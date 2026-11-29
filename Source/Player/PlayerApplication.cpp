// =======================================================================
//
// PlayerApplication.cpp
//
// =======================================================================
#include "Player/PlayerApplication.h"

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
#include "Module/ModuleRegistry.h"
#include "Project/ProjectManifest.h"
#include "Project/ProjectPaths.h"
#include "Graphics/RHI/RHIService.h"
#include "Platform/SDL3/SDLPlatform.h"
#include "Assets/AssetFileSystem.h"
#include "Player/PlayerAssetDecoders.h"
#include "Player/PlayerRenderer.h"
#include "Player/PlayerScene.h"
#include "Player/PlayerServices.h"
#include "Player/PngWriter.h"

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
#if defined(__APPLE__)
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
			else throw std::invalid_argument("unknown --backend " + name + " (d3d12 | vulkan | metal)");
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
	default: return "unknown";
	}
}

} // namespace

int RunPlayer(int argc, char** argv){
	const PlayerOptions options = ParseOptions(argc, argv);
	const bool hidden = options.launch.windowMode == project::WindowLaunchMode::Hidden;

	if(!options.catalogPath.empty()){
		std::string error;
		if(!module::ModuleRegistry::Builtin().WriteCatalog(options.catalogPath, &error)){
			Log("error", "--dump-module-catalog failed: " + error);
			return 1;
		}
		return 0;
	}

	// ---- Project / Pack -------------------------------------------------
	assets::AssetFileSystem files;
	project::ProjectManifest manifest;
	bool hasProject = false;
	if(!options.pack.empty()){
		std::string error;
		auto pack = assets::PackAssetSource::Open(options.pack, &error);
		if(!pack){ Log("error", error); return -1; }
		auto text = pack->Read(project::kManifestFileName);
		if(!text){ Log("error", "pack has no Project.geproject: " + Utf8(options.pack)); return -1; }
		auto parsed = project::ParseManifest(text->Text(), &error);
		if(!parsed){ Log("error", "Project.geproject in pack: " + error); return -1; }
		manifest = std::move(*parsed);
		hasProject = true;
		Log("info", "pack " + Utf8(options.pack) + " entries=" + std::to_string(pack->Reader().Entries().size()));
		if(options.listAssets) for(const auto& entry : pack->Reader().Entries()) Log("info", "  " + entry.path + " " + std::to_string(entry.size));
		files.Mount(std::move(pack));
		// Project Root は持たない (Engine の起動オプションだけ有効にする)。
		project::ProjectLaunchOptions launch = options.launch;
		launch.projectRoot.clear();
		project::Initialize(launch);
	} else {
		std::string error;
		if(!project::Initialize(options.launch, &error)){ Log("error", "project: " + error); return -1; }
		hasProject = project::HasProject();
		manifest = project::ActiveManifest();
		files.Mount(std::make_unique<assets::DirectoryAssetSource>(project::ProjectRoot()));
		if(project::EngineRoot() != project::ProjectRoot())
			files.Mount(std::make_unique<assets::DirectoryAssetSource>(project::EngineRoot()));
	}

	// ---- Engine Modules ---------------------------------------------------
	EngineContextBuilder builder;
	std::unique_ptr<EngineContext> context = builder.Build(manifest, hasProject);
	if(!context){ Log("error", "engine module configuration is invalid"); return -1; }
	const module::ModuleResolution& modules = module::BootResolution();
	for(const std::string& warning : modules.warnings) Log("warning", "EngineModule: " + warning);

	auto platformService = context->Get<PlatformService>();
	auto assetService = context->Get<AssetService>();
	auto rhi = context->Get<RHI::RenderHardwareInterfaceService>();
	auto graphics = context->Get<PlayerGraphicsService>();
	if(!platformService || !assetService || !rhi || !graphics){ Log("error", "required player services are missing"); return -1; }
	assetService->files = std::move(files);

	int exitCode = 0;
	try {
		// ---- Platform -------------------------------------------------------
		platform::SDLPlatformDesc platformDesc;
		platformDesc.enableAudio = modules.Contains("engine.audio.sdl3") && !hidden;
		std::string error;
		platformService->platform = platform::CreateSDLPlatform(platformDesc, &error);
		if(!platformService->platform) throw std::runtime_error("platform: " + error);
		platform::IPlatform& os = *platformService->platform;

		platform::WindowDesc windowDesc;
		windowDesc.title = "GameEngine Player - " + (manifest.name.empty() ? std::string("Untitled") : manifest.name);
		windowDesc.width = options.width;
		windowDesc.height = options.height;
		windowDesc.hidden = hidden;
		platform::IWindow* window = os.CreateMainWindow(windowDesc);
		if(!window) throw std::runtime_error("window creation failed");

		// ---- Graphics (RHI) ---------------------------------------------------
		if(!rhi->SelectBackend(options.backend)) throw std::runtime_error(std::string("RHI backend not supported: ") + BackendName(options.backend));
		RHI::DeviceCreateDesc deviceDesc;
		deviceDesc.enableDebugLayer = options.debugLayer;
		deviceDesc.swapChain.width = options.width;
		deviceDesc.swapChain.height = options.height;
		// --hidden では Swapchain を作らない (Offscreen だけで描画・Capture する)。
		if(!hidden) deviceDesc.nativeWindow = { window->Native().handle, nullptr, RHI::NativeWindowHandle::Kind::SDL };
		if(!rhi->AdoptDevice(rhi->GetBackend()->CreateDevice(deviceDesc))) throw std::runtime_error(std::string("RHI device creation failed: ") + BackendName(options.backend));
		RHI::IRHIDevice& device = *rhi->GetDevice();
		Log("info", std::string("RHI backend ") + BackendName(options.backend) + (hidden ? " (offscreen)" : ""));

		const std::filesystem::path shaderDirectory = os.Files().BaseDirectory() / "shaders";
		const assets::AssetFileSystem& assetFiles = assetService->files;
		graphics->renderer = std::make_unique<PlayerRenderer>(device, [&](const std::string& name) -> std::optional<std::vector<std::byte>> {
			// Pack に Engine Shader が入っていれば優先 (Web 配布用)、無ければ実行ファイル横の shaders/。
			if(auto blob = assetFiles.Read("Engine/Shader/Portable/" + name)){
				const auto bytes = blob->Bytes();
				return std::vector<std::byte>(bytes.begin(), bytes.end());
			}
			return os.Files().ReadFile(shaderDirectory / FromUtf8(name));
		});
		PlayerRenderer& renderer = *graphics->renderer;
		renderer.Resize(options.width, options.height);

		// ---- Scene ------------------------------------------------------------
		const std::string scenePath = !options.launch.startScene.empty() ? options.launch.startScene : manifest.startScene;
		if(scenePath.empty()) throw std::runtime_error("no start scene (manifest StartScene or --scene)");
		auto sceneText = assetFiles.Read(scenePath);
		if(!sceneText) throw std::runtime_error("scene not found: " + scenePath);
		auto scene = LoadPlayerScene(sceneText->Text(), &error);
		if(!scene) throw std::runtime_error("scene parse failed: " + scenePath + " (" + error + ")");
		Log("info", "scene " + scenePath + " entities=" + std::to_string(scene->entityCount) +
			" renderables=" + std::to_string(scene->objects.size()) + " from " + assetFiles.Where(scenePath));
		for(const auto& [type, count] : scene->unsupportedComponents)
			Log("info", "scene component not supported by the portable player: " + type + " x" + std::to_string(count));

		SceneResources resources(assetFiles, renderer);
		FrameView frame;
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

		SceneCamera camera = scene->camera.value_or(SceneCamera{});
		if(!scene->camera) Log("warning", "scene has no camera; using a default view");
		frame.cameraPosition = camera.position;
		frame.nearZ = camera.nearZ;
		frame.farZ = camera.farZ;
		frame.view = camera.lockToTarget
			? LookAtLH(camera.position, camera.target, { 0, 1, 0 })
			: LookAtLH(camera.position, camera.position + camera.forward, camera.up);
		frame.projection = PerspectiveFovLH(camera.fovY, float(options.width) / float(options.height), camera.nearZ, camera.farZ);

		// ---- Main loop ----------------------------------------------------------
		const auto& launch = options.launch;
		const double start = os.Clock().NowSeconds();
		double nextFrame = start;
		uint64_t frameNumber = 0;
		bool captured = launch.captureFrame == 0 || launch.capturePath.empty();
		while(!window->ShouldClose()){
			os.PumpEvents();
			if(!hidden && os.Input().WasKeyPressed(platform::Key::Escape)) window->RequestClose();
			++frameNumber;

			renderer.Render(frame, !hidden, options.verticalSync);

			if(!captured && frameNumber >= launch.captureFrame){
				ImageData image;
				if(!renderer.Capture(image)) throw std::runtime_error("capture readback failed");
				const auto png = EncodePngRgb(image.rgba, image.width, image.height);
				if(!os.Files().WriteFile(launch.capturePath, png)) throw std::runtime_error("capture write failed: " + Utf8(launch.capturePath));
				Log("info", "capture frame " + std::to_string(frameNumber) + " " + std::to_string(image.width) + "x" +
					std::to_string(image.height) + " -> " + Utf8(launch.capturePath));
				captured = true;
			}

			const double elapsed = os.Clock().NowSeconds() - start;
			const bool frameLimit = launch.quitAfterFrames != 0 && frameNumber >= launch.quitAfterFrames;
			const bool timeLimit = launch.quitAfterSeconds > 0.0 && elapsed >= launch.quitAfterSeconds;
			const bool diagnosticsDone = !launch.capturePath.empty() && captured;
			if(frameLimit || timeLimit || diagnosticsDone){
				Log("info", "quit condition reached at frame " + std::to_string(frameNumber));
				window->RequestClose();
			}
			// --hidden は Present で待たないので約 60fps に制限する (Engine と同じ)。
			if(hidden){
				nextFrame += 1.0 / 60.0;
				const double wait = nextFrame - os.Clock().NowSeconds();
				if(wait > 0) os.Clock().SleepSeconds(wait);
				else nextFrame = os.Clock().NowSeconds();
			}
		}
		const RendererStats& stats = renderer.Stats();
		Log("info", "frames=" + std::to_string(stats.frames) + " draws=" + std::to_string(stats.draws) +
			" shadowDraws=" + std::to_string(stats.shadowDraws) + " graphPasses=" + std::to_string(stats.graphPasses) +
			" culledPasses=" + std::to_string(stats.culledPasses));
		if(!captured){ Log("error", "capture frame was not reached"); exitCode = 1; }
	} catch(const std::exception& exception){
		Log("error", exception.what());
		exitCode = -1;
	}
	context->Shutdown();
	return exitCode;
}

} // namespace player
