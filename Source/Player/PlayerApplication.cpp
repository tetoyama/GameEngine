// =======================================================================
//
// PlayerApplication.cpp
//
// =======================================================================
#include "Player/PlayerApplication.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "engineContext.h"
#include "Diagnostics/StartupTimeline.h"
#include "Module/ModuleRegistry.h"
#include "Project/ProjectManifest.h"
#include "Project/ProjectPaths.h"
#include "Graphics/RHI/RHIService.h"
#include "Platform/SDL3/SDLPlatform.h"
#include "Platform/InputSystem/InputActions.h"
#include "Platform/InputSystem/InputActionsYaml.h"
#include "Assets/AssetFileSystem.h"
#include "Player/PlayerAssetDecoders.h"
#include "Player/PlayerEffects.h"
#include "Player/PlayerAudio.h"
#include "Player/PlayerRenderer.h"
#include "Player/PlayerScene.h"
#include "Player/PlayerServices.h"
#include "Player/PngWriter.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include "Graphics/RHI/WebGPU/WebGPUBackend.h"
#endif

namespace player {
namespace {

// Verify tooling (Invoke-EngineCheck.ps1 / Invoke-RenderRegression.ps1) と同じ "[log] <level> <source>: <message>"。
void Log(const char* level, const std::string& message){
	std::fprintf(stderr, "[log] %s Player: %s\n", level, message.c_str());
	std::fflush(stderr);
}

std::string Utf8(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::filesystem::path FromUtf8(const std::string& text){
	return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

struct PlayerOptions {
	project::ProjectLaunchOptions launch;
	std::filesystem::path pack;
	RHI::BackendType backend =
#if defined(__EMSCRIPTEN__)
		RHI::BackendType::WebGPU;
#elif defined(__APPLE__)
		RHI::BackendType::Metal;
#elif defined(_WIN32)
		RHI::BackendType::Direct3D12;
#else
		RHI::BackendType::Vulkan;
#endif
	uint32_t width = 1280, height = 720;
	bool verticalSync = true;
	bool debugLayer = false;
	std::filesystem::path catalogPath;
	bool listAssets = false;
};

bool ParseSize(const std::string& text, uint32_t& width, uint32_t& height){
	const size_t x = text.find_first_of("xX");
	if(x == std::string::npos) return false;
	const unsigned long w = std::strtoul(text.substr(0, x).c_str(), nullptr, 10);
	const unsigned long h = std::strtoul(text.substr(x + 1).c_str(), nullptr, 10);
	if(w == 0 || h == 0 || w > 8192 || h > 8192) return false;
	width = static_cast<uint32_t>(w);
	height = static_cast<uint32_t>(h);
	return true;
}

// 共通オプション (--project / --hidden / --scene / --capture-* / --quit-after-* ...) は
// ProjectPaths と同じ解析を使い、Player 固有のものだけここで読む。
PlayerOptions ParseOptions(int argc, char** argv){
	PlayerOptions options;
	options.launch = project::ParseLaunchOptions(argc, argv);
	for(int i = 1; i < argc; ++i){
		const std::string option = argv[i];
		auto value = [&]() -> std::string {
			if(i + 1 >= argc) throw std::invalid_argument("missing value for " + option);
			return argv[++i];
		};
		if(option == "--pack") options.pack = FromUtf8(value());
		else if(option == "--backend"){
			const std::string name = value();
			if(name == "d3d12" || name == "direct3d12") options.backend = RHI::BackendType::Direct3D12;
			else if(name == "vulkan") options.backend = RHI::BackendType::Vulkan;
			else if(name == "metal") options.backend = RHI::BackendType::Metal;
			else if(name == "webgpu") options.backend = RHI::BackendType::WebGPU;
			else throw std::invalid_argument("unknown --backend " + name + " (d3d12 | vulkan | metal | webgpu)");
		}
		else if(option == "--player-view-realtime" || option == "--size"){
			const std::string size = value();
			if(!ParseSize(size, options.width, options.height)) throw std::invalid_argument("invalid size " + size);
		}
		else if(option == "--vsync") options.verticalSync = value() != "off";
		else if(option == "--gpu-debug") options.debugLayer = true;
		else if(option == "--dump-module-catalog") options.catalogPath = FromUtf8(value());
		else if(option == "--list-assets") options.listAssets = true;
	}
	return options;
}

// Scene が参照する Mesh / Texture を Asset 層から読み、GPU へ載せる (同じパスは 1 回だけ)。
class SceneResources {
public:
	SceneResources(const assets::AssetFileSystem& files, PlayerRenderer& renderer) : m_files(files), m_renderer(renderer) {}

	struct MeshInfo { MeshId id = 0; Float4 diffuse{ 1, 1, 1, 1 }; };
	MeshInfo Mesh(const std::string& path, bool isBlender){
		const std::string key = assets::AssetLookupKey(path) + (isBlender ? "#blender" : "");
		if(auto found = m_meshes.find(key); found != m_meshes.end()) return found->second;
		MeshInfo id;
		auto blob = m_files.Read(path);
		if(!blob){ Log("warning", "model not found: " + path); ++missing; }
		else {
			std::string error;
			auto mesh = DecodeModel(blob->Bytes(), assets::AssetExtension(path), isBlender, &error);
			if(!mesh) Log("warning", "model decode failed: " + path + " (" + error + ")");
			else {
				id.id = m_renderer.CreateMesh(*mesh);
				id.diffuse = mesh->diffuseColor;
				Log("info", "model " + path + " vertices=" + std::to_string(mesh->vertices.size()) +
					" triangles=" + std::to_string(mesh->indices.size() / 3) + " from " + m_files.Where(path));
			}
		}
		m_meshes.emplace(key, id);
		return id;
	}

	TextureId Texture(const std::string& path){
		if(path.empty()) return 0;
		const std::string key = assets::AssetLookupKey(path);
		if(auto found = m_textures.find(key); found != m_textures.end()) return found->second;
		TextureId id = 0;
		auto blob = m_files.Read(path);
		if(!blob){ Log("warning", "texture not found: " + path); ++missing; }
		else {
			std::string error;
			auto image = DecodeImage(blob->Bytes(), &error);
			if(!image) Log("warning", "texture decode failed: " + path + " (" + error + ")");
			else {
				LimitImageSize(*image, 4096);
				id = m_renderer.CreateTexture(*image);
				Log("info", "texture " + path + " " + std::to_string(image->width) + "x" + std::to_string(image->height) + " from " + m_files.Where(path));
			}
		}
		m_textures.emplace(key, id);
		return id;
	}

	int missing = 0;

private:
	const assets::AssetFileSystem& m_files;
	PlayerRenderer& m_renderer;
	std::unordered_map<std::string, MeshInfo> m_meshes;
	std::unordered_map<std::string, TextureId> m_textures;
};

const char* BackendName(RHI::BackendType type){
	switch(type){
	case RHI::BackendType::Direct3D12: return "d3d12";
	case RHI::BackendType::Vulkan: return "vulkan";
	case RHI::BackendType::Metal: return "metal";
	case RHI::BackendType::WebGPU: return "webgpu";
	default: return "unknown";
	}
}

bool EndsWithInputActions(const std::string& path){
	static const std::string suffix = ".inputactions";
	if(path.size() < suffix.size()) return false;
	std::string tail = path.substr(path.size() - suffix.size());
	for(char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return tail == suffix;
}

// Player 共通の Action (Project の .inputactions より先に足すので、同名 Map を Project 側で上書きできる)。
input::InputActionMap PlayerActionMap(){
	input::InputActionMap map;
	map.name = "Player";
	input::InputAction quit;
	quit.name = "Quit";
	for(const char* path : { "<Keyboard>/escape", "<Gamepad>/select" }){
		input::InputBinding binding;
		binding.path = path;
		quit.bindings.push_back(binding);
	}
	map.actions.push_back(quit);
	return map;
}

#if defined(__EMSCRIPTEN__)
// Tools/Web/index.html (Invoke-WebCheck.ps1) への通知。Module.geOnCapture / geOnExit が無ければ何もしない。
void NotifyCapture(const std::string& path){
	EM_ASM({ if(Module.geOnCapture) Module.geOnCapture(UTF8ToString($0)); }, path.c_str());
}
void NotifyExit(int code){
	EM_ASM({ if(Module.geOnExit) Module.geOnExit($0); }, code);
}
#endif

// 起動 → (Device 待ち) → Scene 構築 → Frame を 1 つずつ進める。
// Desktop は while(Step()) で回し、Web は emscripten_set_main_loop から 1 Frame ずつ呼ぶ
// (Browser の Main Thread は止められず、WebGPU の Device 取得も Readback も非同期のため)。
class PlayerSession {
public:
	// false = 起動段階で終わった (Finish() で終了コードを得る)。
	bool Start(int argc, char** argv);
	// 1 Frame 進める。false で終了。
	bool Step();
	int Finish();

private:
	enum class Stage { Starting, WaitDevice, Running };
	bool TryCreateDevice();
	void SetupScene();
	void SetupInput();
	bool RunFrame();
	void OnStartupInteractive();

	Stage m_stage = Stage::Starting;
	int m_exitCode = 0;
	bool m_finished = false;
	PlayerOptions m_options;
	bool m_hidden = false;
	project::ProjectManifest m_manifest;
	std::unique_ptr<EngineContext> m_context;
	PlatformService* m_platform = nullptr;
	AssetService* m_assets = nullptr;
	RHI::RenderHardwareInterfaceService* m_rhi = nullptr;
	PlayerGraphicsService* m_graphics = nullptr;
	platform::IWindow* m_window = nullptr;
	FrameView m_frame;
	double m_start = 0, m_nextFrame = 0;
	uint64_t m_frameNumber = 0;
	bool m_captured = true;
	bool m_capturePending = false;
	bool m_startupInteractive = false;
	bool m_startupReportDone = true; // --startup-report が無ければ最初から完了扱い
	// 入力: Project の Asset/Input/*.inputactions + User の Rebind (InputBindings.yaml)
	std::vector<std::string> m_inputAssetPaths;
	input::InputActionSystem m_actions;
	std::filesystem::path m_userBindingsPath;
	uint64_t m_savedOverrideRevision = 0;
	// Scene Audio (ISSUE-061): Listener は Scene の Camera (静止)。
	PlayerAudio m_audio;
	audio::ListenerState m_listener;
};

bool PlayerSession::Start(int argc, char** argv){
	m_options = ParseOptions(argc, argv);
	m_hidden = m_options.launch.windowMode == project::WindowLaunchMode::Hidden;

	if(!m_options.catalogPath.empty()){
		std::string error;
		if(!module::ModuleRegistry::Builtin().WriteCatalog(m_options.catalogPath, &error)){
			Log("error", "--dump-module-catalog failed: " + error);
			m_exitCode = 1;
		}
		return false;
	}

	// ---- Project / Pack -------------------------------------------------
	// 起動計測 (ISSUE-095): Diagnostics/StartupTimeline.h。区間名は Editor と揃える (modules.register / scene.load)。
	m_startupReportDone = m_options.launch.startupReportPath.empty();
	assets::AssetFileSystem files;
	bool hasProject = false;
	const double projectStart = diagnostics::startup::NowMs();
	if(!m_options.pack.empty()){
		std::string error;
		auto pack = assets::PackAssetSource::Open(m_options.pack, &error);
		if(!pack){ Log("error", error); m_exitCode = -1; return false; }
#if defined(__EMSCRIPTEN__)
		// index.html が MEMFS に置いた .gepak は Open で全体をメモリに読んだので、二重に持たないよう消す。
		std::error_code removeError;
		std::filesystem::remove(m_options.pack, removeError);
#endif
		auto text = pack->Read(project::kManifestFileName);
		if(!text){ Log("error", "pack has no Project.geproject: " + Utf8(m_options.pack)); m_exitCode = -1; return false; }
		auto parsed = project::ParseManifest(text->Text(), &error);
		if(!parsed){ Log("error", "Project.geproject in pack: " + error); m_exitCode = -1; return false; }
		m_manifest = std::move(*parsed);
		hasProject = true;
		Log("info", "pack " + Utf8(m_options.pack) + " entries=" + std::to_string(pack->Reader().Entries().size()));
		if(m_options.listAssets) for(const auto& entry : pack->Reader().Entries()) Log("info", "  " + entry.path + " " + std::to_string(entry.size));
		for(const auto& entry : pack->Reader().Entries()) if(EndsWithInputActions(entry.path)) m_inputAssetPaths.push_back(entry.path);
		files.Mount(std::move(pack));
		// Project Root は持たない (Engine の起動オプションだけ有効にする)。
		project::ProjectLaunchOptions launch = m_options.launch;
		launch.projectRoot.clear();
		project::Initialize(launch);
	} else {
		std::string error;
		if(!project::Initialize(m_options.launch, &error)){ Log("error", "project: " + error); m_exitCode = -1; return false; }
		hasProject = project::HasProject();
		m_manifest = project::ActiveManifest();
		files.Mount(std::make_unique<assets::DirectoryAssetSource>(project::ProjectRoot()));
		std::error_code inputError;
		for(const auto& entry : std::filesystem::directory_iterator(project::ProjectRoot() / "Asset" / "Input", inputError)){
			if(entry.is_regular_file() && EndsWithInputActions(Utf8(entry.path().filename())))
				m_inputAssetPaths.push_back("Asset/Input/" + Utf8(entry.path().filename()));
		}
		if(project::EngineRoot() != project::ProjectRoot())
			files.Mount(std::make_unique<assets::DirectoryAssetSource>(project::EngineRoot()));
	}

	diagnostics::startup::Record("player.project", projectStart, diagnostics::startup::NowMs());

	// ---- Engine Modules ---------------------------------------------------
	EngineContextBuilder builder;
	m_context = builder.Build(m_manifest, hasProject);
	if(!m_context){ Log("error", "engine module configuration is invalid"); m_exitCode = -1; return false; }
	diagnostics::startup::Mark("modulesRegistered");
	const module::ModuleResolution& modules = module::BootResolution();
	for(const std::string& warning : modules.warnings) Log("warning", "EngineModule: " + warning);

	m_platform = m_context->Get<PlatformService>().get();
	m_assets = m_context->Get<AssetService>().get();
	m_rhi = m_context->Get<RHI::RenderHardwareInterfaceService>().get();
	m_graphics = m_context->Get<PlayerGraphicsService>().get();
	if(!m_platform || !m_assets || !m_rhi || !m_graphics){ Log("error", "required player services are missing"); m_exitCode = -1; return false; }
	m_assets->files = std::move(files);

	try {
		// ---- Platform -------------------------------------------------------
		diagnostics::startup::Scope platformScope("player.platform");
		platform::SDLPlatformDesc platformDesc;
		platformDesc.enableAudio = modules.Contains("engine.audio.sdl3") && !m_hidden;
		std::string error;
		m_platform->platform = platform::CreateSDLPlatform(platformDesc, &error);
		if(!m_platform->platform) throw std::runtime_error("platform: " + error);

		platform::WindowDesc windowDesc;
		windowDesc.title = "GameEngine Player - " + (m_manifest.name.empty() ? std::string("Untitled") : m_manifest.name);
		windowDesc.width = m_options.width;
		windowDesc.height = m_options.height;
		windowDesc.hidden = m_hidden;
		m_window = m_platform->platform->CreateMainWindow(windowDesc);
		if(!m_window) throw std::runtime_error("window creation failed");

		if(!m_rhi->SelectBackend(m_options.backend)) throw std::runtime_error(std::string("RHI backend not supported: ") + BackendName(m_options.backend));
	} catch(const std::exception& exception){
		Log("error", exception.what());
		m_exitCode = -1;
		return false;
	}
	m_stage = Stage::WaitDevice;
	return true;
}

// Device を作れたら true。WebGPU の Adapter / Device 要求が終わっていなければ false (次 Frame でもう一度)。
bool PlayerSession::TryCreateDevice(){
	std::string adapter;
#if defined(__EMSCRIPTEN__)
	if(auto* web = dynamic_cast<RHI::WebGPUBackend*>(m_rhi->GetBackend())){
		switch(web->PollInitialization(m_options.debugLayer)){
		case RHI::WebGPUInitStatus::Pending: return false;
		case RHI::WebGPUInitStatus::Failed: throw std::runtime_error("WebGPU initialization failed: " + web->InitializationError());
		default: break;
		}
		adapter = web->AdapterDescription();
	}
#endif
	RHI::DeviceCreateDesc deviceDesc;
	deviceDesc.enableDebugLayer = m_options.debugLayer;
	deviceDesc.swapChain.width = m_options.width;
	deviceDesc.swapChain.height = m_options.height;
	// --hidden では Swapchain を作らない (Offscreen だけで描画・Capture する)。
	if(!m_hidden){
#if defined(__EMSCRIPTEN__)
		static char canvasSelector[] = "#canvas";
		deviceDesc.nativeWindow = { canvasSelector, nullptr, RHI::NativeWindowHandle::Kind::HtmlCanvas };
#else
		deviceDesc.nativeWindow = { m_window->Native().handle, nullptr, RHI::NativeWindowHandle::Kind::SDL };
#endif
	}
	if(!m_rhi->AdoptDevice(m_rhi->GetBackend()->CreateDevice(deviceDesc))) throw std::runtime_error(std::string("RHI device creation failed: ") + BackendName(m_options.backend));
	Log("info", std::string("RHI backend ") + BackendName(m_options.backend) + (m_hidden ? " (offscreen)" : "") + (adapter.empty() ? "" : " adapter: " + adapter));
	return true;
}

void PlayerSession::SetupScene(){
	RHI::IRHIDevice& device = *m_rhi->GetDevice();
	platform::IPlatform& os = *m_platform->platform;
	const std::filesystem::path shaderDirectory = os.Files().BaseDirectory() / "shaders";
	const assets::AssetFileSystem& assetFiles = m_assets->files;
	const ShaderSource shaderSource = [&os, &assetFiles, shaderDirectory](const std::string& name) -> std::optional<std::vector<std::byte>> {
		// Pack に Engine Shader が入っていれば優先 (Web 配布用)、無ければ実行ファイル横の shaders/。
		if(auto blob = assetFiles.Read("Engine/Shader/Portable/" + name)){
			const auto bytes = blob->Bytes();
			return std::vector<std::byte>(bytes.begin(), bytes.end());
		}
		return os.Files().ReadFile(shaderDirectory / FromUtf8(name));
	};
	diagnostics::startup::Scope sceneScope("scene.load");
	{
		diagnostics::startup::Scope rendererScope("player.renderer"); // Pipeline / Shader の生成
		m_graphics->renderer = std::make_unique<PlayerRenderer>(device, shaderSource);
	}
	PlayerRenderer& renderer = *m_graphics->renderer;
	renderer.Resize(m_options.width, m_options.height);

	// ---- Scene ------------------------------------------------------------
	const std::string scenePath = !m_options.launch.startScene.empty() ? m_options.launch.startScene : m_manifest.startScene;
	if(scenePath.empty()) throw std::runtime_error("no start scene (manifest StartScene or --scene)");
	diagnostics::startup::SetNote("scene", scenePath);
	const double parseStart = diagnostics::startup::NowMs();
	auto sceneText = assetFiles.Read(scenePath);
	if(!sceneText) throw std::runtime_error("scene not found: " + scenePath);
	std::string error;
	// ISSUE-053: Scene は資産を GUID で参照する。.gepak / Project の .meta から GUID → パス表を作る。
	assets::AssetGuidIndex guidIndex;
	guidIndex.BuildFrom(assetFiles);
	assets::ReferenceStats references;
	auto scene = LoadPlayerScene(sceneText->Text(), &error, guidIndex.Resolver(), &references);
	if(!scene) throw std::runtime_error("scene parse failed: " + scenePath + " (" + error + ")");
	diagnostics::startup::Record("scene.parse", parseStart, diagnostics::startup::NowMs(), 1);
	diagnostics::startup::SetValue("scene.entities", static_cast<double>(scene->entityCount));
	diagnostics::startup::SetValue("scene.renderables", static_cast<double>(scene->objects.size()));
	Log("info", "asset GUIDs " + std::to_string(guidIndex.Size()) + ", scene references resolved=" + std::to_string(references.resolved) +
		" moved=" + std::to_string(references.moved) + " unresolved=" + std::to_string(references.unresolved));
	for(const std::string& guid : references.unresolvedGuids) Log("warning", "asset GUID not found (using the saved path): " + guid);
	Log("info", "scene " + scenePath + " entities=" + std::to_string(scene->entityCount) +
		" renderables=" + std::to_string(scene->objects.size()) + " from " + assetFiles.Where(scenePath));
	for(const auto& [type, count] : scene->unsupportedComponents)
		Log("info", "scene component not supported by the portable player: " + type + " x" + std::to_string(count));

	const double resourcesStart = diagnostics::startup::NowMs();
	SceneResources resources(assetFiles, renderer);
	FrameView& frame = m_frame;
	frame.light = scene->light;
	if(!scene->environmentTexture.empty()) frame.environment = resources.Texture(scene->environmentTexture);
	for(const SceneObject& object : scene->objects){
		DrawItem draw;
		const auto mesh = resources.Mesh(object.modelPath, object.modelIsBlender);
		draw.mesh = mesh.id;
		draw.world = object.world;
		draw.uvTransform = object.uvTransform;
		draw.material = object.material;
		// D3D11 版と同じく Model の Diffuse 色を MaterialComponent.BaseColor に掛ける。
		draw.material.baseColor = { draw.material.baseColor.x * mesh.diffuse.x, draw.material.baseColor.y * mesh.diffuse.y,
			draw.material.baseColor.z * mesh.diffuse.z, draw.material.baseColor.w * mesh.diffuse.w };
		if(object.isEnvironment){
			// Sky: D3D11 版は EnvironmentMap の Texture をそのまま貼って描く。
			draw.material.shaderId = 0;
			draw.material.useDiffuseTexture = true;
			draw.castsShadow = false;
		}
		if(draw.material.useDiffuseTexture) draw.texture = resources.Texture(object.texturePath);
		frame.draws.push_back(draw);
	}
	if(resources.missing) Log("warning", std::to_string(resources.missing) + " referenced asset(s) are missing");
	diagnostics::startup::Record("scene.resources", resourcesStart, diagnostics::startup::NowMs(), 1); // Mesh / Texture の読み込みと GPU 転送

	// ---- Effekseer (EffectComponent) --------------------------------------
	if(!scene->effects.empty()){
		diagnostics::startup::Scope effectsScope("scene.effects");
		try {
			m_graphics->effects = std::make_unique<PlayerEffects>(device, assetFiles, shaderSource,
				[](const char* level, const std::string& message){ Log(level, "Effekseer: " + message); });
			const size_t playable = m_graphics->effects->Load(scene->effects);
			Log("info", "effects " + std::to_string(playable) + "/" + std::to_string(scene->effects.size()) + " playable");
			renderer.SetOverlay(m_graphics->effects.get());
		} catch(const std::exception& exception){
			Log("warning", std::string("effects disabled: ") + exception.what());
			m_graphics->effects.reset();
		}
	}

	SceneCamera camera = scene->camera.value_or(SceneCamera{});
	if(!scene->camera) Log("warning", "scene has no camera; using a default view");
	frame.cameraPosition = camera.position;
	frame.nearZ = camera.nearZ;
	frame.farZ = camera.farZ;
	frame.view = camera.lockToTarget
		? LookAtLH(camera.position, camera.target, { 0, 1, 0 })
		: LookAtLH(camera.position, camera.position + camera.forward, camera.up);
	frame.projection = PerspectiveFovLH(camera.fovY, float(m_options.width) / float(m_options.height), camera.nearZ, camera.farZ);

	// ---- Audio (AudioComponent) -------------------------------------------
	const Float3 listenerForward = camera.lockToTarget ? Normalize(camera.target - camera.position) : camera.forward;
	m_listener.position = { camera.position.x, camera.position.y, camera.position.z };
	m_listener.forward = { listenerForward.x, listenerForward.y, listenerForward.z };
	m_listener.up = camera.lockToTarget ? audio::Vec3{ 0, 1, 0 } : audio::Vec3{ camera.up.x, camera.up.y, camera.up.z };
	if(!scene->audioSources.empty()){
		diagnostics::startup::Scope audioScope("scene.audio");
		m_audio.Load(os.Audio(), assetFiles, *scene, &Log);
		m_audio.Update(os.Audio(), m_listener, 0.0f);
	}

	const auto& launch = m_options.launch;
	m_captured = launch.captureFrame == 0 || launch.capturePath.empty();
	m_start = os.Clock().NowSeconds();
	m_nextFrame = m_start;
	{
		diagnostics::startup::Scope inputScope("player.input");
		SetupInput();
	}
}

void PlayerSession::SetupInput(){
	platform::IPlatform& os = *m_platform->platform;
	m_actions.AddMap(PlayerActionMap());
	std::sort(m_inputAssetPaths.begin(), m_inputAssetPaths.end());
	for(const std::string& path : m_inputAssetPaths){
		auto blob = m_assets->files.Read(path);
		input::InputActionAsset asset;
		std::string error;
		if(!blob || !input::ParseInputActionsYaml(blob->Text(), asset, &error)){
			Log("warning", "input actions " + path + ": " + (blob ? error : std::string("not readable")));
			continue;
		}
		m_actions.AddAsset(asset);
	}
	// User の Rebind は通常起動のときだけ読み書きする (--hidden の検証を決定的に保つ)。
	if(!m_hidden){
		const std::string projectName = m_manifest.name.empty() ? std::string("Default") : m_manifest.name;
		m_userBindingsPath = os.Files().UserDataDirectory() / FromUtf8(projectName) / "InputBindings.yaml";
		std::vector<input::BindingOverride> overrides;
		std::string error;
		if(input::LoadBindingOverridesFile(m_userBindingsPath, overrides, &error)) m_actions.SetBindingOverrides(overrides);
		m_savedOverrideRevision = m_actions.OverrideRevision();
	}
	Log("info", "input actions: " + std::to_string(m_inputAssetPaths.size()) + " asset(s), maps=" + std::to_string(m_actions.MapNames().size()));
}

bool PlayerSession::RunFrame(){
	platform::IPlatform& os = *m_platform->platform;
	PlayerRenderer& renderer = *m_graphics->renderer;
	const auto& launch = m_options.launch;
	if(m_window->ShouldClose()) return false;
	os.PumpEvents();
	m_actions.Update(input::DeviceSnapshot::FromPlatform(os.Input()));
	if(!m_hidden && m_actions.WasPressed("Player/Quit")) m_window->RequestClose();
	if(!m_userBindingsPath.empty() && m_actions.OverrideRevision() != m_savedOverrideRevision){
		m_savedOverrideRevision = m_actions.OverrideRevision();
		std::string error;
		if(!input::SaveBindingOverridesFile(m_userBindingsPath, m_actions.BindingOverrides(), &error))
			Log("warning", "input bindings save failed: " + error);
	}
	++m_frameNumber;

	// Editor の --play と同じく 1 Frame = 1/60 秒で進める (Capture を Frame 番号で揃えるため)。
	if(m_graphics->effects) m_graphics->effects->Update(1.0f / 60.0f);
	if(m_audio.SourceCount()) m_audio.Update(os.Audio(), m_listener, 1.0f / 60.0f);
	const double renderStart = m_startupInteractive ? 0.0 : diagnostics::startup::NowMs();
	renderer.Render(m_frame, !m_hidden, m_options.verticalSync);
	if(!m_startupInteractive){
		diagnostics::startup::Record("frame1.render", renderStart, diagnostics::startup::NowMs());
		OnStartupInteractive();
	}

	if(!m_captured && !m_capturePending && m_frameNumber >= launch.captureFrame){
		renderer.BeginCapture();
		m_capturePending = true;
		Log("info", "capture requested at frame " + std::to_string(m_frameNumber));
	}
	if(m_capturePending){
		ImageData image;
		bool ok = false;
		if(renderer.PollCapture(image, ok)){
			m_capturePending = false;
			if(!ok) throw std::runtime_error("capture readback failed");
			const auto png = EncodePngRgb(image.rgba, image.width, image.height);
			if(!os.Files().WriteFile(launch.capturePath, png)) throw std::runtime_error("capture write failed: " + Utf8(launch.capturePath));
			Log("info", "capture frame " + std::to_string(m_frameNumber) + " " + std::to_string(image.width) + "x" +
				std::to_string(image.height) + " -> " + Utf8(launch.capturePath));
			m_captured = true;
#if defined(__EMSCRIPTEN__)
			NotifyCapture(Utf8(launch.capturePath));
#endif
		}
	}

	const double elapsed = os.Clock().NowSeconds() - m_start;
	const bool frameLimit = launch.quitAfterFrames != 0 && m_frameNumber >= launch.quitAfterFrames;
	const bool timeLimit = launch.quitAfterSeconds > 0.0 && elapsed >= launch.quitAfterSeconds;
#if defined(__EMSCRIPTEN__)
	// Web は Capture 後も描画を続ける (Page を閉じるまで動かし、検証側は Present された Canvas も撮る)。
	const bool diagnosticsDone = false;
#else
	const bool diagnosticsDone = (!launch.capturePath.empty() || !launch.startupReportPath.empty()) && m_captured && m_startupReportDone;
#endif
	if(frameLimit || timeLimit || diagnosticsDone){
		Log("info", "quit condition reached at frame " + std::to_string(m_frameNumber));
		m_window->RequestClose();
	}
#if !defined(__EMSCRIPTEN__)
	// --hidden は Present で待たないので約 60fps に制限する (Engine と同じ)。Web は requestAnimationFrame が刻む。
	if(m_hidden){
		m_nextFrame += 1.0 / 60.0;
		const double wait = m_nextFrame - os.Clock().NowSeconds();
		if(wait > 0) os.Clock().SleepSeconds(wait);
		else m_nextFrame = os.Clock().NowSeconds();
	}
#endif
	return true;
}

// Player の Scene は同期読み込みなので、最初の Frame を描いた時点を "interactive" とする。
// --hidden は Swapchain が無く、Offscreen への描画を Submit した時点になる。
void PlayerSession::OnStartupInteractive(){
	m_startupInteractive = true;
	diagnostics::startup::Mark("firstFrame");
	diagnostics::startup::SetValue("interactiveFrame", static_cast<double>(m_frameNumber));
	diagnostics::startup::Mark("interactive");
	diagnostics::startup::Freeze();
	Log("info", diagnostics::startup::SummaryLine());
	const std::filesystem::path& reportPath = m_options.launch.startupReportPath;
	if(reportPath.empty()) return;
	std::string error;
	if(diagnostics::startup::WriteReport(reportPath, &error)) Log("info", "startup report -> " + Utf8(reportPath));
	else Log("error", "startup report FAILED: " + error + " " + Utf8(reportPath));
	m_startupReportDone = true;
}

bool PlayerSession::Step(){
	try {
		if(m_stage == Stage::WaitDevice){
			const double deviceStart = diagnostics::startup::NowMs();
			if(!TryCreateDevice()) return true;
			// Web は Device 要求が非同期なので、最後の (成功した) 呼び出しだけを区間にする。
			diagnostics::startup::Record("player.device", deviceStart, diagnostics::startup::NowMs());
			diagnostics::startup::Mark("deviceCreated");
			SetupScene();
			diagnostics::startup::Mark("sceneLoaded");
			m_stage = Stage::Running;
		}
		if(m_stage != Stage::Running) return false;
		return RunFrame();
	} catch(const std::exception& exception){
		Log("error", exception.what());
		m_exitCode = -1;
		return false;
	}
}

int PlayerSession::Finish(){
	if(m_finished) return m_exitCode;
	m_finished = true;
	if(m_stage == Stage::Running && m_graphics && m_graphics->renderer){
		const RendererStats& stats = m_graphics->renderer->Stats();
		Log("info", "frames=" + std::to_string(stats.frames) + " draws=" + std::to_string(stats.draws) +
			" shadowDraws=" + std::to_string(stats.shadowDraws) + " graphPasses=" + std::to_string(stats.graphPasses) +
			" culledPasses=" + std::to_string(stats.culledPasses));
		if(m_exitCode == 0 && !m_captured){ Log("error", "capture frame was not reached"); m_exitCode = 1; }
	}
	if(m_context) m_context->Shutdown();
	return m_exitCode;
}

} // namespace

int RunPlayer(int argc, char** argv){
#if defined(__EMSCRIPTEN__)
	// Browser: main は Main Loop を登録してすぐ戻る (EXIT_RUNTIME=0)。Session は Page が生きている間残す。
	static std::unique_ptr<PlayerSession> session;
	session = std::make_unique<PlayerSession>();
	if(!session->Start(argc, argv)){
		const int code = session->Finish();
		NotifyExit(code);
		return code;
	}
	emscripten_set_main_loop_arg([](void* user){
		auto* running = static_cast<PlayerSession*>(user);
		if(running->Step()) return;
		emscripten_cancel_main_loop();
		NotifyExit(running->Finish());
	}, session.get(), 0, false);
	return 0;
#else
	PlayerSession session;
	if(session.Start(argc, argv)) while(session.Step()){}
	return session.Finish();
#endif
}

} // namespace player
