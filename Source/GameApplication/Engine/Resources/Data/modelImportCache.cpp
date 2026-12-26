// =======================================================================
//
// modelImportCache.cpp
//
// =======================================================================
#include "modelImportCache.h"

#include "Backends/Assimp/cimport.h"
#include "Backends/Assimp/cexport.h"
#include "Backends/Assimp/config.h"
#include "Backends/Assimp/postprocess.h"
#include "Backends/Assimp/scene.h"
#include "Backends/Assimp/version.h"

#include "Assets/HotReloadRules.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Diagnostics/StartupTimeline.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <Windows.h>

namespace model_import_cache {
namespace {

namespace fs = std::filesystem;

// Cache 形式 (Key の作り方・ファイルの中身・比較の内容) を変えたら進める。
// 2: assbin の後ろに名前の Trailer を付けた (この版の Assimp の assbin は aiMesh::mName と aiTexture::mFilename を保存しない)。
constexpr std::string_view kCacheFormat = "GE-ModelImportCache-2";
constexpr char kTrailerMagic[8] = { 'G', 'E', 'M', 'D', 'L', 'N', '0', '1' };

uint64_t Fnv1a64(std::string_view text, uint64_t hash = 0xCBF29CE484222325ull){
	for(unsigned char c : text){
		hash ^= c;
		hash *= 0x100000001B3ull;
	}
	return hash;
}

std::string Hex(uint64_t value){
	char buffer[17];
	std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
	return std::string(buffer, 16);
}

std::string LowerAscii(std::string text){
	for(char& c : text) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	return text;
}

bool CacheDisabled(){
	static const bool disabled = [](){
		char* value = nullptr;
		size_t length = 0;
		bool result = false;
		if(_dupenv_s(&value, &length, "GE_DISABLE_IMPORT_CACHE") == 0 && value){
			result = value[0] != '\0' && value[0] != '0';
			std::free(value);
		}
		return result;
	}();
	return disabled;
}

fs::path CacheDirectory(){
	const fs::path& projectRoot = project::ProjectRoot();
	std::error_code ec;
	const fs::path root = projectRoot.empty() ? fs::current_path(ec) : projectRoot;
	return root / "Library" / "ImportCache" / "Models";
}

const aiScene* ImportSource(const std::string& path, unsigned int flags, float scale){
	if(scale > 0.0f && scale != 1.0f){
		aiPropertyStore* properties = aiCreatePropertyStore();
		aiSetImportPropertyFloat(properties, AI_CONFIG_GLOBAL_SCALE_FACTOR_KEY, scale);
		const aiScene* scene = aiImportFileExWithProperties(path.c_str(), flags | aiProcess_GlobalScale, nullptr, properties);
		aiReleasePropertyStore(properties);
		return scene;
	}
	return aiImportFile(path.c_str(), flags);
}

bool ReadBytes(const fs::path& file, std::vector<char>& bytes){
	std::ifstream stream(file, std::ios::binary | std::ios::ate);
	if(!stream) return false;
	const std::streamoff size = stream.tellg();
	if(size <= 0) return false;
	bytes.resize(static_cast<size_t>(size));
	stream.seekg(0, std::ios::beg);
	return static_cast<bool>(stream.read(bytes.data(), size));
}

bool WriteBytesAtomically(const fs::path& file, const void* data, size_t size){
	std::error_code ec;
	fs::path temporary = file;
	temporary += ".tmp" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetCurrentThreadId());
	{
		std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
		if(!stream) return false;
		stream.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
		if(!stream){
			stream.close();
			fs::remove(temporary, ec);
			return false;
		}
	}
	fs::rename(temporary, file, ec);
	if(ec){
		fs::remove(temporary, ec);
		return false;
	}
	return true;
}

// ---- 名前の Trailer ----------------------------------------------------------
// Cache ファイル = [assbin][名前 (uint32 長さ + bytes) を Mesh 順、続けて Texture 順]
//                  [uint32 Mesh 数][uint32 Texture 数][uint64 assbin のバイト数][kTrailerMagic]

template<typename T>
void AppendPod(std::vector<char>& out, const T& value){
	const char* bytes = reinterpret_cast<const char*>(&value);
	out.insert(out.end(), bytes, bytes + sizeof(T));
}

void AppendName(std::vector<char>& out, const aiString& name){
	AppendPod(out, static_cast<uint32_t>(name.length));
	out.insert(out.end(), name.data, name.data + name.length);
}

std::vector<char> BuildCacheFile(const aiScene* scene, const void* assbin, size_t assbinSize){
	std::vector<char> out(static_cast<const char*>(assbin), static_cast<const char*>(assbin) + assbinSize);
	for(unsigned int i = 0; i < scene->mNumMeshes; ++i) AppendName(out, scene->mMeshes[i]->mName);
	for(unsigned int i = 0; i < scene->mNumTextures; ++i) AppendName(out, scene->mTextures[i]->mFilename);
	AppendPod(out, static_cast<uint32_t>(scene->mNumMeshes));
	AppendPod(out, static_cast<uint32_t>(scene->mNumTextures));
	AppendPod(out, static_cast<uint64_t>(assbinSize));
	out.insert(out.end(), kTrailerMagic, kTrailerMagic + sizeof(kTrailerMagic));
	return out;
}

struct SplitCache {
	size_t assbinSize = 0;
	std::vector<std::string> meshNames;
	std::vector<std::string> textureNames;
};

std::optional<SplitCache> SplitCacheFile(const std::vector<char>& bytes){
	constexpr size_t kFooter = sizeof(uint32_t) * 2 + sizeof(uint64_t) + sizeof(kTrailerMagic);
	if(bytes.size() < kFooter) return std::nullopt;
	const char* footer = bytes.data() + bytes.size() - kFooter;
	if(std::memcmp(footer + kFooter - sizeof(kTrailerMagic), kTrailerMagic, sizeof(kTrailerMagic)) != 0) return std::nullopt;
	uint32_t meshCount = 0, textureCount = 0;
	uint64_t assbinSize = 0;
	std::memcpy(&meshCount, footer, sizeof(meshCount));
	std::memcpy(&textureCount, footer + 4, sizeof(textureCount));
	std::memcpy(&assbinSize, footer + 8, sizeof(assbinSize));
	const size_t namesEnd = bytes.size() - kFooter;
	if(assbinSize == 0 || assbinSize > namesEnd) return std::nullopt;
	SplitCache split;
	split.assbinSize = static_cast<size_t>(assbinSize);
	size_t offset = split.assbinSize;
	auto readName = [&](std::string& name){
		uint32_t length = 0;
		if(namesEnd - offset < sizeof(length)) return false;
		std::memcpy(&length, bytes.data() + offset, sizeof(length));
		offset += sizeof(length);
		if(length >= MAXLEN || namesEnd - offset < length) return false;
		name.assign(bytes.data() + offset, length);
		offset += length;
		return true;
	};
	split.meshNames.resize(meshCount);
	split.textureNames.resize(textureCount);
	for(std::string& name : split.meshNames) if(!readName(name)) return std::nullopt;
	for(std::string& name : split.textureNames) if(!readName(name)) return std::nullopt;
	if(offset != namesEnd) return std::nullopt;
	return split;
}

void SetName(aiString& target, const std::string& name){
	target.length = static_cast<ai_uint32>(name.size());
	std::memcpy(target.data, name.data(), name.size());
	target.data[name.size()] = '\0';
}

// assbin から読んだ aiScene に名前を戻す。数が合わなければ false (壊れた Cache)。
bool RestoreNames(const aiScene* scene, const SplitCache& split){
	if(scene->mNumMeshes != split.meshNames.size() || scene->mNumTextures != split.textureNames.size()) return false;
	aiScene* writable = const_cast<aiScene*>(scene);
	for(unsigned int i = 0; i < writable->mNumMeshes; ++i) SetName(writable->mMeshes[i]->mName, split.meshNames[i]);
	for(unsigned int i = 0; i < writable->mNumTextures; ++i) SetName(writable->mTextures[i]->mFilename, split.textureNames[i]);
	return true;
}

// 読み込み: Trailer を外して assbin を Import し、名前を戻す。
const aiScene* ImportCacheBytes(const std::vector<char>& bytes){
	const std::optional<SplitCache> split = SplitCacheFile(bytes);
	if(!split) return nullptr;
	const aiScene* scene = aiImportFileFromMemory(bytes.data(), static_cast<unsigned int>(split->assbinSize), 0, "assbin");
	if(!scene) return nullptr;
	if(!RestoreNames(scene, *split)){
		aiReleaseImport(scene);
		return nullptr;
	}
	return scene;
}

// ---- 読み戻した Cache と元の aiScene の比較 ------------------------------------

bool SameString(const aiString& a, const aiString& b){
	return a.length == b.length && std::memcmp(a.data, b.data, a.length) == 0;
}

template<typename T>
bool SameArray(const T* a, const T* b, size_t count){
	if((a == nullptr) != (b == nullptr)) return false;
	return !a || count == 0 || std::memcmp(a, b, sizeof(T) * count) == 0;
}

// 構造体の詰め物 (aiVectorKey は double + float3) は比べない。
template<typename Key>
bool SameKeys(const Key* a, const Key* b, unsigned int count){
	if((a == nullptr) != (b == nullptr)) return false;
	for(unsigned int i = 0; a && i < count; ++i){
		if(a[i].mTime != b[i].mTime || std::memcmp(&a[i].mValue, &b[i].mValue, sizeof(a[i].mValue)) != 0) return false;
	}
	return true;
}

bool SameMatrix(const aiMatrix4x4& a, const aiMatrix4x4& b){
	return std::memcmp(&a, &b, sizeof(aiMatrix4x4)) == 0;
}

bool SameMesh(const aiMesh* a, const aiMesh* b){
	if(!a || !b) return a == b;
	if(!SameString(a->mName, b->mName) || a->mNumVertices != b->mNumVertices || a->mNumFaces != b->mNumFaces ||
		a->mMaterialIndex != b->mMaterialIndex || a->mPrimitiveTypes != b->mPrimitiveTypes || a->mNumBones != b->mNumBones ||
		a->mNumAnimMeshes != b->mNumAnimMeshes)
		return false;
	const size_t n = a->mNumVertices;
	if(!SameArray(a->mVertices, b->mVertices, n) || !SameArray(a->mNormals, b->mNormals, n) ||
		!SameArray(a->mTangents, b->mTangents, n) || !SameArray(a->mBitangents, b->mBitangents, n))
		return false;
	for(unsigned int c = 0; c < AI_MAX_NUMBER_OF_COLOR_SETS; ++c)
		if(!SameArray(a->mColors[c], b->mColors[c], n)) return false;
	for(unsigned int c = 0; c < AI_MAX_NUMBER_OF_TEXTURECOORDS; ++c){
		if(a->mNumUVComponents[c] != b->mNumUVComponents[c] || !SameArray(a->mTextureCoords[c], b->mTextureCoords[c], n)) return false;
	}
	for(unsigned int f = 0; f < a->mNumFaces; ++f){
		const aiFace& fa = a->mFaces[f];
		const aiFace& fb = b->mFaces[f];
		if(fa.mNumIndices != fb.mNumIndices || !SameArray(fa.mIndices, fb.mIndices, fa.mNumIndices)) return false;
	}
	for(unsigned int i = 0; i < a->mNumBones; ++i){
		const aiBone* ba = a->mBones[i];
		const aiBone* bb = b->mBones[i];
		if(!ba || !bb) return false;
		if(!SameString(ba->mName, bb->mName) || ba->mNumWeights != bb->mNumWeights || !SameMatrix(ba->mOffsetMatrix, bb->mOffsetMatrix) ||
			!SameArray(ba->mWeights, bb->mWeights, ba->mNumWeights))
			return false;
	}
	return true;
}

bool SameMaterial(const aiMaterial* a, const aiMaterial* b){
	if(!a || !b) return a == b;
	if(a->mNumProperties != b->mNumProperties) return false;
	for(unsigned int i = 0; i < a->mNumProperties; ++i){
		const aiMaterialProperty* pa = a->mProperties[i];
		const aiMaterialProperty* pb = b->mProperties[i];
		if(!pa || !pb) return false;
		if(!SameString(pa->mKey, pb->mKey) || pa->mSemantic != pb->mSemantic || pa->mIndex != pb->mIndex ||
			pa->mType != pb->mType || pa->mDataLength != pb->mDataLength || !SameArray(pa->mData, pb->mData, pa->mDataLength))
			return false;
	}
	return true;
}

bool SameAnimation(const aiAnimation* a, const aiAnimation* b){
	if(!a || !b) return a == b;
	if(!SameString(a->mName, b->mName) || a->mDuration != b->mDuration || a->mTicksPerSecond != b->mTicksPerSecond ||
		a->mNumChannels != b->mNumChannels || a->mNumMeshChannels != b->mNumMeshChannels || a->mNumMorphMeshChannels != b->mNumMorphMeshChannels)
		return false;
	for(unsigned int i = 0; i < a->mNumChannels; ++i){
		const aiNodeAnim* ca = a->mChannels[i];
		const aiNodeAnim* cb = b->mChannels[i];
		if(!ca || !cb) return false;
		if(!SameString(ca->mNodeName, cb->mNodeName) || ca->mNumPositionKeys != cb->mNumPositionKeys ||
			ca->mNumRotationKeys != cb->mNumRotationKeys || ca->mNumScalingKeys != cb->mNumScalingKeys ||
			ca->mPreState != cb->mPreState || ca->mPostState != cb->mPostState ||
			!SameKeys(ca->mPositionKeys, cb->mPositionKeys, ca->mNumPositionKeys) ||
			!SameKeys(ca->mRotationKeys, cb->mRotationKeys, ca->mNumRotationKeys) ||
			!SameKeys(ca->mScalingKeys, cb->mScalingKeys, ca->mNumScalingKeys))
			return false;
	}
	return true;
}

bool SameTexture(const aiTexture* a, const aiTexture* b){
	if(!a || !b) return a == b;
	if(a->mWidth != b->mWidth || a->mHeight != b->mHeight || !SameString(a->mFilename, b->mFilename) ||
		std::strncmp(a->achFormatHint, b->achFormatHint, HINTMAXTEXTURELEN) != 0)
		return false;
	// mHeight == 0 は圧縮画像 (mWidth バイト)、それ以外は mWidth * mHeight 個の aiTexel。
	const size_t bytes = a->mHeight == 0 ? a->mWidth : static_cast<size_t>(a->mWidth) * a->mHeight * sizeof(aiTexel);
	if((a->pcData == nullptr) != (b->pcData == nullptr)) return false;
	return !a->pcData || bytes == 0 || std::memcmp(a->pcData, b->pcData, bytes) == 0;
}

bool SameNode(const aiNode* a, const aiNode* b, int depth = 0){
	if(!a || !b) return a == b;
	if(depth > 1024) return false;
	if(!SameString(a->mName, b->mName) || !SameMatrix(a->mTransformation, b->mTransformation) ||
		a->mNumMeshes != b->mNumMeshes || a->mNumChildren != b->mNumChildren ||
		!SameArray(a->mMeshes, b->mMeshes, a->mNumMeshes))
		return false;
	const unsigned int metaA = a->mMetaData ? a->mMetaData->mNumProperties : 0;
	const unsigned int metaB = b->mMetaData ? b->mMetaData->mNumProperties : 0;
	if(metaA != metaB) return false;
	for(unsigned int i = 0; i < a->mNumChildren; ++i)
		if(!SameNode(a->mChildren[i], b->mChildren[i], depth + 1)) return false;
	return true;
}

bool SameScene(const aiScene* a, const aiScene* b){
	if(!a || !b) return false;
	if(a->mNumMeshes != b->mNumMeshes || a->mNumMaterials != b->mNumMaterials || a->mNumAnimations != b->mNumAnimations ||
		a->mNumTextures != b->mNumTextures || a->mNumLights != b->mNumLights || a->mNumCameras != b->mNumCameras ||
		a->mFlags != b->mFlags)
		return false;
	for(unsigned int i = 0; i < a->mNumMeshes; ++i) if(!SameMesh(a->mMeshes[i], b->mMeshes[i])) return false;
	for(unsigned int i = 0; i < a->mNumMaterials; ++i) if(!SameMaterial(a->mMaterials[i], b->mMaterials[i])) return false;
	for(unsigned int i = 0; i < a->mNumAnimations; ++i) if(!SameAnimation(a->mAnimations[i], b->mAnimations[i])) return false;
	for(unsigned int i = 0; i < a->mNumTextures; ++i) if(!SameTexture(a->mTextures[i], b->mTextures[i])) return false;
	return SameNode(a->mRootNode, b->mRootNode);
}

// ---- Cache の場所 --------------------------------------------------------------

struct CacheKey {
	fs::path directory;
	std::string pathHash;   // ファイル名の前半 (同じ Model の古い Cache を探す)
	fs::path cacheFile;
	fs::path noCacheFile;
};

std::optional<CacheKey> MakeKey(const std::string& path, unsigned int flags, float scale){
	std::error_code ec;
	const fs::path source = fs::absolute(project::PathFromEngineString(path), ec).lexically_normal();
	if(ec) return std::nullopt;
	const uintmax_t size = fs::file_size(source, ec);
	if(ec) return std::nullopt;
	const auto writeTime = fs::last_write_time(source, ec);
	if(ec) return std::nullopt;

	uint32_t scaleBits = 0;
	static_assert(sizeof(scaleBits) == sizeof(scale));
	std::memcpy(&scaleBits, &scale, sizeof(scale));
	const std::string identity = std::string(kCacheFormat) +
		"|assimp " + std::to_string(aiGetVersionMajor()) + "." + std::to_string(aiGetVersionMinor()) + "." +
		std::to_string(aiGetVersionPatch()) + "." + std::to_string(aiGetVersionRevision()) +
		"|" + LowerAscii(project::PathToUtf8(fs::path(source.generic_wstring()))) +
		"|flags " + std::to_string(flags) + "|scale " + std::to_string(scaleBits);
	std::string stamp = std::to_string(size) + "|" + std::to_string(writeTime.time_since_epoch().count());
	// OBJ の材質は別ファイル (.mtl)。書き換えたら別 Key にする。
	if(LowerAscii(project::PathToUtf8(source.extension())) == ".obj"){
		std::ifstream file(source, std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(file)), {});
		for(const std::string& library : assets::hotreload::ParseObjMaterialLibraries(text)){
			const fs::path material = source.parent_path() / project::PathFromEngineString(library);
			std::error_code missing;
			const uintmax_t materialSize = fs::file_size(material, missing);
			const auto materialTime = fs::last_write_time(material, missing);
			stamp += missing ? "|none" : "|" + std::to_string(materialSize) + "|" + std::to_string(materialTime.time_since_epoch().count());
		}
	}

	CacheKey key;
	key.directory = CacheDirectory();
	key.pathHash = Hex(Fnv1a64(identity));
	const std::string stem = key.pathHash + "-" + Hex(Fnv1a64(stamp, Fnv1a64(identity)));
	key.cacheFile = key.directory / (stem + ".assbin");
	key.noCacheFile = key.directory / (stem + ".nocache");
	return key;
}

// 同じ Model (pathHash) の古い Cache を消す (元ファイルを書き換えた後に残るもの)。
void RemoveStaleEntries(const CacheKey& key){
	std::error_code ec;
	const std::wstring prefix(key.pathHash.begin(), key.pathHash.end());
	const std::wstring current = key.cacheFile.stem().wstring();
	for(fs::directory_iterator it(key.directory, ec), end; !ec && it != end; it.increment(ec)){
		const std::wstring name = it->path().filename().wstring();
		if(name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0 && name[prefix.size()] == L'-' &&
			it->path().stem().wstring() != current){
			std::error_code removeError;
			fs::remove(it->path(), removeError);
		}
	}
}

const aiScene* LoadCached(const fs::path& cacheFile){
	std::vector<char> bytes;
	if(!ReadBytes(cacheFile, bytes)) return nullptr;
	return ImportCacheBytes(bytes);
}

// 元ファイルを Import して Cache を作る。Cache できなくても Import 結果は返す。
const aiScene* ImportAndCook(const std::string& path, unsigned int flags, float scale, const CacheKey& key){
	const aiScene* scene = ImportSource(path, flags, scale);
	if(!scene) return nullptr;

	std::error_code ec;
	fs::create_directories(key.directory, ec);
	auto markNoCache = [&](const char* reason){
		const std::string text = std::string(reason) + "\n" + path + "\n";
		WriteBytesAtomically(key.noCacheFile, text.data(), text.size());
		OutputDebugStringA(("ModelImportCache: not cached (" + std::string(reason) + "): " + path + "\n").c_str());
	};

	const aiExportDataBlob* blob = aiExportSceneToBlob(scene, "assbin", 0);
	if(!blob || !blob->data || blob->size == 0 || blob->next){
		if(blob) aiReleaseExportBlob(blob);
		markNoCache("assbin export failed");
		return scene;
	}
	const std::vector<char> file = BuildCacheFile(scene, blob->data, blob->size);
	aiReleaseExportBlob(blob);
	// 保存するのと同じバイト列を読み戻し (名前の復元まで)、元と同じか確かめてから保存する。
	const aiScene* roundTrip = ImportCacheBytes(file);
	const bool same = roundTrip && SameScene(scene, roundTrip);
	if(roundTrip) aiReleaseImport(roundTrip);
	if(!same){
		markNoCache("assbin round trip differs");
		return scene;
	}
	if(WriteBytesAtomically(key.cacheFile, file.data(), file.size())){
		RemoveStaleEntries(key);
		diagnostics::startup::AddValue("importCache.model.cooked", 1.0);
	}
	return scene;
}

} // namespace

namespace {
const aiScene* ImportAny(const std::string& path, unsigned int flags, float scale){
	if(CacheDisabled()) return ImportSource(path, flags, scale);
	const std::optional<CacheKey> key = MakeKey(path, flags, scale);
	if(!key) return ImportSource(path, flags, scale);

	std::error_code ec;
	if(fs::exists(key->noCacheFile, ec)){
		diagnostics::startup::AddValue("importCache.model.uncacheable", 1.0);
		return ImportSource(path, flags, scale);
	}
	if(fs::exists(key->cacheFile, ec)){
		if(const aiScene* cached = LoadCached(key->cacheFile)){
			diagnostics::startup::AddValue("importCache.model.hits", 1.0);
			return cached;
		}
		// 壊れた Cache (書き込み途中で落ちた等) は作り直す。
		fs::remove(key->cacheFile, ec);
	}
	return ImportAndCook(path, flags, scale, *key);
}

// glTF の時刻はミリ秒 (1000 tick/秒) で来る。Animator を使わない再生は 60 tick/秒 で進むので、そろえる。
void NormalizeTicks(const aiScene* scene){
	for(unsigned int i = 0; scene && i < scene->mNumAnimations; ++i){
		aiAnimation* animation = scene->mAnimations[i];
		if(!animation || animation->mTicksPerSecond != 1000.0) continue;
		constexpr double ratio = 60.0 / 1000.0;
		animation->mTicksPerSecond = 60.0;
		animation->mDuration *= ratio;
		for(unsigned int c = 0; c < animation->mNumChannels; ++c){
			aiNodeAnim* channel = animation->mChannels[c];
			for(unsigned int k = 0; k < channel->mNumPositionKeys; ++k) channel->mPositionKeys[k].mTime *= ratio;
			for(unsigned int k = 0; k < channel->mNumRotationKeys; ++k) channel->mRotationKeys[k].mTime *= ratio;
			for(unsigned int k = 0; k < channel->mNumScalingKeys; ++k) channel->mScalingKeys[k].mTime *= ratio;
		}
	}
}

// 法線の無いファイルでは、この版の Assimp は左手系へ直した後に法線を作るので、面の裏を向く。
// 三角形の表とほぼ全部が逆を向いている Mesh は、法線を裏返す。
void FixGeneratedNormals(const aiScene* scene){
	for(unsigned int m = 0; scene && m < scene->mNumMeshes; ++m){
		aiMesh* mesh = scene->mMeshes[m];
		if(!mesh || !mesh->mNormals || !mesh->mVertices) continue;
		std::size_t same = 0, opposite = 0;
		for(unsigned int f = 0; f < mesh->mNumFaces; ++f){
			const aiFace& face = mesh->mFaces[f];
			if(face.mNumIndices != 3) continue;
			const aiVector3D& a = mesh->mVertices[face.mIndices[0]];
			const aiVector3D u = mesh->mVertices[face.mIndices[1]] - a, v = mesh->mVertices[face.mIndices[2]] - a;
			const aiVector3D n = mesh->mNormals[face.mIndices[0]] + mesh->mNormals[face.mIndices[1]] + mesh->mNormals[face.mIndices[2]];
			const float facing = (u.y * v.z - u.z * v.y) * n.x + (u.z * v.x - u.x * v.z) * n.y + (u.x * v.y - u.y * v.x) * n.z;
			same += facing > 0.0f;
			opposite += facing < 0.0f;
		}
		if(opposite == 0 || same * 20 > opposite) continue;
		for(unsigned int v = 0; v < mesh->mNumVertices; ++v) mesh->mNormals[v] *= -1.0f;
	}
}
} // namespace

const aiScene* ImportScene(const std::string& path, unsigned int flags, float scale){
	const aiScene* scene = ImportAny(path, flags, scale);
	NormalizeTicks(scene);
	FixGeneratedNormals(scene);
	return scene;
}

} // namespace model_import_cache
