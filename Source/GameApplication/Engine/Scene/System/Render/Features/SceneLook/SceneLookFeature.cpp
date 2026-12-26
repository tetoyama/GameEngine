// =======================================================================
//
// SceneLookFeature.cpp
//
// リニア HDR の描画と画作り (Render Feature 契約: Rendering_Roadmap.md §4)。Player / Editor の両 View で動く。
//
//   BeforeLighting   : SceneLook.AO / AOBlur   半解像度の GTAO → 全解像度、太陽の接触影 (t26)
//                      SceneLook.Bind          b7 / t25 / t27
//   AfterLighting    : SceneLook.Indirect*     画面内の間接光 (半解像度) → SceneColor へ足す
//                      SceneLook.FogLight      霧に差す光 (半解像度、影の Atlas を読む)
//                      SceneLook.SkyFog        背景の空と霧 (Forward の前なので半透明の後ろにも出る)
//   EndView          : SceneLook.Unbind
//
//   Bloom・露出・色調整・トーンマップ・AA は、この後の Camera PostEffect Graph (PostGraphRenderer) のノードが行う。
//
// =======================================================================
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <d3d11.h>

#include "Graphics/graphicsContext.h"
#include "System/Render/RenderSystem/RenderQuality.h"
#include "SceneLookRuntime.h"
#include "Shader/worldLightDefine.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFeature.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameGraph.h"
#include "System/Render/RenderSystem/FrameGraph/RenderFrameView.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"

class SceneLookFeature final : public IRenderFeature {
public:
	const char* Name() const override { return "SceneLook"; }
	RenderStageMask Stages() const override {
		return RenderStageBit(RenderStage::BeforeLighting) | RenderStageBit(RenderStage::AfterLighting) | RenderStageBit(RenderStage::EndView);
	}
	// TAA (Order 0) と Probe (Order 10) の後。
	int Order(RenderStage) const override { return 100; }
	bool IsEnabled(const RenderFrameView& view) const override {
		return SceneLookRuntime::Instance().Active() && view.passContext;
	}

	void AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view) override {
		switch(stage){
		case RenderStage::BeforeLighting: AddLightingInputs(graph, view); break;
		case RenderStage::AfterLighting:
			AddIndirectLight(graph, view);
			AddSky(graph, view);
			break;
		case RenderStage::EndView:
			graph.AddPass("SceneLook.Unbind", [](RenderFramePassBuilder&){},
				[](RenderFramePassContext& pass){ SceneLookRuntime::Instance().BindDisabled(pass.Context()); });
			break;
		default: break;
		}
	}

private:
	using Shader = SceneLookRuntime::Shader;

	// 全画面の 1 Pass。constants は Setup 時の値を写して持つ。
	static void AddFullscreen(RenderFrameGraph& graph, const char* name, Shader shader, const CbSceneLook& constants,
		std::vector<FrameResourceHandle> inputs, FrameResourceHandle output, uint32_t width, uint32_t height, bool add = false){
		graph.AddPass(name,
			[&](RenderFramePassBuilder& builder){
				for(FrameResourceHandle input : inputs) builder.ReadTexture(input);
				builder.WriteRenderTarget(output);
			},
			[shader, constants, inputs, output, width, height, add](RenderFramePassContext& pass){
				SceneLookRuntime& runtime = SceneLookRuntime::Instance();
				ID3D11DeviceContext* dc = pass.Context();
				ID3D11RenderTargetView* rtv = pass.RTV(output);
				dc->OMSetRenderTargets(1, &rtv, nullptr);
				runtime.Upload(dc, constants);
				runtime.BeginFullscreen(*pass.Graphics(), width, height);
				if(add) runtime.BeginAdd(*pass.Graphics());
				ID3D11ShaderResourceView* srvs[5] = {};
				const UINT count = static_cast<UINT>((std::min)(inputs.size(), std::size(srvs)));
				for(UINT index = 0; index < count; ++index) srvs[index] = pass.SRV(inputs[index]);
				dc->PSSetShaderResources(0, count, srvs);
				pass.Graphics()->DrawQuad(runtime.Get(shader), nullptr);
				ID3D11ShaderResourceView* nulls[std::size(srvs)] = {};
				dc->PSSetShaderResources(0, count, nulls);
				if(add) runtime.EndAdd(*pass.Graphics());
			});
	}

	// Lighting の結果を光源とみなし、面から面へ 1 回跳ね返る光を足す。空と霧、半透明より前。
	static void AddIndirectLight(RenderFrameGraph& graph, RenderFrameView& view){
		const CbSceneLook* shared = view.GetBlackboard<CbSceneLook>();
		if(!shared || SceneLookRuntime::Instance().Look().giIntensity <= 0.001f || !render::CurrentQuality().indirectLight) return;
		CbSceneLook constants = *shared;
		// 場面全体の間接光が大まかな跳ね返りを持つ間は、細かい所の分だけを足す。
		if(view.GetBlackboard<CbWorldLight>()) constants.SceneLookIndirect.y *= 0.4f;
		const uint32_t width = (std::max)(1u, view.width / 2);
		const uint32_t height = (std::max)(1u, view.height / 2);
		const FrameResourceHandle color = view.Get(FrameResource::SceneColor);
		const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
		const FrameResourceHandle normal = view.Get(FrameResource::GBufferNormal);
		const auto target = [&](const char* name){
			return graph.CreateTexture(name, RHI::FrameResourceDesc::Texture(width, height, RHI::Format::RGBA16_Float));
		};
		const FrameResourceHandle raw = target("SceneLook.Indirect"), near4 = target("SceneLook.IndirectNear"), smooth = target("SceneLook.IndirectSmooth");
		AddFullscreen(graph, "SceneLook.Indirect", Shader::IndirectLight, constants, {depth, normal, color}, raw, width, height);
		constants.SceneLookIndirect.z = 1.0f;
		AddFullscreen(graph, "SceneLook.IndirectBlur1", Shader::IndirectLightBlur, constants, {raw, normal}, near4, width, height);
		constants.SceneLookIndirect.z = 4.0f;
		AddFullscreen(graph, "SceneLook.IndirectBlur2", Shader::IndirectLightBlur, constants, {near4, normal}, smooth, width, height);
		AddFullscreen(graph, "SceneLook.IndirectApply", Shader::IndirectLightApply, constants,
			{smooth, depth, view.Get(FrameResource::GBufferAlbedo), view.Get(FrameResource::GBufferMaterial), view.Get(FrameResource::GBufferParam)},
			color, view.width, view.height, true);
	}

	void AddLightingInputs(RenderFrameGraph& graph, RenderFrameView& view){
		SceneLookRuntime& runtime = SceneLookRuntime::Instance();
		CbSceneLook constants = runtime.MakeViewConstants(*view.passContext, view.width, view.height, view.frameIndex);

		if((runtime.Look().aoIntensity > 0.001f || runtime.HasContactShadow()) && render::CurrentQuality().ambientOcclusion){
			if(runtime.HasContactShadow()) constants.SceneLookFlags |= SCENE_LOOK_FLAG_CONTACT;
			const uint32_t halfWidth = (std::max)(1u, view.width / 2);
			const uint32_t halfHeight = (std::max)(1u, view.height / 2);
			const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
			const FrameResourceHandle half = graph.CreateTexture("SceneLook.AOHalf",
				RHI::FrameResourceDesc::Texture(halfWidth, halfHeight, RHI::Format::RG16_Float));
			const FrameResourceHandle full = graph.CreateTexture("SceneLook.AO",
				RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RG8_UNorm));
			AddFullscreen(graph, "SceneLook.AO", Shader::AmbientOcclusion, constants,
				{depth, view.Get(FrameResource::GBufferNormal)}, half, halfWidth, halfHeight);
			AddFullscreen(graph, "SceneLook.AOBlur", Shader::AmbientOcclusionBlur, constants,
				{half, depth, view.Get(FrameResource::GBufferNormal)}, full, view.width, view.height);
			view.AddLightingInput(SceneLookSlot_AmbientOcclusion, full);
			constants.SceneLookFlags |= SCENE_LOOK_FLAG_AO;
		}

		// 後段の Pass が同じ View の定数を使えるように渡す。
		view.SetBlackboard<CbSceneLook>(std::make_shared<CbSceneLook>(constants));
		graph.AddPass("SceneLook.Bind", [](RenderFramePassBuilder&){},
			[constants](RenderFramePassContext& pass){
				SceneLookRuntime::Instance().Upload(pass.Context(), constants);
				pass.Graphics()->SetBlendMode(BlendMode::None);
				pass.Graphics()->SetDepthMode(DepthMode::Write);
			});

		if(runtime.DrawsSky()){
			RHI::D3D11FrameViews irradiance;
			irradiance.resource = runtime.IrradianceTexture();
			irradiance.srv = runtime.IrradianceSrv();
			view.AddLightingInput(SceneLookSlot_Irradiance, graph.Import("SceneLook.Irradiance", irradiance));
			RHI::D3D11FrameViews specular;
			specular.resource = runtime.SpecularTexture();
			specular.srv = runtime.SpecularSrv();
			view.AddLightingInput(SceneLookSlot_Specular, graph.Import("SceneLook.Specular", specular));
		}
	}

	void AddSky(RenderFrameGraph& graph, RenderFrameView& view){
		SceneLookRuntime& runtime = SceneLookRuntime::Instance();
		if(!runtime.DrawsSky() && !runtime.HasFog()) return;
		const FrameResourceHandle fogLight = AddFogLight(graph, view);
		const FrameResourceHandle color = view.Get(FrameResource::SceneColor);
		const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
		const uint32_t width = view.width;
		const uint32_t height = view.height;
		graph.AddPass("SceneLook.SkyFog",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(depth);
				if(fogLight) builder.ReadTexture(fogLight);
				builder.WriteRenderTarget(color);
			},
			[color, depth, fogLight, width, height](RenderFramePassContext& pass){
				SceneLookRuntime::Instance().DrawSky(*pass.Graphics(), pass.RTV(color), pass.SRV(depth),
					fogLight ? pass.SRV(fogLight) : nullptr, width, height);
			});
	}

	// 霧の中を進みながら、影の届いていない所のライトを集める。無い Scene では Pass ごと作らない。
	static FrameResourceHandle AddFogLight(RenderFrameGraph& graph, RenderFrameView& view){
		CbSceneLook* constants = view.GetBlackboard<CbSceneLook>();
		if(!constants || !SceneLookRuntime::Instance().HasFogLight() || !render::CurrentQuality().fogLight) return {};
		constants->SceneLookFlags |= SCENE_LOOK_FLAG_FOG_LIGHT;
		const uint32_t width = (std::max)(1u, view.width / 2);
		const uint32_t height = (std::max)(1u, view.height / 2);
		const FrameResourceHandle depth = view.Get(FrameResource::SceneDepth);
		const FrameResourceHandle shadow = view.Get(FrameResource::ShadowAtlas);
		const FrameResourceHandle output = graph.CreateTexture("SceneLook.FogLight",
			RHI::FrameResourceDesc::Texture(width, height, RHI::Format::RGBA16_Float));
		std::vector<RenderLightingInput> clusters;
		for(const RenderLightingInput& input : view.LightingInputs()){
			if(input.slot == LightingInputSlot_ClusterLights || input.slot == LightingInputSlot_ClusterGrid ||
				input.slot == LightingInputSlot_ClusterIndices) clusters.push_back(input);
		}
		graph.AddPass("SceneLook.FogLight",
			[&](RenderFramePassBuilder& builder){
				builder.ReadTexture(depth);
				builder.ReadTexture(shadow);
				for(const RenderLightingInput& input : clusters) builder.ReadBuffer(input.resource);
				builder.WriteRenderTarget(output);
			},
			[constants = *constants, depth, shadow, output, clusters, width, height](RenderFramePassContext& pass){
				SceneLookRuntime& runtime = SceneLookRuntime::Instance();
				ID3D11DeviceContext* dc = pass.Context();
				ID3D11RenderTargetView* rtv = pass.RTV(output);
				dc->OMSetRenderTargets(1, &rtv, nullptr);
				runtime.Upload(dc, constants);
				runtime.BeginFullscreen(*pass.Graphics(), width, height);
				runtime.BindShadowSampler(dc);
				auto bind = [&](UINT slot, ID3D11ShaderResourceView* srv){ dc->PSSetShaderResources(slot, 1, &srv); };
				bind(LightingSlot_ShadowMap, pass.SRV(shadow));
				bind(PostEffectGBufferSlot_Start, pass.SRV(depth));
				for(const RenderLightingInput& input : clusters) bind(input.slot, pass.SRV(input.resource));
				pass.Graphics()->DrawQuad(runtime.Get(Shader::FogLight), nullptr);
				bind(LightingSlot_ShadowMap, nullptr);
				bind(PostEffectGBufferSlot_Start, nullptr);
				for(const RenderLightingInput& input : clusters) bind(input.slot, nullptr);
			});
		return output;
	}

};

RENDER_FEATURE_REGISTER(SceneLookFeature);
