// =======================================================================
//
// VoxelSurvivalEffects.cpp
//
// VoxelSurvival のうち、見た目だけの粒: ブロックのかけら、足元の土、水しぶき、滝つぼの霧、火の粉、蛍、洞窟のほこり。
// 粒の動きは VoxelGame/Effects.h。
//
// =======================================================================
#include "VoxelSurvival.h"

#include <cmath>

#include "ThirdPersonCharacter.h"

using namespace craft;

namespace {
constexpr int kLook = 12, kLow = -7, kHigh = 9;          // 火や滝を探す範囲 (マス)
}

void VoxelSurvival::Chips(const Vector3& at, const std::string& block, int count, const Vector3& away, float force, float spread){
	const uint32_t id = BlockId(block);
	if(!id || particles <= 0.0f) return;
	const float light = m_voxel->SkyAt({at.x + away.x * 0.6f, at.y + away.y * 0.6f, at.z + away.z * 0.6f}), glow = m_voxel->GlowOf(id) * 0.3f;
	const auto random = [this]{ return Random(); };
	for(int n = static_cast<int>(static_cast<float>(count) * particles + Random()); n > 0; --n){
		Particle one = Chip(id, {at.x + (Random() - 0.5f) * spread, at.y + (Random() - 0.5f) * spread, at.z + (Random() - 0.5f) * spread}, {away.x, away.y, away.z}, force, random);
		one.light = light;
		one.glow = glow;
		one.color = {0.78f, 0.78f, 0.78f};
		m_particles.Add(one);
	}
}

void VoxelSurvival::Specks(const Vector3& at, int count, const std::array<float, 3>& color, float force, float size, float gravity, float glow, float spread){
	if(particles <= 0.0f) return;
	const float light = glow > 0.0f ? 1.0f : m_voxel->SkyAt(at);
	for(int n = static_cast<int>(static_cast<float>(count) * particles + Random()); n > 0; --n){
		Particle one;
		one.picture = Picture("ItemWhite");
		one.image = true;
		one.piece = static_cast<int>(Random() * 15.99f);
		one.at = {at.x + (Random() - 0.5f) * spread, at.y, at.z + (Random() - 0.5f) * spread};
		one.speed = {(Random() - 0.5f) * force, Random() * force, (Random() - 0.5f) * force};
		one.gravity = gravity;
		one.size = size * (0.6f + Random() * 0.8f);
		one.color = color;
		one.glow = glow;
		one.light = light;
		one.bounce = 0.0f;
		one.life = 0.5f + Random() * 0.6f;
		m_particles.Add(one);
	}
}

// 熱い物に水がかかった湯気。
void VoxelSurvival::Steam(const Vector3& at, int count){
	Specks({at.x, at.y + 0.3f, at.z}, count, {0.82f, 0.85f, 0.88f}, 1.1f, 0.15f, -1.6f, 0.0f, 0.9f);
	if(m_hiss > 0.0f || std::hypot(at.x - m_feet.x, at.y - m_feet.y, at.z - m_feet.z) > 24.0f) return;
	m_hiss = 0.35f;
	AudioPlay("Hiss Sound");
}

void VoxelSurvival::Effects(float dt){
	m_hiss -= dt;
	if(m_burning > 0.0f && Random() < dt * 24.0f) Specks({m_feet.x, m_feet.y + 0.2f + Random() * 1.3f, m_feet.z}, 1, {1.0f, 0.45f, 0.1f}, 0.5f, 0.06f, -2.0f, 4.0f, 0.6f);
	m_particles.Step(dt, [this](float x, float y, float z){ return Solid(PlaceOf({x, y, z})); });
	const Place feet = PlaceOf(m_feet);
	const ThirdPersonCharacter* player = Player();
	if(!player || particles <= 0.0f) return;

	// 1 Frame に 1 列ずつ、周りの火と滝つぼを探す。
	m_scan = (m_scan + 1) % (kLook * 2 + 1);
	const int x = feet[0] + m_scan - kLook;
	std::erase_if(m_spots, [&](const Spot& one){ return one.at[0] == x || std::abs(one.at[0] - feet[0]) > kLook + 2 || std::abs(one.at[2] - feet[2]) > kLook + 2; });
	const uint32_t water = BlockId("water");
	for(int z = feet[2] - kLook; z <= feet[2] + kLook; ++z) for(int y = feet[1] + kLow; y <= feet[1] + kHigh; ++y){
		const auto cell = m_voxel->GetCell(Centre({x, y, z}));
		if(!cell || !cell->id) continue;
		if(cell->id == water){
			// 落ちて来た水が、床か水面に着く所。
			if(cell->form != voxel::kFlowing) continue;
			const auto under = m_voxel->GetCell(Centre({x, y - 1, z}));
			if(under && !(under->id == water && under->form == voxel::kFlowing)) m_spots.push_back({{x, y, z}, Spot::Fall});
			continue;
		}
		const std::string& name = m_blockNames[cell->id];
		if(name == "torch") m_spots.push_back({{x, y, z}, Spot::Torch});
		else if(name == "furnace_lit") m_spots.push_back({{x, y, z}, Spot::Furnace});
		else if(name == "lava" && Open({x, y + 1, z}) && BlockAt({x, y + 1, z}) != "lava") m_spots.push_back({{x, y, z}, Spot::Lava});
	}
	const auto often = [&](float perSecond){ return Random() < perSecond * dt; };
	for(const Spot& spot : m_spots){
		const Vector3 at = Centre(spot.at);
		switch(spot.kind){
		case Spot::Fall:
			if(often(9.0f)) Specks({at.x, at.y - 0.4f, at.z}, 2, {0.78f, 0.88f, 0.95f}, 2.6f, 0.09f, 7.0f, 0.0f, 0.9f);
			if(often(3.0f)){                                  // 霧
				Specks({at.x, at.y - 0.3f, at.z}, 1, {0.85f, 0.92f, 0.97f}, 0.9f, 0.13f, -0.3f, 0.0f, 1.4f);
			}
			break;
		case Spot::Torch: if(often(1.6f)) Specks({at.x, at.y + 0.22f, at.z}, 1, {1.0f, 0.55f, 0.15f}, 0.35f, 0.035f, -1.2f, 3.0f, 0.08f); break;
		case Spot::Furnace: if(often(2.0f)) Specks({at.x, at.y + 0.55f, at.z}, 1, {0.35f, 0.33f, 0.32f}, 0.25f, 0.08f, -1.0f, 0.0f, 0.4f); break;
		case Spot::Lava: if(often(0.12f)) Specks({at.x, at.y + 0.55f, at.z}, 3, {1.0f, 0.4f, 0.08f}, 3.0f, 0.06f, 9.0f, 4.0f, 0.8f); break;
		}
	}

	// 足元: 走ると地面のかけらが散り、高い所から降りると広がる。
	const std::string ground = BlockAt({feet[0], PlaceOf({m_feet.x, m_feet.y - 0.2f, m_feet.z})[1], feet[2]});
	const float moved = std::hypot(m_feet.x - m_stepFrom.x, m_feet.z - m_stepFrom.z), fall = (m_stepFrom.y - m_feet.y) / dt;
	const bool grounded = player->IsGrounded(), wet = m_voxel->LiquidAt({m_feet.x, m_feet.y + 0.35f, m_feet.z}) != 0;
	if(grounded && !m_stood && m_dropping > 6.0f && !wet) Chips({m_feet.x, m_feet.y + 0.08f, m_feet.z}, ground, static_cast<int>((std::min)(m_dropping * 1.2f, 18.0f)), {0.0f, 0.2f, 0.0f}, 2.6f, 0.7f);
	if(moved < 2.0f) m_stepped += moved;
	const bool hot = wet && Hot({m_feet.x, m_feet.y + 0.35f, m_feet.z});
	const std::array<float, 3> splash = hot ? std::array{1.0f, 0.4f, 0.08f} : std::array{0.77f, 0.87f, 0.95f};
	const float shine = hot ? 4.0f : 0.0f;
	if(m_stepped > 1.5f){
		m_stepped = 0.0f;
		if(wet) Specks({m_feet.x, std::floor(m_feet.y + 0.35f) + 0.9f, m_feet.z}, 4, splash, 2.2f, 0.06f, 9.0f, shine, 0.6f);
		else if(grounded && moved / dt > 3.5f) Chips({m_feet.x, m_feet.y + 0.05f, m_feet.z}, ground, 3, {0.0f, 0.15f, 0.0f}, 1.5f, 0.35f);
	}
	if(wet && !m_soaked && (std::max)(fall, m_dropping) > 2.0f){
		Specks({m_feet.x, m_feet.y + 0.6f, m_feet.z}, static_cast<int>((std::min)(12.0f + m_dropping * 2.0f, 40.0f)), splash, 3.0f + (std::min)(m_dropping, 14.0f) * 0.3f, 0.08f, 10.0f, shine, 0.9f);
		AudioPlay("Splash Sound");
	}
	m_soaked = wet;
	m_stood = grounded;
	m_dropping = grounded || wet || fall > 100.0f ? 0.0f : (std::max)(fall, 0.0f);
	m_stepFrom = m_feet;

	// 夏の夜の草むらに、蛍。暗い洞窟に、漂うほこり。
	if((m_drift -= dt) > 0.0f) return;
	m_drift = 0.35f;
	const float sky = m_voxel->SkyAt({m_feet.x, m_feet.y + 1.4f, m_feet.z}), angle = Random() * 6.2832f, away = 3.0f + Random() * 11.0f;
	Particle one;
	one.picture = Picture("ItemWhite");
	one.image = true;
	one.piece = static_cast<int>(Random() * 15.99f);
	one.gravity = 0.0f;
	one.drag = 1.2f;
	one.bounce = -1.0f;
	if(sky > 0.7f && m_clock.Night() && m_warmth > 0.1f && m_rain.here < 0.1f){
		const float px = m_feet.x + std::sin(angle) * away, pz = m_feet.z + std::cos(angle) * away, top = m_voxel->SurfaceHeight(px, pz);
		if(std::abs(top - m_feet.y) > 8.0f || !m_rules.Is(BlockAt(PlaceOf({px, top - 0.3f, pz})), "#soil")) return;
		one.at = {px, top + 0.5f + Random() * 1.6f, pz};
		one.size = 0.05f;
		one.color = {0.75f, 1.0f, 0.3f};
		one.glow = 6.0f;
		one.wander = 1.4f;
		one.life = 5.0f + Random() * 4.0f;
		m_particles.Add(one);
	}
	else if(sky < 0.3f){
		const Point at{m_feet.x + std::sin(angle) * away * 0.6f, m_feet.y + Random() * 3.0f, m_feet.z + std::cos(angle) * away * 0.6f};
		if(Solid(PlaceOf({at[0], at[1], at[2]}))) return;
		one.at = at;
		one.size = 0.022f;
		one.color = {0.6f, 0.58f, 0.52f};
		one.glow = 0.05f;
		one.light = 0.4f;
		one.wander = 0.25f;
		one.life = 6.0f + Random() * 4.0f;
		m_particles.Add(one);
	}
}

void VoxelSurvival::DrawParticles(std::vector<ScriptVoxelProp>& props) const {
	const Point eye = Eye();
	for(const Particle& one : m_particles.All()){
		const float x = eye[0] - one.at[0], y = eye[1] - one.at[1], z = eye[2] - one.at[2], away = std::sqrt(x * x + y * y + z * z), size = (std::min)(one.Size(), away * 0.055f);      // 目の前の粒で、画面をふさがない
		if(away < 0.3f || size <= 0.004f) continue;
		ScriptVoxelProp prop;
		prop.position = {one.at[0], one.at[1] + size * 0.5f, one.at[2]};
		prop.yaw = std::atan2(x, z);
		prop.pitch = -std::asin(std::clamp(y / away, -1.0f, 1.0f));
		prop.size = {size, size, size};
		prop.picture = one.picture;
		prop.flags = ScriptVoxelProp::kCard | ScriptVoxelProp::kNoShadow | ScriptVoxelProp::Piece(one.piece) | (one.image ? ScriptVoxelProp::kImage : 0u);
		prop.light = one.light;
		prop.cut = 0.35f;
		std::copy(one.color.begin(), one.color.end(), prop.color);
		prop.color[3] = one.glow;
		props.push_back(prop);
	}
}
