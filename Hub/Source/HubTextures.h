// =======================================================================
//
// HubTextures.h
//
// テンプレートのサムネイル (PNG/JPG) を D3D11 テクスチャとして読み込むキャッシュ。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <map>
#include <string>

struct ID3D11Device;
struct ID3D11ShaderResourceView;

namespace hub {

struct HubTexture {
	ID3D11ShaderResourceView* view = nullptr; // 読み込み失敗時は nullptr
	int width = 0;
	int height = 0;
};

class TextureCache {
public:
	TextureCache() = default;
	~TextureCache();
	TextureCache(const TextureCache&) = delete;
	TextureCache& operator=(const TextureCache&) = delete;

	void SetDevice(ID3D11Device* device) { device_ = device; }

	// 失敗も記録し、同じパスを毎フレーム読み直さない。
	const HubTexture& Get(const std::filesystem::path& file);
	void Clear();

private:
	ID3D11Device* device_ = nullptr;
	std::map<std::wstring, HubTexture> textures_;
};

} // namespace hub
