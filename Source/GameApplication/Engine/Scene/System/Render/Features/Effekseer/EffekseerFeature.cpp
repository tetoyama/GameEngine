// =======================================================================
//
// EffekseerFeature.cpp
//
// =======================================================================
#include "EffekseerFeature.h"

#include <array>
#include <string>

#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "sceneManager.h"
#include "Graphics/graphicsContext.h"
#include "Graphics/renderEffectSystem.h"
#include "Service/Graphics/RHI/D3D11/D3D11RHIDevice.h"
#include "Diagnostics/PerfCounters.h"

namespace {

// RHI経路はD3D11 Contextの状態（Blend / Depth / Rasterizer / Shader / Binding）を書き換える。
// 後続のLegacy Pass が暗黙の既定状態に依存しないよう、Draw の前後で退避・復元する
// （EffekseerRendererDX11 の OriginalState と同じ範囲）。D3D11専用のGlueなのでFeature側に置く。
class D3D11StateScope {
public:
	explicit D3D11StateScope(ID3D11DeviceContext* context) : m_context(context){
		m_context->OMGetBlendState(&m_blend, m_blendFactor, &m_sampleMask);
		m_context->OMGetDepthStencilState(&m_depth, &m_stencilRef);
		m_context->RSGetState(&m_rasterizer);
		m_context->IAGetInputLayout(&m_layout);
		m_context->IAGetPrimitiveTopology(&m_topology);
		m_context->IAGetVertexBuffers(0, 1, &m_vertexBuffer, &m_vertexStride, &m_vertexOffset);
		m_context->IAGetIndexBuffer(&m_indexBuffer, &m_indexFormat, &m_indexOffset);
		m_context->VSGetShader(&m_vs, nullptr, nullptr);
		m_context->PSGetShader(&m_ps, nullptr, nullptr);
		m_context->VSGetConstantBuffers(0, 2, m_vsConstants.data());
		m_context->PSGetConstantBuffers(0, 2, m_psConstants.data());
		m_context->VSGetShaderResources(0, kSlots, m_vsResources.data());
		m_context->PSGetShaderResources(0, kSlots, m_psResources.data());
		m_context->VSGetSamplers(0, kSlots, m_vsSamplers.data());
		m_context->PSGetSamplers(0, kSlots, m_psSamplers.data());
	}
	~D3D11StateScope(){
		m_context->OMSetBlendState(m_blend, m_blendFactor, m_sampleMask);
		m_context->OMSetDepthStencilState(m_depth, m_stencilRef);
		m_context->RSSetState(m_rasterizer);
		m_context->IASetInputLayout(m_layout);
		m_context->IASetPrimitiveTopology(m_topology);
		m_context->IASetVertexBuffers(0, 1, &m_vertexBuffer, &m_vertexStride, &m_vertexOffset);
		m_context->IASetIndexBuffer(m_indexBuffer, m_indexFormat, m_indexOffset);
		m_context->VSSetShader(m_vs, nullptr, 0);
		m_context->PSSetShader(m_ps, nullptr, 0);
		m_context->VSSetConstantBuffers(0, 2, m_vsConstants.data());
		m_context->PSSetConstantBuffers(0, 2, m_psConstants.data());
		m_context->VSSetShaderResources(0, kSlots, m_vsResources.data());
		m_context->PSSetShaderResources(0, kSlots, m_psResources.data());
		m_context->VSSetSamplers(0, kSlots, m_vsSamplers.data());
		m_context->PSSetSamplers(0, kSlots, m_psSamplers.data());
		auto release = [](auto*& p){ if(p){ p->Release(); p = nullptr; } };
		release(m_blend); release(m_depth); release(m_rasterizer); release(m_layout);
		release(m_vertexBuffer); release(m_indexBuffer); release(m_vs); release(m_ps);
		for(auto*& p : m_vsConstants) release(p);
		for(auto*& p : m_psConstants) release(p);
		for(auto*& p : m_vsResources) release(p);
		for(auto*& p : m_psResources) release(p);
		for(auto*& p : m_vsSamplers) release(p);
		for(auto*& p : m_psSamplers) release(p);
	}
	D3D11StateScope(const D3D11StateScope&) = delete;
	D3D11StateScope& operator=(const D3D11StateScope&) = delete;

private:
	static constexpr UINT kSlots = 8;   // Effekseer::TextureSlotMax
	ID3D11DeviceContext* m_context = nullptr;
	ID3D11BlendState* m_blend = nullptr;
	FLOAT m_blendFactor[4]{};
	UINT m_sampleMask = 0xffffffffu;
	ID3D11DepthStencilState* m_depth = nullptr;
	UINT m_stencilRef = 0;
	ID3D11RasterizerState* m_rasterizer = nullptr;
	ID3D11InputLayout* m_layout = nullptr;
	D3D11_PRIMITIVE_TOPOLOGY m_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
	ID3D11Buffer* m_vertexBuffer = nullptr;
	UINT m_vertexStride = 0;
	UINT m_vertexOffset = 0;
	ID3D11Buffer* m_indexBuffer = nullptr;
	DXGI_FORMAT m_indexFormat = DXGI_FORMAT_UNKNOWN;
	UINT m_indexOffset = 0;
	ID3D11VertexShader* m_vs = nullptr;
	ID3D11PixelShader* m_ps = nullptr;
	std::array<ID3D11Buffer*, 2> m_vsConstants{};
	std::array<ID3D11Buffer*, 2> m_psConstants{};
	std::array<ID3D11ShaderResourceView*, kSlots> m_vsResources{};
	std::array<ID3D11ShaderResourceView*, kSlots> m_psResources{};
	std::array<ID3D11SamplerState*, kSlots> m_vsSamplers{};
	std::array<ID3D11SamplerState*, kSlots> m_psSamplers{};
};

RHI::D3D11RHIDevice* D3D11Device(GraphicsContext* graphics){
	RHI::RenderHardwareInterfaceService* service = graphics ? graphics->GetRHIService() : nullptr;
	RHI::IRHIDevice* device = service ? service->GetDevice() : nullptr;
	if(!device || device->GetBackendType() != RHI::BackendType::Direct3D11) return nullptr;
	return static_cast<RHI::D3D11RHIDevice*>(device);
}

} // namespace

EffekseerFeature::EffekseerFeature() = default;
EffekseerFeature::~EffekseerFeature() = default;

void EffekseerFeature::Initialize(const RenderFeatureInitContext& context){
	m_context = context.context;
	m_graphics = m_context ? m_context->graphics : nullptr;
}

void EffekseerFeature::Finalize(){
	ReleaseStaleImports(0, true);
	m_commandList.reset();
	m_graphics = nullptr;
	m_context = nullptr;
}

bool EffekseerFeature::IsEnabled(const RenderFrameView&) const {
	RenderEffectSystem* effects = m_graphics ? m_graphics->GetEffectSystem() : nullptr;
	return effects && effects->HasInstances();
}

RHI::TextureViewHandle EffekseerFeature::ImportView(ID3D11ShaderResourceView* srv, uint64_t frame){
	if(!srv) return {};
	auto it = m_imports.find(srv);
	if(it != m_imports.end()){
		it->second.lastUsedFrame = frame;
		return it->second.handle;
	}
	RHI::D3D11RHIDevice* device = D3D11Device(m_graphics);
	if(!device) return {};
	ImportedView imported;
	imported.handle = device->ImportNativeShaderResourceView(srv, "Effekseer.FrameGraphView");
	imported.lastUsedFrame = frame;
	if(!imported.handle) return {};
	m_imports.emplace(srv, imported);
	return imported.handle;
}

void EffekseerFeature::ReleaseStaleImports(uint64_t frame, bool all){
	RHI::D3D11RHIDevice* device = D3D11Device(m_graphics);
	for(auto it = m_imports.begin(); it != m_imports.end();){
		// Transient資源はPoolで再利用されるので、数Frame使われなかったSRVだけ手放す。
		if(all || it->second.lastUsedFrame + 8 < frame){
			if(device) device->DestroyTextureView(it->second.handle);
			it = m_imports.erase(it);
		} else{
			++it;
		}
	}
}

void EffekseerFeature::PublishCounters(uint64_t frame, const EffekseerDrawStats& stats){
	if(frame != m_counterFrame){
		m_counterFrame = frame;
		m_frameDrawCalls = 0;
		m_frameDrawn = 0;
		m_frameCulled = 0;
		m_frameAllocations = 0;
		m_frameCpuMs = 0.0;
	}
	m_frameDrawCalls += stats.drawCalls;
	m_frameDrawn += stats.drawnHandles;
	m_frameCulled += stats.culledHandles;
	m_frameAllocations += stats.allocations;
	m_frameCpuMs += stats.cpuMs;
	// 同じFrameの最後のViewで合計になる。
	diagnostics::SetPerfCounter("effekseer.drawCalls", m_frameDrawCalls);
	diagnostics::SetPerfCounter("effekseer.drawnHandles", m_frameDrawn);
	diagnostics::SetPerfCounter("effekseer.culledHandles", m_frameCulled);
	diagnostics::SetPerfCounter("effekseer.cpuDrawMs", m_frameCpuMs);
	diagnostics::SetPerfCounter("effekseer.drawAllocs", m_frameAllocations);
}

void EffekseerFeature::AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view){
	if(stage != RenderStage::AfterForward || !view.passContext || !m_graphics) return;
	RenderEffectSystem* effects = m_graphics->GetEffectSystem();
	if(!effects || !effects->HasInstances()) return;
	ReleaseStaleImports(view.frameIndex, false);

	const FrameResourceHandle color = view.Get(FrameResource::SceneColor);
	const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
	if(!color || !depth) return;

	const FrameResourceHandle depthCopy = graph.CreateTexture("Effekseer.SceneDepth",
		RHI::FrameResourceDesc::Depth(view.width, view.height, RHI::Format::D32_Float));
	const FrameResourceHandle background = graph.CreateTexture("Effekseer.Background",
		RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RGBA16_Float));
	graph.AddCopyPass("Effekseer.CopyDepth", depth, depthCopy);
	graph.AddCopyPass("Effekseer.CopyBackground", color, background);

	EffekseerViewDraw draw;
	draw.view = view.passContext->viewMatrix;
	draw.projection = view.unjitteredProjection;   // TAA Jitterを掛けない
	draw.cameraPosition = {view.passContext->CameraPosition.x, view.passContext->CameraPosition.y, view.passContext->CameraPosition.z};
	draw.width = view.width;
	draw.height = view.height;
	const uint64_t frame = view.frameIndex;

	graph.AddPass("Effekseer.Draw",
		[&](RenderFramePassBuilder& builder){
			builder.ReadTexture(depthCopy);
			builder.ReadTexture(background);
			builder.WriteRenderTarget(color);
			builder.WriteDepth(depth);
		},
		[this, effects, draw, color, depth, depthCopy, background, frame](RenderFramePassContext& pass) mutable {
			pass.SetRenderTarget(color, depth);
			ID3D11DeviceContext* context = pass.Context();
			EffekseerDrawStats stats;
			if(effects->Kind() == EffekseerRendererKind::RHI){
				RHI::D3D11RHIDevice* device = D3D11Device(m_graphics);
				if(!device) return;
				if(!m_commandList){
					RHI::CommandListCreateDesc desc;
					desc.queueType = RHI::CommandQueueType::Graphics;
					m_commandList = device->CreateCommandList(desc);
					if(!m_commandList) return;
				}
				draw.commandList = m_commandList.get();
				draw.depthView = ImportView(pass.SRV(depthCopy), frame);
				draw.backgroundView = ImportView(pass.SRV(background), frame);
				D3D11StateScope state(context);
				m_commandList->Begin();
				stats = effects->DrawView(draw);
				m_commandList->End();
				if(RHI::IRHICommandQueue* queue = device->GetQueue(RHI::CommandQueueType::Graphics)){
					std::array<RHI::IRHICommandList*, 1> lists{m_commandList.get()};
					RHI::QueueSubmitDesc submit;
					submit.commandLists = lists;
					queue->Submit(submit);
				}
			} else{
				// DX11 Fallback（EffekseerRendererDX11 が自分で状態を退避・復元する）
				draw.depthSrv = pass.SRV(depthCopy);
				draw.backgroundSrv = pass.SRV(background);
				stats = effects->DrawView(draw);
			}
			PublishCounters(frame, stats);
		});
}

RENDER_FEATURE_REGISTER(EffekseerFeature);
