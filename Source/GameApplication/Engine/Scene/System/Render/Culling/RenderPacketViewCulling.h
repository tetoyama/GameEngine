// =======================================================================
//
// RenderPacketViewCulling.h
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include <DirectXMath.h>

#include "CullingContentRevision.h"
#include "CullingFrustumRuntime.h"
#include "CullingVisibilityBuilder.h"
#include "Scene/System/Render/Lod/LodRuntime.h"
#include "Scene/System/Render/RenderSystem/RenderPacket/RenderPacketBuffer.h"

struct RenderPacketCullingView {
	Entity camera{};
	CullingViewKind kind = CullingViewKind::Custom;
	std::uint32_t instanceID = 0;
	DirectX::XMMATRIX viewProjection = DirectX::XMMatrixIdentity();
	// CPU Frustum Near/Far-plane culling policy. This is independent from the
	// GPU rasterizer's DepthClipEnable state.
	bool depthClipEnabled = true;
	// ISSUE-064: LOD 判定の視点。valid=false なら LOD Group は LOD0 (または Preview Level) を描く。
	LodViewParams lod{};
	// true: Dither Cross-fade 用に Fade 中の両 Level を通す (GBuffer 通常経路だけ)。
	// false: Fade 帯の中央で切り替える Hard switch。
	bool lodDither = false;
};

namespace RenderPacketViewCulling {

inline bool HasStableViewIdentity(
	const RenderPacketCullingView& view
) noexcept {
	if(view.camera) return true;
	return view.kind == CullingViewKind::Shadow && view.instanceID != 0;
}

inline CullingViewKey MakeViewKey(
	std::uint32_t sceneContextID,
	const RenderPacketCullingView& view
) noexcept {
	return {
		sceneContextID,
		view.camera,
		view.kind,
		view.instanceID
	};
}

inline CullingFrustum BuildFrustum(
	const RenderPacketCullingView& view
) noexcept {
	CullingFrustum frustum =
		CullingFrustumRuntime::FromViewProjection(view.viewProjection);
	if(view.kind == CullingViewKind::Shadow && !view.depthClipEnabled){
		// CPU Shadow Caster Culling is intentionally conservative for every
		// projection type. Point / Spot may use GPU DepthClipEnable=true, while
		// CPU Near/Far rejection stays disabled so a boundary-touching caster
		// bound is not removed before triangle-level clipping.
		frustum.planes[4] = {};
		frustum.planes[5] = {};
	}
	return frustum;
}

// SceneContext毎のFrame内Culling候補Cache（RenderWorldが所有）。
struct CullingCandidateCache {
	std::vector<std::pair<const SceneContext*, CullingVisibilityBuilder::CullingCandidateList>> scenes;

	const CullingVisibilityBuilder::CullingCandidateList& Get(
		SceneContext& context,
		std::uint64_t serial
	){
		// ISSUE-052: Boundsの内容と対象集合が前回と同じなら、候補一覧をFrameを跨いで使う。
		const std::uint64_t contentRevision =
			CullingContentRevision::Get(*context.component);
		for(auto& [scene, list] : scenes){
			if(scene != &context) continue;
			const bool sameContent = contentRevision != 0 &&
				list.contentRevision == contentRevision;
			if(!list.valid || list.registry != context.component ||
				(list.serial != serial && !sameContent)){
				CullingVisibilityBuilder::BuildCandidates(list, *context.component, serial);
			}
			list.serial = serial;
			list.contentRevision = contentRevision;
			return list;
		}
		scenes.emplace_back(&context, CullingVisibilityBuilder::CullingCandidateList{});
		CullingVisibilityBuilder::BuildCandidates(scenes.back().second, *context.component, serial);
		scenes.back().second.contentRevision = contentRevision;
		return scenes.back().second;
	}

	void Clear() noexcept { scenes.clear(); }
};

inline void Prepare(
	CullingVisibilitySet& visibility,
	const RenderPacketFrameBuffer& packets,
	const RenderPacketCullingView& view,
	CullingCandidateCache* candidateCache = nullptr
){
	if(visibility.FrameSerial() != packets.Generation()){
		visibility.BeginFrame(packets.Generation());
	}
	if(!HasStableViewIdentity(view)) return;

	const CullingFrustum frustum = BuildFrustum(view);
	std::vector<SceneContext*> preparedScenes;

	for(const RenderPacket& packet : packets.Packets()){
		SceneContext* context = packet.bindings.sceneContext;
		if(!context || !context->component || context->contextID == 0) continue;
		if(std::find(preparedScenes.begin(), preparedScenes.end(), context) !=
			preparedScenes.end()){
			continue;
		}
		preparedScenes.push_back(context);

		const CullingViewKey key = MakeViewKey(context->contextID, view);
		if(visibility.HasView(key)) continue;

		if(candidateCache){
			CullingVisibilityBuilder::BuildViewFromCandidates(
				visibility,
				key,
				frustum,
				candidateCache->Get(*context, packets.Generation()),
				context->storageConfig.visibleEntityReserve,
				context->storageConfig.allowRuntimeGrowth
			);
			continue;
		}
		CullingVisibilityBuilder::BuildView(
			visibility,
			key,
			frustum,
			*context->component,
			context->storageConfig.visibleEntityReserve,
			context->storageConfig.allowRuntimeGrowth
		);
	}
}

inline bool ShouldRender(
	const CullingVisibilitySet& visibility,
	const RenderPacketCullingView& view,
	const RenderPacket& packet
){
	SceneContext* context = packet.bindings.sceneContext;
	if(!context || !context->component) return false;
	if(LodRuntime::HasGroups()){
		const LodMath::MemberDraw lod =
			LodRuntime::Evaluate(packet.sceneContextID, packet.entity, view.lod);
		if(!(view.lodDither ? lod.visible : lod.dominant)) return false;
	}
	if(!HasStableViewIdentity(view)) return true;

	return CullingVisibilityBuilder::ShouldRender(
		visibility,
		MakeViewKey(packet.sceneContextID, view),
		packet.entity,
		*context->component
	);
}

} // namespace RenderPacketViewCulling
