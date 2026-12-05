#pragma once

// Engine access boundary for the Assembly Arena runtime: logging, lookup of the
// scene-authored entity pools by name, quaternion helpers and the few PhysX
// calls the adapter needs. Everything engine specific that is not a component
// field access lives here, so the rest of the runtime reads as game code.

#include "Engine/Scene/scene.h"
#include "Engine/Scene/sceneManager.h"
#include "Engine/Scene/Component/ColliderComponent.h"
#include "Engine/Scene/Component/EffectComponent.h"
#include "Engine/Scene/Component/LightComponent.h"
#include "Engine/Scene/Component/materialComponent.h"
#include "Engine/Scene/Component/entityNameComponent.h"
#include "Engine/Scene/Component/transformComponent.h"
#include "Engine/Scene/Reference/EntityRef.h"
#include "Engine/Scene/Registry/componentRegistry.h"
#include "Engine/Scene/System/Physic/physicSystem.h"

#include "Game/AssemblyArena/Core/AssemblyMath.h"

#include <DirectXMath.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace AssemblyArena::Runtime {

// ------------------------------------------------------------------ logging

inline void Log(SceneContext* context, const std::string& line) {
	if(!context || !context->manager || !context->manager->debug) return;
	context->manager->debug->LOG_INFO(line);
}

// ------------------------------------------------------------------ math

inline Vector3 ToVector(const Float3& value) { return Vector3(value.x, value.y, value.z); }

inline DirectX::XMFLOAT4 IdentityRotation() { return {0.0f, 0.0f, 0.0f, 1.0f}; }

inline DirectX::XMFLOAT4 YawRotation(float radians) {
	DirectX::XMFLOAT4 q;
	DirectX::XMStoreFloat4(&q, DirectX::XMQuaternionRotationRollPitchYaw(0.0f, radians, 0.0f));
	return q;
}

// a then b (DirectX order: the rotation a is applied first).
inline DirectX::XMFLOAT4 Compose(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b) {
	DirectX::XMFLOAT4 q;
	DirectX::XMStoreFloat4(&q, DirectX::XMQuaternionMultiply(DirectX::XMLoadFloat4(&a), DirectX::XMLoadFloat4(&b)));
	return q;
}

inline Vector3 Rotate(const DirectX::XMFLOAT4& rotation, const Vector3& value) {
	const DirectX::XMVECTOR v = DirectX::XMVector3Rotate(value.ToXMVECTOR(), DirectX::XMLoadFloat4(&rotation));
	DirectX::XMFLOAT3 out;
	DirectX::XMStoreFloat3(&out, v);
	return Vector3(out.x, out.y, out.z);
}

inline Vector3 InverseRotate(const DirectX::XMFLOAT4& rotation, const Vector3& value) {
	const DirectX::XMVECTOR inverse = DirectX::XMQuaternionInverse(DirectX::XMLoadFloat4(&rotation));
	const DirectX::XMVECTOR v = DirectX::XMVector3Rotate(value.ToXMVECTOR(), inverse);
	DirectX::XMFLOAT3 out;
	DirectX::XMStoreFloat3(&out, v);
	return Vector3(out.x, out.y, out.z);
}

// Rotation that turns +Z toward direction (no roll), for the camera.
inline DirectX::XMFLOAT4 LookRotation(const Vector3& direction) {
	const Vector3 forward = direction.normalize();
	const float yaw = std::atan2(forward.x, forward.z);
	const float pitch = std::asin(std::clamp(-forward.y, -1.0f, 1.0f));
	DirectX::XMFLOAT4 q;
	DirectX::XMStoreFloat4(&q, DirectX::XMQuaternionRotationRollPitchYaw(pitch, yaw, 0.0f));
	return q;
}

inline float Clamp01(float value) { return std::clamp(value, 0.0f, 1.0f); }

inline float ExpBlend(float sharpness, float dt) {
	return 1.0f - std::exp(-(std::max)(0.0f, sharpness) * (std::max)(0.0f, dt));
}

// Parked pool entities wait far below the arena floor.
inline Vector3 ParkingPosition(size_t index) {
	return Vector3(static_cast<float>(index % 32) * 2.0f, -400.0f, static_cast<float>(index / 32) * 2.0f);
}

// ------------------------------------------------------------------ PhysX adapter

inline physx::PxVec3 ToPx(const Vector3& v) { return physx::PxVec3(v.x, v.y, v.z); }
inline Vector3 FromPx(const physx::PxVec3& v) { return Vector3(v.x, v.y, v.z); }

inline PhysicSystem* GetPhysics(SceneContext* context) {
	return context && context->system ? context->system->GetSystem<PhysicSystem>() : nullptr;
}

// ------------------------------------------------------------------ entity pools

// Finds scene entities named "<prefix><index>" and hands them out. The template's
// generator authors every renderable, light and effect the runtime needs up front,
// so the game never loads resources or changes the entity structure while playing.
class EntityPool {
public:
	void Collect(SceneContext* context, std::string_view prefix) {
		m_context = context;
		m_free.clear();
		m_all.clear();
		if(!context || !context->component) return;
		std::vector<std::pair<int, Entity>> found;
		for(Entity entity : context->component->FindEntitiesWithComponent<NameComponent>()){
			const NameComponent* name = context->component->GetComponent<NameComponent>(entity);
			if(!name || name->name.size() <= prefix.size() || name->name.compare(0, prefix.size(), prefix) != 0) continue;
			const std::string suffix = name->name.substr(prefix.size());
			if(suffix.find_first_not_of("0123456789") != std::string::npos) continue;
			found.emplace_back(std::atoi(suffix.c_str()), entity);
		}
		std::sort(found.begin(), found.end(), [](const auto& a, const auto& b){ return a.first < b.first; });
		for(const auto& [index, entity] : found) m_all.push_back(entity);
		// Hand out low indices first.
		m_free.assign(m_all.rbegin(), m_all.rend());
		for(size_t i = 0; i < m_all.size(); ++i) Park(m_all[i], i);
	}

	Entity Acquire() {
		if(m_free.empty()) return {};
		const Entity entity = m_free.back();
		m_free.pop_back();
		return entity;
	}

	void Release(Entity entity) {
		if(!entity) return;
		const auto it = std::find(m_all.begin(), m_all.end(), entity);
		if(it == m_all.end()) return;
		Park(entity, static_cast<size_t>(it - m_all.begin()));
		if(std::find(m_free.begin(), m_free.end(), entity) == m_free.end()) m_free.push_back(entity);
	}

	// Pools park in separate rows so parked entities never overlap.
	void SetParkingOffset(size_t offset) { m_parkingOffset = offset; }
	size_t Capacity() const noexcept { return m_all.size(); }
	size_t Available() const noexcept { return m_free.size(); }
	const std::vector<Entity>& All() const noexcept { return m_all; }

private:
	void Park(Entity entity, size_t index) {
		if(!m_context) return;
		if(TransformComponent* transform = m_context->component->GetComponent<TransformComponent>(entity)){
			transform->position = ParkingPosition(index + m_parkingOffset);
		}
	}

	SceneContext* m_context = nullptr;
	std::vector<Entity> m_all;
	std::vector<Entity> m_free;
	size_t m_parkingOffset = 0;
};

inline Entity FindEntityByName(SceneContext* context, std::string_view wanted) {
	if(!context || !context->component) return {};
	for(Entity entity : context->component->FindEntitiesWithComponent<NameComponent>()){
		const NameComponent* name = context->component->GetComponent<NameComponent>(entity);
		if(name && name->name == wanted) return entity;
	}
	return {};
}

template<typename T>
T* Get(SceneContext* context, Entity entity) {
	if(!context || !context->component || !entity) return nullptr;
	return context->component->GetComponent<T>(entity);
}

// ------------------------------------------------------------------ material helpers

struct Rgb {
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;
};

inline void SetMaterial(MaterialComponent* material, const Rgb& base, float metallic, float roughness,
	const Rgb& emissive, float emissiveIntensity) {
	if(!material) return;
	material->Material.BaseColor = float4(base.r, base.g, base.b, 1.0f);
	material->Material.Metallic = metallic;
	material->Material.Roughness = roughness;
	material->Material.EmissiveColor = float3(emissive.r, emissive.g, emissive.b);
	material->Material.EmissiveIntensity = emissiveIntensity;
}

inline void SetPose(TransformComponent* transform, const Vector3& position, const DirectX::XMFLOAT4& rotation,
	const Vector3& scale) {
	if(!transform) return;
	transform->position = position;
	transform->SetRotation(rotation);
	transform->scale = scale;
}

} // namespace AssemblyArena::Runtime
