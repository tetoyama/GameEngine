// =======================================================================
//
// PlayerAssetDecoders.h
//
// 資産バイト列 → CPU データ。File I/O は行わない (Asset 層が渡したメモリだけを読む)
// ので、ディレクトリ / .gepak / Web の fetch 結果のどれでも同じに動く。
//
//   Model   : Assimp (aiImportFileFromMemory)。D3D11 版 modelLoader.h と同じ
//             Post Process と isBlender の軸変換。Node 行列は D3D11 版同様に適用しない。
//   Texture : stb_image (PNG / JPEG / TGA / BMP)。RGBA8 UNORM (sRGB 変換しない = D3D11 版と同じ)。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Player/PlayerMath.h"

namespace player {

struct MeshVertex {
	float position[3];
	float normal[3];
	float texCoord[2];
};
static_assert(sizeof(MeshVertex) == 32);

struct MeshData {
	std::vector<MeshVertex> vertices;
	std::vector<uint32_t> indices;
	Float3 boundsMin{}, boundsMax{};
	// Model 側 Material の Diffuse 色 (AI_MATKEY_COLOR_DIFFUSE)。D3D11 版は MaterialComponent.BaseColor に掛ける
	// (Assimp 既定: OBJ 0.6, Blender FBX 0.8)。複数 Material の Model は先頭 Mesh の色で代表する。
	Float4 diffuseColor{ 1, 1, 1, 1 };
};

struct ImageData {
	uint32_t width = 0, height = 0;
	std::vector<std::byte> rgba;   // width * height * 4
	// D3D11 版 (DirectXTex WIC) と同じ判定: PNG の sRGB chunk / JPEG EXIF ColorSpace = 1 なら sRGB として
	// サンプリング時に Linear へ戻す。それ以外は UNORM のまま。
	bool srgb = false;
};

// extension は ".fbx" 等 (Assimp の形式判定に使う)。全 Mesh を 1 つに結合する。
std::optional<MeshData> DecodeModel(std::span<const std::byte> bytes, std::string_view extension, bool isBlender, std::string* error = nullptr);
std::optional<ImageData> DecodeImage(std::span<const std::byte> bytes, std::string* error = nullptr);
// GPU の最大サイズへ収める (Box Filter で 1/2 ずつ縮小)。
void LimitImageSize(ImageData& image, uint32_t maxDimension);

} // namespace player
