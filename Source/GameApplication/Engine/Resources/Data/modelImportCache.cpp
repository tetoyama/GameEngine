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
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <Windows.h>

namespace model_import_cache {
namespace {

namespace fs = std::filesystem;

// Cache 形式 (Key の作り方・比較の内容) を変えたら進める。
constexpr std::string_view kCacheFormat = "GE-ModelImportCache-1";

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
	const std::string stamp = std::to_string(size) + "|" + std::to_string(writeTime.time_since_epoch().count());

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
	return aiImportFileFromMemory(bytes.data(), static_cast<unsigned int>(bytes.size()), 0, "assbin");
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

	if(scene->mNumTextures > 0){
		markNoCache("embedded textures");
		return scene;
	}
	const aiExportDataBlob* blob = aiExportSceneToBlob(scene, "assbin", 0);
	if(!blob || !blob->data || blob->size == 0 || blob->next){
		if(blob) aiReleaseExportBlob(blob);
		markNoCache("assbin export failed");
		return scene;
	}
	// 読み戻して元と同じか確かめてから保存する。
	const aiScene* roundTrip = aiImportFileFromMemory(static_cast<const char*>(blob->data), static_cast<unsigned int>(blob->size), 0, "assbin");
	const bool same = roundTrip && SameScene(scene, roundTrip);
	if(roundTrip) aiReleaseImport(roundTrip);
	if(!same){
		aiReleaseExportBlob(blob);
		markNoCache("assbin round trip differs");
		return scene;
	}
	if(WriteBytesAtomically(key.cacheFile, blob->data, blob->size)){
		RemoveStaleEntries(key);
		diagnostics::startup::AddValue("importCache.model.cooked", 1.0);
	}
	aiReleaseExportBlob(blob);
	return scene;
}

} // namespace

const aiScene* ImportScene(const std::string& path, unsigned int flags, float scale){
	if(CacheDisabled()) return ImportSource(path, flags, scale);
	const std::optional<CacheKey> key = MakeKey(path, flags, scale);
	if(!key) return ImportSource(path, flags, scale);

	std::error_code ec;
	if(fs::exists(key->noCacheFile, ec)) return ImportSource(path, flags, scale);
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

} // namespace model_import_cache
