#include "VoxelBodies.h"

#include "Voxel/VoxelFlow.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "Backends/PhysX/PxPhysicsAPI.h"
#include "Scene/System/Physic/physicSystem.h"
#include "System/Render/Features/Voxel/VoxelRenderer.h"
#include "voxelSystem.h"

using namespace physx;
using voxel::Place;

namespace {

constexpr float kWater = 1000.0f;                        // 水の密度 (kg/m³)
constexpr float kGap = 0.015f;                           // 箱を少し小さくして、隣り合うブロックに引っ掛からないようにする
constexpr float kFastest = 45.0f;

PxVec3 Px(const Vector3& v){ return {v.x, v.y, v.z}; }
Vector3 Out(const PxVec3& v){ return Vector3(v.x, v.y, v.z); }
PxVec3 Px(const std::array<float, 3>& v){ return {v[0], v[1], v[2]}; }
PxVec3 Middle(const Place& at){ return {static_cast<float>(at[0]) + 0.5f, static_cast<float>(at[1]) + 0.5f, static_cast<float>(at[2]) + 0.5f}; }

} // namespace

struct VoxelBodies::Body {
	std::uint32_t id = 0;
	voxel::BodyGrid grid;
	voxel::BodyMass mass;
	std::vector<Place> hard, soft;
	PxTransform pose{PxIdentity};                        // 重心の位置と、物の向き。Scene の座標
	PxVec3 velocity{0.0f}, spin{0.0f}, before{0.0f};
	PxRigidDynamic* actor = nullptr;
	bool rebuild = false;                                // 形が変わったので、物理の形を作り直す
	bool fresh = true;                                   // 切り離したばかりで、世界の側が追い付くのを待つ
	bool held = true, asleep = false;
	bool painted = false;                                // 面を渡したか
	PxVec3 topple{0.0f};                                 // 切られた木が倒れる軸。傾ききるまで、根元を中心に回し続ける (0 = 済んだ)
	float still = 0.0f;                                  // ほとんど動いていない秒数
	float cushion = 0.0f;                                // 枝葉が地面に触れている度合い (0..1)
	float age = 0.0f, quiet = 0.0f, sincePaint = 1.0f;
	std::size_t next = 0;                                // 次に調べる葉

	PxVec3 ToScene(const PxVec3& local) const { return pose.transform(local - Px(mass.centre)); }
	PxVec3 ToLocal(const PxVec3& scene) const { return pose.transformInv(scene) + Px(mass.centre); }
	PxVec3 SpeedAt(const PxVec3& scene) const { return held ? PxVec3(0.0f) : velocity + spin.cross(scene - pose.p); }
};

VoxelBodies::VoxelBodies(VoxelWorldInstance& world) : m_world(world), m_mesher(std::make_unique<voxel::Mesher>(world.streamer->GetWorld().GetRules())) {}
VoxelBodies::~VoxelBodies() = default;

VoxelBodies::Body* VoxelBodies::Find(std::uint32_t id) const {
	const auto found = std::find_if(m_bodies.begin(), m_bodies.end(), [&](const auto& body){ return body->id == id; });
	return found == m_bodies.end() ? nullptr : found->get();
}

VoxelBodies::Body& VoxelBodies::Add(voxel::BodyState state, bool fresh){
	Body& body = *m_bodies.emplace_back(std::make_unique<Body>());
	body.id = m_next++;
	body.grid = std::move(state.grid);
	body.pose = PxTransform(PxVec3(state.position[0] + static_cast<float>(m_world.originX), state.position[1] + static_cast<float>(m_world.originY), state.position[2] + static_cast<float>(m_world.originZ)),
		PxQuat(state.turn[0], state.turn[1], state.turn[2], state.turn[3]).getNormalized());
	body.velocity = body.before = Px(state.velocity);
	body.spin = Px(state.spin);
	body.fresh = body.held = fresh;
	Refresh(body);
	return body;
}

void VoxelBodies::Refresh(Body& body){
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	const voxel::BodyMass old = body.mass;
	body.mass = voxel::MassOf(rules, body.grid);
	if(old.mass > 0.0f){
		// 重心が動いても、ブロックの場所は動かさない。
		const PxVec3 moved = body.pose.rotate(Px(body.mass.centre) - Px(old.centre));
		body.velocity += body.spin.cross(moved);
		body.pose.p += moved;
	}
	body.hard.clear();
	body.soft.clear();
	body.grid.Each([&](const Place& at, const voxel::Cell& cell){ (rules.Of(cell.block).Opaque() ? body.hard : body.soft).push_back(at); });
	body.rebuild = true;
	body.painted = false;
	body.next = 0;
}

void VoxelBodies::Remove(std::size_t index){
	Body& body = *m_bodies[index];
	if(body.actor) m_dead.push_back(body.actor);
	if(m_world.renderer) m_world.renderer->RemoveBody(body.id);
	m_bodies.erase(m_bodies.begin() + static_cast<std::ptrdiff_t>(index));
}

void VoxelBodies::Clear(PhysicSystem* physics){
	while(!m_bodies.empty()) Remove(m_bodies.size() - 1);
	m_events.clear();
	if(!physics) return;
	for(PxRigidDynamic* actor : m_dead) physics->RemoveBody(actor);
	m_dead.clear();
}

int VoxelBodies::Fell(const Place& at, const Vector3& push){
	voxel::Streamer& streamer = *m_world.streamer;
	const std::optional<voxel::Cell> old = streamer.GetCell(at[0], at[1], at[2]);
	const bool natural = streamer.GetWorld().Natural(at[0], at[1], at[2]);
	if(!old || !streamer.Break(at[0], at[1], at[2])) return -1;
	const auto fallen = voxel::FindFallen(streamer.GetWorld().GetRules(), at, *old, natural, [&](const Place& p){ return streamer.GetCell(p[0], p[1], p[2]); },
		[&](const Place& p){ return streamer.GetWorld().Natural(p[0], p[1], p[2]); });
	const float length = std::hypot(push.x, push.z);
	const PxVec3 way = length > 1.0e-4f ? PxVec3(push.x / length, 0.0f, push.z / length) : PxVec3(0.0f);
	for(const std::vector<voxel::Placed>& tree : fallen){
		voxel::BodyState state;
		state.grid = voxel::BodyGrid::Of(tree);
		const voxel::BodyMass mass = voxel::MassOf(streamer.GetWorld().GetRules(), state.grid);
		state.position = mass.centre;
		// 切り口を軸に、押した向きへ傾き始める。
		constexpr float turn = 0.45f;
		const PxVec3 spin = PxVec3(0.0f, 1.0f, 0.0f).cross(way) * turn, move = way * turn * (std::min)(mass.centre[1] - static_cast<float>(at[1]), 8.0f);
		state.spin = {spin.x, spin.y, spin.z};
		state.velocity = {move.x, move.y, move.z};
		for(const auto& [place, cell] : tree) streamer.SetCell(place[0], place[1], place[2], streamer.GetWorld().GetRules().Drained(streamer.GetCell(place[0], place[1], place[2]).value_or(voxel::Cell{})), false);
		Add(std::move(state), true).topple = PxVec3(0.0f, 1.0f, 0.0f).cross(way);
	}
	return static_cast<int>(fallen.size());
}

bool VoxelBodies::Raycast(const Vector3& origin, const Vector3& direction, float reach, Hit& out) const {
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	bool found = false;
	for(const auto& body : m_bodies){
		const PxVec3 from = body->ToLocal(Px(origin)), way = body->pose.rotateInv(Px(direction));
		const auto hit = voxel::CastRay(rules, {from.x, from.y, from.z}, {way.x, way.y, way.z}, reach, [&](int x, int y, int z){ return std::optional<voxel::Cell>(body->grid.At({x, y, z})); });
		if(!hit) continue;
		found = true;
		reach = hit->distance;
		out.body = body->id;
		out.cell = hit->cell;
		out.block = hit->block;
		out.point = Out(Px(origin) + Px(direction) * hit->distance);
		out.normal = Out(body->pose.rotate(PxVec3(static_cast<float>(hit->normal[0]), static_cast<float>(hit->normal[1]), static_cast<float>(hit->normal[2]))));
		out.centre = Out(body->ToScene(Middle(hit->cell)));
		out.distance = hit->distance;
	}
	return found;
}

bool VoxelBodies::Break(std::uint32_t id, const Place& cell, voxel::BlockId& block){
	const auto found = std::find_if(m_bodies.begin(), m_bodies.end(), [&](const auto& body){ return body->id == id; });
	if(found == m_bodies.end() || !((block = (*found)->grid.At(cell).block))) return false;
	Body& body = **found;
	const voxel::Rules& rules = m_world.streamer->GetWorld().GetRules();
	body.grid.Set(cell, {});
	if(rules.Of(block).trunk) voxel::CutLogs(rules, cell, [&](const Place& at){ return std::optional<voxel::Cell>(body.grid.At(at)); }, [&](const Place& at, const voxel::Cell& log){ body.grid.Set(at, log); });
	if(!rules.Of(block).Opaque()){ Refresh(body); return true; }
	voxel::Pieces pieces = voxel::Split(rules, body.grid);
	for(const auto& [at, leaf] : pieces.loose) Tell({Event::Kind::Leaf, Out(body.ToScene(Middle(at))), leaf.block, 0.0f, 0.0f, id});
	if(pieces.bodies.size() == 1){
		body.grid = std::move(pieces.bodies.front());
		Refresh(body);
		return true;
	}
	// 切れた物は、元の動きを引き継いだ別の物になる。
	for(voxel::BodyGrid& piece : pieces.bodies){
		voxel::BodyState state;
		const voxel::BodyMass mass = voxel::MassOf(rules, piece);
		const PxVec3 at = body.ToScene(Px(mass.centre)), speed = body.SpeedAt(at);
		state.grid = std::move(piece);
		state.position = {at.x - static_cast<float>(m_world.originX), at.y - static_cast<float>(m_world.originY), at.z - static_cast<float>(m_world.originZ)};
		state.turn = {body.pose.q.x, body.pose.q.y, body.pose.q.z, body.pose.q.w};
		state.velocity = {speed.x, speed.y, speed.z};
		state.spin = {body.spin.x, body.spin.y, body.spin.z};
		Add(std::move(state), body.fresh);
	}
	Remove(static_cast<std::size_t>(std::find_if(m_bodies.begin(), m_bodies.end(), [&](const auto& one){ return one->id == id; }) - m_bodies.begin()));
	return true;
}

bool VoxelBodies::Push(std::uint32_t id, const Vector3& point, const Vector3& impulse){
	Body* body = Find(id);
	if(!body || body->mass.mass <= 0.0f || body->held) return false;
	// 次の歩で、物理へ渡す。
	const PxVec3 push = Px(impulse), arm = Px(point) - body->pose.p;
	const float size = (std::max)((body->mass.inertia[0] + body->mass.inertia[1] + body->mass.inertia[2]) / 3.0f, 1.0f);
	body->velocity += push / body->mass.mass;
	body->spin += arm.cross(push) / size;
	if(body->actor){
		body->actor->setLinearVelocity(body->velocity);
		body->actor->setAngularVelocity(body->spin);
	}
	body->asleep = false;
	return true;
}

bool VoxelBodies::TouchAt(const Vector3& centre, float radius, Touch& out) const {
	const int reach = static_cast<int>(std::ceil(radius));
	for(const auto& body : m_bodies){
		const PxVec3 local = body->ToLocal(Px(centre));
		const Place at{static_cast<int>(std::floor(local.x)), static_cast<int>(std::floor(local.y)), static_cast<int>(std::floor(local.z))};
		bool close = true;
		for(std::size_t k = 0; k < 3; ++k) close &= at[k] >= body->grid.low[k] - reach && at[k] < body->grid.low[k] + body->grid.size[k] + reach;
		if(!close) continue;
		for(int y = -reach; y <= reach; ++y) for(int z = -reach; z <= reach; ++z) for(int x = -reach; x <= reach; ++x){
			const Place cell{at[0] + x, at[1] + y, at[2] + z};
			const voxel::BlockId block = body->grid.At(cell).block;
			if(!m_world.streamer->GetWorld().GetRules().Of(block).Opaque()) continue;
			const PxVec3 low(static_cast<float>(cell[0]), static_cast<float>(cell[1]), static_cast<float>(cell[2]));
			const PxVec3 nearest = local.maximum(low).minimum(low + PxVec3(1.0f));
			if((nearest - local).magnitudeSquared() > radius * radius) continue;
			out = {body->id, block, Out(body->SpeedAt(body->ToScene(nearest))), body->mass.mass, cell, Out(body->ToScene(Middle(cell)))};
			return true;
		}
	}
	return false;
}

std::vector<VoxelBodies::Info> VoxelBodies::List() const {
	std::vector<Info> list;
	for(const auto& body : m_bodies) list.push_back({body->id, Out(body->pose.p), Out(body->held ? PxVec3(0.0f) : body->velocity), body->mass.mass, static_cast<int>(body->hard.size()), static_cast<int>(body->soft.size()), body->held, body->asleep});
	return list;
}
void VoxelBodies::Met(const Place& at, voxel::BlockId before, voxel::BlockId after){
	Tell({Event::Kind::Contact, Vector3(static_cast<float>(at[0] + m_world.originX) + 0.5f, static_cast<float>(at[1] + m_world.originY) + 0.5f, static_cast<float>(at[2] + m_world.originZ) + 0.5f), after, 0.0f, 0.0f, before});
}

std::vector<VoxelBodies::Event> VoxelBodies::TakeEvents(){ return std::exchange(m_events, {}); }

void VoxelBodies::Mark(std::uint32_t body, const Place& cell, float progress){ if(m_world.renderer) m_world.renderer->MarkBody(body, cell, progress); }

std::string VoxelBodies::Save() const {
	if(m_bodies.empty()) return {};
	std::vector<voxel::BodyState> all;
	for(const auto& body : m_bodies){
		const PxVec3 at = body->pose.p - PxVec3(static_cast<float>(m_world.originX), static_cast<float>(m_world.originY), static_cast<float>(m_world.originZ));
		all.push_back({body->grid, {at.x, at.y, at.z}, {body->velocity.x, body->velocity.y, body->velocity.z}, {body->spin.x, body->spin.y, body->spin.z}, {body->pose.q.x, body->pose.q.y, body->pose.q.z, body->pose.q.w}});
	}
	return voxel::EncodeBodies(m_world.streamer->GetWorld().GetRules(), all);
}

bool VoxelBodies::Load(std::string_view data){
	while(!m_bodies.empty()) Remove(m_bodies.size() - 1);
	m_events.clear();
	if(data.empty()) return true;
	auto all = voxel::DecodeBodies(m_world.streamer->GetWorld().GetRules(), data);
	if(!all) return false;
	for(voxel::BodyState& state : *all) Add(std::move(state), true);
	return true;
}

// ---------------------------------------------------------------- 物理

std::set<voxel::CubeKey> VoxelBodies::Around(const Body& body, float reach) const {
	PxBounds3 bounds = PxBounds3::empty();
	const voxel::BodyGrid& grid = body.grid;
	for(int n = 0; n < 8; ++n) bounds.include(body.ToScene(PxVec3(static_cast<float>(grid.low[0] + (n & 1 ? grid.size[0] : 0)), static_cast<float>(grid.low[1] + (n & 2 ? grid.size[1] : 0)), static_cast<float>(grid.low[2] + (n & 4 ? grid.size[2] : 0)))));
	bounds.fattenFast(reach);
	std::set<voxel::CubeKey> cubes;
	const auto cube = [](float value, int origin){ return voxel::CubeOf(static_cast<int>(std::floor(value)) - origin); };
	for(int y = cube(bounds.minimum.y, m_world.originY); y <= cube(bounds.maximum.y, m_world.originY); ++y) for(int z = cube(bounds.minimum.z, m_world.originZ); z <= cube(bounds.maximum.z, m_world.originZ); ++z)
		for(int x = cube(bounds.minimum.x, m_world.originX); x <= cube(bounds.maximum.x, m_world.originX); ++x) cubes.insert({x, y, z});
	return cubes;
}

void VoxelBodies::Wanted(std::set<voxel::CubeKey>& wanted) const {
	for(const auto& body : m_bodies){
		// 読み込まれていない所では、止めて待たせる。
		const PxVec3 at = body->pose.p;
		if(!m_world.streamer->GetCell(static_cast<int>(std::floor(at.x)) - m_world.originX, static_cast<int>(std::floor(at.y)) - m_world.originY, static_cast<int>(std::floor(at.z)) - m_world.originZ)) continue;
		wanted.merge(Around(*body, body->asleep ? 1.0f : 4.0f));
	}
}

void VoxelBodies::Create(PhysicSystem& physics, Body& body){
	if(body.actor){ physics.RemoveBody(body.actor); body.actor = nullptr; }
	body.rebuild = false;
	const PxVec3 centre = Px(body.mass.centre);
	std::vector<PxTransform> places;
	std::vector<PxVec3> halves;
	for(const voxel::BodyBox& box : voxel::SolidBoxes(m_world.streamer->GetWorld().GetRules(), body.grid)){
		places.push_back(PxTransform((Px(box.low) + Px(box.high)) * 0.5f - centre));
		halves.push_back((Px(box.high) - Px(box.low)) * 0.5f - PxVec3(kGap));
	}
	const auto& i = body.mass.inertia;
	body.actor = physics.AddBody(places, halves, body.pose, body.mass.mass, PxMat33(PxVec3(i[0], i[3], i[4]), PxVec3(i[3], i[1], i[5]), PxVec3(i[4], i[5], i[2])), m_world.entity, m_world.scene);
	if(!body.actor) return;
	PxSceneWriteLock lock(*physics.GetScene());
	body.actor->setMaxLinearVelocity(kFastest);
	body.actor->setMaxDepenetrationVelocity(3.0f);
	body.actor->setLinearDamping(0.02f);
	body.actor->setAngularDamping(0.12f);
	body.actor->setSolverIterationCounts(10, 3);
	if(body.held) body.actor->setRigidBodyFlag(PxRigidBodyFlag::eKINEMATIC, true);
	else { body.actor->setLinearVelocity(body.velocity); body.actor->setAngularVelocity(body.spin); }
}

void VoxelBodies::Read(Body& body) const {
	if(!body.actor || body.held || body.rebuild) return;
	// 物理の側の原点は重心。
	body.pose = body.actor->getGlobalPose();
	body.velocity = body.actor->getLinearVelocity();
	body.spin = body.actor->getAngularVelocity();
	body.asleep = body.actor->isSleeping();
}

// 水に入った分だけ持ち上げ、動きを鈍らせる。
void VoxelBodies::Float(Body& body) const {
	const voxel::Streamer& streamer = *m_world.streamer;
	const voxel::Rules& rules = streamer.GetWorld().GetRules();
	const std::size_t step = body.hard.size() / 48 + 1;
	for(std::size_t n = 0; n < body.hard.size(); n += step){
		const PxVec3 at = body.ToScene(Middle(body.hard[n]));
		const int x = static_cast<int>(std::floor(at.x)) - m_world.originX, z = static_cast<int>(std::floor(at.z)) - m_world.originZ;
		int y = static_cast<int>(std::floor(at.y - 0.45f)) - m_world.originY;
		const auto liquid = [&](int height){ const auto cell = streamer.GetCell(x, height, z); return cell && rules.LiquidIn(*cell) != voxel::kAir; };
		if(!liquid(y)) continue;
		int top = y;
		while(top < y + 2 && liquid(top + 1)) ++top;
		const voxel::Cell surface = streamer.GetCell(x, top, z).value_or(voxel::Cell{});
		const float level = static_cast<float>(top + m_world.originY) + (voxel::Flow::IsLiquid(rules, surface) ? voxel::LiquidHeight(surface.state) : voxel::kLiquidLevel), under = std::clamp(level - (at.y - 0.5f), 0.0f, 1.0f) * static_cast<float>(step);
		const PxVec3 lift(0.0f, under * (std::min)(rules.Of(rules.LiquidIn(surface)).density, 1.5f * kWater) * 9.0f, 0.0f), drag = body.SpeedAt(at) * (-900.0f * under);
		PxRigidBodyExt::addForceAtPos(*body.actor, lift + drag, at, PxForceMode::eFORCE, false);
	}
}

// 地面に押し付けられた葉と、幹の通り道にある世界の葉は、散る。
void VoxelBodies::Crush(Body& body){
	voxel::Streamer& streamer = *m_world.streamer;
	const voxel::Rules& rules = streamer.GetWorld().GetRules();
	const auto place = [&](const PxVec3& at){ return Place{static_cast<int>(std::floor(at.x)) - m_world.originX, static_cast<int>(std::floor(at.y)) - m_world.originY, static_cast<int>(std::floor(at.z)) - m_world.originZ}; };
	std::vector<Place> gone;
	int pressed = 0;
	for(std::size_t n = 0; n < body.soft.size() / 4 + 1 && !body.soft.empty(); ++n){
		body.next = (body.next + 1) % body.soft.size();
		const Place cell = body.soft[body.next];
		const PxVec3 at = body.ToScene(Middle(cell));
		const Place ground = place(at);
		const auto block = streamer.GetCell(ground[0], ground[1], ground[2]);
		if(!block || !body.grid.At(cell).block) continue;
		if(!rules.Of(block->block).Opaque()){
			const auto under = streamer.GetCell(ground[0], ground[1] - 1, ground[2]);
			pressed += under && rules.Of(under->block).Opaque();
			continue;
		}
		++pressed;
		Tell({Event::Kind::Leaf, Out(at), body.grid.At(cell).block, 0.0f, 0.0f, body.id});
		body.grid.Set(cell, {});
		gone.push_back(cell);
	}
	if(!gone.empty()){
		std::erase_if(body.soft, [&](const Place& at){ return std::find(gone.begin(), gone.end(), at) != gone.end(); });
		body.painted = false;
	}
	// 枝葉は、地面に触れると転がりを受け止める。
	body.cushion += ((pressed > 0 ? 1.0f : 0.0f) - body.cushion) * 0.12f;
	body.actor->setAngularDamping(0.12f + 2.6f * body.cushion);
	body.actor->setLinearDamping(0.02f + 0.7f * body.cushion);
	int left = 16;
	for(const Place& cell : body.hard){
		if(left <= 0) break;
		const PxVec3 at = body.ToScene(Middle(cell)), speed = body.SpeedAt(at);
		if(speed.magnitudeSquared() < 1.0f) continue;
		for(const float ahead : {0.0f, 0.6f}){
			const Place there = place(at + speed.getNormalized() * ahead);
			const auto block = streamer.GetCell(there[0], there[1], there[2]);
			if(!block || rules.Of(block->block).shape != voxel::BlockShape::Leaves || !streamer.GetWorld().Natural(there[0], there[1], there[2]) || !streamer.Break(there[0], there[1], there[2])) continue;
			Tell({Event::Kind::Leaf, Out(Middle(there) + PxVec3(static_cast<float>(m_world.originX), static_cast<float>(m_world.originY), static_cast<float>(m_world.originZ))), block->block, 0.0f, 0.0f, body.id});
			--left;
		}
	}
}

void VoxelBodies::Step(PhysicSystem& physics, float dt, const std::set<voxel::CubeKey>& ready){
	for(PxRigidDynamic* actor : m_dead) physics.RemoveBody(actor);
	m_dead.clear();
	while(m_bodies.size() > kMost){
		const Body& oldest = *m_bodies.front();
		for(const Place& at : oldest.hard) Tell({Event::Kind::Dissolve, Out(oldest.ToScene(Middle(at))), oldest.grid.At(at).block, 0.0f, 0.0f, oldest.id});
		if(oldest.actor) m_dead.push_back(oldest.actor);
		if(m_world.renderer) m_world.renderer->RemoveBody(oldest.id);
		m_bodies.erase(m_bodies.begin());
	}
	const float floor_ = static_cast<float>(m_world.streamer->GetWorld().BottomLevel() + m_world.originY) - 16.0f;
	for(std::size_t n = m_bodies.size(); n-- > 0;) if(m_bodies[n]->pose.p.y < floor_ || !m_bodies[n]->pose.isFinite()) Remove(n);

	for(const auto& one : m_bodies){
		Body& body = *one;
		Read(body);
		body.age += dt;
		if(body.rebuild) Create(physics, body);
		if(!body.actor) continue;

		const std::set<voxel::CubeKey> cubes = Around(body, 0.5f);
		const bool ground = std::all_of(cubes.begin(), cubes.end(), [&](const voxel::CubeKey& key){ return body.fresh ? ready.contains(key) : m_world.bodies.contains(key); });
		bool hold = !ground;
		if(body.fresh && ground){
			// 絵の方も、木の消えた物に替わるのを待つ。
			body.quiet = m_world.streamer->MeshesReady(cubes) ? body.quiet + dt : 0.0f;
			hold = body.quiet < 0.05f && body.age < 1.0f;
			body.fresh = hold;
		}
		if(hold != body.held){
			PxSceneWriteLock lock(*physics.GetScene());
			body.held = hold;
			body.actor->setRigidBodyFlag(PxRigidBodyFlag::eKINEMATIC, hold);
			if(!hold){
				body.actor->setLinearVelocity(body.velocity);
				body.actor->setAngularVelocity(body.spin);
				body.before = body.velocity;
			}
		}
		if(body.held || body.asleep) continue;
		{
			// 1 歩で落ちる分より大きく速さが変わったら、ぶつかった。
			const float jolt = (body.velocity - body.before - PxVec3(0.0f, -9.0f * dt, 0.0f)).magnitude();
			body.before = body.velocity;
			if(jolt > 0.8f && !body.hard.empty()){
				PxVec3 lowest = body.ToScene(Middle(body.hard.front()));
				for(const Place& at : body.hard) if(const PxVec3 here = body.ToScene(Middle(at)); here.y < lowest.y) lowest = here;
				Tell({Event::Kind::Land, Out(lowest - PxVec3(0.0f, 0.5f, 0.0f)), body.grid.At(body.hard.front()).block, jolt, body.mass.mass, body.id});
			}
		}
		{
			PxSceneWriteLock lock(*physics.GetScene());
			if(body.topple.magnitudeSquared() > 0.0f){
				// 地面に着いた時に勢いが消えても、立ったままにならないように。
				constexpr float turn = 0.55f;
				const float now = body.spin.dot(body.topple);
				if(body.pose.q.rotate(PxVec3(0.0f, 1.0f, 0.0f)).y < 0.8f || body.age > 6.0f) body.topple = PxVec3(0.0f);
				else if(now < turn){
					const float height = (std::min)(body.mass.centre[1] - static_cast<float>(body.grid.low[1]), 12.0f), more = (std::min)(turn - now, 2.0f * dt);
					body.spin += body.topple * more;
					body.velocity += body.topple.cross(PxVec3(0.0f, height, 0.0f)) * more;
					body.before = body.velocity;
					body.actor->setAngularVelocity(body.spin);
					body.actor->setLinearVelocity(body.velocity);
				}
			}
			// わずかに揺れ続ける物も、眠らせる。
			body.still = body.topple.isZero() && body.velocity.magnitudeSquared() < 0.02f && body.spin.magnitudeSquared() < 0.01f ? body.still + dt : 0.0f;
			if(body.still > 1.5f){ body.still = 0.0f; body.actor->putToSleep(); body.asleep = true; continue; }
			Float(body);
		}
		Crush(body);
	}
}

// 足元の地面が変わったら、眠っていた物を起こす。
void VoxelBodies::GroundChanged(const voxel::CubeKey& cube){
	for(const auto& body : m_bodies) if(body->asleep && !body->held && body->actor && Around(*body, 0.5f).contains(cube)){
		body->actor->wakeUp();
		body->asleep = false;
	}
}

void VoxelBodies::Present(){
	if(!m_world.renderer) return;
	for(const auto& one : m_bodies){
		Body& body = *one;
		Read(body);
		body.sincePaint += 1.0f / 60.0f;
		if(!body.painted && body.sincePaint > 0.1f){
			body.painted = true;
			body.sincePaint = 0.0f;
			m_world.renderer->SetBody(body.id, voxel::MeshBody(*m_mesher, m_world.streamer->GetWorld().GetRules(), body.grid), *m_world.streamer);
		}
		const PxMat33 turn(body.pose.q);
		const PxVec3 pivot = Px(body.mass.centre) + PxVec3(static_cast<float>(m_world.originX), static_cast<float>(m_world.originY), static_cast<float>(m_world.originZ));
		VoxelRenderer::Pose pose;
		for(int row = 0; row < 3; ++row) pose.turn[static_cast<std::size_t>(row)] = {turn(row, 0), turn(row, 1), turn(row, 2), 0.0f};
		pose.pivot = {pivot.x, pivot.y, pivot.z, 1.0f};
		pose.at = {body.pose.p.x, body.pose.p.y, body.pose.p.z, 0.0f};
		m_world.renderer->MoveBody(body.id, pose);
	}
}
