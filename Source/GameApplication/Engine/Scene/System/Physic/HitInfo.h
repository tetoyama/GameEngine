// =======================================================================
//
// HitInfo.h
//
// =======================================================================
#pragma once
#include "../../Reference/EntityRef.h"
#include "PhysicsQuery.h"
#include <cstdint>

// コリジョン・トリガーイベントの情報
// スクリプトへは PhysicSystem::CollisionEventDispatch (メインスレッド) から
// フレーム安定バッファ経由で配送される。PhysX コールバック内からは呼ばれない。
//
// 方向の規約: normal / impulse は「other から self へ」向き
// (self が other から受けた押し出し方向)。
struct HitInfo {
	EntityRef other;      // 衝突した相手エンティティへの安全なリファレンス
	uint32_t  layer = 0;  // 相手コライダのレイヤービット (生のレイヤーワード)

	EntityRef           self;            // このイベントを受け取ったエンティティ
	PhysicsColliderInfo selfCollider;
	PhysicsColliderInfo otherCollider;
	bool                isTrigger = false;
	PhysicsContactPhase phase = PhysicsContactPhase::Begin;

	// 接触情報 (Collision 系のみ。Trigger / Exit では contactCount == 0)
	Vector3             point;           // 先頭接触点 (ワールド)
	Vector3             normal;          // 平均法線 other -> self
	Vector3             impulse;         // self が受けた合計インパルス
	uint32_t            contactCount = 0;
	uint32_t            pointCount = 0;
	PhysicsContactPoint contacts[kPhysicsMaxContactPoints]{};
};
