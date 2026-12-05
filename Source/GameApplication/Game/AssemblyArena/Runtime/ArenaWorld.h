#pragma once

// The set of constructs in the arena and the pools they draw engine objects
// from, plus the short-lived feedback objects (effects, light flashes).

#include "Game/AssemblyArena/Runtime/ArenaConstruct.h"

#include <memory>
#include <string>
#include <vector>

namespace AssemblyArena::Runtime {

// Round-robin player for pooled Effekseer entities.
class EffectPool {
public:
	void Collect(SceneContext* context, std::string_view prefix) {
		m_pool.SetParkingOffset(m_parkingOffset);
		m_pool.Collect(context, prefix);
		m_next = 0;
	}

	void SetParkingOffset(size_t offset) { m_parkingOffset = offset; }

	void Play(SceneContext* context, const Vector3& position, float scale = 1.0f) {
		const std::vector<Entity>& all = m_pool.All();
		if(all.empty()) return;
		const Entity entity = all[m_next % all.size()];
		++m_next;
		TransformComponent* transform = Get<TransformComponent>(context, entity);
		EffectComponent* effect = Get<EffectComponent>(context, entity);
		if(!transform || !effect) return;
		transform->position = position;
		transform->scale = Vector3(scale, scale, scale);
		effect->Stop(context);
		effect->Play(context);
	}

private:
	EntityPool m_pool;
	size_t m_next = 0;
	size_t m_parkingOffset = 0;
};

// Short point-light flashes (muzzle, hits, explosions) from a pool of lights.
class LightFlashPool {
public:
	void Collect(SceneContext* context, std::string_view prefix) {
		m_pool.SetParkingOffset(m_parkingOffset);
		m_pool.Collect(context, prefix);
		m_flashes.assign(m_pool.All().size(), {});
		for(Entity entity : m_pool.All()) SetLight(context, entity, Vector3(0.0f, -400.0f, 0.0f), Rgb{}, 0.0f, 0.1f);
		m_next = 0;
	}

	void SetParkingOffset(size_t offset) { m_parkingOffset = offset; }

	void Flash(const Vector3& position, const Rgb& color, float intensity, float range, float duration) {
		if(m_flashes.empty()) return;
		Slot& slot = m_flashes[m_next % m_flashes.size()];
		++m_next;
		slot = {position, color, intensity, range, duration, duration};
	}

	void Update(SceneContext* context, float dt) {
		const std::vector<Entity>& all = m_pool.All();
		for(size_t i = 0; i < m_flashes.size() && i < all.size(); ++i){
			Slot& slot = m_flashes[i];
			if(slot.duration <= 0.0f){
				if(slot.wasLit){
					SetLight(context, all[i], Vector3(0.0f, -400.0f, 0.0f), Rgb{}, 0.0f, 0.1f);
					slot.wasLit = false;
				}
				continue;
			}
			slot.left -= dt;
			const float fade = slot.left > 0.0f ? slot.left / slot.duration : 0.0f;
			SetLight(context, all[i], slot.position, slot.color, slot.intensity * fade * fade, slot.range);
			slot.wasLit = true;
			if(slot.left <= 0.0f) slot.duration = 0.0f;
		}
	}

private:
	struct Slot {
		Vector3 position;
		Rgb color;
		float intensity = 0.0f;
		float range = 1.0f;
		float duration = 0.0f;
		float left = 0.0f;
		bool wasLit = false;
	};

	static void SetLight(SceneContext* context, Entity entity, const Vector3& position, const Rgb& color,
		float intensity, float range) {
		LightComponent* light = Get<LightComponent>(context, entity);
		TransformComponent* transform = Get<TransformComponent>(context, entity);
		if(!light || !transform) return;
		transform->position = position;
		light->light.Position = float4(position.x, position.y, position.z, 0.0f);
		light->light.Diffuse = float4(color.r * intensity, color.g * intensity, color.b * intensity, 1.0f);
		light->light.Param.x = range;
		light->light.Enable = intensity > 0.0f ? 1 : 0;
		light->dirty = true;
	}

	EntityPool m_pool;
	std::vector<Slot> m_flashes;
	size_t m_next = 0;
	size_t m_parkingOffset = 0;
};

struct ArenaWorld {
	SceneContext* context = nullptr;
	// shared_ptr: scene component storage copies scripts; OnStart rebuilds the world, so copies never run together.
	std::vector<std::shared_ptr<ArenaConstruct>> constructs;
	EntityPool bodies;
	VisualPools visuals;
	EffectPool muzzleEffects;
	EffectPool hitEffects;
	EffectPool explosionEffects;
	LightFlashPool flashes;
	uint32_t nextHandle = 1;
	int debrisSerial = 0;

	ArenaConstruct* FindByHandle(uint32_t handle) {
		for(auto& construct : constructs){
			if(construct && construct->alive && construct->handle == handle) return construct.get();
		}
		return nullptr;
	}

	ArenaConstruct* FindByRoot(Entity root) {
		if(!root) return nullptr;
		for(auto& construct : constructs){
			if(construct && construct->alive && construct->root == root) return construct.get();
		}
		return nullptr;
	}

	ArenaConstruct* FindByName(std::string_view name) {
		for(auto& construct : constructs){
			if(construct && construct->alive && construct->name == name) return construct.get();
		}
		return nullptr;
	}

	// A new construct on a pooled body, at the given pose.
	ArenaConstruct* Spawn(std::string name, ConstructRole role, Construct data, const Vector3& position,
		const DirectX::XMFLOAT4& rotation) {
		const Entity body = bodies.Acquire();
		if(!body) return nullptr;
		auto construct = std::make_shared<ArenaConstruct>();
		construct->handle = nextHandle++;
		construct->name = std::move(name);
		construct->role = role;
		construct->data = std::move(data);
		construct->root = body;
		construct->alive = true;
		if(TransformComponent* transform = Get<TransformComponent>(context, body)){
			transform->position = position;
			transform->SetRotation(rotation);
			transform->scale = Vector3(1.0f, 1.0f, 1.0f);
		}
		constructs.push_back(std::move(construct));
		return constructs.back().get();
	}

	void Despawn(ArenaConstruct& construct) {
		if(!construct.alive) return;
		ConstructRenderBridge::ReleaseAll(construct, visuals);
		ConstructPhysicsBridge::Release(context, construct);
		bodies.Release(construct.root);
		construct.alive = false;
		construct.root = {};
	}

	// Drop despawned entries (called outside iteration).
	void Compact() {
		constructs.erase(std::remove_if(constructs.begin(), constructs.end(),
			[](const std::shared_ptr<ArenaConstruct>& construct){ return !construct || !construct->alive; }),
			constructs.end());
	}

	int CountRole(ConstructRole role) const {
		int count = 0;
		for(const auto& construct : constructs){
			if(construct && construct->alive && construct->role == role) ++count;
		}
		return count;
	}
};

inline Vector3 PartWorldPosition(SceneContext* context, const ArenaConstruct& construct, const ConstructPart& part) {
	const TransformComponent* transform = Get<TransformComponent>(context, construct.root);
	if(!transform) return Vector3();
	return transform->position + Rotate(transform->GetRotation(), ToVector(CellCenter(part.cell)));
}

inline std::string PartLabel(const ConstructPart& part) {
	return std::string(part.Definition().id) + "#" + std::to_string(part.id);
}

} // namespace AssemblyArena::Runtime
