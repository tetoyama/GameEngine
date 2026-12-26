#include "buildSetting.h"
#include "engine.h"
#include "engineContext.h"
#include "Project/ProjectPaths.h"

#include <chrono>
#include <thread>

#include <string>

#include "Platform/WindowSystem/windowSystem.h"
#include "Taskbar/taskbar.h"
#include "Runtime/TimeService/timeService.h"
#include "Graphics/GraphicsContext.h"
#include "Graphics/mainRenderer.h"
#include "Graphics/RHI/RHIService.h"
#include "Graphics/RHI/D3D11/D3D11GraphicsContextInterop.h"
#include "DebugTools/ImGuiSystem.h"
#include "DebugTools/DebugSystem.h"
#include "Platform/InputSystem/InputSystem.h"
#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Resources/resourceService.h"
#include "Resources/Loader/llamaModelLoader.h"
#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"
#include "Editor/UI/ModernImGui/EngineImGuiStyle.h"
#include "Config/ConfigSystem.h"
#include "LlamaService/LLAMAService.h"
#include "AgentOS/Service/AgentOSService.h"
#include "AgentOS/UI/AgentOSPanel.h"
#include "Backends/ImGuiFunc.h"
#include "Project/ProjectPaths.h"
#include "Audio/audioContext.h"
#include "Module/ModuleRegistry.h"
#include "Diagnostics/LaunchDiagnostics.h"
#include "Scene/Schema/SchemaLaunchTools.h"
#include "Diagnostics/StartupTimeline.h"
#include "Automation/AutomationService.h"
#include "Assets/AssetDatabaseService.h"
#include "Assets/FileWatchService.h"
#include "Assets/AssetHotReloadService.h"
#include "Build/ScriptHotReloadService.h"
#include "GameRuntime/GameRuntimeService.h"
#include "Navigation/NavigationService.h"
#include "Diagnostics/Profiler/EngineProfiler.h"

#include <optional>

namespace {
	bool FailInitialize(DebugLogService* debug, const char* reason){
		std::string message = "Engine::Initialize failed: ";
		message += reason ? reason : "unknown error";

		if(debug){
			debug->Error(message, "Engine::Initialize");
		}

		message += "\n";
		OutputDebugStringA(message.c_str());
		return false;
	}

	void LogRunFailure(DebugLogService* debug, const char* reason){
		std::string message = "Engine::Run aborted: ";
		message += reason ? reason : "unknown error";

		if(debug){
			debug->Error(message, "Engine::Run");
		}

		message += "\n";
		OutputDebugStringA(message.c_str());
	}
}

bool Engine::Initialize(EngineContext* context, HINSTANCE hInstance, int nCmdShow){
	if(!context) return FailInitialize(nullptr, "EngineContext is null");

	// 起動計測 (ISSUE-095): 各段階を "init.<name>" の区間で記録する (Diagnostics/StartupTimeline.h)。
	using StartupScope = diagnostics::startup::Scope;

	auto debug = context->Get<DebugLogService>();
	if(!debug) return FailInitialize(nullptr, "DebugLogService is not registered");
	{
		StartupScope scope("init.debug");
		debug->Initialize();
	}
	// 非対話起動: Info 以上を "[log] ..." で stderr へ (検証ケースのログ判定用)。
	if(!project::IsInteractiveLaunch()) debug->AddSink(std::make_shared<StderrLogSink>());
	for(const std::string& warning : module::BootResolution().warnings){
		debug->LOG_WARNING("EngineModule: " + warning);
	}

	auto config = context->Get<ConfigService>();
	auto rhi = context->Get<RHI::RenderHardwareInterfaceService>();
	auto window = context->Get<WindowService>();
	auto time = context->Get<TimeService>();
	auto audio = context->Get<AudioContext>();
	auto graphics = context->Get<GraphicsContext>();
	auto renderer = context->Get<MainRenderer>();
	auto input = context->Get<InputService>();
	auto resources = context->Get<ResourceService>();
	auto scenes = context->Get<SceneManager>();
	auto imgui = context->Get<ImGuiService>();
#ifdef _EDITOR
	auto editor = context->Get<EditorService>();
#else
	ServiceRef<EditorService> editor{};
#endif
	auto llama = context->Get<LLAMAService>();
#ifdef _EDITOR
	auto agentOS = context->Get<agentos::AgentOSService>();
#else
	ServiceRef<agentos::AgentOSService> agentOS{};
#endif

	if(!config) return FailInitialize(debug.get(), "ConfigService is not registered");
	if(!rhi) return FailInitialize(debug.get(), "RenderHardwareInterfaceService is not registered");
	if(!window) return FailInitialize(debug.get(), "WindowService is not registered");
	if(!time) return FailInitialize(debug.get(), "TimeService is not registered");
	// AudioContext (engine.audio.xaudio2) と LLAMAService (engine.llm.llama) は
	// Projectで無効化できる Optional Module なので未登録でも起動を続ける。
	if(!graphics) return FailInitialize(debug.get(), "GraphicsContext is not registered");
	if(!renderer) return FailInitialize(debug.get(), "MainRenderer is not registered");
	if(!input) return FailInitialize(debug.get(), "InputService is not registered");
	if(!resources) return FailInitialize(debug.get(), "ResourceService is not registered");
	if(!scenes) return FailInitialize(debug.get(), "SceneManager is not registered");
	if(!imgui) return FailInitialize(debug.get(), "ImGuiService is not registered");

	{
		StartupScope scope("init.config");
		if(!config->Initialize()){
			return FailInitialize(debug.get(), "ConfigService::Initialize returned false");
		}
	}
	// Window の大きさ・全画面はプレイヤーの設定で決まるので、Window の生成より前。
	auto gameRuntime = context->Get<GameRuntimeService>();
	if(gameRuntime){
		StartupScope scope("init.game");
		if(!gameRuntime->Boot(debug.get(), config.get())) return false; // Steam から起動し直される
	}
	{
		StartupScope scope("init.rhi");
		if(!rhi->SelectBackend(config->engineConfig.graphics.backend)){
			return FailInitialize(debug.get(), "RHI backend selection failed");
		}
	}
	{
		StartupScope scope("init.window");
		if(!window->Initialize(hInstance, nCmdShow, config->appConfig)){
			return FailInitialize(debug.get(), "WindowService::Initialize returned false");
		}
	}

	auto mainWindow = window->GetMainWindow();
	if(!mainWindow){
		return FailInitialize(debug.get(), "WindowService returned null main window");
	}
	InitTaskBar(mainWindow->GetHWND());

	time->Initialize();
	if(audio){
		StartupScope scope("init.audio");
		audio->Initialize();
	}
	{
		StartupScope scope("init.graphics");
		if(!graphics->Initialize(
			mainWindow->GetHWND(), mainWindow->GetWidth(), mainWindow->GetHeight())){
			return FailInitialize(debug.get(), "GraphicsContext::Initialize returned false");
		}
	}

	if(rhi->GetSelectedBackend() == RHI::BackendType::Direct3D11){
		StartupScope scope("init.rhiDeviceBinding");
		if(!RHI::EnsureGraphicsContextRHIDevice(*graphics.get())){
			return FailInitialize(debug.get(), "D3D11 RHI device binding failed");
		}
	}

	graphics->SetMaximumFrameLatency(
		static_cast<UINT>(config->engineConfig.graphics.maximumFrameLatency)
	);

	{
		StartupScope scope("init.resources");
		resources->Initialize(graphics.get(), audio.get(), debug.get());
	}
	{
		StartupScope scope("init.input");
		input->Initialize(mainWindow->GetHWND());
		// Input Actions (ISSUE-058): <AssetDirectory>/Input/*.inputactions と、人が操作する起動なら
		// User Settings の Rebind (%APPDATA%/GameEngine/<Project>/InputBindings.yaml)。
		// 非対話起動 (検証) は User Settings を読みも書きもしない (結果をユーザーの設定に依らせない)。
		const std::string assetDirectory = project::HasProject() ? project::ActiveManifest().assetDirectory : std::string("Asset");
		std::vector<std::string> errors;
		const int loaded = input->LoadInputActions(project::ResolveProjectPath(assetDirectory + "/Input"), &errors);
		for(const std::string& error : errors) debug->Error("Input Actions: " + error, "Engine::Initialize");
		if(project::IsInteractiveLaunch()){
			input->SetUserBindingsPath(project::DefaultUserDataDirectory() / "InputBindings.yaml", true);
			std::string error;
			if(input->LoadUserBindings(&error) || !error.empty()){
				debug->Info("Input Actions: user bindings " + (error.empty() ? std::string("loaded") : error), "Engine::Initialize");
			}
		}
		if(loaded > 0){
			debug->Info("Input Actions: " + std::to_string(loaded) + " asset(s), maps=" +
				std::to_string(input->Actions().MapNames().size()), "Engine::Initialize");
		}
	}
	{
		StartupScope scope("init.imgui");
		ImGuiServiceHooks imguiHooks{};
		imguiHooks.applyStyle = [](){ MImGui::ApplyEngineStyle(); };
		imguiHooks.beginFrame = [](){ MImGui::BeginFrame(); };
		if(!imgui->Initialize(mainWindow.get(), graphics.get(), std::move(imguiHooks))){
			return FailInitialize(debug.get(), "ImGuiService::Initialize returned false");
		}
	}
	{
		StartupScope scope("init.mainRenderer");
		renderer->Initialize(graphics.get(), mainWindow.get());
	}

	mainWindow->SetMainRenderer(renderer.get());
	mainWindow->SetImGuiSystem(imgui.get());
	mainWindow->SetInputSystem(input.get());

	if(editor){
		StartupScope scope("init.editor");
		EditorServiceContext editorContext{};
		editorContext.debugLogSystem = debug.get();
		editorContext.llamaService = llama.get();
		editorContext.resourceService = resources.get();
		editorContext.sceneManager = scenes.get();
		editor->Initialize(editorContext);
	}

	{
		StartupScope scope("init.sceneManager");
		SceneManagerContext managerContext{};
		managerContext.audio = audio.get();
		managerContext.graphics = graphics.get();
		managerContext.renderer = renderer.get();
		managerContext.input = input.get();
		managerContext.resource = resources.get();
		managerContext.hwnd = renderer->GetHWND();
		managerContext.debug = debug.get();
		managerContext.imgui = imgui.get();
		managerContext.sceneManager = scenes.get();
		managerContext.config = config.get();
		managerContext.editor = editor.get();
		scenes->Initialize(managerContext);
	}

	if(gameRuntime){
		GameRuntimeService::Dependencies gameDependencies{};
		gameDependencies.debug = debug.get();
		gameDependencies.config = config.get();
		gameDependencies.window = window.get();
		gameDependencies.input = input.get();
		gameDependencies.scenes = scenes.get();
		gameRuntime->Initialize(gameDependencies);
	}
	if(auto navigation = context->Get<NavigationService>()) navigation->Initialize(scenes.get(), debug.get());

#ifdef _EDITOR
	// ISSUE-054: 資産のホットリロード。Scene / Resource / AssetDatabase の準備ができてから監視を始める。
	if(editor){
		auto hotReload = context->Get<AssetHotReloadService>();
		if(hotReload){
			AssetHotReloadService::Dependencies hotReloadDependencies{};
			hotReloadDependencies.debug = debug.get();
			hotReloadDependencies.resources = resources.get();
			hotReloadDependencies.scenes = scenes.get();
			hotReloadDependencies.database = context->Get<AssetDatabaseService>().get();
			hotReloadDependencies.watch = context->Get<FileWatchService>().get();
			hotReloadDependencies.graphics = graphics.get();
			hotReload->Initialize(hotReloadDependencies);
		}
		// ISSUE-068: Script の自動ビルドと読み直し。ScriptSystem が Script.dll を読み込んだ後に始める。
		if(auto scriptHotReload = context->Get<ScriptHotReloadService>()){
			ScriptHotReloadService::Dependencies scriptDependencies{};
			scriptDependencies.debug = debug.get();
			scriptDependencies.scenes = scenes.get();
			scriptDependencies.watch = context->Get<FileWatchService>().get();
			scriptHotReload->Initialize(scriptDependencies);
		}
	}
#endif

	if(editor){
		auto menu = editor->GetUI<MenuBar>();
		if(menu){
			menu->Register(MenuEvent::File_Exit, [window](){
				window->GetMainWindow()->Close();
			});
			menu->Register(MenuEvent::File_New, [scenes](){
				scenes->AddScene(std::make_shared<Scene>());
			});
			menu->Register(MenuEvent::File_Save, [scenes](){ scenes->SaveScenes(); });
			menu->Register(MenuEvent::File_Open, [scenes](){
				scenes->AddScene(scenes->OpenFromYAMLFile());
			});
			menu->Register(MenuEvent::Edit_Undo, [editor](){ editor->commandManager.Undo(); });
			menu->Register(MenuEvent::Edit_Redo, [editor](){ editor->commandManager.Redo(); });
			menu->Register(MenuEvent::Window_ResetLayout, [imgui](){
				imgui->RequestLayout(project::EngineRoot() / "Templates/BlankProject/Asset/imgui.ini");
			});
		}
	}

	if(llama){
		StartupScope scope("init.llama");
		// LLAMAService (Service 層) は ResourceService を知らないので、
		// キャッシュ付きのロード/アンロードをここで関数として渡す。
		ResourceService* resourceService = resources.get();
		LLAMAServiceContext llamaContext{};
		llamaContext.loadModel = [resourceService](const std::string& path, int gpuLayers){
			return resourceService->Load<LLAMAModelData>(path, gpuLayers);
		};
		llamaContext.unloadModel = [resourceService](const std::string& path){
			resourceService->Unload<LLAMAModelData>(path);
		};
		llama->Initialize(std::move(llamaContext));
	}

#ifdef _EDITOR
	// AgentOS初期化。
	// editor->Initialize()の後でないとGetUI<AgentOSPanel>()が解決できず、
	// llama->Initialize()の後でないとモデルロードが行えないため、ここで行う。
	if(agentOS && editor && llama){
		StartupScope scope("init.agentos");
		agentos::AgentOSServiceContext agentOSContext{};
		agentOSContext.sceneManager = scenes.get();
		agentOSContext.debugLog = debug.get();
		agentOSContext.llamaService = llama.get();
		agentOSContext.modelPath = "Asset/BRAIN/model/Qwen3.5-9B-Q4_K_M.gguf";
		agentOSContext.dbPath = "Logs/AgentOS/agentos.db";
		agentOS->Initialize(agentOSContext);

		// EditorServiceContextにAgentOS用の経路が無いため、パネルへ事後注入する。
		if(agentos::AgentOSPanel* panel = editor->GetUI<agentos::AgentOSPanel>()){
			panel->SetService(agentOS.get());
		} else if(debug){
			debug->LOG_WARNING(
				"AgentOSPanel is not registered in EditorService; "
				"AgentOSService will run without UI.");
		}
	}
#endif

	// engine.automation (任意)。他Serviceの初期化がすべて終わってから外部要求を受け付ける。
	if(auto automationService = context->Get<automation::AutomationService>()){
		StartupScope scope("init.automation");
		automation::AutomationContext automationContext{};
		automationContext.debug = debug.get();
		automationContext.scenes = scenes.get();
		automationContext.graphics = graphics.get();
		automationContext.time = time.get();
		automationContext.window = window.get();
		automationContext.input = input.get();
		automationService->Initialize(automationContext);
	}

	return true;
}

void Engine::Shutdown(EngineContext* context){
	if(context) context->Shutdown();
}

namespace {

// sleep_until は約 15 ms 刻みで、見えない Window の Process では timeBeginPeriod も効かないので、高精度 Timer で待つ。
void WaitUntil(std::chrono::steady_clock::time_point time){
	static const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	const auto rest = std::chrono::duration_cast<std::chrono::nanoseconds>(time - std::chrono::steady_clock::now()).count();
	if(rest <= 0) return;
	LARGE_INTEGER due;
	due.QuadPart = -(rest / 100);   // 100 ns 単位。負は相対時間
	if(timer && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(timer, INFINITE);
	else std::this_thread::sleep_until(time);
}

} // namespace

void Engine::Run(EngineContext* context){
	if(!context) return;

	auto debug = context->Get<DebugLogService>();
	auto window = context->Get<WindowService>();
	auto config = context->Get<ConfigService>();
	auto time = context->Get<TimeService>();
	auto input = context->Get<InputService>();
	auto imgui = context->Get<ImGuiService>();
	auto graphics = context->Get<GraphicsContext>();
	auto renderer = context->Get<MainRenderer>();
	auto scenes = context->Get<SceneManager>();
#ifdef _EDITOR
	auto editor = context->Get<EditorService>();
#else
	ServiceRef<EditorService> editor{};
#endif

	if(!debug) return LogRunFailure(nullptr, "DebugLogService is not registered");
	if(!window) return LogRunFailure(debug.get(), "WindowService is not registered");
	if(!config) return LogRunFailure(debug.get(), "ConfigService is not registered");
	if(!time) return LogRunFailure(debug.get(), "TimeService is not registered");
	if(!input) return LogRunFailure(debug.get(), "InputService is not registered");
	if(!imgui) return LogRunFailure(debug.get(), "ImGuiService is not registered");
	if(!graphics) return LogRunFailure(debug.get(), "GraphicsContext is not registered");
	if(!renderer) return LogRunFailure(debug.get(), "MainRenderer is not registered");
	if(!scenes) return LogRunFailure(debug.get(), "SceneManager is not registered");

	auto mainWindow = window->GetMainWindow();
	if(!mainWindow){
		LogRunFailure(debug.get(), "WindowService returned null main window");
		return;
	}

	uint64_t drawFrameSerial = 0;
	uint64_t completedResizeSerial = 0;
	double completedResizeCpuTime = 0.0;

	// Editorや通常の開始Scene経路で既にSceneが開かれている場合はそれを使用する。
	// 何も供給されていない場合だけ、従来の既定Sceneを生成または読み込む。
	// Projectを開いている場合は、Build構成に関わらずmanifestのStartSceneを開く。
	const std::string& sceneOverride = project::LaunchOptions().startScene; // --scene
	const bool useSceneOverride = !sceneOverride.empty() && diagnostics::LaunchDiagnostics::CheckStartScene(sceneOverride);
	const std::string projectStartScene = useSceneOverride
		? sceneOverride
		: project::HasProject() ? project::ActiveManifest().startScene : std::string{};
	{
		diagnostics::startup::Scope scope("scene.load");
		if(scenes->GetActiveScenes().empty() && !projectStartScene.empty()){
			diagnostics::startup::SetNote("scene", projectStartScene);
			scenes->LoadFromFilePath(projectStartScene);
		}
		if(scenes->GetActiveScenes().empty()){
			auto initialScene = std::make_shared<Scene>();
#ifdef _DEBUG_BUILD
			diagnostics::startup::SetNote("scene", "(empty default scene)");
			scenes->LoadScene(initialScene);
#else
			diagnostics::startup::SetNote("scene", config->appConfig.startSceneFilePath);
			scenes->LoadFromFilePath(config->appConfig.startSceneFilePath);
#endif
		}
	}
	diagnostics::startup::Mark("sceneLoaded");

	// 起動オプションによる自動終了 / 非表示時のFrame制限。
	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	const auto launchStartTime = std::chrono::steady_clock::now();
	auto lastHiddenFrameTime = launchStartTime;
	unsigned long long launchFrameCount = 0;
	bool launchQuitRequested = false;
	// --capture-frame / --perf-report (自動検証用)。要求が無ければ何もしない。
	diagnostics::LaunchDiagnostics launchDiagnostics(launch);
	// --export-schema / --validate-scene (ISSUE-100)。要求が無ければ何もしない。
	schema::SchemaLaunchTools schemaTools(launch);
	auto automationServer = context->Get<automation::AutomationService>();
	auto gameRuntime = context->Get<GameRuntimeService>();
	auto navigation = context->Get<NavigationService>();
#ifdef _EDITOR
	auto fileWatch = context->Get<FileWatchService>();
	auto hotReload = context->Get<AssetHotReloadService>();
	auto scriptHotReload = context->Get<ScriptHotReloadService>();
#endif
	// Profiler window / `--profile-record` (ISSUE-073)。記録していない間は各 Hook が bool を見て戻るだけ。
	profiler::FrameProfiler& frameProfiler = profiler::EngineProfiler();
	profiler::SetCurrentThreadName("Main");
	profiler::InstallEngineMemorySampler(graphics.get(), context->Get<ResourceService>().get(), scenes.get());
	profiler::LaunchProfileRecorder launchProfileRecorder(launch);
	// 起動計測: 最初の数 Frame は Update / Draw / Present を区間で残し、
	// Scene 読み込み (--play なら再生開始も) が済んだ後の最初の Present を "interactive" とする。
	bool startupInteractive = false;

	while(!mainWindow->ShouldClose()){
		// 自動終了は通常の「ウィンドウを閉じる」と同じ経路 (WM_CLOSE → WM_DESTROY → WM_QUIT) を通す。
		// ループを直接breakするとServiceのShutdown後にウィンドウ破棄が走り、
		// WndProc内で解放済みImGui等へ触れてクラッシュするため。
		if(!launchQuitRequested){
			// 要求された診断 (capture / perf report / profile 記録) を書き終えたら待たずに終了する。
			const bool diagnosticsRequested = launchDiagnostics.Enabled() || launchProfileRecorder.Enabled();
			const bool diagnosticsDone = diagnosticsRequested &&
				(!launchDiagnostics.Enabled() || launchDiagnostics.Completed()) && launchProfileRecorder.Completed();
			const bool frameLimit = (launch.quitAfterFrames != 0 && launchFrameCount >= launch.quitAfterFrames) ||
				diagnosticsDone ||
				schemaTools.Completed(); // --export-schema / --validate-scene を書き終えたら終了する (ISSUE-100)
			const bool timeLimit = launch.quitAfterSeconds > 0.0 &&
				std::chrono::duration<double>(std::chrono::steady_clock::now() - launchStartTime).count() >= launch.quitAfterSeconds;
			if(frameLimit || timeLimit){
				if(debug) debug->Info("起動オプションの自動終了条件に到達したため終了を要求します", "Engine::Run");
				launchQuitRequested = true;
				PostMessage(mainWindow->GetHWND(), WM_CLOSE, 0, 0);
			}
		}
		++launchFrameCount;
		// 外部 Automation 要求は Frame 先頭 (Update 前) の安全な境界でだけ実行する。
		if(automationServer) automationServer->PumpFrameStart(launchFrameCount);
		schemaTools.Update(launchFrameCount, scenes.get());
		if(gameRuntime){
			gameRuntime->Update(time->GetDeltaTime());
			time->SetTimeScale(gameRuntime->TimeScale());
		}
		if(navigation) navigation->Update();
		// 最小化中は Present が待たないので、CPU / GPU を使い切らないようにする。
		if(launch.gameMode && mainWindow->IsMinimized()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
#ifdef _EDITOR
		// ISSUE-054: ファイル変更の反映も同じ境界 (前フレームの描画の後、Update の前) で行う。
		if(fileWatch) fileWatch->Pump();
		if(hotReload) hotReload->Update();
		if(scriptHotReload) scriptHotReload->Update();
#endif

		// 非表示ウィンドウではPresentがVSyncで待たないため、CPU/GPUを空回りさせないよう約60fpsへ制限する。
		if(launch.windowMode == project::WindowLaunchMode::Hidden && !launchDiagnostics.WantsUncappedFrames()){
			WaitUntil(lastHiddenFrameTime + std::chrono::microseconds(16667));
			lastHiddenFrameTime = std::chrono::steady_clock::now();
		}

		// この Frame の serial は下の ++drawFrameSerial と同じ値 (Loop を抜けない限り launchFrameCount と一致)。
		launchProfileRecorder.OnFrameStart(launchFrameCount);
		frameProfiler.BeginFrame(drawFrameSerial + 1);

		// 起動計測: interactive までの Frame (最大 16) は Update / Draw / Present を区間で残す。
		const bool recordStartupFrame = !startupInteractive && launchFrameCount <= 16;
		const std::string startupFramePrefix = recordStartupFrame ? "frame" + std::to_string(launchFrameCount) + "." : std::string();
		const double startupUpdateStart = recordStartupFrame ? diagnostics::startup::NowMs() : 0.0;
		time->Tick();
		// `--play` の非対話起動: 壁時計に依らず 1 Frame = 固定 1 Step (検証の Frame番号決定性)。
		// 部屋に入る時は、相手と同じ実際の時間で進める。
		const bool lockstep = launch.playOnStart && launch.windowMode != project::WindowLaunchMode::Normal && !launch.netHost && launch.netJoin.empty();
		if(lockstep) time->UseLockstep();
		while(time->ShouldRunFixedUpdate()){
			PROFILE_SCOPE("FixedUpdate");
			scenes->FixedUpdate(time->GetFixedDeltaTime());
			time->EndFixedUpdate();
		}

		if(lockstep) time->EndLockstep();

		time->BeginDeltaUpdate();
		{
			PROFILE_SCOPE("Update");
			{
				PROFILE_SCOPE("Update.PollEvents");
				window->PollEvents();
				input->Update();
			}
			// Script/System scheduleから予約されたAdditive Sceneを、
			// 次フレームのschedule開始前に安全に初期化する。
			scenes->ProcessQueuedAdditiveSceneLoads();
			const float frameTime = lockstep ? time->GetFixedDeltaTime() : time->GetDeltaTime();
			scenes->Update(frameTime * time->GetTimeScale(), frameTime);
		}
		time->EndDeltaUpdate();
		const double startupDrawStart = recordStartupFrame ? diagnostics::startup::NowMs() : 0.0;
		if(recordStartupFrame) diagnostics::startup::Record(startupFramePrefix + "update", startupUpdateStart, startupDrawStart);
		if(mainWindow->ShouldClose()) break;

		const uint64_t activeFrameSerial = ++drawFrameSerial;
		const uint64_t activeResizeSerial = renderer->GetResizeSerial();
		const double activeResizeCpuTime =
			renderer->GetLastResizeCpuTimeSeconds();
		time->BeginDraw(activeFrameSerial);
		std::optional<profiler::ScopedMarker> drawScope;
		drawScope.emplace("Draw");

		time->BeginDrawSection(DrawTimingSection::FramePacingWait);
		{
			PROFILE_SCOPE("Draw.FramePacingWait");
			graphics->WaitForFrameLatency();
		}
		time->EndDrawSection(DrawTimingSection::FramePacingWait);

		GpuPassTimingProfiler& gpuPassTiming =
			renderer->GetGpuPassTimingProfiler();
		gpuPassTiming.BeginFrame(
			graphics->GetDevice(),
			graphics->GetDeviceContext(),
			activeFrameSerial
		);
		const auto resolvedGpuFrameTimings =
			gpuPassTiming.ConsumeResolved(graphics->GetDeviceContext());
		frameProfiler.SubmitGpuResults(resolvedGpuFrameTimings, activeFrameSerial);

		time->BeginDrawSection(DrawTimingSection::FrameSetup);
		{
			PROFILE_SCOPE("Draw.FrameSetup");
			renderer->BeginFrame();
		}
		time->EndDrawSection(DrawTimingSection::FrameSetup);

		time->BeginDrawSection(DrawTimingSection::ImGuiBegin);
		{
			PROFILE_SCOPE("Draw.ImGuiBegin");
			imgui->Begin();
			if(editor) ImGui::SetCommandManager(&editor->commandManager);
		}
		time->EndDrawSection(DrawTimingSection::ImGuiBegin);

		time->BeginDrawSection(DrawTimingSection::RenderSchedule);
		{
			PROFILE_SCOPE("Draw.RenderSchedule");
			scenes->Draw();
			// Runtime UIはRenderSystemのPlayerPass後にSwapChainへ重ねる。
			// Debug / Editor ImGuiはこの後に描画されるため最前面を維持する。
			renderer->FlushRuntime2DOverlay();
		}
		time->EndDrawSection(DrawTimingSection::RenderSchedule);

		time->BeginDrawSection(DrawTimingSection::DebugDraw);
		{
			PROFILE_SCOPE("Draw.DebugDraw");
			if(debug) debug->Draw();
		}
		time->EndDrawSection(DrawTimingSection::DebugDraw);

		if(editor){
			EditorDrawContext draw{};
			draw.DrawTiming = time->GetDrawTimingBreakdown();
			draw.UpdateTime = draw.DrawTiming.update;
			draw.DrawTime = draw.DrawTiming.total;
			draw.FPS = time->GetFrameFPS();
			draw.FixedUpdateFPS = time->GetFixedUpdateFPS();
			draw.ResolvedGpuFrameTimings = &resolvedGpuFrameTimings;
			draw.VSyncEnabled = config->appConfig.Vsync;
			draw.TearingSupported = graphics->IsTearingSupported();
			draw.FrameLatencyWaitableObjectEnabled = graphics->IsFrameLatencyWaitableObjectEnabled();
			draw.FrameLatencyWaitTimeoutCount = graphics->GetFrameLatencyWaitTimeoutCount();
			draw.ResizeSerial = completedResizeSerial;
			draw.LastResizeCpuTime = completedResizeCpuTime;

			time->BeginDrawSection(DrawTimingSection::EditorUIBuild);
			{
				PROFILE_SCOPE("Draw.EditorUI");
				editor->Draw(draw);
			}
			time->EndDrawSection(DrawTimingSection::EditorUIBuild);
		}

		time->BeginDrawSection(DrawTimingSection::ImGuiRender);
		{
			PROFILE_SCOPE("Draw.ImGuiRender");
			ScopedGpuPassTiming gpuTiming(
				gpuPassTiming,
				graphics->GetDeviceContext(),
				GpuPassTimingScope::ImGui
			);
			imgui->End();
		}
		time->EndDrawSection(DrawTimingSection::ImGuiRender);

		gpuPassTiming.EndFrame(graphics->GetDeviceContext());

		if(automationServer) automationServer->BeforePresent(*graphics.get(), scenes.get());
		launchDiagnostics.BeforePresent(launchFrameCount, *graphics.get(), scenes.get(),
			resolvedGpuFrameTimings, time->GetDrawTimingBreakdown());

		const double startupPresentStart = recordStartupFrame ? diagnostics::startup::NowMs() : 0.0;
		time->BeginDrawSection(DrawTimingSection::Present);
		{
			PROFILE_SCOPE("Draw.Present");
			renderer->EndFrame(config->appConfig.Vsync);
		}
		time->EndDrawSection(DrawTimingSection::Present);
		if(!startupInteractive){
			if(recordStartupFrame){
				const double presented = diagnostics::startup::NowMs();
				diagnostics::startup::Record(startupFramePrefix + "draw", startupDrawStart, startupPresentStart);
				diagnostics::startup::Record(startupFramePrefix + "present", startupPresentStart, presented);
			}
			diagnostics::startup::Mark("firstFrame");
			// 予約された Scene 切り替え / Additive 読み込みが残っておらず、Play 状態の遷移も終わっている。
			if(!scenes->HasPendingSceneLoads() && scenes->State == scenes->OldState){
				startupInteractive = true;
				diagnostics::startup::SetValue("interactiveFrame", static_cast<double>(launchFrameCount));
				diagnostics::startup::Mark("interactive");
				diagnostics::startup::Freeze();
				const std::string summary = diagnostics::startup::SummaryLine();
				if(debug) debug->Info(summary, "Engine::Run");
				OutputDebugStringA((summary + "\n").c_str());
				launchDiagnostics.OnStartupInteractive();
			}
		}

		drawScope.reset();
		time->EndDraw();
		// CPU 内訳が確定した後で Frame を閉じる (perf report と同じ DrawTimingBreakdown を記録する)。
		frameProfiler.EndFrame(profiler::ToProfilerCpuTiming(time->GetDrawTimingBreakdown()));
		completedResizeSerial = activeResizeSerial;
		completedResizeCpuTime = activeResizeCpuTime;

		// H2: デバイスロスト(TDR/ドライバ更新/GPU切替)を検出したら、
		// 無効なDevice/SwapChainを参照し続けてCrash/黒画面固定になる前に制御された終了へ移る。
		// (Device/SwapChain/全View/Query Poolの完全再生成は後続フェーズで対応)
		if(graphics->IsDeviceLost()){
			if(debug) debug->Error(
				"デバイスロストを検出したためGraceful終了します(H2)。",
				"Engine::Run"
			);
			break;
		}
	}
	launchDiagnostics.Finish(graphics.get());
	launchProfileRecorder.Finish();
}
