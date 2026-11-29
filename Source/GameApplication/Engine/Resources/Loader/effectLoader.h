// =======================================================================
// 
// effectLoader.h
// 
// =======================================================================
#pragma once
#include "ResourceLoader.h"

#include <memory>
#include <string>
#include "Resources/Data/effectData.h"
#include "Graphics/graphicsContext.h"

#include <uchar.h>
#include <windows.h>

inline std::shared_ptr<EffectData> LoadEffectFromFile(const std::string& filePath, GraphicsContext* context) {

	std::shared_ptr<EffectData> efc = std::make_shared<EffectData>();
	efc->FilePath = filePath;
	// filePath は UTF-8（Project modeでは日本語を含む絶対パスになり得る）。1byteずつchar16_tへ広げると壊れるので変換する。
	std::u16string widePath;
	if(!filePath.empty()){
		const int length = MultiByteToWideChar(CP_UTF8, 0, filePath.data(), static_cast<int>(filePath.size()), nullptr, 0);
		widePath.resize(static_cast<size_t>(length > 0 ? length : 0));
		if(length > 0){
			MultiByteToWideChar(CP_UTF8, 0, filePath.data(), static_cast<int>(filePath.size()),
				reinterpret_cast<wchar_t*>(widePath.data()), length);
		}
	}
	efc->effect = Effekseer::Effect::Create(context->GetEffectManager(), widePath.c_str());
	if(efc->effect == nullptr){
		OutputDebugStringA(("Failed to load effect: " + filePath + "\n").c_str());
		return nullptr;
	}
	return efc;
}

template<>
inline void ResourceLoader<EffectData>::SetupLoadFunc(void* contextPtr) {
	OutputDebugStringA("SetupLoadFunc EffectData called\n");

	auto context = static_cast<GraphicsContext*>(contextPtr);
	SetLoadFunction([=](const std::string& path, std::shared_ptr<void> /*args*/) {
		return LoadEffectFromFile(path, context);
	});
}
