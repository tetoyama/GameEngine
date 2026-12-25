// =======================================================================
// RenderFrameGraph.cpp
// =======================================================================
#include "RenderFrameGraph.h"

#include <algorithm>
#include <array>

#include "Service/Graphics/GpuPassTimingProfiler.h"
#include "Service/Graphics/graphicsContext.h"
#include "Service/Graphics/RHI/RHIRenderGraph.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"

#include "RenderFrameGraphRuntime.h"
#include "Diagnostics/Profiler/ProfilerMarkers.h"

namespace {

std::wstring Widen(const std::string& text){
	std::wstring wide;
	wide.reserve(text.size());
	for(unsigned char c : text) wide.push_back(static_cast<wchar_t>(c));
	return wide;
}

RHI::RenderGraphAccessType ToGraphAccess(FrameAccess access) noexcept {
	switch(access){
		case FrameAccess::ShaderRead:
		case FrameAccess::DepthRead:
		case FrameAccess::CopySource:
			return RHI::RenderGraphAccessType::Read;
		case FrameAccess::RenderTarget:
		case FrameAccess::DepthWrite:
		case FrameAccess::CopyDest:
			return RHI::RenderGraphAccessType::Write;
		case FrameAccess::UnorderedAccess:
			return RHI::RenderGraphAccessType::ReadWrite;
	}
	return RHI::RenderGraphAccessType::Read;
}

const char* HazardName(FrameHazardOp op) noexcept {
	switch(op){
		case FrameHazardOp::UnbindShaderResource: return "unbind SRV";
		case FrameHazardOp::UnbindOutput: return "unbind RTV/DSV";
		case FrameHazardOp::UnbindUnorderedAccess: return "unbind UAV";
	}
	return "?";
}

} // namespace

const char* FrameAccessName(FrameAccess access) noexcept {
	switch(access){
		case FrameAccess::ShaderRead: return "SRV";
		case FrameAccess::RenderTarget: return "RTV";
		case FrameAccess::DepthWrite: return "DSV";
		case FrameAccess::DepthRead: return "DSV(read)";
		case FrameAccess::UnorderedAccess: return "UAV";
		case FrameAccess::CopySource: return "CopySrc";
		case FrameAccess::CopyDest: return "CopyDst";
	}
	return "?";
}

// ---------------------------------------------------------------------
// RenderFramePassContext
// ---------------------------------------------------------------------
RHI::D3D11FrameViews RenderFramePassContext::Views(FrameResourceHandle h) const {
	if(!m_graph || !h || h.index >= m_graph->m_resources.size()) return {};
	return m_graph->m_resources[h.index].views;
}
ID3D11ShaderResourceView* RenderFramePassContext::SRV(FrameResourceHandle h) const { return Views(h).srv; }
ID3D11RenderTargetView* RenderFramePassContext::RTV(FrameResourceHandle h) const { return Views(h).rtv; }
ID3D11DepthStencilView* RenderFramePassContext::DSV(FrameResourceHandle h) const { return Views(h).dsv; }
ID3D11UnorderedAccessView* RenderFramePassContext::UAV(FrameResourceHandle h) const { return Views(h).uav; }
ID3D11Resource* RenderFramePassContext::Resource(FrameResourceHandle h) const { return Views(h).resource; }

RenderTarget* RenderFramePassContext::LegacyTarget(FrameResourceHandle h) const {
	if(!m_graph || !h || h.index >= m_graph->m_resources.size()) return nullptr;
	return m_graph->EnsureLegacyTarget(h.index);
}

void RenderFramePassContext::SetRenderTarget(FrameResourceHandle color, FrameResourceHandle depth) const {
	if(!m_context) return;
	const RHI::D3D11FrameViews colorViews = Views(color);
	const RHI::D3D11FrameViews depthViews = Views(depth);
	ID3D11RenderTargetView* rtv = colorViews.rtv;
	m_context->OMSetRenderTargets(rtv ? 1u : 0u, rtv ? &rtv : nullptr, depthViews.dsv);
	const uint32_t width = color ? colorViews.width : depthViews.width;
	const uint32_t height = color ? colorViews.height : depthViews.height;
	if(width != 0 && height != 0){
		D3D11_VIEWPORT viewport{};
		viewport.Width = static_cast<float>(width);
		viewport.Height = static_cast<float>(height);
		viewport.MaxDepth = 1.0f;
		m_context->RSSetViewports(1, &viewport);
	}
}

void RenderFramePassContext::UpdateImportedViews(FrameResourceHandle h, const RHI::D3D11FrameViews& views) const {
	if(!m_graph || !h || h.index >= m_graph->m_resources.size()) return;
	auto& resource = m_graph->m_resources[h.index];
	if(resource.origin != FrameResourceOrigin::Imported) return;
	resource.views = views;
	resource.legacyTarget = nullptr;
}

RHI::IRHICommandList* RenderFramePassContext::BeginRHI() const {
	return m_graph && m_context ? m_graph->m_runtime.BeginRHI(m_context) : nullptr;
}

void RenderFramePassContext::EndRHI() const {
	if(m_graph) m_graph->m_runtime.EndRHI();
}

RHI::TextureViewHandle RenderFramePassContext::RHIShaderView(FrameResourceHandle h) const {
	return m_graph ? m_graph->m_runtime.ImportRHIView(SRV(h)) : RHI::TextureViewHandle{};
}

// ---------------------------------------------------------------------
// RenderFrameGraph
// ---------------------------------------------------------------------
RenderFrameGraph::RenderFrameGraph(RenderFrameGraphRuntime& runtime, std::string viewName)
	: m_runtime(runtime), m_viewName(std::move(viewName)){
}

FrameResourceHandle RenderFrameGraph::CreateTexture(std::string name, const RHI::FrameResourceDesc& desc){
	Resource resource;
	resource.name = std::move(name);
	resource.origin = FrameResourceOrigin::Transient;
	resource.desc = desc;
	m_resources.push_back(std::move(resource));
	m_compiled = false;
	return {static_cast<uint32_t>(m_resources.size() - 1)};
}

FrameResourceHandle RenderFrameGraph::Import(std::string name, const RHI::D3D11FrameViews& views){
	Resource resource;
	resource.name = std::move(name);
	resource.origin = FrameResourceOrigin::Imported;
	resource.views = views;
	resource.desc.width = views.width;
	resource.desc.height = views.height;
	m_resources.push_back(std::move(resource));
	m_compiled = false;
	return {static_cast<uint32_t>(m_resources.size() - 1)};
}

FrameResourceHandle RenderFrameGraph::ImportRenderTarget(std::string name, RenderTarget* target){
	RHI::D3D11FrameViews views;
	if(target){
		views.resource = target->tex.Get();
		views.srv = target->srv.Get();
		views.rtv = target->rtv.Get();
		views.dsv = target->dsv.Get();
		views.width = static_cast<uint32_t>((std::max)(0.0f, target->size.x));
		views.height = static_cast<uint32_t>((std::max)(0.0f, target->size.y));
	}
	const FrameResourceHandle handle = Import(std::move(name), views);
	m_resources[handle.index].legacyTarget = target;
	return handle;
}

FrameResourceHandle RenderFrameGraph::Persistent(
	std::string name,
	const RHI::FrameResourceDesc& desc,
	bool* createdThisFrame
){
	bool created = false;
	RHI::D3D11FramePhysicalResource* physical =
		m_runtime.AcquirePersistent(m_viewName, name, desc, &created);
	if(createdThisFrame) *createdThisFrame = created;
	Resource resource;
	resource.name = std::move(name);
	resource.origin = FrameResourceOrigin::Persistent;
	resource.desc = desc;
	if(physical) resource.views = physical->Views();
	m_resources.push_back(std::move(resource));
	m_compiled = false;
	return {static_cast<uint32_t>(m_resources.size() - 1)};
}

uint32_t RenderFrameGraph::AddPass(std::string name, const SetupCallback& setup, ExecuteCallback execute){
	RenderFramePassBuilder builder;
	if(setup) setup(builder);
	Pass pass;
	pass.wideName = Widen(name);
	pass.name = std::move(name);
	pass.accesses = std::move(builder.m_accesses);
	pass.cullable = builder.m_cullable;
	pass.timingGroup = builder.m_timingGroup;
	pass.execute = std::move(execute);
	m_passes.push_back(std::move(pass));
	m_compiled = false;
	return static_cast<uint32_t>(m_passes.size() - 1);
}

uint32_t RenderFrameGraph::AddCopyPass(std::string name, FrameResourceHandle source, FrameResourceHandle dest){
	return AddPass(std::move(name),
		[source, dest](RenderFramePassBuilder& builder){
			builder.CopySource(source);
			builder.CopyDest(dest);
		},
		[source, dest](RenderFramePassContext& context){
			ID3D11Resource* src = context.Resource(source);
			ID3D11Resource* dst = context.Resource(dest);
			if(src && dst && src != dst) context.Context()->CopyResource(dst, src);
		});
}

bool RenderFrameGraph::Compile(){
	m_error.clear();
	m_executionOrder.clear();
	m_dependencies.assign(m_passes.size(), {});
	m_lifetimes.assign(m_resources.size(), {FrameResourceHandle::Invalid, FrameResourceHandle::Invalid});

	// 依存解析・Culling・寿命は低水準RHI::RenderGraphへ委譲する（二重実装しない）。
	// D3D11では論理State遷移Barrierは不要なため状態はUndefinedで渡し、
	// Binding Hazardは本クラスがAccess種別から導出する。
	RHI::RenderGraph graph;
	std::vector<RHI::RenderGraphResource> graphResources;
	graphResources.reserve(m_resources.size());
	for(const Resource& resource : m_resources){
		const RHI::RenderGraphResource handle = graph.AddResource(resource.name);
		// Import / Persistentへの書込は外部から観測される副作用 → Pass Cullingの根。
		if(resource.origin != FrameResourceOrigin::Transient) graph.MarkOutput(handle);
		graphResources.push_back(handle);
	}
	for(const Pass& pass : m_passes){
		graph.AddPass(
			pass.name,
			pass.cullable ? RHI::RenderGraphPassFlags::Cullable : RHI::RenderGraphPassFlags::None,
			[&](RHI::RenderGraphPassBuilder& builder){
				for(const auto& access : pass.accesses){
					if(access.resource.index >= graphResources.size()) continue;
					const RHI::RenderGraphResource resource = graphResources[access.resource.index];
					switch(ToGraphAccess(access.access)){
						case RHI::RenderGraphAccessType::Read: builder.Read(resource); break;
						case RHI::RenderGraphAccessType::Write: builder.Write(resource); break;
						case RHI::RenderGraphAccessType::ReadWrite: builder.ReadWrite(resource); break;
					}
				}
			},
			{}
		);
	}
	if(!graph.Compile()){
		m_error = graph.Error();
		m_compiled = false;
		return false;
	}

	m_executionOrder = graph.ExecutionOrder();
	for(uint32_t passIndex = 0; passIndex < m_passes.size(); ++passIndex){
		m_passes[passIndex].culled = graph.IsPassCulled(passIndex);
		m_dependencies[passIndex] = graph.DependenciesForPass(passIndex);
	}
	for(uint32_t index = 0; index < m_resources.size(); ++index){
		const RHI::RenderGraphResourceLifetime& lifetime = graph.Lifetime(graphResources[index]);
		if(lifetime.IsUsed()){
			m_lifetimes[index] = {lifetime.firstExecutionIndex, lifetime.lastExecutionIndex};
		}
	}

	// Transient割当（寿命Aliasing）。
	using Pool = RenderFrameGraphRuntime::TransientPool;
	std::vector<Pool::Request> requests;
	std::vector<uint32_t> requestResource;
	m_transientBytesRequested = 0;
	for(uint32_t index = 0; index < m_resources.size(); ++index){
		Resource& resource = m_resources[index];
		if(resource.origin != FrameResourceOrigin::Transient) continue;
		resource.views = {};
		resource.physicalSlot = FrameResourceHandle::Invalid;
		resource.aliased = false;
		if(m_lifetimes[index].first == FrameResourceHandle::Invalid) continue;
		requests.push_back({resource.desc, m_lifetimes[index].first, m_lifetimes[index].second});
		requestResource.push_back(index);
		m_transientBytesRequested += resource.desc.ByteSizeEstimate();
	}
	ID3D11Device* device = m_runtime.Device();
	const std::string viewName = m_viewName;
	const std::vector<uint32_t> slots = m_runtime.Pool().Assign(requests,
		[device, viewName](const RHI::FrameResourceDesc& desc){
			const std::string name = "FrameGraph.Transient." + desc.ToString();
			return RHI::CreateD3D11FrameResource(device, desc, name.c_str());
		});
	std::vector<uint32_t> slotUse;
	m_transientBytesPhysical = 0;
	for(size_t request = 0; request < slots.size(); ++request){
		Resource& resource = m_resources[requestResource[request]];
		resource.physicalSlot = slots[request];
		if(slots[request] == Pool::InvalidSlot){
			m_error = resource.name + ": transient allocation failed (" + resource.desc.ToString() + ")";
			continue;
		}
		if(RHI::D3D11FramePhysicalResource* physical = m_runtime.Pool().Get(slots[request])){
			resource.views = physical->Views();
		}
		if(std::find(slotUse.begin(), slotUse.end(), slots[request]) != slotUse.end()){
			resource.aliased = true;
			for(size_t other = 0; other < request; ++other){
				if(slots[other] == slots[request]) m_resources[requestResource[other]].aliased = true;
			}
		}
		else{
			slotUse.push_back(slots[request]);
			m_transientBytesPhysical += resource.desc.ByteSizeEstimate();
		}
	}

	BuildHazards();
	m_compiled = m_error.empty();
	return m_compiled;
}

void RenderFrameGraph::BuildHazards(){
	std::vector<BindState> state(m_resources.size(), BindState::Unknown);
	for(Pass& pass : m_passes) pass.hazards.clear();

	for(uint32_t passIndex : m_executionOrder){
		Pass& pass = m_passes[passIndex];
		auto add = [&pass](FrameResourceHandle resource, FrameHazardOp op){
			for(const Hazard& hazard : pass.hazards){
				if(hazard.resource == resource && hazard.op == op) return;
			}
			pass.hazards.push_back({resource, op});
		};
		for(const auto& access : pass.accesses){
			BindState& current = state[access.resource.index];
			switch(access.access){
				case FrameAccess::ShaderRead:
					if(current == BindState::Unknown || current == BindState::Output) add(access.resource, FrameHazardOp::UnbindOutput);
					if(current == BindState::Unknown || current == BindState::UnorderedAccess) add(access.resource, FrameHazardOp::UnbindUnorderedAccess);
					current = BindState::ShaderRead;
					break;
				case FrameAccess::RenderTarget:
				case FrameAccess::DepthWrite:
				case FrameAccess::DepthRead:
					if(current == BindState::Unknown || current == BindState::ShaderRead) add(access.resource, FrameHazardOp::UnbindShaderResource);
					if(current == BindState::Unknown || current == BindState::UnorderedAccess) add(access.resource, FrameHazardOp::UnbindUnorderedAccess);
					current = BindState::Output;
					break;
				case FrameAccess::UnorderedAccess:
					if(current == BindState::Unknown || current == BindState::ShaderRead) add(access.resource, FrameHazardOp::UnbindShaderResource);
					if(current == BindState::Unknown || current == BindState::Output) add(access.resource, FrameHazardOp::UnbindOutput);
					current = BindState::UnorderedAccess;
					break;
				case FrameAccess::CopySource:
				case FrameAccess::CopyDest:
					// D3D11のCopyはBindingと競合しない。Bind状態は変えない。
					break;
			}
		}
	}
}

void RenderFrameGraph::ApplyHazards(ID3D11DeviceContext* context, Pass& pass){
	// Pass毎に種類別へまとめ、Binding問い合わせはStage毎に1回だけ行う。
	pass.hazardUnbinds = 0;
	if(pass.hazards.empty()) return;
	std::array<std::vector<ID3D11Resource*>, 3> targets;
	for(const Hazard& hazard : pass.hazards){
		ID3D11Resource* resource = m_resources[hazard.resource.index].views.resource;
		if(resource) targets[static_cast<size_t>(hazard.op)].push_back(resource);
	}
	pass.hazardUnbinds += RHI::D3D11UnbindShaderResources(context,
		targets[static_cast<size_t>(FrameHazardOp::UnbindShaderResource)]);
	pass.hazardUnbinds += RHI::D3D11UnbindOutputs(context,
		targets[static_cast<size_t>(FrameHazardOp::UnbindOutput)]);
	pass.hazardUnbinds += RHI::D3D11UnbindUnorderedAccess(context,
		targets[static_cast<size_t>(FrameHazardOp::UnbindUnorderedAccess)]);
}

RenderTarget* RenderFrameGraph::EnsureLegacyTarget(uint32_t index){
	Resource& resource = m_resources[index];
	if(resource.legacyTarget) return resource.legacyTarget;
	auto target = std::make_unique<RenderTarget>();
	if(resource.views.resource){
		resource.views.resource->QueryInterface(__uuidof(ID3D11Texture2D),
			reinterpret_cast<void**>(target->tex.GetAddressOf()));
	}
	target->srv = resource.views.srv;
	target->rtv = resource.views.rtv;
	target->dsv = resource.views.dsv;
	target->size = Vector2(static_cast<float>(resource.views.width), static_cast<float>(resource.views.height));
	target->type = (resource.views.dsv && !resource.views.rtv)
		? RENDERTARGET_TYPE_DEPTH
		: RENDERTARGET_TYPE_COLOR_NO_DSV;
	resource.legacyTarget = target.get();
	m_legacyTargets.push_back(std::move(target));
	return resource.legacyTarget;
}

bool RenderFrameGraph::Execute(GraphicsContext* graphics, GpuPassTimingProfiler* profiler){
	if(!m_compiled && !Compile()) return false;
	ID3D11DeviceContext* context = graphics ? graphics->GetDeviceContext() : nullptr;
	if(!context){
		m_error = "RenderFrameGraph: no device context.";
		return false;
	}

	RenderFramePassContext passContext;
	passContext.m_graph = this;
	passContext.m_context = context;
	passContext.m_graphics = graphics;

	for(uint32_t passIndex : m_executionOrder){
		Pass& pass = m_passes[passIndex];
		ApplyHazards(context, pass);
		RHI::D3D11PassMarker marker(context, pass.wideName);
		std::optional<ScopedGpuPassTiming> groupTiming;
		if(profiler && pass.timingGroup){
			groupTiming.emplace(*profiler, context, *pass.timingGroup);
		}
		std::optional<ScopedGpuNamedPassTiming> namedTiming;
		if(profiler){
			namedTiming.emplace(*profiler, context, m_viewName + "/" + pass.name);
		}
		if(pass.execute){
			PROFILE_SCOPE_DYNAMIC(pass.name);   // CPU 側の描画発行時間 (GPU 時間は GpuPassTimingProfiler)
			pass.execute(passContext);
		}
	}
	// View単位でCommandをGPUへ送る。D3D11のTimestampは実際にFlushされるまでGPUで実行されないため、
	// 送らないとこのViewのPass計測区間が、Present前に積まれるEditor UI構築等のCPU時間まで含んでしまう
	// （CPU-boundなDebug Frameで「Shadowが0.7 s」と見えた原因）。GPUも早く仕事を始められる。
	context->Flush();
	return true;
}

RenderFrameGraphDebugSnapshot RenderFrameGraph::BuildDebugSnapshot() const {
	RenderFrameGraphDebugSnapshot snapshot;
	snapshot.viewName = m_viewName;
	snapshot.error = m_error;
	snapshot.transientBytesRequested = m_transientBytesRequested;
	snapshot.transientBytesPhysical = m_transientBytesPhysical;

	std::vector<uint32_t> executionIndexOf(m_passes.size(), FrameResourceHandle::Invalid);
	for(uint32_t order = 0; order < m_executionOrder.size(); ++order){
		executionIndexOf[m_executionOrder[order]] = order;
	}

	auto resourceName = [this](FrameResourceHandle handle) -> const std::string& {
		static const std::string invalid = "<invalid>";
		return handle.index < m_resources.size() ? m_resources[handle.index].name : invalid;
	};

	for(uint32_t passIndex = 0; passIndex < m_passes.size(); ++passIndex){
		const Pass& pass = m_passes[passIndex];
		RenderFrameGraphPassDebug debug;
		debug.name = pass.name;
		debug.culled = pass.culled;
		debug.executionIndex = executionIndexOf[passIndex];
		debug.hazardUnbinds = pass.hazardUnbinds;
		for(const auto& access : pass.accesses){
			if(!debug.accesses.empty()) debug.accesses += ", ";
			debug.accesses += resourceName(access.resource);
			debug.accesses += ":";
			debug.accesses += FrameAccessName(access.access);
		}
		for(const Hazard& hazard : pass.hazards){
			if(!debug.hazards.empty()) debug.hazards += ", ";
			debug.hazards += HazardName(hazard.op);
			debug.hazards += " ";
			debug.hazards += resourceName(hazard.resource);
		}
		if(passIndex < m_dependencies.size()){
			for(uint32_t dependency : m_dependencies[passIndex]){
				if(!debug.dependencies.empty()) debug.dependencies += ", ";
				debug.dependencies += m_passes[dependency].name;
			}
		}
		snapshot.passes.push_back(std::move(debug));
	}
	std::sort(snapshot.passes.begin(), snapshot.passes.end(),
		[](const RenderFrameGraphPassDebug& lhs, const RenderFrameGraphPassDebug& rhs){
			return lhs.executionIndex < rhs.executionIndex;
		});

	for(uint32_t index = 0; index < m_resources.size(); ++index){
		const Resource& resource = m_resources[index];
		RenderFrameGraphResourceDebug debug;
		debug.name = resource.name;
		debug.origin = resource.origin;
		debug.desc = resource.origin == FrameResourceOrigin::Imported
			? std::to_string(resource.views.width) + "x" + std::to_string(resource.views.height) + " (imported)"
			: resource.desc.ToString();
		debug.bytes = resource.origin == FrameResourceOrigin::Imported ? 0 : resource.desc.ByteSizeEstimate();
		debug.firstExecution = index < m_lifetimes.size() ? m_lifetimes[index].first : FrameResourceHandle::Invalid;
		debug.lastExecution = index < m_lifetimes.size() ? m_lifetimes[index].second : FrameResourceHandle::Invalid;
		debug.physicalSlot = resource.physicalSlot;
		debug.aliased = resource.aliased;
		snapshot.resources.push_back(std::move(debug));
	}
	return snapshot;
}
