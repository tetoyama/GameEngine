// =======================================================================
//
// PhysicsScriptAPI.h
//
// Script DLL から物理を使う API Table ("engine.physics")。Script からは下の PhysicsAPI を使う:
//
//   #include "Scene/System/Physic/PhysicsScriptAPI.h"
//   const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
//   if(const auto hit = physics.Raycast(position, {0, -1, 0}, 2.0f)) ...   // 真下に何があるか
//   const auto move = physics.MoveCharacter(velocity * dt, dt);            // CharacterControllerComponent を動かす
//   for(const ScriptPhysicsContact& touch : physics.Contacts()) ...        // 直前の物理の 1 歩で触れた相手
//
// 動かす処理と Contacts() は OnFixedUpdate から呼ぶ。拡張は末尾への追加だけ。追加したら kTableVersion を上げる。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <vector>

#include "Backends/myVector3.h"
#include "Scene/Entity/Entity.h"
#include "Scene/Reference/EntityRef.h"
#include "Scene/scene.h"

struct ScriptPhysicsHit {
	Entity entity{};                // 無効なら Entity ではない物
	Vector3 point, normal;
	float distance = 0.0f;
	uint8_t hit = 0;
	explicit operator bool() const { return hit != 0; }
};

enum class ScriptContactPhase : uint8_t { Enter = 0, Stay = 1, Exit = 2 };
struct ScriptPhysicsContact {
	Entity other{};
	Vector3 normal;                 // 相手から自分へ (Trigger と Exit では 0)
	Vector3 impulse;                // 自分が受けた力積
	ScriptContactPhase phase = ScriptContactPhase::Enter;
	uint8_t isTrigger = 0;
};

struct ScriptPhysicsAPI {
	uint32_t structSize;
	// direction の長さは問わない。ignore (0 なら無し) は調べる本人など。layerMask は Physics Layer の Bit。当たれば 1。
	uint8_t (*raycast)(SceneContext* scene, const Vector3* origin, const Vector3* direction, float maxDistance, Entity ignore, uint32_t layerMask, ScriptPhysicsHit* out);
	// 重なっている Entity を out へ capacity まで書き、見つけた数を返す。includeTriggers = 1 なら Trigger も。
	uint32_t (*overlapSphere)(SceneContext* scene, const Vector3* center, float radius, Entity ignore, uint32_t layerMask, uint8_t includeTriggers, Entity* out, uint32_t capacity);
	// CharacterControllerComponent を、壁と段差に従って動かす。当たった向きの Bit (1 = 横、2 = 上、4 = 下) を返す。
	uint8_t (*moveCharacter)(SceneContext* scene, Entity entity, const Vector3* displacement, float dt);
	uint8_t (*teleportCharacter)(SceneContext* scene, Entity entity, const Vector3* position);
	// Dynamic の ColliderComponent。遊び始めて最初の物理の 1 歩までは、まだ無いので 0。
	uint8_t (*getVelocity)(SceneContext* scene, Entity entity, Vector3* out);
	uint8_t (*setVelocity)(SceneContext* scene, Entity entity, const Vector3* velocity);
	uint8_t (*addImpulse)(SceneContext* scene, Entity entity, const Vector3* impulse);
	// 直前の物理の 1 歩で entity が触れた index 番目の相手。無ければ 0。
	uint8_t (*contactAt)(SceneContext* scene, Entity entity, uint32_t index, ScriptPhysicsContact* out);
	// --- v2 ---
	// 立てたカプセルを飛ばす。height は端から端まで (2 * radius 以下なら球)。初めから重なっていたら distance = 0。
	uint8_t (*capsuleCast)(SceneContext* scene, const Vector3* center, float radius, float height, const Vector3* direction, float maxDistance, Entity ignore, uint32_t layerMask, ScriptPhysicsHit* out);
	uint8_t (*overlapCapsule)(SceneContext* scene, const Vector3* center, float radius, float height, Entity ignore, uint32_t layerMask);
	// CharacterControllerComponent の高さを、足元を動かさずに変える。頭がつかえるかは調べない。
	uint8_t (*resizeCharacter)(SceneContext* scene, Entity entity, float height);

	static constexpr const char* kTableId = "engine.physics";
	static constexpr uint32_t kTableVersion = 2;

	static const ScriptPhysicsAPI* Table(); // Engine 側だけ
};

struct CharacterMoveResult {
	bool sides = false, above = false, below = false;
};

class PhysicsAPI {
public:
	PhysicsAPI(const ScriptPhysicsAPI* table, const EntityRef& self) : m(table), m_scene(self.GetScene()), m_self(self.GetEntityID()) {}
	explicit operator bool() const { return m != nullptr; }

	// 自分には当たらない。
	ScriptPhysicsHit Raycast(const Vector3& origin, const Vector3& direction, float maxDistance, uint32_t layerMask = 0xFFFFFFFFu) const {
		ScriptPhysicsHit hit;
		if(m) m->raycast(m_scene, &origin, &direction, maxDistance, m_self, layerMask, &hit);
		return hit;
	}
	std::vector<Entity> OverlapSphere(const Vector3& center, float radius, bool includeTriggers = false, uint32_t layerMask = 0xFFFFFFFFu) const {
		std::vector<Entity> found(m ? 64 : 0);
		const uint32_t count = m ? m->overlapSphere(m_scene, &center, radius, m_self, layerMask, includeTriggers ? 1 : 0, found.data(), 64) : 0;
		found.resize(count < 64 ? count : 64);
		return found;
	}

	// 太さのある Raycast。
	ScriptPhysicsHit SphereCast(const Vector3& origin, float radius, const Vector3& direction, float maxDistance, uint32_t layerMask = 0xFFFFFFFFu) const { return CapsuleCast(origin, radius, 0.0f, direction, maxDistance, layerMask); }
	ScriptPhysicsHit CapsuleCast(const Vector3& center, float radius, float height, const Vector3& direction, float maxDistance, uint32_t layerMask = 0xFFFFFFFFu) const {
		ScriptPhysicsHit hit;
		if(m) m->capsuleCast(m_scene, &center, radius, height, &direction, maxDistance, m_self, layerMask, &hit);
		return hit;
	}
	bool OverlapCapsule(const Vector3& center, float radius, float height, uint32_t layerMask = 0xFFFFFFFFu) const { return m && m->overlapCapsule(m_scene, &center, radius, height, m_self, layerMask); }
	bool ResizeCharacter(float height) const { return m && m->resizeCharacter(m_scene, m_self, height); }

	CharacterMoveResult MoveCharacter(const Vector3& displacement, float dt) const { return MoveCharacter(m_self, displacement, dt); }
	CharacterMoveResult MoveCharacter(Entity entity, const Vector3& displacement, float dt) const {
		const uint8_t flags = m ? m->moveCharacter(m_scene, entity, &displacement, dt) : uint8_t{0};
		return {(flags & 1) != 0, (flags & 2) != 0, (flags & 4) != 0};
	}
	bool TeleportCharacter(const Vector3& position) const { return TeleportCharacter(m_self, position); }
	bool TeleportCharacter(Entity entity, const Vector3& position) const { return m && m->teleportCharacter(m_scene, entity, &position); }

	Vector3 Velocity(Entity entity) const {
		Vector3 velocity;
		if(m) m->getVelocity(m_scene, entity, &velocity);
		return velocity;
	}
	bool SetVelocity(Entity entity, const Vector3& velocity) const { return m && m->setVelocity(m_scene, entity, &velocity); }
	bool AddImpulse(Entity entity, const Vector3& impulse) const { return m && m->addImpulse(m_scene, entity, &impulse); }

	std::vector<ScriptPhysicsContact> Contacts() const { return Contacts(m_self); }
	std::vector<ScriptPhysicsContact> Contacts(Entity entity) const {
		std::vector<ScriptPhysicsContact> contacts;
		ScriptPhysicsContact contact;
		while(m && m->contactAt(m_scene, entity, static_cast<uint32_t>(contacts.size()), &contact)) contacts.push_back(contact);
		return contacts;
	}

private:
	const ScriptPhysicsAPI* m;
	SceneContext* m_scene;
	Entity m_self;
};
