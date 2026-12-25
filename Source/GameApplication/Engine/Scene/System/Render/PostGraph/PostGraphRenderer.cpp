// =======================================================================
//
// PostGraphRenderer.cpp
//
// =======================================================================
#include "PostGraphRenderer.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>

#include "Graphics/graphicsContext.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/textureData.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/resourceService.h"
#include "Scene/Component/CameraComponent.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "sceneManager.h"

using namespace postgraph;

namespace {

constexpr uint32_t PreviewWidth = 256;
constexpr uint32_t PreviewHeight = 144;

RHI::FrameResourceDesc Color(uint32_t width, uint32_t height, RHI::Format format = RHI::Format::RGBA16_Float){
	return RHI::FrameResourceDesc::Texture(width, height, format);
}

std::shared_ptr<PostEffectShader> LoadFullscreen(ResourceService& resources, const char* pixelShader){
	auto vs = resources.Load<VertexShaderData>("Asset\\Shader\\PostEffectVS.cso");
	auto ps = resources.Load<PixelShaderData>(std::string("Asset\\Shader\\") + pixelShader);
	if(!vs || !ps || !vs->m_VertexShader || !ps->m_PixelShader) return nullptr;
	auto shader = std::make_shared<PostEffectShader>();
	shader->m_VS = vs->m_VertexShader;
	shader->m_PS = ps->m_PixelShader;
	shader->m_InputLayout = vs->m_VertexLayout;
	return shader;
}

void Unbind(ID3D11DeviceContext* dc, UINT count){
	ID3D11ShaderResourceView* nulls[8] = {};
	dc->PSSetShaderResources(0, (std::min)(count, 8u), nulls);
}

} // namespace

struct PostGraphRenderer::Frame {
	Plan plan;
	std::vector<FrameResourceHandle> results;   // Step ごと
	std::vector<std::pair<uint32_t, uint32_t>> sizes;
	std::vector<NodeAssets> assets;
	FrameResourceHandle screen;
	FrameResourceHandle gbuffer[7];
	FrameResourceHandle velocity;
	uint32_t width = 1;
	uint32_t height = 1;
	uint64_t index = 0;
	float time = 0.0f;
	bool linear = true;
	GpuPassTimingScope timing = GpuPassTimingScope::PlayerPostEffect;
	std::string prefix;

	FrameResourceHandle Resolve(const Texture& texture) const {
		if(texture.kind == Texture::Kind::GBuffer) return gbuffer[texture.index];
		return texture.kind == Texture::Kind::Screen ? screen
			: texture.kind == Texture::Kind::Step ? results[texture.index] : FrameResourceHandle{};
	}
	std::pair<uint32_t, uint32_t> Size(const Texture& texture) const {
		return texture.kind == Texture::Kind::Step ? sizes[texture.index] : std::pair{width, height};
	}
	void Read(RenderFramePassBuilder& builder, unsigned needs) const {
		for(std::size_t index = 0; index < std::size(gbuffer); ++index) if((needs & (1u << index)) != 0u) builder.ReadTexture(gbuffer[index]);
	}
	void Bind(RenderFramePassContext& pass, unsigned needs, bool bind) const {
		for(std::size_t index = 0; index < std::size(gbuffer); ++index){
			if((needs & (1u << index)) == 0u) continue;
			ID3D11ShaderResourceView* srv = bind ? pass.SRV(gbuffer[index]) : nullptr;
			pass.Context()->PSSetShaderResources(PostEffectGBufferSlot_Start + static_cast<UINT>(index), 1, &srv);
		}
	}
};

// cbuffer の並びに詰める。変えていない変数は Shader の初期値。
static std::vector<std::byte> PackVariables(const PixelShaderInterface& shader, const std::map<std::string, std::vector<float>>& values){
	std::vector<std::byte> bytes(PixelShaderInterface::kVariableBytes);
	for(const PixelShaderInterface::Variable& variable : shader.variables){
		const auto found = values.find(variable.name);
		for(int component = 0; component < variable.components; ++component){
			const float value = found != values.end() && component < static_cast<int>(found->second.size())
				? found->second[component] : variable.value[component];
			std::byte* target = bytes.data() + variable.offset + 4 * component;
			if(variable.type == PixelShaderInterface::Type::Float) std::memcpy(target, &value, 4);
			else if(variable.type == PixelShaderInterface::Type::Uint){
				const std::uint32_t integer = static_cast<std::uint32_t>((std::max)(value, 0.0f));
				std::memcpy(target, &integer, 4);
			}
			else{
				const std::int32_t integer = static_cast<std::int32_t>(value);
				std::memcpy(target, &integer, 4);
			}
		}
	}
	return bytes;
}

PostGraphRenderer& PostGraphRenderer::Instance(){
	static PostGraphRenderer instance;
	return instance;
}

void PostGraphRenderer::Release(){
	*this = PostGraphRenderer{};
}

bool PostGraphRenderer::EnsureResources(SceneManagerContext& context){
	if(m_ready) return true;
	if(m_failed || !context.graphics || !context.resource) return false;
	ID3D11Device* device = context.graphics->GetDevice();
	if(!device) return false;
	m_failed = true;   // 毎 Frame 作り直さない

	const auto makeBuffer = [&](UINT size, Microsoft::WRL::ComPtr<ID3D11Buffer>& target){
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = size;
		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		return SUCCEEDED(device->CreateBuffer(&desc, nullptr, target.ReleaseAndGetAddressOf()));
	};
	if(!makeBuffer(sizeof(CbPostGraph), m_constants) || !makeBuffer(sizeof(CbSceneLook), m_lookConstants) ) return false;
	for(auto& buffer : m_variables) if(!makeBuffer(static_cast<UINT>(PixelShaderInterface::kVariableBytes), buffer)) return false;

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	if(FAILED(device->CreateSamplerState(&sampler, m_clamp.ReleaseAndGetAddressOf()))) return false;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	if(FAILED(device->CreateSamplerState(&sampler, m_wrap.ReleaseAndGetAddressOf()))) return false;
	D3D11_DEPTH_STENCIL_DESC depth{};
	if(FAILED(device->CreateDepthStencilState(&depth, m_noDepth.ReleaseAndGetAddressOf()))) return false;

	static constexpr const char* kFiles[] = {"PostStackPS.cso", "PostFilterPS.cso", "BloomDownPS.cso", "BloomUpPS.cso", "AntiAliasPS.cso"};
	static_assert(std::size(kFiles) == static_cast<std::size_t>(Builtin::Count));
	for(std::size_t index = 0; index < std::size(kFiles); ++index){
		m_shaders[index] = LoadFullscreen(*context.resource, kFiles[index]);
		if(!m_shaders[index]) return false;
	}
	m_failed = false;
	return m_ready = true;
}

void PostGraphRenderer::Synchronize(SceneManagerContext& context, CameraComponent* mainCamera, bool active){
	m_camera = mainCamera;
	m_active = active && EnsureResources(context);
	if(m_active) m_library.Update(context.graphics->GetDevice(), context.debug);
	m_nodes.clear();
	m_assets.clear();
	m_names.clear();
	m_output = kScreen;
	if(!m_active || !mainCamera) return;

	CameraPostEffectNodes::EnsureInitialized(*mainCamera);
	auto input = CameraPostEffectNodes::MakeCompilerInput(*mainCamera);
	m_nodes = std::move(input.nodes);
	m_output = input.output;
	m_outputPin = input.outputPin;
	for(std::size_t index = 0; index < m_nodes.size(); ++index){
		const CameraPostEffect& effect = mainCamera->postEffects[index];
		NodeAssets assets;
		assets.param = effect.Param;
		assets.mips = static_cast<uint16_t>(std::clamp(effect.mipLevels, 1, 8));
		assets.image = effect.image;
		if(assets.image && !assets.image->pTexture) m_nodes[index].ready = false;
		if(effect.kind == PostNodeKind::Shader && m_nodes[index].ready){
			assets.shader = std::make_shared<PostEffectShader>();
			assets.shader->m_VS = effect.vs->m_VertexShader;
			assets.shader->m_PS = effect.ps->m_PixelShader;
			assets.shader->m_InputLayout = effect.vs->m_VertexLayout;
			m_nodes[index].ready = assets.shader->m_VS && assets.shader->m_PS;
			if(effect.ps->m_Interface && !effect.ps->m_Interface->variables.empty()) assets.variables = PackVariables(*effect.ps->m_Interface, effect.variables);
		}
		m_assets.push_back(std::move(assets));
		m_names.push_back("Post." + std::string(effect.kind == PostNodeKind::Shader ? effect.name : PostNodeInfo(effect.kind).name));
	}
}

bool PostGraphRenderer::WantsVelocity() const noexcept {
	return m_active && std::any_of(m_nodes.begin(), m_nodes.end(), [](const Node& node){
		return node.kind == PostNodeKind::MotionBlur && node.enabled && node.values[0] > 0.0f;
	});
}

void PostGraphRenderer::Upload(ID3D11DeviceContext* context, const CbPostGraph& constants) const {
	context->UpdateSubresource(m_constants.Get(), 0, nullptr, &constants, 0, 0);
	context->PSSetConstantBuffers(9, 1, m_constants.GetAddressOf());
}

void PostGraphRenderer::Upload(ID3D11DeviceContext* context, const CbSceneLook& constants) const {
	context->UpdateSubresource(m_lookConstants.Get(), 0, nullptr, &constants, 0, 0);
	context->PSSetConstantBuffers(SceneLookSlot_ConstantBuffer, 1, m_lookConstants.GetAddressOf());
}

void PostGraphRenderer::Begin(RenderFramePassContext& pass, FrameResourceHandle target, uint32_t width, uint32_t height) const {
	ID3D11DeviceContext* dc = pass.Context();
	ID3D11RenderTargetView* rtv = pass.RTV(target);
	dc->OMSetRenderTargets(1, &rtv, nullptr);
	pass.Graphics()->SetBlendMode(BlendMode::None);
	pass.Graphics()->SetCullMode(CullMode::None);
	dc->OMSetDepthStencilState(m_noDepth.Get(), 0);
	D3D11_VIEWPORT viewport{};
	viewport.Width = static_cast<float>(width);
	viewport.Height = static_cast<float>(height);
	viewport.MaxDepth = 1.0f;
	dc->RSSetViewports(1, &viewport);
	dc->PSSetSamplers(3, 1, m_wrap.GetAddressOf());
	dc->PSSetSamplers(6, 1, m_clamp.GetAddressOf());
}

CbPostGraph PostGraphRenderer::Constants(const Frame& frame, uint32_t width, uint32_t height, uint32_t sourceWidth, uint32_t sourceHeight) const {
	const auto size = [](uint32_t w, uint32_t h){
		return float4{static_cast<float>(w), static_cast<float>(h), 1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h)};
	};
	CbPostGraph constants{};
	constants.PostScreen = size(width, height);
	constants.PostSource = size(sourceWidth, sourceHeight);
	constants.PostTime = {frame.time, static_cast<float>(frame.index % 1024u),
		static_cast<float>(frame.width) / static_cast<float>(frame.height), static_cast<float>(height) / 1080.0f};
	return constants;
}

void PostGraphRenderer::AddStack(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step,
	std::string name, FrameResourceHandle target, uint32_t width, uint32_t height, bool preview, std::shared_ptr<PostEffectShader> shader){
	if(!shader) shader = m_shaders[static_cast<int>(Builtin::Stack)];
	CbPostGraph constants = Constants(*frame, width, height, frame->width, frame->height);
	const std::size_t count = (std::min)(step.ops.size(), std::size_t{POST_MAX_OPS});
	std::copy_n(step.ops.begin(), count, constants.PostOps);
	constants.PostInfo = {static_cast<float>(count), frame->linear ? 1.0f : 0.0f, preview && !step.display ? 1.0f : 0.0f, 0.0f};
	const unsigned needs = StepNeeds(step);
	const std::vector<Texture> textures = step.textures;
	std::vector<int> customs;
	for(const PostOp& op : step.ops) if(static_cast<int>(op.Head.x) == POST_OP_CUSTOM) customs.push_back(static_cast<int>(op.Head.y));
	graph.AddPass(std::move(name),
		[&](RenderFramePassBuilder& builder){
			for(const Texture& texture : textures) builder.ReadTexture(frame->Resolve(texture));
			frame->Read(builder, needs);
			builder.WriteRenderTarget(target);
			builder.SetTimingGroup(frame->timing);
		},
		[this, frame, constants, textures, customs, shader, target, width, height, needs](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			Begin(pass, target, width, height);
			Upload(dc, constants);
			ID3D11ShaderResourceView* srvs[POST_MAX_TEXTURES] = {};
			const UINT used = static_cast<UINT>((std::min)(textures.size(), std::size_t{POST_MAX_TEXTURES}));
			for(UINT slot = 0; slot < used; ++slot){
				const auto& image = textures[slot].kind == Texture::Kind::Image ? frame->assets[textures[slot].index].image : nullptr;
				srvs[slot] = image ? image->pTexture.Get() : pass.SRV(frame->Resolve(textures[slot]));
			}
			if(used > 0) dc->PSSetShaderResources(0, used, srvs);
			for(std::size_t index = 0; index < customs.size(); ++index){
				const std::vector<std::byte>& variables = frame->assets[customs[index]].variables;
				if(variables.empty()) continue;
				dc->UpdateSubresource(m_variables[index].Get(), 0, nullptr, variables.data(), 0, 0);
				dc->PSSetConstantBuffers(PixelShaderInterface::kVariableSlot + static_cast<UINT>(index), 1, m_variables[index].GetAddressOf());
			}
			frame->Bind(pass, needs, true);
			pass.Graphics()->DrawQuad(shader.get(), nullptr);
			frame->Bind(pass, needs, false);
			if(used > 0) Unbind(dc, used);
		});
}

void PostGraphRenderer::AddFilter(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, std::string name, int filter, const PostOp& values,
	std::vector<FrameResourceHandle> inputs, uint32_t sourceWidth, uint32_t sourceHeight,
	FrameResourceHandle target, uint32_t width, uint32_t height, unsigned needs){
	CbPostGraph constants = Constants(*frame, width, height, sourceWidth, sourceHeight);
	constants.PostInfo.x = static_cast<float>(filter);
	constants.PostOps[0] = values;
	graph.AddPass(std::move(name),
		[&](RenderFramePassBuilder& builder){
			for(const FrameResourceHandle input : inputs) builder.ReadTexture(input);
			frame->Read(builder, needs);
			builder.WriteRenderTarget(target);
			builder.SetTimingGroup(frame->timing);
		},
		[this, frame, constants, inputs, target, width, height, needs](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			Begin(pass, target, width, height);
			Upload(dc, constants);
			for(UINT slot = 0; slot < static_cast<UINT>(inputs.size()); ++slot){
				ID3D11ShaderResourceView* srv = pass.SRV(inputs[slot]);
				dc->PSSetShaderResources(slot, 1, &srv);
			}
			frame->Bind(pass, needs, true);
			pass.Graphics()->DrawQuad(m_shaders[static_cast<int>(Builtin::Filter)].get(), nullptr);
			frame->Bind(pass, needs, false);
			Unbind(dc, static_cast<UINT>(inputs.size()));
		});
}

void PostGraphRenderer::AddLook(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, std::string name, Builtin shader, const CbSceneLook& constants,
	std::vector<FrameResourceHandle> inputs, FrameResourceHandle target, uint32_t width, uint32_t height){
	graph.AddPass(std::move(name),
		[&](RenderFramePassBuilder& builder){
			for(const FrameResourceHandle input : inputs) builder.ReadTexture(input);
			builder.WriteRenderTarget(target);
			builder.SetTimingGroup(frame->timing);
		},
		[this, shader, constants, inputs, target, width, height](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			Begin(pass, target, width, height);
			Upload(dc, constants);
			for(UINT slot = 0; slot < static_cast<UINT>(inputs.size()); ++slot){
				ID3D11ShaderResourceView* srv = pass.SRV(inputs[slot]);
				dc->PSSetShaderResources(slot, 1, &srv);
			}
			pass.Graphics()->DrawQuad(m_shaders[static_cast<int>(shader)].get(), nullptr);
			Unbind(dc, static_cast<UINT>(inputs.size()));
		});
}

FrameResourceHandle PostGraphRenderer::AddBloom(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step, const std::string& name){
	CbSceneLook constants{};
	constants.SceneLookBloom = {step.values[0], step.values[1], step.values[2], 0.0f};
	constants.SceneLookGrade.x = step.values[3];
	const auto texel = [](std::pair<uint32_t, uint32_t> source, std::pair<uint32_t, uint32_t> target){
		return float4{1.0f / static_cast<float>(source.first), 1.0f / static_cast<float>(source.second),
			1.0f / static_cast<float>(target.first), 1.0f / static_cast<float>(target.second)};
	};

	std::vector<FrameResourceHandle> down;
	std::vector<std::pair<uint32_t, uint32_t>> sizes;
	FrameResourceHandle input = frame->Resolve(step.textures[0]);
	std::pair<uint32_t, uint32_t> size = frame->Size(step.textures[0]);
	for(int level = 0; level < 6; ++level){
		const std::pair<uint32_t, uint32_t> next{(std::max)(1u, size.first / 2), (std::max)(1u, size.second / 2)};
		if(level > 0 && (std::min)(next.first, next.second) < 8u) break;
		CbSceneLook c = constants;
		c.SceneLookBloom.w = level == 0 ? 1.0f : 0.0f;
		c.SceneLookBloomTexel = texel(size, next);
		const FrameResourceHandle target = graph.CreateTexture(name + ".Down" + std::to_string(level), Color(next.first, next.second));
		AddLook(graph, frame, name + ".Down", Builtin::BloomDown, c, {input}, target, next.first, next.second);
		down.push_back(target);
		sizes.push_back(next);
		input = target;
		size = next;
	}
	FrameResourceHandle bloom = down.back();
	for(int level = static_cast<int>(down.size()) - 2; level >= 0; --level){
		CbSceneLook c = constants;
		c.SceneLookBloomTexel = texel(sizes[level + 1], sizes[level]);
		const FrameResourceHandle target = graph.CreateTexture(name + ".Up" + std::to_string(level), Color(sizes[level].first, sizes[level].second));
		AddLook(graph, frame, name + ".Up", Builtin::BloomUp, c, {bloom, down[level]}, target, sizes[level].first, sizes[level].second);
		bloom = target;
	}
	return bloom;
}

void PostGraphRenderer::AddMotionBlur(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step, const std::string& name,
	FrameResourceHandle target, uint32_t width, uint32_t height){
	PostOp values{};
	values.A = {step.values[0], step.values[1] * 0.01f, 0.0f, 0.0f};
	// 筋の半分の長さを四角の大きさにすると、隣の四角まで見れば足りる。
	const uint32_t tile = (std::max)(4u, static_cast<uint32_t>(std::ceil(static_cast<float>(height) * values.A.y * 0.5f)));
	const uint32_t columns = (width + tile - 1) / tile;
	const uint32_t rows = (height + tile - 1) / tile;
	const FrameResourceHandle fastest = graph.CreateTexture(name + ".Tile", Color(columns, rows, RHI::Format::RG16_Float));
	const FrameResourceHandle spread = graph.CreateTexture(name + ".Spread", Color(columns, rows, RHI::Format::RG16_Float));
	AddFilter(graph, frame, name + ".Tile", POST_FILTER_MOTION_TILE, values, {frame->velocity}, width, height, fastest, columns, rows, 0);
	AddFilter(graph, frame, name + ".Spread", POST_FILTER_MOTION_SPREAD, values, {fastest}, columns, rows, spread, columns, rows, 0);
	const auto source = frame->Size(step.textures[0]);
	AddFilter(graph, frame, name, POST_FILTER_MOTION_BLUR, values, {frame->Resolve(step.textures[0]), spread, frame->velocity},
		source.first, source.second, target, width, height, NeedsDepth);
}

FrameResourceHandle PostGraphRenderer::AddAutoExposure(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step, const std::string& name){
	FrameResourceHandle input = frame->Resolve(step.textures[0]);
	std::pair<uint32_t, uint32_t> source = frame->Size(step.textures[0]);
	for(uint32_t size = 64; size >= 1; size /= 4){
		const FrameResourceHandle target = graph.CreateTexture(name + ".Meter" + std::to_string(size), Color(size, size, RHI::Format::R16_Float));
		AddFilter(graph, frame, name + ".Meter", size == 64 ? POST_FILTER_LUMINANCE : POST_FILTER_REDUCE, {}, {input},
			source.first, source.second, target, size, size, 0);
		input = target;
		source = {size, size};
	}
	// 前の Frame の値と交互に使う 2 枚。
	const std::string key = frame->prefix + name + std::to_string(step.node) + ".Adapted";
	bool createdA = false;
	bool createdB = false;
	const FrameResourceHandle a = graph.Persistent(key + "A", Color(1, 1), &createdA);
	const FrameResourceHandle b = graph.Persistent(key + "B", Color(1, 1), &createdB);
	const bool even = frame->index % 2 == 0;
	PostOp values{};
	values.A = {step.values[0], step.values[1], step.values[2], step.values[3]};
	values.B.x = createdA || createdB ? 1.0f : 1.0f - std::exp(-(std::max)(m_deltaTime, 0.0f) * step.values[3]);
	AddFilter(graph, frame, name + ".Adapt", POST_FILTER_ADAPT, values, {input, even ? b : a}, 1, 1, even ? a : b, 1, 1, 0);
	return even ? a : b;
}

void PostGraphRenderer::AddShader(RenderFrameGraph& graph, const std::shared_ptr<Frame>& frame, const postgraph::Step& step,
	std::string name, FrameResourceHandle target, uint32_t width, uint32_t height){
	const std::vector<Texture> textures = step.textures;
	CbSceneLook look{};
	look.SceneLookFlags = step.display ? SCENE_LOOK_FLAG_DISPLAY_INPUT : 0u;
	const int node = step.node;
	graph.AddPass(std::move(name),
		[&](RenderFramePassBuilder& builder){
			for(const Texture& texture : textures){
				if(texture.kind == Texture::Kind::Screen || texture.kind == Texture::Kind::Step) builder.ReadTexture(frame->Resolve(texture));
			}
			for(const FrameResourceHandle resource : frame->gbuffer) builder.ReadTexture(resource);
			builder.WriteRenderTarget(target);
			builder.SetTimingGroup(frame->timing);
		},
		[this, frame, textures, look, node, target, width, height](RenderFramePassContext& pass){
			ID3D11DeviceContext* dc = pass.Context();
			Begin(pass, target, width, height);
			// 自作 Shader の約束: s0 は Clamp、t0.. が入力、t8..t14 が GBuffer、黒の上に Alpha 合成。
			pass.Graphics()->SetBlendMode(BlendMode::Alpha);
			const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
			dc->ClearRenderTargetView(pass.RTV(target), clear);
			Upload(dc, look);
			Microsoft::WRL::ComPtr<ID3D11SamplerState> previous;
			dc->PSGetSamplers(0, 1, previous.GetAddressOf());
			dc->PSSetSamplers(0, 1, m_clamp.GetAddressOf());

			const UINT count = static_cast<UINT>((std::min)(textures.size(), std::size_t{8}));
			for(UINT slot = 0; slot < count; ++slot){
				ID3D11ShaderResourceView* srv = textures[slot].kind == Texture::Kind::None ? nullptr : pass.SRV(frame->Resolve(textures[slot]));
				dc->PSSetShaderResources(slot, 1, &srv);
			}
			ID3D11ShaderResourceView* buffers[std::size(decltype(Frame::gbuffer){})] = {};
			for(std::size_t slot = 0; slot < std::size(buffers); ++slot) buffers[slot] = pass.SRV(frame->gbuffer[slot]);
			dc->PSSetShaderResources(PostEffectGBufferSlot_Start, static_cast<UINT>(std::size(buffers)), buffers);

			pass.Graphics()->SetParameter(frame->assets[node].param);
			if(!frame->assets[node].variables.empty()){
				dc->UpdateSubresource(m_variables[0].Get(), 0, nullptr, frame->assets[node].variables.data(), 0, 0);
				dc->PSSetConstantBuffers(PixelShaderInterface::kVariableSlot, 1, m_variables[0].GetAddressOf());
			}
			pass.Graphics()->DrawQuad(frame->assets[node].shader.get(), nullptr);

			ID3D11ShaderResourceView* nulls[8] = {};
			dc->PSSetShaderResources(PostEffectGBufferSlot_Start, static_cast<UINT>(std::size(buffers)), nulls);
			Unbind(dc, count);
			dc->PSSetSamplers(0, 1, previous.GetAddressOf());
			if(frame->assets[node].mips > 1){
				ID3D11RenderTargetView* none = nullptr;
				dc->OMSetRenderTargets(1, &none, nullptr);
				dc->GenerateMips(pass.SRV(target));
			}
		});
}

FrameResourceHandle PostGraphRenderer::AddPasses(RenderFrameGraph& graph, RenderFrameView& view, bool linear, GpuPassTimingScope timing){
	const bool editor = view.name == "Editor";
	const auto now = std::chrono::steady_clock::now();
	if(!editor) m_lastPlayerView = now;
	const bool wanted = m_camera && m_camera->postEffectPreviewRequest > 0;
	if(!editor){
		const FrameResourceHandle result = AddPlan(graph, view, linear, timing, false, wanted, "Post");
		if(wanted) --m_camera->postEffectPreviewRequest;
		return result;
	}

	const FrameResourceHandle result = AddPlan(graph, view, linear, timing, true, false, "Post");
	// Play View が裏にある間は、ノードの Preview を Editor View の絵から作る。重いので毎 Frame は描かない。
	if(wanted && now - m_lastPlayerView > std::chrono::milliseconds(500) && now - m_lastSidePreview > std::chrono::milliseconds(150)){
		m_lastSidePreview = now;
		m_camera->postEffectPreviewRequest = 0;
		AddPlan(graph, view, linear, timing, false, true, "PostNodes");
	}
	return result;
}

std::shared_ptr<PostEffectShader> PostGraphRenderer::FindShader(const postgraph::Step& step, bool request){
	auto pixel = m_library.Find(step, m_nodes, request);
	if(!pixel) return nullptr;
	auto shader = std::make_shared<PostEffectShader>(*m_shaders[static_cast<int>(Builtin::Stack)]);
	shader->m_PS = std::move(pixel);
	return shader;
}

bool PostGraphRenderer::FindShaders(const Plan& plan, bool request, std::vector<std::shared_ptr<PostEffectShader>>& shaders, bool& failed){
	bool complete = true;
	shaders.assign(plan.steps.size(), nullptr);
	for(std::size_t index = 0; index < plan.steps.size(); ++index){
		const postgraph::Step& step = plan.steps[index];
		if(step.kind != postgraph::Step::Kind::Stack) continue;
		shaders[index] = FindShader(step, request);
		if(shaders[index]) continue;
		failed = failed || m_library.Failed(step, m_nodes);
		if(CustomCount(step.ops) > 0) complete = false;
	}
	return complete;
}

FrameResourceHandle PostGraphRenderer::AddPlan(RenderFrameGraph& graph, RenderFrameView& view, bool linear, GpuPassTimingScope timing,
	bool sceneView, bool previews, const std::string& prefix){
	const FrameResourceHandle screen = view.Get(FrameResource::SceneColor);
	CameraComponent* camera = sceneView ? nullptr : m_camera;

	Options options;
	options.linear = linear;
	options.sceneView = sceneView;
	options.previews = previews;
	options.outputPin = m_outputPin;
	DirectX::XMFLOAT4X4 current{};
	DirectX::XMFLOAT4X4 unjittered{};
	DirectX::XMStoreFloat4x4(&current, view.passContext->projectionMatrix);
	DirectX::XMStoreFloat4x4(&unjittered, view.unjitteredProjection);
	options.temporal = std::memcmp(&current, &unjittered, sizeof(current)) != 0;

	auto frame = std::make_shared<Frame>();

	// 専用の Shader がそろうまでは、自作ノードを別の描画にして、残りを PostStackPS で描く。
	std::vector<std::shared_ptr<PostEffectShader>> shaders;
	bool ready = true;
	bool failed = false;
	options.separate = m_camera && m_camera->postEffectSeparate && !sceneView;
	options.fuseShaders = !options.separate;
	frame->plan = Compile(m_nodes, m_output, options);
	if(!options.separate && !FindShaders(frame->plan, true, shaders, failed)){
		ready = false;
		options.fuseShaders = false;
		frame->plan = Compile(m_nodes, m_output, options);
		bool ignored = false;
		FindShaders(frame->plan, failed, shaders, ignored);
	}
	shaders.resize(frame->plan.steps.size());
	frame->assets = m_assets;
	frame->screen = screen;
	const FrameResource gbuffer[] = {FrameResource::GBufferAlbedo, FrameResource::GBufferNormal, FrameResource::GBufferPosition,
		FrameResource::GBufferMaterial, FrameResource::GBufferEmissive, FrameResource::GBufferParam, FrameResource::SceneDepth};
	for(std::size_t index = 0; index < std::size(gbuffer); ++index) frame->gbuffer[index] = view.Get(gbuffer[index]);
	frame->velocity = view.Get(FrameResource::Velocity);
	frame->width = view.width;
	frame->height = view.height;
	frame->index = view.frameIndex;
	frame->time = m_time;
	frame->linear = linear;
	frame->timing = timing;
	frame->prefix = prefix;

	const std::size_t before = graph.PassCount();
	const Plan& plan = frame->plan;
	for(std::size_t index = 0; index < plan.steps.size(); ++index){
		const postgraph::Step& step = plan.steps[index];
		const bool final = static_cast<int>(index) == plan.output;
		const uint32_t width = (std::max)(1u, static_cast<uint32_t>(static_cast<float>(view.width) * step.scale));
		const uint32_t height = (std::max)(1u, static_cast<uint32_t>(static_cast<float>(view.height) * step.scale));
		const std::string name = step.node >= 0 && step.node < static_cast<int>(m_names.size()) ? m_names[step.node] : "Post";
		const std::string pass = step.kind == postgraph::Step::Kind::Stack ? "Post.Combine" : name;

		FrameResourceHandle target;
		std::pair<uint32_t, uint32_t> size{width, height};
		if(step.kind == postgraph::Step::Kind::Bloom) target = AddBloom(graph, frame, step, name);
		else if(step.kind == postgraph::Step::Kind::AutoExposure) target = AddAutoExposure(graph, frame, step, name);
		else{
			// 最後の絵は View の結果として残るため、View 専用の Persistent にする (Transient は別 View に再利用される)。
			target = final ? graph.Persistent(prefix + ".Output", Color(width, height))
				: graph.CreateTexture(pass + std::to_string(index), step.kind == postgraph::Step::Kind::Shader
					? RHI::FrameResourceDesc::Texture(width, height, RHI::Format::RGBA16_Float,
						RHI::FrameResourceUsage::ShaderResource | RHI::FrameResourceUsage::RenderTarget,
						(std::min)(m_assets[step.node].mips, static_cast<uint16_t>(std::bit_width((std::max)(width, height)))))
					: Color(width, height));
			switch(step.kind){
			case postgraph::Step::Kind::Stack: AddStack(graph, frame, step, pass, target, width, height, false, shaders[index]); break;
			case postgraph::Step::Kind::Shader: AddShader(graph, frame, step, pass, target, width, height); break;
			case postgraph::Step::Kind::MotionBlur: AddMotionBlur(graph, frame, step, pass, target, width, height); break;
			case postgraph::Step::Kind::AntiAlias: {
				CbSceneLook constants{};
				constants.SceneLookScreen = {static_cast<float>(width), static_cast<float>(height),
					1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
				constants.SceneLookBloom.x = step.values[0] > 0.5f ? 1.0f : 0.0f;
				constants.SceneLookFinish.w = step.values[1];
				AddLook(graph, frame, pass, Builtin::AntiAlias, constants, {frame->Resolve(step.textures[0])}, target, width, height);
				break;
			}
			default: {
				const auto source = frame->Size(step.textures[0]);
				AddFilter(graph, frame, pass, step.filter, step.ops[0], {frame->Resolve(step.textures[0])},
					source.first, source.second, target, width, height, StepNeeds(step));
				break;
			}
			}
		}
		frame->results.push_back(target);
		frame->sizes.push_back(size);
	}

	if(camera){
		camera->postEffectPassCount = static_cast<int>(graph.PassCount() - before);
		camera->postEffectNodesInUse = true;
		for(std::size_t index = 0; index < plan.steps.size(); ++index) ready = ready && (plan.steps[index].kind != postgraph::Step::Kind::Stack || shaders[index]);
		using State = CameraComponent::PostShaderState;
		camera->postEffectShaderState = options.separate ? State::Separate : failed ? State::Failed : ready ? State::Ready : State::Compiling;
		if(camera->postEffectSourceRequest){
			camera->postEffectSourceRequest = false;
			camera->postEffectSource.clear();
			for(const postgraph::Step& step : plan.steps){
				if(step.kind == postgraph::Step::Kind::Stack) camera->postEffectSource += m_library.Source(step, m_nodes) + "\n";
			}
		}
		for(std::size_t index = 0; index < camera->postEffects.size(); ++index){
			if(options.previews) camera->postEffects[index].srv.Reset();   // 作らない Frame では前の絵を残す (点滅させない)
			camera->postEffects[index].inUse = index < plan.used.size() && plan.used[index] != 0;
		}
		if(options.previews){
			m_shownPreviews.assign(camera->postEffects.size(), nullptr);
			for(const Preview& preview : plan.previews){
				std::shared_ptr<PostEffectShader> shader;
				if(CustomCount(preview.step.ops) > 0){
					shader = FindShader(preview.step, true);
					if(!shader) continue;   // 自作ノードは専用の Shader でしか描けない。できるまで絵を出さない
				}
				const FrameResourceHandle target = graph.Persistent(prefix + ".Preview" + std::to_string(preview.node), Color(PreviewWidth, PreviewHeight));
				AddStack(graph, frame, preview.step, "Post.Preview", target, PreviewWidth, PreviewHeight, true, shader);
				graph.AddPass("Post.PublishPreview",
					[&](RenderFramePassBuilder& builder){ builder.ReadTexture(target); },
					[this, camera, target, node = preview.node](RenderFramePassContext& pass){
						if(node >= static_cast<int>(camera->postEffects.size())) return;
						m_shownPreviews[node] = pass.SRV(target);
						camera->postEffects[node].srv.Set(m_shownPreviews[node].Get());
					});
			}
		}
	}
	return plan.output >= 0 ? frame->results[plan.output] : screen;
}
