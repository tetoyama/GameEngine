// =======================================================================
// 
// textureLoader.h
// 
// =======================================================================
#pragma once
#include "ResourceLoader.h"

#include <memory>
#include <string>
#include <d3d11.h>
#include <wrl/client.h>

#include "Resources/Data/textureData.h"
#include "Graphics/graphicsContext.h"
#include "Backends/DirectX11/DirectXTex.h"
#include "Backends/checkFileExtention.h"
#include "Assets/AssetDatabase.h"

inline std::shared_ptr<TextureData> LoadTextureFromFile(const std::string& filePath, GraphicsContext* context) {
	std::shared_ptr<TextureData> tex = std::make_shared<TextureData>();
	tex->FilePath = filePath;

	bool isTgaFile = HasExtension(filePath, "tga");
	bool isDdsFile = HasExtension(filePath, "dds");

	// UTF-8 / ANSI → UTF-16 変換
	const std::wstring w_FilePath = project::PathFromEngineString(filePath).wstring();

	DirectX::TexMetadata metadata;
	DirectX::ScratchImage image;

	HRESULT hr = S_OK;
	if (isTgaFile) {
		hr = DirectX::LoadFromTGAFile(w_FilePath.c_str(), &metadata, image);
	} else if (isDdsFile) {
		hr = DirectX::LoadFromDDSFile(w_FilePath.c_str(), DirectX::DDS_FLAGS_NONE, &metadata, image);
	} else {
		hr = DirectX::LoadFromWICFile(w_FilePath.c_str(), DirectX::WIC_FLAGS_NONE, &metadata, image);
	}

	if (FAILED(hr)) {
		OutputDebugStringA(("Failed to load texture: " + filePath + "\n").c_str());
		return nullptr;
	}

	// ISSUE-053: .meta の Import 設定。既定 (sRGB=false, GenerateMips=false) は従来と同じ経路。
	assets::TextureImportSettings import;
	if (const assets::AssetDatabase* database = assets::ActiveAssetDatabase()) {
		if (auto record = database->FindByPath(filePath)) import = assets::TextureImportSettings::From(record->meta.settings);
	}
	if (import.generateMips && metadata.mipLevels <= 1 && metadata.dimension == DirectX::TEX_DIMENSION_TEXTURE2D &&
		!DirectX::IsCompressed(metadata.format)) {
		DirectX::ScratchImage mipChain;
		if (SUCCEEDED(DirectX::GenerateMipMaps(image.GetImages(), image.GetImageCount(), metadata, DirectX::TEX_FILTER_DEFAULT, 0, mipChain))) {
			image = std::move(mipChain);
			metadata = image.GetMetadata();
		}
	}

	if (import.sRGB) {
		hr = DirectX::CreateShaderResourceViewEx(
			context->GetDevice(),
			image.GetImages(),
			image.GetImageCount(),
			metadata,
			D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0,
			DirectX::CREATETEX_FORCE_SRGB,
			tex->pTexture.GetAddressOf()
		);
	} else {
		hr = DirectX::CreateShaderResourceView(
			context->GetDevice(),
			image.GetImages(),
			image.GetImageCount(),
			metadata,
			tex->pTexture.GetAddressOf()
		);
	}

	if (FAILED(hr) || !tex->pTexture) {
		OutputDebugStringA(("Failed to create SRV for texture: " + filePath + "\n").c_str());
		return nullptr;
	}

	tex->Width = static_cast<int>(metadata.width);
	tex->Height = static_cast<int>(metadata.height);

	return tex;
}

template<>
inline void ResourceLoader<TextureData>::SetupLoadFunc(void* contextPtr) {
	OutputDebugStringA("SetupLoadFunc TextureData called\n");

	auto context = static_cast<GraphicsContext*>(contextPtr);
	SetLoadFunction([=](const std::string& path, std::shared_ptr<void> /*args*/) {
		return LoadTextureFromFile(path, context);
	});
}