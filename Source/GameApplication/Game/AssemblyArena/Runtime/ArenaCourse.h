#pragma once

// The test-drive course: checkpoints, the finish line and two hazards that
// take parts off a passing vehicle.
//   Laser gate (z = 98): two emitters sweep a beam at cannon height from the
//     walls to the centre line; each cuts the first part it touches.
//   Ground cutter (left lane, z = 109..111): a floor strip that cuts a wheel
//     whose suspension contact lands on it.
// Both recharge for 1.5 s after a cut, so one pass costs one part per emitter.

#include "Game/AssemblyArena/Runtime/ArenaCombat.h"

#include <cstdio>
#include <string>
#include <vector>

namespace AssemblyArena::Runtime {

struct CourseLayout {
	std::vector<float> checkpointZ{20.0f, 40.0f, 70.0f, 98.0f};
	float finishZ = 125.0f;
	float courseHalfWidth = 8.0f;
	// Laser gate
	float gateZ = 98.0f;
	float gateHeight = 1.0f;            // centre of cell row y=2 (cannons, thrusters on a deck at y=1)
	float gateHalfWidth = 6.2f;
	float gateDamage = 120.0f;
	float hazardRecharge = 1.5f;
	// Ground cutter
	float cutterMinX = -4.0f;
	float cutterMaxX = -2.0f;
	float cutterMinZ = 109.0f;
	float cutterMaxZ = 111.0f;
	float cutterDamage = 120.0f;
};

class ArenaCourse {
public:
	void Collect(SceneContext* context) {
		m_context = context;
		m_beams[0] = FindEntityByName(context, "AA.Gate.BeamLeft");
		m_beams[1] = FindEntityByName(context, "AA.Gate.BeamRight");
		m_cutterStrip = FindEntityByName(context, "AA.Cutter.Strip");
		Reset();
	}

	void Reset() {
		m_nextCheckpoint = 0;
		m_finished = false;
		m_time = 0.0f;
		m_runStarted = false;
		m_recharge[0] = m_recharge[1] = m_recharge[2] = 0.0f;
	}

	const CourseLayout& Layout() const noexcept { return m_layout; }
	int NextCheckpoint() const noexcept { return m_nextCheckpoint; }
	int CheckpointCount() const noexcept { return static_cast<int>(m_layout.checkpointZ.size()); }
	bool Finished() const noexcept { return m_finished; }
	float RunTime() const noexcept { return m_time; }

	void StepRun(ArenaConstruct& player, float dt) {
		const TransformComponent* transform = Get<TransformComponent>(m_context, player.root);
		if(!transform) return;
		if(!m_runStarted && transform->position.z > 1.0f) m_runStarted = true;
		if(m_runStarted && !m_finished) m_time += dt;
		if(std::fabs(transform->position.x) > m_layout.courseHalfWidth) return;
		if(m_nextCheckpoint < CheckpointCount() &&
			transform->position.z >= m_layout.checkpointZ[static_cast<size_t>(m_nextCheckpoint)]){
			++m_nextCheckpoint;
			char line[128];
			std::snprintf(line, sizeof(line), "[arena] checkpoint %d t=%.2f", m_nextCheckpoint, m_time);
			Log(m_context, line);
		}
		if(!m_finished && transform->position.z >= m_layout.finishZ){
			m_finished = true;
			char line[160];
			std::snprintf(line, sizeof(line), "[arena] finish t=%.2f checkpoints=%d parts=%zu", m_time,
				m_nextCheckpoint, player.data.PartCount());
			Log(m_context, line);
		}
	}

	void StepHazards(ArenaWorld& world, ArenaCombat& combat, float dt) {
		for(float& recharge : m_recharge) recharge = (std::max)(0.0f, recharge - dt);
		PhysicSystem* physics = GetPhysics(m_context);
		if(!physics) return;

		// Laser gate: one emitter per side, each reaching the centre line.
		for(int side = 0; side < 2; ++side){
			if(m_recharge[side] > 0.0f) continue;
			const float sign = side == 0 ? -1.0f : 1.0f;
			const Vector3 origin(sign * m_layout.gateHalfWidth, m_layout.gateHeight, m_layout.gateZ);
			const Vector3 direction(-sign, 0.0f, 0.0f);
			PhysicsQueryFilter filter;
			filter.MovableOnly().Triggers(PhysicsTriggerQuery::Include);
			const PhysicsQueryHit hit = physics->Raycast(origin, direction, m_layout.gateHalfWidth, filter);
			if(!hit.hit) continue;
			ArenaConstruct* target = world.FindByRoot(hit.entity.GetEntityID());
			if(!target || target->role == ConstructRole::Debris) continue;
			const uint32_t partId = ConstructPhysicsBridge::PartFromShape(*target, hit.collider.shapeIndex);
			if(partId == 0) continue;
			combat.QueueDamage(target->handle, partId, m_layout.gateDamage, "laser gate");
			world.hitEffects.Play(m_context, hit.point, 0.3f);
			world.flashes.Flash(hit.point, Rgb{1.0f, 0.1f, 0.2f}, 8.0f, 5.0f, 0.3f);
			m_recharge[side] = m_layout.hazardRecharge;
		}

		// Ground cutter: wheels whose contact point lands on the strip.
		if(m_recharge[2] <= 0.0f){
			for(auto& construct : world.constructs){
				if(!construct || !construct->alive || !construct->IsVehicle()) continue;
				for(const ConstructPart& part : construct->data.Parts()){
					if(part.type != PartType::Wheel) continue;
					const auto found = construct->wheels.find(part.id);
					if(found == construct->wheels.end() || !found->second.grounded) continue;
					const Vector3& contact = found->second.contactPoint;
					if(contact.x < m_layout.cutterMinX || contact.x > m_layout.cutterMaxX ||
						contact.z < m_layout.cutterMinZ || contact.z > m_layout.cutterMaxZ) continue;
					combat.QueueDamage(construct->handle, part.id, m_layout.cutterDamage, "ground cutter");
					world.hitEffects.Play(m_context, contact, 0.3f);
					world.flashes.Flash(contact + Vector3(0.0f, 0.2f, 0.0f), Rgb{1.0f, 0.45f, 0.1f}, 8.0f, 5.0f, 0.3f);
					m_recharge[2] = m_layout.hazardRecharge;
					break;
				}
				if(m_recharge[2] > 0.0f) break;
			}
		}
	}

	// Beams dim while recharging and flicker when armed.
	void UpdateVisuals(float time) {
		for(int side = 0; side < 2; ++side){
			MaterialComponent* material = Get<MaterialComponent>(m_context, m_beams[side]);
			if(!material) continue;
			const bool armed = m_recharge[side] <= 0.0f;
			const float flicker = 0.85f + 0.15f * std::sin(time * 37.0f + static_cast<float>(side) * 1.7f);
			SetMaterial(material, Rgb{0.4f, 0.02f, 0.05f}, 0.0f, 0.2f, Rgb{1.0f, 0.08f, 0.15f},
				armed ? 9.0f * flicker : 0.6f);
		}
		if(MaterialComponent* strip = Get<MaterialComponent>(m_context, m_cutterStrip)){
			const bool armed = m_recharge[2] <= 0.0f;
			const float pulse = 0.7f + 0.3f * std::sin(time * 6.0f);
			SetMaterial(strip, Rgb{0.3f, 0.12f, 0.02f}, 0.0f, 0.3f, Rgb{1.0f, 0.42f, 0.05f}, armed ? 5.0f * pulse : 0.5f);
		}
	}

private:
	SceneContext* m_context = nullptr;
	CourseLayout m_layout;
	Entity m_beams[2]{};
	Entity m_cutterStrip{};
	float m_recharge[3]{};
	int m_nextCheckpoint = 0;
	bool m_finished = false;
	bool m_runStarted = false;
	float m_time = 0.0f;
};

} // namespace AssemblyArena::Runtime
