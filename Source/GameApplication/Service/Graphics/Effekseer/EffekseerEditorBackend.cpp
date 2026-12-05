// =======================================================================
// EffekseerEditorBackend.cpp
// =======================================================================
#include "EffekseerEditorBackend.h"

#include "Service/Graphics/graphicsContext.h"
#include "Project/ProjectPaths.h"

#include <EffekseerRendererDX11.h>
#include <EffekseerRendererDX11/GraphicsDevice.h>

#include <windows.h>

#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

// 起動引数 `<name> <value>` の値（無ければ空）。ProjectLaunchOptions を増やさずに済むよう、ここで直接読む。
std::wstring LaunchArgument(const wchar_t* name){
	const std::wstring commandLine = GetCommandLineW();
	const size_t at = commandLine.find(name);
	if(at == std::wstring::npos) return {};
	size_t begin = at + wcslen(name);
	while(begin < commandLine.size() && commandLine[begin] == L' ') ++begin;
	size_t end = begin;
	while(end < commandLine.size() && commandLine[end] != L' ') ++end;
	std::wstring value = commandLine.substr(begin, end - begin);
	for(wchar_t& c : value) c = static_cast<wchar_t>(std::towlower(c));
	return value;
}

void Report(const std::string& message){
	OutputDebugStringA((message + "\n").c_str());
	if(!project::IsInteractiveLaunch()) fprintf(stderr, "[log] %s\n", message.c_str());
}

bool LoadShaderBytecode(const char* name, std::vector<std::byte>& out){
	const std::filesystem::path path = project::ResolveEnginePath(std::string("Asset/Shader/Effekseer/") + name + ".cso");
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if(!file) return false;
	const std::streamsize size = file.tellg();
	file.seekg(0, std::ios::beg);
	out.resize(static_cast<size_t>(size));
	return size > 0 && file.read(reinterpret_cast<char*>(out.data()), size).good();
}

// Engine Shader Pipeline（GameEngine.vcxproj の FxCompile、出力 Asset/Shader/Effekseer/）で作った組み込みShader。
bool LoadBuiltinShaders(EffekseerRendererRHI::BuiltinShaderSet& set){
	struct Names { const char* spriteVS; const char* modelVS; const char* pixel; };
	static constexpr Names kNames[] = {
		{"sprite_unlit_vs", "model_unlit_vs", "model_unlit_ps"},
		{"sprite_lit_vs", "model_lit_vs", "model_lit_ps"},
		{"sprite_distortion_vs", "model_distortion_vs", "model_distortion_ps"},
		{"ad_sprite_unlit_vs", "ad_model_unlit_vs", "ad_model_unlit_ps"},
		{"ad_sprite_lit_vs", "ad_model_lit_vs", "ad_model_lit_ps"},
		{"ad_sprite_distortion_vs", "ad_model_distortion_vs", "ad_model_distortion_ps"},
	};
	for(size_t i = 0; i < std::size(kNames); ++i){
		if(!LoadShaderBytecode(kNames[i].spriteVS, set.standard[i].vertex) ||
			!LoadShaderBytecode(kNames[i].pixel, set.standard[i].pixel) ||
			!LoadShaderBytecode(kNames[i].modelVS, set.model[i].vertex) ||
			!LoadShaderBytecode(kNames[i].pixel, set.model[i].pixel)){
			return false;
		}
	}
	return true;
}

// --effekseer-renderer dx11: 従来の EffekseerRendererDX11（自分で D3D11 状態を退避・復元する）。
class DX11FallbackRenderer final : public EffekseerFallbackRenderer {
public:
	explicit DX11FallbackRenderer(GraphicsContext* graphics) : m_graphics(graphics){}

	EffekseerRenderer::RendererRef Create(int32_t squareMaxCount) override {
		auto graphicsDevice = ::EffekseerRendererDX11::CreateGraphicsDevice(m_graphics->GetDevice(), m_graphics->GetDeviceContext());
		return EffekseerRendererDX11::Renderer::Create(graphicsDevice, squareMaxCount);
	}

	void BeginView(EffekseerRenderer::Renderer& renderer, const EffekseerViewDraw& draw,
		const EffekseerRenderer::DepthReconstructionParameter& depth) override {
		auto* background = static_cast<ID3D11ShaderResourceView*>(draw.nativeBackground);
		auto* depthSrv = static_cast<ID3D11ShaderResourceView*>(draw.nativeDepth);
		if(background){
			Wrap(renderer, m_background, background);
			renderer.SetBackground(m_background);
		} else{
			renderer.SetBackground(nullptr);
		}
		if(depthSrv){
			Wrap(renderer, m_depth, depthSrv);
			renderer.SetDepth(m_depth, depth);
		} else{
			renderer.SetDepth(nullptr, depth);
		}
	}

	void EndView(EffekseerRenderer::Renderer& renderer, const EffekseerRenderer::DepthReconstructionParameter& depth) override {
		renderer.SetBackground(nullptr);
		renderer.SetDepth(nullptr, depth);
	}

	void Release() override {
		m_depth = nullptr;
		m_background = nullptr;
	}

private:
	static void Wrap(EffekseerRenderer::Renderer& renderer, Effekseer::Backend::TextureRef& texture, ID3D11ShaderResourceView* srv){
		if(texture == nullptr){
			texture = EffekseerRendererDX11::CreateTexture(renderer.GetGraphicsDevice(), srv, nullptr, nullptr);
		} else{
			static_cast<EffekseerRendererDX11::Backend::Texture*>(texture.Get())->Init(srv, nullptr, nullptr);
		}
	}

	GraphicsContext* m_graphics = nullptr;
	Effekseer::Backend::TextureRef m_depth;
	Effekseer::Backend::TextureRef m_background;
};

} // namespace

void ApplyEditorEffekseerLaunchOptions(){
	EffekseerLaunchOptions options;
	options.updateOnWorkerThread = LaunchArgument(L"--effekseer-update") != L"main";
	options.culling = LaunchArgument(L"--effekseer-cull") != L"off";
	options.batching = LaunchArgument(L"--effekseer-batch") != L"off";
	options.dx11Renderer = LaunchArgument(L"--effekseer-renderer") == L"dx11";
	RenderEffectSystem::SetLaunchOptions(options);
}

EffekseerSystemDesc MakeEditorEffekseerDesc(GraphicsContext* graphics){
	EffekseerSystemDesc desc;
	desc.device = [graphics]() -> RHI::IRHIDevice* {
		RHI::RenderHardwareInterfaceService* service = graphics ? graphics->GetRHIService() : nullptr;
		return service ? service->GetDevice() : nullptr;
	};
	desc.loadShaders = [](RHI::IRHIDevice&, EffekseerRendererRHI::BuiltinShaderSet& shaders){
		if(LoadBuiltinShaders(shaders)) return true;
		Report("Effekseer: Asset/Shader/Effekseer/*.cso is missing");
		return false;
	};
	desc.log = Report;
	if(graphics) desc.fallback = std::make_unique<DX11FallbackRenderer>(graphics);
	return desc;
}
