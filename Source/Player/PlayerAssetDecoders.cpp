// =======================================================================
//
// PlayerAssetDecoders.cpp
//
// =======================================================================
#include "Player/PlayerAssetDecoders.h"

#include <algorithm>
#include <cstring>
#include <limits>

#if __has_include(<assimp/cimport.h>)
#include <assimp/cimport.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/material.h>
#else
// Windows: リポジトリ同梱の Assimp (assimp-vc143-mt) を Editor と共有する。
#include "Backends/Assimp/cimport.h"
#include "Backends/Assimp/postprocess.h"
#include "Backends/Assimp/scene.h"
#include "Backends/Assimp/material.h"
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_BMP
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4456 4457 4701 4702 4100)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "Backends/llama/vendor/stb/stb_image.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace player {

std::optional<MeshData> DecodeModel(std::span<const std::byte> bytes, std::string_view extension, bool isBlender, std::string* error){
	std::string hint(extension);
	if(!hint.empty() && hint.front() == '.') hint.erase(hint.begin());
	const aiScene* scene = aiImportFileFromMemory(reinterpret_cast<const char*>(bytes.data()), static_cast<unsigned int>(bytes.size()),
		aiProcessPreset_TargetRealtime_MaxQuality | aiProcess_ConvertToLeftHanded, hint.c_str());
	if(!scene){
		if(error) *error = aiGetErrorString();
		return std::nullopt;
	}
	MeshData mesh;
	if(scene->mNumMeshes > 0 && scene->mMaterials && scene->mMeshes[0]->mMaterialIndex < scene->mNumMaterials){
		aiColor4D color;
		if(aiGetMaterialColor(scene->mMaterials[scene->mMeshes[0]->mMaterialIndex], AI_MATKEY_COLOR_DIFFUSE, &color) == AI_SUCCESS)
			mesh.diffuseColor = { color.r, color.g, color.b, color.a };
	}
	bool first = true;
	for(unsigned int m = 0; m < scene->mNumMeshes; ++m){
		const aiMesh* source = scene->mMeshes[m];
		const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
		const bool skinnedFlip = source->HasBones() && !isBlender;   // modelLoader.h の Bind Pose 回転と同じ
		for(unsigned int v = 0; v < source->mNumVertices; ++v){
			MeshVertex vertex{};
			aiVector3D p = source->HasPositions() ? source->mVertices[v] : aiVector3D(0, 0, 0);
			aiVector3D n = source->HasNormals() ? source->mNormals[v] : aiVector3D(1, 1, 1);
			if(isBlender){ p = aiVector3D(p.x, -p.z, p.y); n = aiVector3D(n.x, -n.z, n.y); }
			if(skinnedFlip){ p = aiVector3D(-p.x, p.y, -p.z); n = aiVector3D(-n.x, n.y, -n.z); }
			vertex.position[0] = p.x; vertex.position[1] = p.y; vertex.position[2] = p.z;
			vertex.normal[0] = n.x; vertex.normal[1] = n.y; vertex.normal[2] = n.z;
			if(source->HasTextureCoords(0)){
				vertex.texCoord[0] = source->mTextureCoords[0][v].x;
				vertex.texCoord[1] = source->mTextureCoords[0][v].y;
			}
			const Float3 position{ p.x, p.y, p.z };
			if(first){ mesh.boundsMin = mesh.boundsMax = position; first = false; }
			mesh.boundsMin = { std::min(mesh.boundsMin.x, p.x), std::min(mesh.boundsMin.y, p.y), std::min(mesh.boundsMin.z, p.z) };
			mesh.boundsMax = { std::max(mesh.boundsMax.x, p.x), std::max(mesh.boundsMax.y, p.y), std::max(mesh.boundsMax.z, p.z) };
			mesh.vertices.push_back(vertex);
		}
		for(unsigned int f = 0; f < source->mNumFaces; ++f){
			const aiFace& face = source->mFaces[f];
			if(face.mNumIndices != 3) continue;   // Triangulate 済み。点 / 線は描かない
			for(unsigned int k = 0; k < 3; ++k) mesh.indices.push_back(base + face.mIndices[k]);
		}
	}
	aiReleaseImport(scene);
	if(mesh.indices.empty()){
		if(error) *error = "model has no triangles";
		return std::nullopt;
	}
	return mesh;
}

namespace {

uint32_t BE32(const unsigned char* p){ return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

// PNG: IDAT より前に sRGB chunk があるか。
bool PngIsSrgb(std::span<const std::byte> bytes){
	const auto* d = reinterpret_cast<const unsigned char*>(bytes.data());
	size_t i = 8;
	while(i + 8 <= bytes.size()){
		const uint32_t length = BE32(d + i);
		if(std::memcmp(d + i + 4, "sRGB", 4) == 0) return true;
		if(std::memcmp(d + i + 4, "IDAT", 4) == 0) return false;
		if(length > bytes.size() - i - 12) return false;
		i += 12 + length;
	}
	return false;
}

// JPEG: APP1 Exif の IFD0 → Exif IFD (0x8769) → ColorSpace (0xA001) == 1。
bool JpegIsSrgb(std::span<const std::byte> bytes){
	const auto* d = reinterpret_cast<const unsigned char*>(bytes.data());
	const size_t n = bytes.size();
	size_t i = 2;
	while(i + 4 <= n && d[i] == 0xFF){
		const unsigned marker = d[i + 1];
		const size_t length = (size_t(d[i + 2]) << 8) | d[i + 3];
		if(marker == 0xDA || length < 2 || i + 2 + length > n) break;
		if(marker == 0xE1 && length >= 16 && std::memcmp(d + i + 4, "Exif\0\0", 6) == 0){
			const unsigned char* tiff = d + i + 10;
			const size_t size = length - 8;
			const bool little = tiff[0] == 'I';
			auto u16 = [&](size_t o) -> uint32_t { return o + 2 > size ? 0 : little ? (tiff[o] | (tiff[o + 1] << 8)) : ((tiff[o] << 8) | tiff[o + 1]); };
			auto u32 = [&](size_t o) -> uint32_t { return o + 4 > size ? 0 : little ? (u16(o) | (u16(o + 2) << 16)) : ((u16(o) << 16) | u16(o + 2)); };
			auto find = [&](size_t ifd, uint32_t tag) -> std::optional<uint32_t> {
				const uint32_t count = u16(ifd);
				for(uint32_t k = 0; k < count && k < 512; ++k){
					const size_t entry = ifd + 2 + k * 12;
					if(entry + 12 > size) break;
					if(u16(entry) == tag) return u16(entry + 2) == 3 ? u16(entry + 8) : u32(entry + 8);
				}
				return std::nullopt;
			};
			const auto exif = find(u32(4), 0x8769);
			if(!exif) return false;
			const auto colorSpace = find(*exif, 0xA001);
			return colorSpace && *colorSpace == 1;
		}
		i += 2 + length;
	}
	return false;
}

} // namespace

std::optional<ImageData> DecodeImage(std::span<const std::byte> bytes, std::string* error){
	if(bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())){
		if(error) *error = "image too large";
		return std::nullopt;
	}
	int width = 0, height = 0, channels = 0;
	stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()),
		&width, &height, &channels, 4);
	if(!pixels){
		if(error) *error = stbi_failure_reason() ? stbi_failure_reason() : "decode failed";
		return std::nullopt;
	}
	ImageData image;
	image.width = static_cast<uint32_t>(width);
	image.height = static_cast<uint32_t>(height);
	image.rgba.resize(static_cast<size_t>(width) * height * 4);
	std::memcpy(image.rgba.data(), pixels, image.rgba.size());
	stbi_image_free(pixels);
	if(bytes.size() > 8 && std::memcmp(bytes.data(), "\x89PNG", 4) == 0) image.srgb = PngIsSrgb(bytes);
	else if(bytes.size() > 4 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xD8) image.srgb = JpegIsSrgb(bytes);
	return image;
}

void LimitImageSize(ImageData& image, uint32_t maxDimension){
	while(image.width > maxDimension || image.height > maxDimension){
		const uint32_t w = std::max(1u, image.width / 2), h = std::max(1u, image.height / 2);
		std::vector<std::byte> out(static_cast<size_t>(w) * h * 4);
		for(uint32_t y = 0; y < h; ++y)
			for(uint32_t x = 0; x < w; ++x)
				for(uint32_t c = 0; c < 4; ++c){
					uint32_t sum = 0;
					for(uint32_t dy = 0; dy < 2; ++dy)
						for(uint32_t dx = 0; dx < 2; ++dx){
							const uint32_t sx = std::min(image.width - 1, x * 2 + dx), sy = std::min(image.height - 1, y * 2 + dy);
							sum += static_cast<uint32_t>(image.rgba[(static_cast<size_t>(sy) * image.width + sx) * 4 + c]);
						}
					out[(static_cast<size_t>(y) * w + x) * 4 + c] = static_cast<std::byte>(sum / 4);
				}
		image.rgba = std::move(out);
		image.width = w;
		image.height = h;
	}
}

} // namespace player
