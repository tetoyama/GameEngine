// =======================================================================
//
// textureImage.h
//
// 画像ファイル / メモリ → SRV。Texture と Model の Loader が共有する。
//   ・画像に埋め込まれた sRGB 情報は使わない。Shader が色の Texture を自分でリニアへ戻す
//     (sceneLookDefine.h の色の契約)。埋め込み情報に従うと、同じ見た目の PNG でも明るさが変わる。
//   ・縮小表示のちらつきを防ぐミップを作る。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <utility>

#include <d3d11.h>

#include "Backends/DirectX11/DirectXTex.h"

namespace textureimage {

struct Image {
	DirectX::TexMetadata metadata{};
	DirectX::ScratchImage pixels;
	bool linear = false;   // .hdr / 浮動小数。色の値がすでにリニア
};

inline std::wstring LowerExtension(const std::filesystem::path& path){
	std::wstring extension = path.extension().wstring();
	for(wchar_t& c : extension) if(c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
	return extension;
}

inline bool Load(const std::filesystem::path& path, Image& image){
	const std::wstring extension = LowerExtension(path);
	HRESULT hr = E_FAIL;
	if(extension == L".tga"){
		hr = DirectX::LoadFromTGAFile(path.c_str(), &image.metadata, image.pixels);
	}else if(extension == L".dds"){
		hr = DirectX::LoadFromDDSFile(path.c_str(), DirectX::DDS_FLAGS_NONE, &image.metadata, image.pixels);
	}else if(extension == L".hdr"){
		hr = DirectX::LoadFromHDRFile(path.c_str(), &image.metadata, image.pixels);
	}else{
		hr = DirectX::LoadFromWICFile(path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, &image.metadata, image.pixels);
	}
	if(FAILED(hr)) return false;
	image.linear = DirectX::FormatDataType(image.metadata.format) == DirectX::FORMAT_TYPE_FLOAT;
	return true;
}

inline void GenerateMips(Image& image){
	const DirectX::TexMetadata& source = image.metadata;
	if(source.mipLevels > 1 || source.dimension != DirectX::TEX_DIMENSION_TEXTURE2D ||
		DirectX::IsCompressed(source.format) || (source.width <= 1 && source.height <= 1)) return;
	DirectX::ScratchImage chain;
	if(SUCCEEDED(DirectX::GenerateMipMaps(image.pixels.GetImages(), image.pixels.GetImageCount(), source,
		DirectX::TEX_FILTER_DEFAULT, 0, chain))){
		image.pixels = std::move(chain);
		image.metadata = image.pixels.GetMetadata();
	}
}

inline HRESULT CreateView(ID3D11Device* device, const Image& image, ID3D11ShaderResourceView** view, bool forceSRGB = false){
	return DirectX::CreateShaderResourceViewEx(device, image.pixels.GetImages(), image.pixels.GetImageCount(), image.metadata,
		D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0,
		forceSRGB ? DirectX::CREATETEX_FORCE_SRGB : DirectX::CREATETEX_IGNORE_SRGB, view);
}

} // namespace textureimage
