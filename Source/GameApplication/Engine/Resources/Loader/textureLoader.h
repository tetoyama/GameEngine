// =======================================================================
// 
// textureLoader.h
// 
// =======================================================================
#pragma once
#include "ResourceLoader.h"

#include <filesystem>
#include <memory>
#include <string>
#include <d3d11.h>
#include <wrl/client.h>

#include "Resources/Data/textureData.h"
#include "Graphics/graphicsContext.h"
#include "Resources/Loader/textureImage.h"
#include "Assets/AssetDatabase.h"

inline std::shared_ptr<TextureData> LoadTextureFromFile(const std::string& filePath, GraphicsContext* context) {
	std::shared_ptr<TextureData> tex = std::make_shared<TextureData>();
	tex->FilePath = filePath;

	// UTF-8 / ANSI → UTF-16 変換
	const std::filesystem::path path = project::PathFromEngineString(filePath);

	textureimage::Image image;
	if (!textureimage::Load(path, image)) {
		OutputDebugStringA(("Failed to load texture: " + filePath + "\n").c_str());
		return nullptr;
	}

	// ISSUE-053: .meta の Import 設定。
	assets::TextureImportSettings import;
	if (const assets::AssetDatabase* database = assets::ActiveAssetDatabase()) {
		if (auto record = database->FindByPath(filePath)) import = assets::TextureImportSettings::From(record->meta.settings);
	}
	if (import.generateMips) textureimage::GenerateMips(image);
	tex->linear = image.linear || import.sRGB;

	const HRESULT hr = textureimage::CreateView(context->GetDevice(), image, tex->pTexture.GetAddressOf(), import.sRGB);
	if (FAILED(hr) || !tex->pTexture) {
		OutputDebugStringA(("Failed to create SRV for texture: " + filePath + "\n").c_str());
		return nullptr;
	}

	// 付属マップ (名前の規約は textureData.h)。
	auto loadCompanion = [&](const wchar_t* suffix, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view) {
		for (const wchar_t* extension : { L".png", L".jpg", L".tga", L".dds" }) {
			std::filesystem::path companion = path;
			companion.replace_filename(path.stem().wstring() + suffix + extension);
			std::error_code ec;
			if (!std::filesystem::is_regular_file(companion, ec)) continue;
			textureimage::Image map;
			if (!textureimage::Load(companion, map)) return;
			if (import.generateMips) textureimage::GenerateMips(map);
			textureimage::CreateView(context->GetDevice(), map, view.GetAddressOf());
			return;
		}
	};
	loadCompanion(L"_normal", tex->pNormal);
	loadCompanion(L"_orm", tex->pSurface);
	loadCompanion(L"_emissive", tex->pEmissive);

	tex->Width = static_cast<int>(image.metadata.width);
	tex->Height = static_cast<int>(image.metadata.height);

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