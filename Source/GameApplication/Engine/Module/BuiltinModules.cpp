// =======================================================================
//
// BuiltinModules.cpp
//
// 既存のEngine Serviceを Engine Module として包む。
// Module id は Project.geproject に保存されるので変更しないこと。
//
// 宣言順は従来の EngineContextBuilder::Build() の Service 登録順に合わせている。
// (ModuleRegistry は同順位のModuleを宣言順で並べる)
//
//   engine.core.platform   DebugLog, Config, Window, Time, Input
//   engine.audio.xaudio2   AudioContext
//   engine.core.graphics   GraphicsContext, RHI (+D3D11 backend), MainRenderer
//   engine.core.resource   ResourceService, AssetDatabaseService (GUID / .meta)
//   engine.core.scene      SceneManager
//   engine.core.imgui      ImGuiService
//   engine.editor          EditorService                 (_EDITOR)
//   engine.llm.llama       LLAMAService
//   engine.agentos         agentos::AgentOSService       (_EDITOR)
//
// Physics (PhysX) は Service ではなく Scene System 内にあるため、まだModule化していない。
// Module化には PhysX の Foundation/Physics 生成を Service に切り出し、
// PhysicsSystem を「Serviceが無ければ登録しない」形にする必要がある
// (physics-query セッションの担当範囲)。
//
// =======================================================================
#include "buildSetting.h"
#include "Module/ModuleRegistry.h"
#include "Module/ExternalModules.h"

#include <functional>

#include "engineContext.h"

#include "Platform/WindowSystem/windowSystem.h"
#include "Runtime/TimeService/timeService.h"
#include "Graphics/GraphicsContext.h"
#include "Graphics/RHI/RHIService.h"
#include "Graphics/RHI/D3D11/D3D11RHIBackend.h"
#include "DebugTools/ImGuiSystem.h"
#include "DebugTools/DebugSystem.h"
#include "Platform/InputSystem/InputSystem.h"
#include "Scene/sceneManager.h"
#include "Graphics/mainRenderer.h"
#include "Resources/resourceService.h"
#include "Assets/AssetDatabaseService.h"
#include "Assets/FileWatchService.h"
#include "Assets/AssetHotReloadService.h"
#include "Audio/audioContext.h"
#include "Config/ConfigSystem.h"
#include "Project/ProjectPaths.h"
#include "Editor/editorService.h"
#include "LlamaService/LLAMAService.h"
#include "AgentOS/Service/AgentOSService.h"
#include "Automation/AutomationService.h"

namespace module {

namespace {

class BuiltinModule final : public IEngineModule {
public:
	using RegisterFunction = std::function<bool(EngineContext&)>;

	BuiltinModule(ModuleDescriptor descriptor, RegisterFunction registerFunction)
		: m_descriptor(std::move(descriptor)), m_register(std::move(registerFunction)){}

	const ModuleDescriptor& Descriptor() const override { return m_descriptor; }
	bool RegisterServices(EngineContext& context) override {
		return m_register ? m_register(context) : true;
	}

private:
	ModuleDescriptor m_descriptor;
	RegisterFunction m_register;
};

ModuleDescriptor Describe(
	const char* id,
	const char* displayName,
	ModuleCategory category,
	bool required,
	const char* description,
	std::vector<std::string> dependencies,
	std::vector<std::string> capabilities){
	ModuleDescriptor descriptor;
	descriptor.id = id;
	descriptor.displayName = displayName;
	descriptor.version = "1.0.0";
	descriptor.description = description;
	descriptor.category = category;
	descriptor.required = required;
	descriptor.enabledByDefault = true;
	descriptor.dependencies = std::move(dependencies);
	descriptor.capabilities = std::move(capabilities);
	return descriptor;
}

void Add(ModuleRegistry& registry, ModuleDescriptor descriptor,
	BuiltinModule::RegisterFunction registerFunction,
	std::vector<std::string> orderAfter = {}){
	registry.Add(
		std::make_unique<BuiltinModule>(std::move(descriptor), std::move(registerFunction)),
		std::move(orderAfter));
}

// Register<T> は同じ型が既に登録済みだと nullptr を返す。
template<typename T>
bool Registered(T* service){ return service != nullptr; }

DebugLogService* DebugLog(EngineContext& context){
	return context.Get<DebugLogService>().get();
}

} // namespace

void RegisterBuiltinModules(ModuleRegistry& registry){
	Add(registry,
		Describe("engine.core.platform", "Platform", ModuleCategory::Core, true,
			"Debug log, configuration, Win32 window, time and input services.",
			{}, { "log", "config", "window", "time", "input" }),
		[](EngineContext& context){
			auto* debugLog = context.Register<DebugLogService>(std::make_unique<DebugLogService>());
			auto config = std::make_unique<ConfigService>();
			// 非対話起動 (--hidden / --background) では設定ファイルを書き戻さない (読み込みはする)。
			config->persistOnShutdown = project::IsInteractiveLaunch();
			return Registered(debugLog)
				&& Registered(context.Register<ConfigService>(std::move(config)))
				&& Registered(context.Register<WindowService>(std::make_unique<WindowService>(debugLog)))
				&& Registered(context.Register<TimeService>(std::make_unique<TimeService>()))
				// InputService::Shutdown は空なので、従来 (Graphics の後) より前に登録しても終了順の影響は無い。
				&& Registered(context.Register<InputService>(std::make_unique<InputService>()));
		});

	Add(registry,
		Describe("engine.audio.xaudio2", "Audio (XAudio2)", ModuleCategory::Feature, false,
			"XAudio2 audio device used by AudioComponent and effect sounds.",
			{ "engine.core.platform" }, { "audio" }),
		[](EngineContext& context){
			return Registered(context.Register<AudioContext>(
				std::make_unique<AudioContext>(DebugLog(context))));
		});

	Add(registry,
		Describe("engine.core.graphics", "Graphics (D3D11)", ModuleCategory::Core, true,
			"Direct3D 11 graphics context, RHI with the D3D11 backend, and the main renderer.",
			{ "engine.core.platform" }, { "graphics", "rhi.d3d11", "renderer" }),
		[](EngineContext& context){
			auto rhiOwner = std::make_unique<RHI::RenderHardwareInterfaceService>();
			RHI::RegisterD3D11RHIBackend(rhiOwner->GetRegistry());
			RHI::RenderHardwareInterfaceService* rhiService = rhiOwner.get();

			if(!Registered(context.Register<GraphicsContext>(
				std::make_unique<GraphicsContext>(DebugLog(context), rhiService)))) return false;

			// RHI owns resources layered on top of GraphicsContext's native device.
			// Register it after GraphicsContext so reverse-order shutdown releases RHI
			// resources before GraphicsContext resets the native D3D11 objects.
			if(!Registered(context.Register<RHI::RenderHardwareInterfaceService>(std::move(rhiOwner)))) return false;

			return Registered(context.Register<MainRenderer>(std::make_unique<MainRenderer>()));
		},
		// 従来どおり Audio の後に登録し、Audio より先に終了させる。
		{ "engine.audio.xaudio2" });

	Add(registry,
		Describe("engine.core.resource", "Resources", ModuleCategory::Core, true,
			"Resource loading and caching (textures, models, shaders, audio clips, prefabs), and the GUID asset database (.meta).",
			{ "engine.core.graphics" }, { "resources" }),
		[](EngineContext& context){
			if(!Registered(context.Register<ResourceService>(std::make_unique<ResourceService>()))) return false;
			return Registered(context.Register<AssetDatabaseService>(std::make_unique<AssetDatabaseService>(DebugLog(context))));
		},
		{ "engine.audio.xaudio2" });

	Add(registry,
		Describe("engine.core.scene", "Scene", ModuleCategory::Core, true,
			"Scene manager, ECS scenes and their systems.",
			{ "engine.core.platform", "engine.core.graphics", "engine.core.resource" }, { "scene", "ecs" }),
		[](EngineContext& context){
			return Registered(context.Register<SceneManager>(std::make_unique<SceneManager>()));
		},
		// AudioComponent が XAudio2 の Source Voice を持つので、Scene は Audio より先に終了する。
		{ "engine.audio.xaudio2" });

	Add(registry,
		Describe("engine.core.imgui", "Dear ImGui", ModuleCategory::Core, true,
			"Dear ImGui context used by debug overlays and the editor.",
			{ "engine.core.platform", "engine.core.graphics" }, { "imgui" }),
		[](EngineContext& context){
			return Registered(context.Register<ImGuiService>(std::make_unique<ImGuiService>()));
		},
		{ "engine.core.scene" });

#ifdef _EDITOR
	// Module Manager 自体が Editor 上にあるため、Editor ビルドでは無効化できない。
	Add(registry,
		Describe("engine.editor", "Editor", ModuleCategory::Editor, true,
			"Editor UI: hierarchy, inspector, assets browser, module manager, and asset hot reload (file watching).",
			{ "engine.core.imgui", "engine.core.scene", "engine.core.resource" }, { "editor", "hotreload" }),
		[](EngineContext& context){
			// ISSUE-054: FileWatchService は汎用 (ISSUE-068 の Script 自動ビルドも購読する)。
			// HotReload は Watch の後に登録し、先に終了させる (購読を外してから監視 Thread を止める)。
			return Registered(context.Register<EditorService>(std::make_unique<EditorService>()))
				&& Registered(context.Register<FileWatchService>(std::make_unique<FileWatchService>()))
				&& Registered(context.Register<AssetHotReloadService>(std::make_unique<AssetHotReloadService>()));
		});
#endif

	Add(registry,
		Describe("engine.llm.llama", "LLM (llama.cpp)", ModuleCategory::Feature, false,
			"Local LLM inference through llama.cpp (model loading, agents).",
			{ "engine.core.platform", "engine.core.resource" }, { "llm" }),
		[](EngineContext& context){
			return Registered(context.Register<LLAMAService>(
				std::make_unique<LLAMAService>(DebugLog(context))));
		},
		{ "engine.editor", "engine.core.imgui" });

#ifdef _EDITOR
	// AgentOSServiceはLLAMAServiceより後に登録する (依存で保証)。
	// EngineContext::Shutdown()は登録の逆順にShutdown()を呼ぶため、
	// AgentOSServiceが保持するLLAMAAgent/CommandPipelineを
	// LLAMAService::Shutdown()より先に解放できる。
	Add(registry,
		Describe("engine.agentos", "AgentOS", ModuleCategory::Editor, false,
			"LLM agent platform for the editor (AgentOS panel, command pipeline).",
			{ "engine.llm.llama", "engine.editor", "engine.core.scene" }, { "agent" }),
		[](EngineContext& context){
			return Registered(context.Register<agentos::AgentOSService>(
				std::make_unique<agentos::AgentOSService>()));
		});
#endif

	// 外部ツール (MCP Bridge / 自動テスト) 向けのローカル専用 JSON-RPC サーバー。
	// 既定では無効。`--automation-port <port>` を付けると起動オプションで強制有効化される
	// (engineContext.cpp)。最後に登録して最初に終了させる (他Serviceを操作するため)。
	{
		ModuleDescriptor descriptor = Describe("engine.automation", "Automation Server", ModuleCategory::Editor, false,
			"Localhost-only (127.0.0.1) JSON-RPC 2.0 server for external tools and the MCP bridge (Tools/MCP): "
			"scene load, play/stop, entity query, capture, log tail, perf. Started by --automation-port <port>.",
			{ "engine.core.platform", "engine.core.graphics", "engine.core.scene" }, { "automation", "jsonrpc" });
		descriptor.enabledByDefault = false;
		Add(registry, std::move(descriptor),
			[](EngineContext& context){
				return Registered(context.Register<automation::AutomationService>(
					std::make_unique<automation::AutomationService>()));
			},
			{ "engine.core.imgui", "engine.editor", "engine.llm.llama", "engine.agentos" });
	}

	// オプトイン External Module (ISSUE-104): <EngineRoot>/Modules/*/module.yaml と --module-path。
	// 組み込みModuleの後に宣言するので、同順位なら最後に登録され最初に終了する。
	RegisterExternalModules(registry, ExternalModuleRoots());
}

} // namespace module
