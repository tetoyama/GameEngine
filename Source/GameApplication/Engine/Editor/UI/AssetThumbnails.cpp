// =======================================================================
//
// AssetThumbnails.cpp
//
// =======================================================================
#include "AssetThumbnails.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>

#include <DirectXMath.h>
#include <Windows.h>

#include "Assets/AssetDatabase.h"
#include "Backends/yaml-cpp/yaml.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Resources/Loader/modelLoader.h"
#include "Resources/Loader/textureImage.h"

using namespace DirectX;
namespace fs = std::filesystem;

namespace {

constexpr int kScale = 2;   // 縁をなめらかにするため、縦横 2 倍で描いて縮める
constexpr int kRender = AssetThumbnails::kSize * kScale;
constexpr std::uint32_t kFormat = 1;

std::wstring Extension(const fs::path& path){
	std::wstring extension = path.extension().wstring();
	std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
	return extension;
}

bool IsModel(const fs::path& path){
	const std::wstring extension = Extension(path);
	return extension == L".fbx" || extension == L".obj" || extension == L".glb" || extension == L".gltf";
}

std::uint64_t Hash(const void* data, std::size_t size, std::uint64_t hash = 14695981039346656037ull){
	const auto* bytes = static_cast<const unsigned char*>(data);
	for(std::size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
	return hash;
}

std::uint64_t Stamp(const fs::path& path){
	std::error_code error;
	const std::uint64_t values[] = {
		static_cast<std::uint64_t>(fs::file_size(path, error)),
		static_cast<std::uint64_t>(fs::last_write_time(path, error).time_since_epoch().count()), kFormat };
	return Hash(values, sizeof(values)) | 1;
}

fs::path CacheFile(const std::wstring& key, std::uint64_t stamp){
	const fs::path& project = project::ProjectRoot();
	std::error_code error;
	wchar_t name[48];
	swprintf_s(name, L"%016llx-%016llx.rgba", Hash(key.data(), key.size() * sizeof(wchar_t)), stamp);
	return (project.empty() ? fs::current_path(error) : project) / "Library" / "Thumbnails" / name;
}

// 色の画像。小さく描くので、256 までに縮めて最も近い画素を読む。
struct Picture {
	std::vector<std::uint8_t> pixels;
	int width = 0, height = 0;

	bool Set(textureimage::Image& image){
		ScratchImage converted;
		if(IsCompressed(image.metadata.format)){
			ScratchImage plain;
			if(FAILED(Decompress(*image.pixels.GetImage(0, 0, 0), DXGI_FORMAT_R8G8B8A8_UNORM, plain))) return false;
			image.pixels = std::move(plain);
		} else if(image.metadata.format != DXGI_FORMAT_R8G8B8A8_UNORM){
			if(FAILED(Convert(*image.pixels.GetImage(0, 0, 0), DXGI_FORMAT_R8G8B8A8_UNORM, TEX_FILTER_DEFAULT, TEX_THRESHOLD_DEFAULT, converted))) return false;
			image.pixels = std::move(converted);
		}
		const DirectX::Image* source = image.pixels.GetImage(0, 0, 0);
		ScratchImage resized;
		if(source && (source->width > 256 || source->height > 256) &&
			SUCCEEDED(Resize(*source, (std::min)(source->width, size_t(256)), (std::min)(source->height, size_t(256)), TEX_FILTER_BOX, resized))){
			source = resized.GetImage(0, 0, 0);
		}
		if(!source) return false;
		width = static_cast<int>(source->width);
		height = static_cast<int>(source->height);
		pixels.resize(static_cast<std::size_t>(width) * height * 4);
		for(int y = 0; y < height; ++y) std::copy_n(source->pixels + y * source->rowPitch, width * 4, pixels.data() + static_cast<std::size_t>(y) * width * 4);
		return true;
	}

	XMFLOAT4 At(float u, float v) const {
		const int x = (std::min)(static_cast<int>((u - std::floor(u)) * width), width - 1);
		const int y = (std::min)(static_cast<int>((v - std::floor(v)) * height), height - 1);
		const std::uint8_t* pixel = &pixels[(static_cast<std::size_t>(y) * width + x) * 4];
		return { pixel[0] / 255.0f, pixel[1] / 255.0f, pixel[2] / 255.0f, pixel[3] / 255.0f };
	}
};

std::unique_ptr<Picture> LoadPicture(const aiScene& scene, const aiMaterial& material, const fs::path& directory){
	aiString reference;
	if(material.GetTexture(aiTextureType_BASE_COLOR, 0, &reference) != AI_SUCCESS || reference.length == 0){
		if(material.GetTexture(aiTextureType_DIFFUSE, 0, &reference) != AI_SUCCESS || reference.length == 0) return nullptr;
	}
	auto picture = std::make_unique<Picture>();
	textureimage::Image image;
	const std::string key = reference.C_Str();
	const std::string fileName = key.substr(key.find_last_of("/\\") + 1);
	for(unsigned int i = 0; i < scene.mNumTextures; ++i){
		const aiTexture* embedded = scene.mTextures[i];
		if(!embedded || !embedded->pcData || embedded->mHeight != 0) continue;
		if(key != "*" + std::to_string(i) && key != embedded->mFilename.C_Str() && fileName != embedded->mFilename.C_Str()) continue;
		if(FAILED(LoadFromWICMemory(embedded->pcData, embedded->mWidth, WIC_FLAGS_IGNORE_SRGB, &image.metadata, image.pixels)) &&
			FAILED(LoadFromTGAMemory(embedded->pcData, embedded->mWidth, &image.metadata, image.pixels))) return nullptr;
		return picture->Set(image) ? std::move(picture) : nullptr;
	}
	const fs::path relative = project::PathFromEngineString(key);
	for(const fs::path& candidate : { directory / relative, directory / relative.filename(), directory / "textures" / relative.filename() }){
		std::error_code error;
		if(fs::is_regular_file(candidate, error)) return textureimage::Load(candidate, image) && picture->Set(image) ? std::move(picture) : nullptr;
	}
	return nullptr;
}

struct Corner {
	XMFLOAT3 position;   // 画素の位置と奥行き
	XMFLOAT3 normal;
	XMFLOAT4 color;
	float u = 0.0f, v = 0.0f;
};

struct Canvas {
	std::vector<float> depth = std::vector<float>(static_cast<std::size_t>(kRender) * kRender, 1.0e30f);
	std::vector<XMFLOAT4> color = std::vector<XMFLOAT4>(static_cast<std::size_t>(kRender) * kRender, XMFLOAT4(0, 0, 0, 0));

	void Triangle(const Corner& a, const Corner& b, const Corner& c, const Picture* picture){
		const float area = (b.position.x - a.position.x) * (c.position.y - a.position.y) - (c.position.x - a.position.x) * (b.position.y - a.position.y);
		if(!(std::fabs(area) > 1.0e-6f)) return;
		const int left = (std::max)(0, static_cast<int>(std::floor((std::min)({ a.position.x, b.position.x, c.position.x }))));
		const int right = (std::min)(kRender - 1, static_cast<int>(std::ceil((std::max)({ a.position.x, b.position.x, c.position.x }))));
		const int top = (std::max)(0, static_cast<int>(std::floor((std::min)({ a.position.y, b.position.y, c.position.y }))));
		const int bottom = (std::min)(kRender - 1, static_cast<int>(std::ceil((std::max)({ a.position.y, b.position.y, c.position.y }))));
		for(int y = top; y <= bottom; ++y) for(int x = left; x <= right; ++x){
			const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
			const float wb = ((px - a.position.x) * (c.position.y - a.position.y) - (c.position.x - a.position.x) * (py - a.position.y)) / area;
			const float wc = ((b.position.x - a.position.x) * (py - a.position.y) - (px - a.position.x) * (b.position.y - a.position.y)) / area;
			const float wa = 1.0f - wb - wc;
			if(wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
			const float z = a.position.z * wa + b.position.z * wb + c.position.z * wc;
			const std::size_t index = static_cast<std::size_t>(y) * kRender + x;
			if(z >= depth[index]) continue;

			XMVECTOR surface = XMLoadFloat4(&a.color) * wa + XMLoadFloat4(&b.color) * wb + XMLoadFloat4(&c.color) * wc;
			if(picture){
				const XMFLOAT4 sample = picture->At(a.u * wa + b.u * wb + c.u * wc, a.v * wa + b.v * wb + c.v * wc);
				if(sample.w < 0.35f) continue;   // 葉などの抜き
				surface = surface * XMLoadFloat4(&sample);
			}
			// 左上の手前からの光と、空の明るさ。裏を向いた面も暗くしすぎない。
			XMVECTOR normal = XMVector3Normalize(XMLoadFloat3(&a.normal) * wa + XMLoadFloat3(&b.normal) * wb + XMLoadFloat3(&c.normal) * wc);
			if(XMVectorGetZ(normal) > 0.0f) normal = -normal;
			const float light = (std::max)(0.0f, XMVectorGetX(XMVector3Dot(normal, XMVector3Normalize(XMVectorSet(-0.45f, 0.65f, -0.6f, 0.0f)))));
			const float sky = XMVectorGetY(normal) * 0.5f + 0.5f;
			surface = surface * (0.30f + 0.22f * sky + 0.62f * light);
			depth[index] = z;
			XMStoreFloat4(&color[index], XMVectorSetW(XMVectorSaturate(surface), 1.0f));
		}
	}

	std::vector<std::uint8_t> Shrink() const {
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(AssetThumbnails::kSize) * AssetThumbnails::kSize * 4);
		for(int y = 0; y < AssetThumbnails::kSize; ++y) for(int x = 0; x < AssetThumbnails::kSize; ++x){
			XMVECTOR sum = XMVectorZero();
			for(int j = 0; j < kScale; ++j) for(int i = 0; i < kScale; ++i) sum += XMLoadFloat4(&color[static_cast<std::size_t>(y * kScale + j) * kRender + x * kScale + i]);
			const float alpha = XMVectorGetW(sum);
			XMFLOAT4 value(0, 0, 0, 0);
			if(alpha > 0.0f) XMStoreFloat4(&value, XMVectorSetW(sum / alpha, alpha / (kScale * kScale)));
			std::uint8_t* pixel = &pixels[(static_cast<std::size_t>(y) * AssetThumbnails::kSize + x) * 4];
			pixel[0] = static_cast<std::uint8_t>(value.x * 255.0f + 0.5f);
			pixel[1] = static_cast<std::uint8_t>(value.y * 255.0f + 0.5f);
			pixel[2] = static_cast<std::uint8_t>(value.z * 255.0f + 0.5f);
			pixel[3] = static_cast<std::uint8_t>(value.w * 255.0f + 0.5f);
		}
		return pixels;
	}
};

std::vector<std::uint8_t> RenderModel(const fs::path& path){
	const std::string name = project::PathToUtf8(path);
	assets::ModelImportSettings import;
	if(const assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		if(const auto record = database->FindByPath(name)) import = assets::ModelImportSettings::From(record->meta.settings);
	}
	const aiScene* scene = model_import_cache::ImportScene(name, kModelImportFlags, import.scale);
	if(!scene) return {};
	const std::unique_ptr<const aiScene, void(*)(const aiScene*)> release(scene, [](const aiScene* value){ aiReleaseImport(value); });

	bool skinned = false;
	for(unsigned int m = 0; m < scene->mNumMeshes; ++m) skinned = skinned || scene->mMeshes[m]->HasBones();
	const bool zUp = import.upAxis == "Z";
	// 描画 (modelLoader.h) と同じ向き。骨のあるモデルは正面が見える側から描く。
	const auto oriented = [&](const aiVector3D& value){
		XMVECTOR result = zUp ? XMVectorSet(value.x, -value.z, value.y, 0.0f) : XMVectorSet(value.x, value.y, value.z, 0.0f);
		if(skinned && !zUp) result = result * XMVectorSet(-1.0f, 1.0f, -1.0f, 0.0f);
		return result;
	};
	const XMMATRIX turn = XMMatrixRotationY(skinned ? XM_PI - 0.45f : 0.6f) * XMMatrixRotationX(skinned ? -0.12f : -0.42f);

	XMVECTOR minimum = XMVectorReplicate(1.0e30f), maximum = XMVectorReplicate(-1.0e30f);
	std::size_t points = 0;
	for(unsigned int m = 0; m < scene->mNumMeshes; ++m){
		const aiMesh& mesh = *scene->mMeshes[m];
		for(unsigned int v = 0; mesh.HasPositions() && v < mesh.mNumVertices; ++v, ++points){
			const XMVECTOR position = XMVector3TransformCoord(oriented(mesh.mVertices[v]), turn);
			minimum = XMVectorMin(minimum, position);
			maximum = XMVectorMax(maximum, position);
		}
	}
	if(points == 0) return {};
	XMFLOAT3 size, center;
	XMStoreFloat3(&size, maximum - minimum);
	XMStoreFloat3(&center, (maximum + minimum) * 0.5f);
	const float extent = (std::max)(size.x, size.y);
	if(!(extent > 0.0f) || !std::isfinite(extent)) return {};
	const float pixels = kRender * 0.92f / extent;

	std::vector<std::unique_ptr<Picture>> pictures(scene->mNumMaterials);
	std::vector<XMFLOAT4> colors(scene->mNumMaterials, XMFLOAT4(0.8f, 0.8f, 0.8f, 1.0f));
	for(unsigned int i = 0; i < scene->mNumMaterials; ++i){
		pictures[i] = LoadPicture(*scene, *scene->mMaterials[i], path.parent_path());
		aiColor4D color;
		if(scene->mMaterials[i]->Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS || scene->mMaterials[i]->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS){
			// 材質の色はリニア。画像と同じ見た目の値へ直す。
			const auto encode = [](float value){ return std::pow(std::clamp(value, 0.0f, 1.0f), 1.0f / 2.2f); };
			colors[i] = XMFLOAT4(encode(color.r), encode(color.g), encode(color.b), 1.0f);
		}
		if(pictures[i] && colors[i].x + colors[i].y + colors[i].z < 0.05f) colors[i] = XMFLOAT4(1, 1, 1, 1);
	}

	Canvas canvas;
	std::vector<Corner> corners;
	for(unsigned int m = 0; m < scene->mNumMeshes; ++m){
		const aiMesh& mesh = *scene->mMeshes[m];
		if(!mesh.HasPositions()) continue;
		const bool material = mesh.mMaterialIndex < scene->mNumMaterials;
		const XMFLOAT4 base = material ? colors[mesh.mMaterialIndex] : XMFLOAT4(0.8f, 0.8f, 0.8f, 1.0f);
		corners.resize(mesh.mNumVertices);
		for(unsigned int v = 0; v < mesh.mNumVertices; ++v){
			Corner& corner = corners[v];
			XMFLOAT3 position;
			XMStoreFloat3(&position, XMVector3TransformCoord(oriented(mesh.mVertices[v]), turn));
			corner.position = XMFLOAT3((position.x - center.x) * pixels + kRender * 0.5f, kRender * 0.5f - (position.y - center.y) * pixels, position.z);
			XMStoreFloat3(&corner.normal, mesh.HasNormals() ? XMVector3TransformNormal(oriented(mesh.mNormals[v]), turn) : XMVectorSet(0, 0, -1, 0));
			const XMFLOAT4 tint = MeshVertexColor(mesh, v);
			corner.color = XMFLOAT4(base.x * tint.x, base.y * tint.y, base.z * tint.z, 1.0f);
			if(mesh.HasTextureCoords(0)){
				corner.u = mesh.mTextureCoords[0][v].x;
				corner.v = mesh.mTextureCoords[0][v].y;
			}
		}
		const Picture* picture = material ? pictures[mesh.mMaterialIndex].get() : nullptr;
		for(unsigned int f = 0; f < mesh.mNumFaces; ++f){
			const aiFace& face = mesh.mFaces[f];
			if(face.mNumIndices == 3) canvas.Triangle(corners[face.mIndices[0]], corners[face.mIndices[1]], corners[face.mIndices[2]], picture);
		}
	}
	return canvas.Shrink();
}

// Prefab の中のモデル。ファイルが一番大きい物を代表にする。
fs::path ModelOf(const fs::path& prefab){
	fs::path best;
	std::uintmax_t largest = 0;
	try {
		std::ifstream stream(prefab);
		YAML::Node root = YAML::Load(stream);
		assets::ResolveSceneDocument(root);
		for(const YAML::Node& entity : root["Entities"]) for(const YAML::Node& component : entity["Components"]){
			if(component["Component"].as<std::string>("") != "ModelRendererComponent" || !component["FilePath"]) continue;
			const YAML::Node value = component["FilePath"];
			const fs::path model = project::ResolveAssetFsPath(value.IsMap() ? value["path"].as<std::string>("") : value.as<std::string>(""));
			std::error_code error;
			const std::uintmax_t size = fs::file_size(model, error);
			if(!error && IsModel(model) && size > largest){
				largest = size;
				best = model;
			}
		}
	}
	catch(const std::exception&){} // 読めない Prefab には絵が無いだけ
	return best;
}

} // namespace

bool AssetThumbnails::Supports(const fs::path& path){
	return IsModel(path) || Extension(path) == L".prefab";
}

std::vector<std::uint8_t> AssetThumbnails::Render(const fs::path& path){
	const fs::path model = IsModel(path) ? path : ModelOf(path);
	return model.empty() ? std::vector<std::uint8_t>{} : RenderModel(model);
}

ID3D11ShaderResourceView* AssetThumbnails::Get(ID3D11Device* device, const fs::path& path){
	{
		std::vector<Work> done;
		{
			std::lock_guard lock(m_mutex);
			done.swap(m_done);
		}
		for(Work& work : done){
			Entry& entry = m_entries[work.key];
			entry.waiting = false;
			entry.view.Reset();
			if(work.pixels.empty() || !device) continue;
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = desc.Height = kSize;
			desc.MipLevels = desc.ArraySize = 1;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.Usage = D3D11_USAGE_IMMUTABLE;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			const D3D11_SUBRESOURCE_DATA data{ work.pixels.data(), kSize * 4, 0 };
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			if(SUCCEEDED(device->CreateTexture2D(&desc, &data, texture.GetAddressOf()))) device->CreateShaderResourceView(texture.Get(), nullptr, entry.view.GetAddressOf());
		}
	}

	std::error_code error;
	const std::wstring key = path.lexically_normal().wstring();
	Entry& entry = m_entries[key];
	if(entry.generation != m_generation && !entry.waiting){
		entry.generation = m_generation;
		const std::uint64_t stamp = Stamp(path);
		if(stamp != entry.stamp){
			entry.stamp = stamp;
			entry.waiting = true;
			{
				std::lock_guard lock(m_mutex);
				m_queue.push_front({ key, stamp, {} });   // 今見ている物を先に描く
			}
			if(!m_thread.joinable()) m_thread = std::thread([this]{ Run(); });
			m_wake.notify_one();
		}
	}
	return entry.view.Get();
}

void AssetThumbnails::Run(){
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	while(true){
		Work work;
		{
			std::unique_lock lock(m_mutex);
			m_wake.wait(lock, [this]{ return m_stop || !m_queue.empty(); });
			if(m_stop) break;
			work = std::move(m_queue.front());
			m_queue.pop_front();
		}
		constexpr std::size_t bytes = static_cast<std::size_t>(kSize) * kSize * 4;
		const fs::path file = CacheFile(work.key, work.stamp);
		std::error_code error;
		if(fs::file_size(file, error) == bytes){
			work.pixels.resize(bytes);
			std::ifstream stream(file, std::ios::binary);
			if(!stream.read(reinterpret_cast<char*>(work.pixels.data()), bytes)) work.pixels.clear();
		}
		if(work.pixels.empty()){
			try { work.pixels = Render(work.key); }
			catch(const std::exception&){ work.pixels.clear(); }
			if(!work.pixels.empty()){
				// 古い絵は、同じ元ファイル (名前の前半) の物だけ消す。
				fs::create_directories(file.parent_path(), error);
				const std::wstring prefix = file.filename().wstring().substr(0, 17);
				std::vector<fs::path> old;
				for(fs::directory_iterator it(file.parent_path(), error), end; !error && it != end; it.increment(error)){
					if(it->path().filename().wstring().starts_with(prefix)) old.push_back(it->path());
				}
				for(const fs::path& path : old) fs::remove(path, error);
				std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(work.pixels.data()), bytes);
			}
		}
		std::lock_guard lock(m_mutex);
		m_done.push_back(std::move(work));
	}
	if(SUCCEEDED(com)) CoUninitialize();
}

void AssetThumbnails::Stop(){
	{
		std::lock_guard lock(m_mutex);
		m_stop = true;
		m_queue.clear();
	}
	m_wake.notify_all();
	if(m_thread.joinable()) m_thread.join();
	m_stop = false;
	m_entries.clear();
}
