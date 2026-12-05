#pragma once

// Weapons, hazards and the damage pipeline:
//   fire -> projectile sweep (sphere cast) -> hit + splash -> DamageEvent queue
//   -> part HP -> destroyed parts removed -> structural split -> debris bodies
// Physics queries happen during the step; the structural changes are applied
// together at the end of the step (ResolveDamage), never in the middle of a sweep.

#include "Game/AssemblyArena/Core/StructuralGraph.h"
#include "Game/AssemblyArena/Runtime/ArenaWorld.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace AssemblyArena::Runtime {

struct DamageEvent {
	uint32_t construct = 0;
	uint32_t partId = 0;
	float amount = 0.0f;
	std::string cause;
	bool direct = true;   // splash damage is not logged per part
};

// What the HUD shows about recent damage.
struct DamageNotice {
	std::string text;
	float age = 0.0f;
	bool playerSide = false;
};

struct HitMarker {
	Vector3 position;
	float age = 0.0f;
	bool destroyed = false;
};

struct Projectile {
	Vector3 position;
	Vector3 velocity;
	float life = 0.0f;
	uint32_t owner = 0;
	Entity visual;
};

class ArenaCombat {
public:
	static constexpr float kAimCone = 0.1045f;       // 6 degrees, radians
	static constexpr float kMuzzleReach = 0.56f;

	void Collect(SceneContext* context) {
		m_context = context;
		m_shotPool.SetParkingOffset(512);
		m_shotPool.Collect(context, "AA.Shot.");
		m_projectiles.clear();
		m_events.clear();
	}

	// ---------------------------------------------------------------- weapons

	enum class FireResult { Fired, Cooling, NoWeapon };

	FireResult TryFire(ArenaWorld& world, ArenaConstruct& shooter, const Vector3& aimPoint) {
		if(!shooter.alive || !shooter.data.HasCockpit()) return FireResult::NoWeapon;
		std::vector<const ConstructPart*> cannons;
		for(const ConstructPart& part : shooter.data.Parts()){
			if(part.type == PartType::Cannon) cannons.push_back(&part);
		}
		if(cannons.empty()) return FireResult::NoWeapon;
		if(shooter.cannonCooldown > 0.0f) return FireResult::Cooling;

		const ConstructPart& cannon = *cannons[shooter.nextCannon % cannons.size()];
		++shooter.nextCannon;
		const TransformComponent* transform = Get<TransformComponent>(m_context, shooter.root);
		if(!transform) return FireResult::NoWeapon;
		const DirectX::XMFLOAT4 rotation = transform->GetRotation();
		const Vector3 facing = Rotate(rotation, ToVector(FacingVector(cannon.rotation)));
		const Vector3 muzzle = transform->position +
			Rotate(rotation, ToVector(CellCenter(cannon.cell)) + Vector3(0.0f, 0.02f, 0.0f)) + facing * kMuzzleReach;
		Vector3 direction = (aimPoint - muzzle);
		direction = direction.length() > 0.01f ? direction.normalize() : facing;
		if(direction.dot(facing) < std::cos(kAimCone)) direction = facing;

		// Two cannons alternate, so the cadence scales with the weapon count.
		shooter.cannonCooldown = VehicleTuning::CannonCooldown / static_cast<float>(cannons.size());
		SpawnProjectile(muzzle, direction * VehicleTuning::ProjectileSpeed +
			ConstructPhysicsBridge::LinearVelocity(m_context, shooter), shooter.handle);
		world.muzzleEffects.Play(m_context, muzzle, 0.1f);
		world.flashes.Flash(muzzle, Rgb{1.0f, 0.3f, 0.35f}, 6.0f, 5.0f, 0.12f);
		++m_shotsFired;
		char line[160];
		std::snprintf(line, sizeof(line), "[arena] fire construct=%s weapon=%s shots=%d",
			shooter.name.c_str(), PartLabel(cannon).c_str(), m_shotsFired);
		Log(m_context, line);
		return FireResult::Fired;
	}

	void StepProjectiles(ArenaWorld& world, float dt) {
		PhysicSystem* physics = GetPhysics(m_context);
		for(Projectile& projectile : m_projectiles){
			if(projectile.life <= 0.0f) continue;
			const float speed = projectile.velocity.length();
			const float distance = speed * dt;
			PhysicsQueryHit hit;
			if(physics && speed > 0.0f){
				PhysicsQueryFilter filter;
				filter.Triggers(PhysicsTriggerQuery::Include);
				if(ArenaConstruct* owner = world.FindByHandle(projectile.owner)) filter.Ignore(EntityRef(owner->root, m_context));
				hit = physics->SphereCast(projectile.position, VehicleTuning::ProjectileRadius, projectile.velocity,
					distance, filter);
			}
			if(hit.hit){
				const Vector3 point = hit.startedPenetrating ? projectile.position : hit.point;
				OnProjectileHit(world, projectile, hit, point);
				projectile.life = 0.0f;
				continue;
			}
			projectile.position += projectile.velocity * dt;
			projectile.life -= dt;
		}
		for(Projectile& projectile : m_projectiles){
			if(projectile.life <= 0.0f && projectile.visual){
				m_shotPool.Release(projectile.visual);
				projectile.visual = {};
			}
		}
		m_projectiles.erase(std::remove_if(m_projectiles.begin(), m_projectiles.end(),
			[](const Projectile& projectile){ return projectile.life <= 0.0f; }), m_projectiles.end());
	}

	void UpdateProjectileVisuals() {
		for(const Projectile& projectile : m_projectiles){
			TransformComponent* transform = Get<TransformComponent>(m_context, projectile.visual);
			if(!transform) continue;
			transform->position = projectile.position;
			const Vector3 direction = projectile.velocity.length() > 0.01f ? projectile.velocity : Vector3(0, 0, 1);
			transform->SetRotation(LookRotation(direction));
		}
	}

	// ---------------------------------------------------------------- damage

	void QueueDamage(uint32_t construct, uint32_t partId, float amount, std::string cause, bool direct = true) {
		if(partId == 0 || amount <= 0.0f) return;
		m_events.push_back({construct, partId, amount, std::move(cause), direct});
	}

	// Applies queued damage and every structural consequence. Returns the
	// handles of constructs whose capabilities changed.
	std::vector<uint32_t> ResolveDamage(ArenaWorld& world) {
		std::vector<uint32_t> changed;
		if(m_events.empty()) return changed;
		std::vector<DamageEvent> events;
		events.swap(m_events);

		struct Destroyed {
			uint32_t partId;
			std::string cause;
		};
		std::vector<std::pair<uint32_t, std::vector<Destroyed>>> destroyedByConstruct;

		for(const DamageEvent& event : events){
			ArenaConstruct* target = world.FindByHandle(event.construct);
			if(!target) continue;
			const ConstructPart* part = target->data.FindById(event.partId);
			if(!part || part->hp <= 0.0f) continue;
			const bool destroyed = target->data.ApplyDamage(event.partId, event.amount);
			ConstructRenderBridge::Flash(*target, event.partId);
			part = target->data.FindById(event.partId);
			const Vector3 at = PartWorldPosition(m_context, *target, *part);
			if(event.direct){
				char line[200];
				std::snprintf(line, sizeof(line), "[arena] hit construct=%s part=%s dmg=%.0f hp=%.0f cause=%s",
					target->name.c_str(), PartLabel(*part).c_str(), event.amount, part->hp, event.cause.c_str());
				Log(m_context, line);
				AddMarker(at, false);
			}
			if(destroyed){
				auto it = std::find_if(destroyedByConstruct.begin(), destroyedByConstruct.end(),
					[&](const auto& entry){ return entry.first == target->handle; });
				if(it == destroyedByConstruct.end()){
					destroyedByConstruct.push_back({target->handle, {}});
					it = destroyedByConstruct.end() - 1;
				}
				it->second.push_back({event.partId, event.cause});
			}
		}

		for(auto& [handle, destroyed] : destroyedByConstruct){
			ArenaConstruct* target = world.FindByHandle(handle);
			if(!target) continue;
			const Capabilities before = target->caps;
			std::vector<uint32_t> ids;
			for(const Destroyed& entry : destroyed){
				const ConstructPart* part = target->data.FindById(entry.partId);
				if(!part) continue;
				const Vector3 at = PartWorldPosition(m_context, *target, *part);
				char line[200];
				std::snprintf(line, sizeof(line), "[arena] destroyed construct=%s part=%s cause=%s",
					target->name.c_str(), PartLabel(*part).c_str(), entry.cause.c_str());
				Log(m_context, line);
				Notify(target->name + ": " + std::string(part->Definition().displayName) + " destroyed by " + entry.cause,
					target->role == ConstructRole::Player);
				world.explosionEffects.Play(m_context, at, 0.55f);
				world.flashes.Flash(at, Rgb{1.0f, 0.55f, 0.2f}, 9.0f, 7.0f, 0.45f);
				AddMarker(at, true);
				ids.push_back(entry.partId);
			}
			target->data.RemoveParts(ids);
			for(uint32_t id : ids) target->wheels.erase(id);

			const SplitPlan plan = PlanSplit(target->data);
			int pieces = 0;
			int detachedParts = 0;
			for(const std::vector<uint32_t>& group : plan.detached){
				if(SpawnDebris(world, *target, group)) ++pieces;
				detachedParts += static_cast<int>(group.size());
			}
			if(!plan.detached.empty()){
				std::vector<uint32_t> loose;
				for(const auto& group : plan.detached) loose.insert(loose.end(), group.begin(), group.end());
				target->data.RemoveParts(loose);
				++m_splitCounts[target->handle];
				for(uint32_t id : loose) target->wheels.erase(id);
				char line[160];
				std::snprintf(line, sizeof(line), "[arena] split construct=%s pieces=%d detached=%d kept=%zu",
					target->name.c_str(), pieces, detachedParts, target->data.PartCount());
				Log(m_context, line);
				Notify(target->name + " split: " + std::to_string(detachedParts) + " parts broke away",
					target->role == ConstructRole::Player);
			}
			if(target->data.Empty()){
				world.Despawn(*target);
				continue;
			}
			// Capabilities follow from the remaining parts.
			target->mass = ComputeMassProperties(target->data.Parts());
			target->caps = ComputeCapabilities(target->data, target->mass);
			target->shapesDirty = true;
			LogCapabilityChange(*target, before);
			changed.push_back(target->handle);
		}
		return changed;
	}

	// ---------------------------------------------------------------- feedback

	void Notify(std::string text, bool playerSide) {
		m_notices.insert(m_notices.begin(), DamageNotice{std::move(text), 0.0f, playerSide});
		if(m_notices.size() > 5) m_notices.resize(5);
	}

	void AddMarker(const Vector3& position, bool destroyed) {
		m_markers.push_back({position, 0.0f, destroyed});
		if(m_markers.size() > 24) m_markers.erase(m_markers.begin());
	}

	void TickFeedback(float dt) {
		for(DamageNotice& notice : m_notices) notice.age += dt;
		m_notices.erase(std::remove_if(m_notices.begin(), m_notices.end(),
			[](const DamageNotice& notice){ return notice.age > 7.0f; }), m_notices.end());
		for(HitMarker& marker : m_markers) marker.age += dt;
		m_markers.erase(std::remove_if(m_markers.begin(), m_markers.end(),
			[](const HitMarker& marker){ return marker.age > 0.8f; }), m_markers.end());
	}

	const std::vector<DamageNotice>& Notices() const noexcept { return m_notices; }
	const std::vector<HitMarker>& Markers() const noexcept { return m_markers; }
	int ShotsFired() const noexcept { return m_shotsFired; }
	int Hits() const noexcept { return m_hits; }
	int SplitCount(uint32_t handle) const {
		const auto found = m_splitCounts.find(handle);
		return found == m_splitCounts.end() ? 0 : found->second;
	}

	void Reset(ArenaWorld& world) {
		(void)world;
		for(Projectile& projectile : m_projectiles){
			if(projectile.visual) m_shotPool.Release(projectile.visual);
		}
		m_projectiles.clear();
		m_events.clear();
	}

private:
	void SpawnProjectile(const Vector3& position, const Vector3& velocity, uint32_t owner) {
		Projectile projectile;
		projectile.position = position;
		projectile.velocity = velocity;
		projectile.life = VehicleTuning::ProjectileLifetime;
		projectile.owner = owner;
		projectile.visual = m_shotPool.Acquire();
		m_projectiles.push_back(projectile);
	}

	void OnProjectileHit(ArenaWorld& world, const Projectile& projectile, const PhysicsQueryHit& hit, const Vector3& point) {
		world.hitEffects.Play(m_context, point, 0.28f);
		world.flashes.Flash(point, Rgb{1.0f, 0.25f, 0.3f}, 5.0f, 4.0f, 0.18f);
		ArenaConstruct* target = world.FindByRoot(hit.entity.GetEntityID());
		if(!target || target->handle == projectile.owner) return;
		++m_hits;
		const uint32_t partId = ConstructPhysicsBridge::PartFromShape(*target, hit.collider.shapeIndex);
		QueueDamage(target->handle, partId, VehicleTuning::CannonDamage, "pulse cannon");
		// Splash with linear falloff to the neighbouring parts.
		for(const ConstructPart& part : target->data.Parts()){
			if(part.id == partId || part.hp <= 0.0f) continue;
			const float distance = (PartWorldPosition(m_context, *target, part) - point).length();
			if(distance >= VehicleTuning::CannonSplashRadius) continue;
			const float falloff = 1.0f - distance / VehicleTuning::CannonSplashRadius;
			QueueDamage(target->handle, part.id, VehicleTuning::CannonSplashDamage * falloff, "pulse cannon splash", false);
		}
	}

	bool SpawnDebris(ArenaWorld& world, ArenaConstruct& source, const std::vector<uint32_t>& partIds) {
		std::vector<ConstructPart> parts;
		for(uint32_t id : partIds){
			if(const ConstructPart* part = source.data.FindById(id)) parts.push_back(*part);
		}
		if(parts.empty()) return false;
		const TransformComponent* transform = Get<TransformComponent>(m_context, source.root);
		if(!transform) return false;
		// Keep the debris count bounded: the oldest piece goes first.
		if(world.bodies.Available() == 0) RetireOldestDebris(world);

		const Vector3 sourceCom = ConstructPhysicsBridge::WorldCenterOfMass(m_context, source);
		const Vector3 linear = ConstructPhysicsBridge::LinearVelocity(m_context, source);
		const Vector3 angular = ConstructPhysicsBridge::AngularVelocity(m_context, source);
		const std::string name = source.name + ".piece" + std::to_string(++world.debrisSerial);
		ArenaConstruct* debris = world.Spawn(name, ConstructRole::Debris,
			Construct::FromParts(parts, source.data.NextId()), transform->position, transform->GetRotation());
		if(!debris) return false;
		debris->lifetime = 20.0f;
		debris->mass = ComputeMassProperties(debris->data.Parts());
		const Vector3 debrisCom = transform->position + Rotate(transform->GetRotation(), ToVector(debris->mass.centerOfMass));
		debris->pendingLinear = linear + Vec3Cross(angular, debrisCom - sourceCom);
		debris->pendingAngular = angular;
		debris->hasPendingVelocity = true;
		ConstructRenderBridge::TransferVisuals(source, *debris, partIds);
		return true;
	}

	static void RetireOldestDebris(ArenaWorld& world) {
		ArenaConstruct* oldest = nullptr;
		for(auto& construct : world.constructs){
			if(construct && construct->alive && construct->role == ConstructRole::Debris &&
				(!oldest || construct->age > oldest->age)) oldest = construct.get();
		}
		if(oldest) world.Despawn(*oldest);
	}

	void LogCapabilityChange(const ArenaConstruct& construct, const Capabilities& before) {
		const Capabilities& after = construct.caps;
		char line[256];
		std::snprintf(line, sizeof(line),
			"[arena] capability construct=%s wheels=%d weapons=%d thrusters=%d canDrive=%d canFire=%d mass=%.0f topSpeed=%.1f",
			construct.name.c_str(), after.wheels, after.cannons, after.thrusters, after.CanDrive() ? 1 : 0,
			after.CanFire() ? 1 : 0, after.mass, after.topSpeed);
		Log(m_context, line);
		const bool playerSide = construct.role == ConstructRole::Player;
		if(after.cannons < before.cannons && after.cannons == 0) Notify(construct.name + " lost all weapons", playerSide);
		if(after.wheels < before.wheels){
			char text[128];
			std::snprintf(text, sizeof(text), "%s: %d wheels left, top speed %.0f -> %.0f km/h", construct.name.c_str(),
				after.wheels, before.topSpeed * 3.6f, after.topSpeed * 3.6f);
			Notify(text, playerSide);
		}
		if(!after.hasCockpit && before.hasCockpit) Notify(construct.name + " cockpit destroyed", playerSide);
	}

	SceneContext* m_context = nullptr;
	EntityPool m_shotPool;
	std::vector<Projectile> m_projectiles;
	std::vector<DamageEvent> m_events;
	std::vector<DamageNotice> m_notices;
	std::vector<HitMarker> m_markers;
	std::unordered_map<uint32_t, int> m_splitCounts;
	int m_shotsFired = 0;
	int m_hits = 0;
};

} // namespace AssemblyArena::Runtime
