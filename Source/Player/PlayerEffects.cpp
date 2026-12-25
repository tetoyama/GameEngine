// =======================================================================
//
// PlayerEffects.cpp
//
// =======================================================================
#include "Player/PlayerEffects.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>

#include "Assets/AssetFileSystem.h"
#include "Service/Graphics/RHI/RHIInterfaces.h"
#include "Service/Graphics/renderEffectSystem.h"

namespace player {
namespace {

std::string Utf8FromUtf16(const char16_t* text){
	std::string result;
	for(const char16_t* p = text; p && *p; ++p){
		uint32_t code = *p;
		if(code >= 0xD800 && code <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF){
			code = 0x10000 + ((code - 0xD800) << 10) + (static_cast<uint32_t>(p[1]) - 0xDC00);
			++p;
		}
		if(code < 0x80) result += static_cast<char>(code);
		else if(code < 0x800){ result += static_cast<char>(0xC0 | (code >> 6)); result += static_cast<char>(0x80 | (code & 0x3F)); }
		else if(code < 0x10000){
			result += static_cast<char>(0xE0 | (code >> 12)); result += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
			result += static_cast<char>(0x80 | (code & 0x3F));
		} else{
			result += static_cast<char>(0xF0 | (code >> 18)); result += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
			result += static_cast<char>(0x80 | ((code >> 6) & 0x3F)); result += static_cast<char>(0x80 | (code & 0x3F));
		}
	}
	return result;
}

std::u16string Utf16FromUtf8(const std::string& text){
	std::u16string result;
	for(size_t i = 0; i < text.size();){
		const unsigned char c = static_cast<unsigned char>(text[i]);
		uint32_t code = c;
		size_t length = 1;
		if(c >= 0xF0 && i + 3 < text.size() + 0){ code = c & 0x07; length = 4; }
		else if(c >= 0xE0){ code = c & 0x0F; length = 3; }
		else if(c >= 0xC0){ code = c & 0x1F; length = 2; }
		if(i + length > text.size()) break;
		for(size_t k = 1; k < length; ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
		if(code >= 0x10000){
			code -= 0x10000;
			result += static_cast<char16_t>(0xD800 + (code >> 10));
			result += static_cast<char16_t>(0xDC00 + (code & 0x3FF));
		} else{
			result += static_cast<char16_t>(code);
		}
		i += length;
	}
	return result;
}

// Effekseer は Effect の Directory + 相対パスで Texture / Model を開く ("Asset/Effect/../Texture/a.png" 等)。
std::string NormalizePath(std::string path){
	std::replace(path.begin(), path.end(), '\\', '/');
	std::vector<std::string> parts;
	size_t begin = 0;
	while(begin <= path.size()){
		const size_t end = path.find('/', begin);
		const std::string part = path.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
		if(part == ".."){ if(!parts.empty() && parts.back() != "..") parts.pop_back(); else parts.push_back(part); }
		else if(!part.empty() && part != ".") parts.push_back(part);
		if(end == std::string::npos) break;
		begin = end + 1;
	}
	std::string result;
	for(const std::string& part : parts){
		if(!result.empty()) result += '/';
		result += part;
	}
	return result;
}

class MemoryFileReader final : public Effekseer::FileReader {
public:
	explicit MemoryFileReader(std::vector<uint8_t> data) : m_data(std::move(data)){}
	size_t Read(void* buffer, size_t size) override {
		const size_t count = (std::min)(size, m_data.size() - m_position);
		if(count) std::memcpy(buffer, m_data.data() + m_position, count);
		m_position += count;
		return count;
	}
	void Seek(int position) override { m_position = (std::min)(static_cast<size_t>((std::max)(position, 0)), m_data.size()); }
	int GetPosition() const override { return static_cast<int>(m_position); }
	size_t GetLength() const override { return m_data.size(); }

private:
	std::vector<uint8_t> m_data;
	size_t m_position = 0;
};

// Asset Access Layer（Project Directory / .gepak）を Effekseer の FileInterface として見せる。
class AssetFileInterface final : public Effekseer::FileInterface {
public:
	AssetFileInterface(const assets::AssetFileSystem& files, PlayerEffects::LogFunction log) : m_files(files), m_log(std::move(log)){}

	Effekseer::FileReaderRef OpenRead(const char16_t* path) override {
		auto reader = TryOpenRead(path);
		if(reader == nullptr && m_log) m_log("warning", "effect asset not found: " + NormalizePath(Utf8FromUtf16(path)));
		return reader;
	}
	Effekseer::FileReaderRef TryOpenRead(const char16_t* path) override {
		const std::string utf8 = NormalizePath(Utf8FromUtf16(path));
		auto blob = m_files.Read(utf8);
		if(!blob) return nullptr;
		const auto bytes = blob->Bytes();
		std::vector<uint8_t> data(bytes.size());
		if(!bytes.empty()) std::memcpy(data.data(), bytes.data(), bytes.size());
		return Effekseer::MakeRefPtr<MemoryFileReader>(std::move(data));
	}
	Effekseer::FileWriterRef OpenWrite(const char16_t*) override { return nullptr; }

private:
	const assets::AssetFileSystem& m_files;
	PlayerEffects::LogFunction m_log;
};

// RenderEffectSystem::BuiltinShaderSet の並び（EffekseerEditorBackend.cpp と同じ組）。
struct BuiltinNames { const char* spriteVS; const char* modelVS; const char* pixel; uint32_t pixelTextures; };
constexpr BuiltinNames kBuiltinShaders[] = {
	{"sprite_unlit_vs", "model_unlit_vs", "model_unlit_ps", 2},
	{"sprite_lit_vs", "model_lit_vs", "model_lit_ps", 3},
	{"sprite_distortion_vs", "model_distortion_vs", "model_distortion_ps", 3},
	{"ad_sprite_unlit_vs", "ad_model_unlit_vs", "ad_model_unlit_ps", 7},
	{"ad_sprite_lit_vs", "ad_model_lit_vs", "ad_model_lit_ps", 8},
	{"ad_sprite_distortion_vs", "ad_model_distortion_vs", "ad_model_distortion_ps", 8},
};

EffekseerMatrix ToEffekseer(const Matrix& matrix){
	EffekseerMatrix result;
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) result.m[r][c] = matrix.at(r, c);
	return result;
}

Effekseer::Matrix43 BaseMatrix(const Matrix& world){
	Effekseer::Matrix43 result;
	for(int r = 0; r < 4; ++r) for(int c = 0; c < 3; ++c) result.Value[r][c] = world.at(r, c);
	return result;
}

} // namespace

struct PlayerEffects::Impl {
	struct Instance {
		SceneEffect desc;
		Effekseer::EffectRef effect;
		Effekseer::Handle handle = -1;
		bool playing = false;
		float time = 0.0f;
	};

	RHI::IRHIDevice& device;
	ShaderSource shaders;
	LogFunction log;
	RenderEffectSystem system;
	std::vector<Instance> instances;
	std::vector<EffekseerInstanceInfo> published;

	Impl(RHI::IRHIDevice& d, ShaderSource s, LogFunction l) : device(d), shaders(std::move(s)), log(std::move(l)) {}

	bool LoadShaders(RHI::IRHIDevice& rhi, EffekseerRendererRHI::BuiltinShaderSet& set){
		std::string extension, entry = "main";
		RHI::ShaderDesc::CodeFormat format = RHI::ShaderDesc::CodeFormat::BackendNative;
		switch(rhi.GetBackendType()){
		case RHI::BackendType::Direct3D12: extension = ".dxil"; format = RHI::ShaderDesc::CodeFormat::DXIL; break;
		case RHI::BackendType::Vulkan: extension = ".spv"; format = RHI::ShaderDesc::CodeFormat::SPIRV; break;
		case RHI::BackendType::Metal: extension = ".msl"; format = RHI::ShaderDesc::CodeFormat::MetalSource; entry = "main0"; break;
		case RHI::BackendType::WebGPU: extension = ".wgsl"; format = RHI::ShaderDesc::CodeFormat::WGSL; break;
		default: return false;
		}
		auto read = [&](const char* name, std::vector<std::byte>& out){
			auto bytes = shaders(std::string("Effekseer_") + name + extension);
			if(!bytes){
				log("error", std::string("missing Effekseer shader: Effekseer_") + name + extension);
				return false;
			}
			out = std::move(*bytes);
			if(format == RHI::ShaderDesc::CodeFormat::MetalSource) out.push_back(std::byte{0});
			return true;
		};
		for(size_t i = 0; i < std::size(kBuiltinShaders); ++i){
			const BuiltinNames& names = kBuiltinShaders[i];
			for(auto* code : {&set.standard[i], &set.model[i]}){
				code->codeFormat = format;
				code->entryPoint = entry;
				code->pixelTextures = names.pixelTextures;
			}
			if(!read(names.spriteVS, set.standard[i].vertex) || !read(names.pixel, set.standard[i].pixel) ||
				!read(names.modelVS, set.model[i].vertex)) return false;
			set.model[i].pixel = set.standard[i].pixel;
		}
		return true;
	}

	void Play(Instance& instance){
		const Effekseer::ManagerRef& manager = system.manager;
		instance.handle = manager->Play(instance.effect, 0.0f, 0.0f, 0.0f);
		manager->SetSpeed(instance.handle, instance.desc.timeScale);
		instance.time = 0.0f;
		instance.playing = true;
	}

	void Stop(Instance& instance){
		if(instance.playing && system.manager->Exists(instance.handle)) system.manager->StopEffect(instance.handle);
		instance.handle = -1;
		instance.playing = false;
		instance.time = 0.0f;
	}

	// EffectComponent::Tick と同じ。
	void Tick(Instance& instance, float deltaSeconds, bool simulate){
		const Effekseer::ManagerRef& manager = system.manager;
		if(!instance.playing){
			if(instance.time > 0.0f && (instance.desc.maxPlayTime <= 0.0f || instance.time < instance.desc.maxPlayTime)){
				instance.desc.maxPlayTime = instance.time;
			}
			if(instance.desc.loop) Play(instance);
			return;
		}
		if(!manager->Exists(instance.handle)){
			instance.playing = false;
			return;
		}
		if(!simulate) return;
		manager->UpdateHandle(instance.handle, deltaSeconds * 60.0f);
		manager->SetSpeed(instance.handle, instance.desc.timeScale);
		instance.time += deltaSeconds * instance.desc.timeScale;
		if(instance.desc.maxPlayTime > 0.0f && instance.time >= instance.desc.maxPlayTime) Stop(instance);
	}
};

PlayerEffects::PlayerEffects(RHI::IRHIDevice& device, const assets::AssetFileSystem& files, ShaderSource shaders, LogFunction log)
	: m_impl(std::make_unique<Impl>(device, std::move(shaders), std::move(log))){
	Impl& impl = *m_impl;
	Effekseer::SetLogger([log = impl.log](Effekseer::LogType type, const std::string& message){
		log(type == Effekseer::LogType::Error ? "error" : type == Effekseer::LogType::Warning ? "warning" : "info", message);
	});
	// Player は Main Thread で 1 Frame に 1 回更新する (Web は Worker Thread を使えない)。DX11 Fallback は無い。
	EffekseerLaunchOptions options = RenderEffectSystem::LaunchOptions();
	options.updateOnWorkerThread = false;
	options.dx11Renderer = false;
	RenderEffectSystem::SetLaunchOptions(options);
	EffekseerSystemDesc desc;
	desc.device = [&device]{ return &device; };
	desc.loadShaders = [&impl](RHI::IRHIDevice& rhi, EffekseerRendererRHI::BuiltinShaderSet& set){ return impl.LoadShaders(rhi, set); };
	desc.fileInterface = Effekseer::MakeRefPtr<AssetFileInterface>(files, impl.log);
	desc.log = [log = impl.log](const std::string& message){ log("info", message); };
	if(!impl.system.Initialize(std::move(desc))) throw std::runtime_error("Effekseer initialization failed");
	if(!impl.system.EnsureRenderer()) throw std::runtime_error("Effekseer renderer creation failed");
}

PlayerEffects::~PlayerEffects(){
	m_impl->instances.clear();
	m_impl->system.Shutdown();
	Effekseer::SetLogger(nullptr);
}

size_t PlayerEffects::Load(const std::vector<SceneEffect>& effects){
	Impl& impl = *m_impl;
	std::lock_guard<std::recursive_mutex> lock(impl.system.Mutex());
	std::map<std::string, Effekseer::EffectRef> loaded;
	for(const SceneEffect& desc : effects){
		const std::string path = NormalizePath(desc.filePath);
		auto found = loaded.find(path);
		if(found == loaded.end()){
			const std::u16string widePath = Utf16FromUtf8(path);
			Effekseer::EffectRef effect = Effekseer::Effect::Create(impl.system.manager, widePath.c_str());
			if(effect == nullptr){
				impl.log("warning", "effect load failed: " + path);
			} else if(effect->GetMaterialCount() > 0){
				// Custom Material (.efkmat) は Runtime Shader 生成が必要で Portable 経路では未対応 (ISSUE-040)。
				impl.log("warning", "effect uses custom materials (.efkmat), skipped on the portable player: " + path);
				effect = nullptr;
			} else{
				impl.log("info", "effect " + path + " textures=" + std::to_string(effect->GetColorImageCount()) +
					" models=" + std::to_string(effect->GetModelCount()));
			}
			found = loaded.emplace(path, effect).first;
		}
		if(found->second == nullptr) continue;
		Impl::Instance instance;
		instance.desc = desc;
		instance.effect = found->second;
		impl.instances.push_back(std::move(instance));
	}
	for(Impl::Instance& instance : impl.instances){
		if(instance.desc.playOnStart) impl.Play(instance);
	}
	return impl.instances.size();
}

void PlayerEffects::Update(float deltaSeconds){
	Impl& impl = *m_impl;
	if(impl.instances.empty()) return;
	std::lock_guard<std::recursive_mutex> lock(impl.system.Mutex());
	const Effekseer::ManagerRef& manager = impl.system.manager;
	manager->BeginUpdate();
	for(Impl::Instance& instance : impl.instances){
		const SceneEffect& desc = instance.desc;
		const EffekseerFloat3 center{desc.position.x, desc.position.y, desc.position.z};
		const float radius = desc.cullRadius > 0.0f ? desc.cullRadius * desc.maxScale : 0.0f;
		// 位置は更新の前に置く（同じFrameの更新で反映される）。発生元だけを動かし、出た粒はその場に残す。
		if(instance.playing && manager->Exists(instance.handle)) manager->SetMatrix(instance.handle, BaseMatrix(desc.world));
		const bool visible = !desc.pauseWhenOffscreen || impl.system.IsVisible(center, radius);
		impl.Tick(instance, deltaSeconds, visible);
		if(instance.playing && manager->Exists(instance.handle)){
			impl.published.push_back({instance.handle, instance.effect.Get(), center, radius});
		}
	}
	manager->EndUpdate();
	impl.system.PublishInstances(impl.published);
}

bool PlayerEffects::Record(const FrameView& view, uint32_t width, uint32_t height,
	RHI::TextureViewHandle depthCopy, RHI::TextureViewHandle backgroundCopy){
	Impl& impl = *m_impl;
	if(!impl.system.HasInstances()) return false;
	EffekseerViewDraw draw;
	draw.view = ToEffekseer(view.view);
	draw.projection = ToEffekseer(view.projection);
	draw.cameraPosition = {view.cameraPosition.x, view.cameraPosition.y, view.cameraPosition.z};
	draw.width = width;
	draw.height = height;
	draw.depthView = depthCopy;
	draw.backgroundView = backgroundCopy;
	impl.system.RecordView(draw);
	return impl.system.HasRecordedDraws();
}

void PlayerEffects::SubmitUploads(RHI::IRHICommandList& list){ m_impl->system.SubmitUploads(list); }
void PlayerEffects::SubmitDraws(RHI::IRHICommandList& list){ m_impl->system.SubmitDraws(list); }

} // namespace player
