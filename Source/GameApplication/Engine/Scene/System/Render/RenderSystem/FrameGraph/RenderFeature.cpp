// =======================================================================
// RenderFeature.cpp
// =======================================================================
#include "RenderFeature.h"

#include <algorithm>

#include "RenderFrameView.h"

const char* RenderStageName(RenderStage stage) noexcept {
	switch(stage){
		case RenderStage::BeginView: return "BeginView";
		case RenderStage::BeforeGBuffer: return "BeforeGBuffer";
		case RenderStage::AfterGBuffer: return "AfterGBuffer";
		case RenderStage::AfterShadow: return "AfterShadow";
		case RenderStage::BeforeLighting: return "BeforeLighting";
		case RenderStage::AfterLighting: return "AfterLighting";
		case RenderStage::AfterForward: return "AfterForward";
		case RenderStage::AfterPostProcess: return "AfterPostProcess";
		case RenderStage::EndView: return "EndView";
		case RenderStage::Count: break;
	}
	return "?";
}

const char* FrameResourceName(FrameResource resource) noexcept {
	switch(resource){
		case FrameResource::SceneColor: return "SceneColor";
		case FrameResource::SceneColorDepth: return "SceneColorDepth";
		case FrameResource::SceneDepth: return "SceneDepth";
		case FrameResource::GBufferAlbedo: return "GBufferAlbedo";
		case FrameResource::GBufferNormal: return "GBufferNormal";
		case FrameResource::GBufferPosition: return "GBufferPosition";
		case FrameResource::GBufferMaterial: return "GBufferMaterial";
		case FrameResource::GBufferEmissive: return "GBufferEmissive";
		case FrameResource::GBufferParam: return "GBufferParam";
		case FrameResource::ShadowAtlas: return "ShadowAtlas";
		case FrameResource::Velocity: return "Velocity";
		case FrameResource::PostOutput: return "PostOutput";
		case FrameResource::Count: break;
	}
	return "?";
}

namespace {
std::vector<RenderFeatureRegistry::Entry>& MutableEntries(){
	// 静的初期化順に依存しないよう関数内staticで保持する。
	static std::vector<RenderFeatureRegistry::Entry> entries;
	return entries;
}
} // namespace

bool RenderFeatureRegistry::Register(const char* name, Factory factory){
	auto& entries = MutableEntries();
	for(const Entry& entry : entries){
		if(entry.name == name) return false;
	}
	entries.push_back({name ? name : "", std::move(factory)});
	return true;
}

const std::vector<RenderFeatureRegistry::Entry>& RenderFeatureRegistry::Entries(){
	return MutableEntries();
}

void RunRenderFeatureStage(
	std::vector<std::unique_ptr<IRenderFeature>>& features,
	const std::vector<std::string>& disabledFeatures,
	RenderStage stage,
	RenderFrameGraph& graph,
	RenderFrameView& view
){
	std::vector<IRenderFeature*> active;
	for(const auto& feature : features){
		if(!feature) continue;
		if((feature->Stages() & RenderStageBit(stage)) == 0) continue;
		if(std::find(disabledFeatures.begin(), disabledFeatures.end(), feature->Name()) != disabledFeatures.end()) continue;
		if(!feature->IsEnabled(view)) continue;
		active.push_back(feature.get());
	}
	std::stable_sort(active.begin(), active.end(), [stage](IRenderFeature* lhs, IRenderFeature* rhs){
		return lhs->Order(stage) < rhs->Order(stage);
	});
	for(IRenderFeature* feature : active){
		if(stage == RenderStage::BeginView) feature->OnBeginView(view);
		else feature->AddPasses(stage, graph, view);
	}
}
