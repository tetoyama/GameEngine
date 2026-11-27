// =======================================================================
//
// HubTextures.cpp
//
// =======================================================================
#include "HubTextures.h"

#include "HubText.h"

#include <fstream>
#include <vector>

#include <d3d11.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"

namespace hub {

TextureCache::~TextureCache() {
	Clear();
}

void TextureCache::Clear() {
	for(auto& [key, texture] : textures_){
		if(texture.view) texture.view->Release();
	}
	textures_.clear();
}

const HubTexture& TextureCache::Get(const std::filesystem::path& file) {
	const std::wstring key = PathKey(file);
	if(auto it = textures_.find(key); it != textures_.end()) return it->second;
	HubTexture& texture = textures_[key];
	if(!device_ || file.empty()) return texture;

	// 日本語パスを扱えるよう、ファイルはC++側で読んでメモリからデコードする。
	std::ifstream stream(file, std::ios::binary);
	if(!stream) return texture;
	const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	if(bytes.empty()) return texture;

	int width = 0;
	int height = 0;
	int channels = 0;
	stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4);
	if(!pixels) return texture;

	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = static_cast<UINT>(width);
	desc.Height = static_cast<UINT>(height);
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	D3D11_SUBRESOURCE_DATA data{};
	data.pSysMem = pixels;
	data.SysMemPitch = static_cast<UINT>(width * 4);

	ID3D11Texture2D* resource = nullptr;
	if(SUCCEEDED(device_->CreateTexture2D(&desc, &data, &resource)) && resource){
		D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
		viewDesc.Format = desc.Format;
		viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		viewDesc.Texture2D.MipLevels = 1;
		if(SUCCEEDED(device_->CreateShaderResourceView(resource, &viewDesc, &texture.view))){
			texture.width = width;
			texture.height = height;
		}
		resource->Release();
	}
	stbi_image_free(pixels);
	return texture;
}

} // namespace hub
