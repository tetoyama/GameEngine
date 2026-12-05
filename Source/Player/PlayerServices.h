// =======================================================================
//
// PlayerServices.h
//
// Portable Player の Engine Module が EngineContext へ登録する Service。
// Windows Editor の Service (WindowService / GraphicsContext / ResourceService ...) とは
// 別実装だが、同じ EngineContext / ModuleRegistry / Project.geproject の契約に乗る。
//
// =======================================================================
#pragma once

#include <memory>
#include <string>

#include "Service/IService.h"
#include "Platform/Abstraction/PlatformInterfaces.h"
#include "Assets/AssetFileSystem.h"

namespace player {

class PlayerRenderer;
class PlayerEffects;

// engine.core.platform — SDL3 Window / Input / Audio / File / Time。最後に終了する。
class PlatformService final : public IService {
public:
	std::unique_ptr<platform::IPlatform> platform;
	void Shutdown() override { platform.reset(); }
};

// engine.audio.sdl3 — 登録されていれば Platform 生成時に SDL Audio を開く。
class AudioModuleService final : public IService {
public:
	void Shutdown() override {}
};

// engine.core.resource — Asset Access Layer (ディレクトリ / .gepak)。
class AssetService final : public IService {
public:
	assets::AssetFileSystem files;
	void Shutdown() override {}
};

// engine.core.graphics — 描画器。RHI Device は RenderHardwareInterfaceService が持つ。
class PlayerGraphicsService final : public IService {
public:
	std::unique_ptr<PlayerRenderer> renderer;
	std::unique_ptr<PlayerEffects> effects;   // Effekseer (Renderer の Overlay。Renderer より先に破棄する)
	void Shutdown() override;
};

// engine.core.scene — Scene の描画スナップショット (ECS は未移植)。
class SceneRuntimeService final : public IService {
public:
	void Shutdown() override {}
};

} // namespace player
