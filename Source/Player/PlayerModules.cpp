// =======================================================================
//
// PlayerModules.cpp
//
// Portable Player (CMake: GameEnginePlayer, GAMEENGINE_PORTABLE) の組み込み Module。
// Windows Editor の BuiltinModules.cpp の代わりにリンクされ、同じ
// ModuleRegistry::Builtin() / Project.geproject の解決規則に乗る。
//
// Module id は Windows 版と共有する (manifest が両方で通るように)。
//   engine.core.platform   SDL3 Window / Input / Time / File  (Windows: Win32 + XInput)
//   engine.audio.sdl3      SDL3 Audio                          (Windows: engine.audio.xaudio2)
//   engine.core.resource   Asset Access Layer (ディレクトリ / .gepak)
//   engine.core.graphics   RHI + SDL_GPU (D3D12 / Vulkan / Metal) または WebGPU (Web) + Portable Frame Graph
//   engine.core.scene      Scene 描画スナップショット
//
// Windows 専用 Module (engine.audio.xaudio2, engine.core.imgui, engine.editor,
// engine.llm.llama, engine.agentos, engine.automation) はここに登録しない。
// manifest で有効になっていても ModuleRegistry が「未登録」の警告を出して読み飛ばすので、
// 同じ Project.geproject を Windows Editor と Portable Player の両方で開ける。
//
// =======================================================================
#include "Module/ModuleRegistry.h"

#include <functional>

#include "engineContext.h"
#include "Graphics/RHI/RHIService.h"
#if defined(__EMSCRIPTEN__)
#include "Graphics/RHI/WebGPU/WebGPUBackend.h"
#else
#include "Graphics/RHI/SDL/SDLGPUBackend.h"
#endif
#include "Player/PlayerEffects.h"
#include "Player/PlayerRenderer.h"
#include "Player/PlayerServices.h"

namespace player {
void PlayerGraphicsService::Shutdown(){
	if(renderer) renderer->SetOverlay(nullptr);
	effects.reset();
	renderer.reset();
}
}

namespace module {
namespace {

class PlayerModule final : public IEngineModule {
public:
	using RegisterFunction = std::function<bool(EngineContext&)>;
	PlayerModule(ModuleDescriptor descriptor, RegisterFunction function)
		: m_descriptor(std::move(descriptor)), m_register(std::move(function)) {}
	const ModuleDescriptor& Descriptor() const override { return m_descriptor; }
	bool RegisterServices(EngineContext& context) override { return m_register(context); }
private:
	ModuleDescriptor m_descriptor;
	RegisterFunction m_register;
};

ModuleDescriptor Describe(const char* id, const char* name, ModuleCategory category, bool required,
	const char* description, std::vector<std::string> dependencies, std::vector<std::string> capabilities){
	ModuleDescriptor descriptor;
	descriptor.id = id;
	descriptor.displayName = name;
	descriptor.version = "1.0.0";
	descriptor.description = description;
	descriptor.category = category;
	descriptor.required = required;
	descriptor.enabledByDefault = true;
	descriptor.dependencies = std::move(dependencies);
	descriptor.capabilities = std::move(capabilities);
	descriptor.capabilities.push_back("platform.portable");
	return descriptor;
}

template<typename T>
bool Add(EngineContext& context){ return context.Register<T>(std::make_unique<T>()) != nullptr; }

} // namespace

void RegisterBuiltinModules(ModuleRegistry& registry){
	registry.Add(std::make_unique<PlayerModule>(
		Describe("engine.core.platform", "Platform (SDL3)", ModuleCategory::Core, true,
			"SDL3 window, input (keyboard / mouse / gamepad), time and file system.",
			{}, { "window", "time", "input", "files" }),
		[](EngineContext& context){ return Add<player::PlatformService>(context); }));

	registry.Add(std::make_unique<PlayerModule>(
		Describe("engine.audio.sdl3", "Audio (SDL3)", ModuleCategory::Feature, false,
			"SDL3 audio stream with a CPU mixer (WAV clips).",
			{ "engine.core.platform" }, { "audio" }),
		[](EngineContext& context){ return Add<player::AudioModuleService>(context); }));

	registry.Add(std::make_unique<PlayerModule>(
		Describe("engine.core.resource", "Resources (Asset Access Layer)", ModuleCategory::Core, true,
			"Reads assets from the project / engine directories or a .gepak archive.",
			{ "engine.core.platform" }, { "resources" }),
		[](EngineContext& context){ return Add<player::AssetService>(context); }),
		{ "engine.audio.sdl3" });

	registry.Add(std::make_unique<PlayerModule>(
		Describe("engine.core.graphics", "Graphics (SDL_GPU)", ModuleCategory::Core, true,
			"RHI with the SDL_GPU backends (Direct3D 12 / Vulkan / Metal) and the portable frame graph renderer.",
			{ "engine.core.platform" }, { "graphics", "rhi.sdlgpu", "renderer" }),
		[](EngineContext& context){
			auto rhi = std::make_unique<RHI::RenderHardwareInterfaceService>();
#if defined(__EMSCRIPTEN__)
			// Web: Browser の WebGPU だけ (SDL_GPU は Emscripten に Backend が無い)。
			RHI::RegisterWebGPUBackend(rhi->GetRegistry());
#else
			RHI::RegisterSDLGPUBackends(rhi->GetRegistry());
#endif
			// RHI を先に登録し、逆順 Shutdown で Renderer → Device の順に解放する。
			return context.Register<RHI::RenderHardwareInterfaceService>(std::move(rhi)) != nullptr
				&& Add<player::PlayerGraphicsService>(context);
		}),
		{ "engine.core.resource" });

	registry.Add(std::make_unique<PlayerModule>(
		Describe("engine.core.scene", "Scene (portable)", ModuleCategory::Core, true,
			"Scene YAML loading into a render snapshot. ECS systems, scripts and physics are Windows-only for now.",
			{ "engine.core.platform", "engine.core.graphics", "engine.core.resource" }, { "scene" }),
		[](EngineContext& context){ return Add<player::SceneRuntimeService>(context); }));
}

} // namespace module
