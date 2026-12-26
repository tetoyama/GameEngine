// VoxelSurvival の、ブロック・落ちている物・生き物の部分。
#include "VoxelSurvival.h"

#include "Voxel/VoxelWeather.h"

#include "ThirdPersonCharacter.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/transformComponent.h"

#include <algorithm>
#include <cmath>

using namespace craft;

namespace {
constexpr float kKeep = 300.0f, kWarn = 20.0f;             // 落ちている物が消えるまでと、その前に点滅する秒数
constexpr Place kSides[6] = {{0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
Place Step(const Place& at, const Place& by){ return {at[0] + by[0], at[1] + by[1], at[2] + by[2]}; }
}

Vector3 VoxelSurvival::Centre(const Place& at) const { return Vector3(static_cast<float>(at[0] + m_origin[0]) + 0.5f, static_cast<float>(at[1] + m_origin[1]) + 0.5f, static_cast<float>(at[2] + m_origin[2]) + 0.5f); }
VoxelSurvival::Place VoxelSurvival::PlaceOf(const Vector3& p) const { return {static_cast<int>(std::floor(p.x)) - m_origin[0], static_cast<int>(std::floor(p.y)) - m_origin[1], static_cast<int>(std::floor(p.z)) - m_origin[2]}; }
uint32_t VoxelSurvival::BlockId(const std::string& name) const { const auto found = m_blockIds.find(name); return found == m_blockIds.end() ? 0u : found->second; }
std::string VoxelSurvival::BlockAt(const Place& at) const { const uint32_t id = m_voxel->GetBlock(Centre(at)); return id && id < m_blockNames.size() ? m_blockNames[id] : std::string(); }
bool VoxelSurvival::Solid(const Place& at) const { const Vector3 centre = Centre(at); if(!m_voxel->IsLoaded(centre)) return true; const uint32_t id = m_voxel->GetBlock(centre); return id < m_solidId.size() && m_solidId[id]; }
bool VoxelSurvival::Open(const Place& at) const {
	const std::string block = BlockAt(at);
	if(block.empty()) return m_voxel->IsLoaded(Centre(at));
	const VoxelAPI::Shape shape = m_voxel->ShapeOf(BlockId(block));
	return shape == VoxelAPI::Shape::Liquid || (shape == VoxelAPI::Shape::Cross && m_rules.MiningOf(block).hardness <= 0.0f && block != "torch" && block != "sapling" && block.rfind("wheat", 0) != 0);
}
uint32_t VoxelSurvival::Picture(const std::string& name) const { const int image = m_voxel->ImageOf(name.c_str()); return image < 0 ? 0u : static_cast<uint32_t>(image); }

bool VoxelSurvival::Put(const Place& at, const std::string& block){
	if(!Open(at) || !m_voxel->SetBlock(Centre(at), BlockId(block))) return false;
	++m_edits;
	Changed(at);
	return true;
}

// 壊して、中身と落とす物を散らす。tool があれば使った分だけ減らす。
bool VoxelSurvival::Dig(const Place& at, Stack* tool, bool drops, bool hold){
	const std::string block = BlockAt(at);
	const Mining& mining = m_rules.MiningOf(block);
	const Vector3 centre = Centre(at);
	if(block.empty() || mining.hardness < 0.0f) return false;
	const int fallen = hold ? (m_voxel->Break(centre) ? 0 : -1) : m_voxel->Fell(centre, Ahead());
	if(fallen < 0) return false;
	if(const auto found = m_chests.find(at); found != m_chests.end()){ for(const Stack& stack : found->second) if(!stack.Empty()) Drop(stack, centre); m_chests.erase(found); }
	if(const auto found = m_tables.find(at); found != m_tables.end()){ for(const Stack& stack : found->second) if(!stack.Empty()) Drop(stack, centre); m_tables.erase(found); }
	if(const auto found = m_furnaces.find(at); found != m_furnaces.end()){ for(const Stack& stack : {found->second.input, found->second.fuel, found->second.output}) if(!stack.Empty()) Drop(stack, centre); m_furnaces.erase(found); }
	m_growing.erase(at);
	if(m_bed && *m_bed == at) m_bed.reset();
	if(drops) Spoils(block, centre, tool);
	else if(tool && mining.hardness > 0.0f && m_rules.Of(tool->item).uses > 0) Wear(m_rules, *tool, 1);
	m_life.tired += 0.005f;
	++m_edits;
	Changed(at);
	if(tool || drops) Chips(centre, block, 16);
	if(fallen > 0) AudioPlay("Crack Sound");
	else if(m_rules.Is(block, "#logs")) ScatterLeaves(at);
	return true;
}

void VoxelSurvival::Spoils(const std::string& block, const Vector3& position, Stack* tool){
	for(Stack stack : m_rules.Drops(block, tool ? *tool : Stack{}, [this]{ return Random(); })){
		// 掘った原石が、焼けて出る。石や丸太のように、置ける物はそのまま。
		if(tool && m_gifts["smelt"] > 0.0f && m_rules.Of(stack.item).block.empty()) if(const auto* baked = m_rules.Smelt(stack.item)) stack = {baked->result.item, stack.count * baked->result.count};
		Drop(stack, position);
	}
	if(tool && m_rules.MiningOf(block).hardness > 0.0f && m_rules.Of(tool->item).uses > 0) Wear(m_rules, *tool, m_rules.Of(tool->item).tool == "sword" ? 2 : 1);
}

bool VoxelSurvival::Supported(const Place& at, const std::string& block) const {
	const std::string& needs = m_rules.MiningOf(block).needs;
	if(needs.empty()) return true;
	const Place under{at[0], at[1] - 1, at[2]};
	return needs == "#any" ? Solid(under) : m_rules.Is(BlockAt(under), needs);
}

void VoxelSurvival::Changed(const Place& at){
	// 上へ順に: 支えを失った草は散り、砂は落ち始める。
	for(Place now = at;; ++now[1]){
		const std::string block = BlockAt(now);
		if(block.empty()){ if(now == at) continue; break; }
		const Mining& mining = m_rules.MiningOf(block);
		if(!Supported(now, block)){ Dig(now, nullptr, true); break; }
		if(!mining.falls || !Open({now[0], now[1] - 1, now[2]})){ if(now == at) continue; break; }
		if(!m_voxel->Break(Centre(now))) break;
		const Vector3 centre = Centre(now);
		m_falling.push_back({block, {centre.x, centre.y, centre.z}, 0.0f});
		++m_edits;
	}
}

// 幹とのつながりを失った葉だけが、少しずつ散る。
void VoxelSurvival::ScatterLeaves(const Place& at){
	const auto leaf = [this](const Place& one){ return m_rules.Is(BlockAt(one), "#leaves"); };
	std::vector<Around> leaves = Vein(at, 500, leaf);
	leaves.erase(leaves.begin());
	std::erase_if(leaves, [&](const Around& one){ return std::abs(one.at[0] - at[0]) > 7 || std::abs(one.at[2] - at[2]) > 7; });
	for(const Place& loose : Loose(leaves, 6, [this](const Place& one){ return m_rules.Is(BlockAt(one), "#logs"); }))
		if(std::none_of(m_later.begin(), m_later.end(), [&](const Later& one){ return one.what == 1 && one.at == loose; })) m_later.push_back({loose, 0.4f + Random() * 3.0f, BlockAt(loose), 1});
}

void VoxelSurvival::Drop(const Stack& stack, const Vector3& position, bool thrown){
	if(stack.Empty()) return;
	Dropped one{stack, {position.x, position.y, position.z}, {(Random() - 0.5f) * 2.4f, 2.2f, (Random() - 0.5f) * 2.4f}};
	if(thrown) if(const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()))){
		const Point eye = Eye();
		const float x = lens->Target.x - eye[0], z = lens->Target.z - eye[2], length = (std::max)(std::hypot(x, z), 1.0e-4f);
		one.speed = {x / length * 4.5f, 2.4f, z / length * 4.5f};
		one.wait = 1.4f;
	}
	// 近くの同じ物は 1 つの山にまとめる。
	if(!thrown) for(Dropped& other : m_drops) if(other.stack.Same(stack) && other.stack.count + stack.count <= m_rules.StackSize(stack) && std::hypot(other.at[0] - position.x, other.at[1] - position.y, other.at[2] - position.z) < 2.5f){
		other.stack.count += stack.count;
		other.age = 0.0f;
		other.wait = (std::max)(other.wait, 0.3f);
		return;
	}
	if(m_drops.size() >= 200) m_drops.erase(m_drops.begin());
	m_drops.push_back(one);
}

void VoxelSurvival::MoveThings(float dt){
	for(size_t n = 0; n < m_drops.size();){
		Dropped& one = m_drops[n];
		one.age += dt;
		one.wait -= dt;
		const float dx = m_feet.x - one.at[0], dy = m_feet.y + 0.8f - one.at[1], dz = m_feet.z - one.at[2], away = std::hypot(dx, dy, dz);
		bool gone = one.age > kKeep;
		if(one.wait <= 0.0f && !m_life.Dead() && away < 1.9f + m_gifts["magnet"]){
			// 入る分だけ吸い寄せる。持ち物がいっぱいなら、背中の荷物へ。
			if(m_screen->Room(one.stack) > 0){
				if(away < 0.7f){
					Stack stack = one.stack;
					const int left = m_screen->Gain(stack);
					Tell("", one.stack.item, one.stack.count - left);
					one.stack.count = left;
					gone = left == 0;
					one.wait = 0.5f;
					AudioPlay("Pick Sound");
				}
				else { const float pull = (std::min)(dt * 9.0f, 1.0f) / away * 0.9f; one.at = {one.at[0] + dx * pull, one.at[1] + dy * pull, one.at[2] + dz * pull}; one.still = false; }
			}
		}
		if(!gone && Hot({one.at[0], one.at[1], one.at[2]})){      // 溶岩に落ちた物は燃える
			gone = true;
			Specks({one.at[0], one.at[1] + 0.2f, one.at[2]}, 6, {1.0f, 0.45f, 0.1f}, 1.6f, 0.06f, -0.5f, 4.0f, 0.3f);
		}
		if(!gone){
			const auto solid = [this](float x, float y, float z){ return Solid(PlaceOf({x, y, z})); };
			if(!one.still || std::fmod(one.age, 0.5f) < dt){
				one.speed[1] = (std::max)(one.speed[1] - 16.0f * dt, -20.0f);
				if(m_voxel->LiquidAt({one.at[0], one.at[1], one.at[2]})){
					one.speed[1] = 0.6f;
					if(const auto flow = m_voxel->FlowAt({one.at[0], one.at[1], one.at[2]})){ one.speed[0] += (flow->velocity.x - one.speed[0]) * (std::min)(dt * 3.0f, 1.0f); one.speed[2] += (flow->velocity.z - one.speed[2]) * (std::min)(dt * 3.0f, 1.0f); }
				}
				Point next{one.at[0] + one.speed[0] * dt, one.at[1], one.at[2] + one.speed[2] * dt};
				if(solid(next[0], next[1], next[2])){ next[0] = one.at[0]; next[2] = one.at[2]; one.speed[0] = one.speed[2] = 0.0f; }
				next[1] += one.speed[1] * dt;
				one.still = false;
				if(one.speed[1] < 0.0f && solid(next[0], next[1] - 0.15f, next[2])){
					next[1] = std::floor(next[1] - 0.15f) + 1.15f;
					one.speed = {one.speed[0] * 0.6f, 0.0f, one.speed[2] * 0.6f};
					one.still = std::abs(one.speed[0]) + std::abs(one.speed[2]) < 0.05f;
				}
				one.at = next;
			}
		}
		if(gone){ m_drops.erase(m_drops.begin() + static_cast<std::ptrdiff_t>(n)); continue; }
		++n;
	}
	// 離れて落ちた同じ物も、止まったら寄せる。
	if(m_drops.size() > 1 && std::fmod(m_time, 1.0f) < dt) for(size_t a = 0; a < m_drops.size(); ++a) for(size_t b = a + 1; b < m_drops.size();){
		if(m_drops[a].stack.Same(m_drops[b].stack) && m_drops[a].stack.count + m_drops[b].stack.count <= m_rules.StackSize(m_drops[a].stack) && std::hypot(m_drops[a].at[0] - m_drops[b].at[0], m_drops[a].at[1] - m_drops[b].at[1], m_drops[a].at[2] - m_drops[b].at[2]) < 1.5f){
			m_drops[a].stack.count += m_drops[b].stack.count;
			m_drops[a].age = (std::min)(m_drops[a].age, m_drops[b].age);
			m_drops.erase(m_drops.begin() + static_cast<std::ptrdiff_t>(b));
		}
		else ++b;
	}

	for(size_t n = 0; n < m_falling.size();){
		Falling& one = m_falling[n];
		one.speed = (std::min)(one.speed + 18.0f * dt, 24.0f);
		one.at[1] -= one.speed * dt;
		const Place at = PlaceOf({one.at[0], one.at[1] - 0.5f, one.at[2]});
		if(Open(at) && at[1] > -64){ ++n; continue; }
		const Falling landed = one;
		m_falling.erase(m_falling.begin() + static_cast<std::ptrdiff_t>(n));
		const Place rest{at[0], at[1] + 1, at[2]};
		if(!Put(rest, landed.block)) Drop({m_rules.Find(landed.block), 1}, Centre(rest));
	}

	std::vector<Later> due;
	std::erase_if(m_later, [&](Later& one){ if((one.wait -= dt) > 0.0f) return false; due.push_back(one); return true; });
	int sounds = 0;
	for(const Later& one : due){
		if(BlockAt(one.at) != one.block) continue;                // もう別の物になっている
		const Stack used = Held();
		if(one.what == 0){
			if(!m_rules.Harvests(one.block, used)){ m_later.clear(); break; }   // 道具が壊れた、持ち替えた
			if(Dig(one.at, &Held(), true, std::any_of(m_later.begin(), m_later.end(), [](const Later& other){ return other.what == 0; }) || &one != &due.back()) && !sounds++) AudioPlay("Dig Sound");
			AfterUse(used);
		}
		else Dig(one.at, nullptr, true);
	}
	// 死んだ所の荷物。触れると、元のマスへ戻る。
	for(size_t n = 0; n < m_graves.size() && !m_life.Dead(); ++n){
		const Vector3 at = Centre(m_graves[n].at);
		if(std::hypot(at.x - m_feet.x, at.y - m_feet.y - 0.5f, at.z - m_feet.z) > 1.6f) continue;
		Slots rest;
		for(size_t slot = 0; slot < m_graves[n].slots.size(); ++slot){
			Stack& stack = m_graves[n].slots[slot];
			Stack& mine = slot < static_cast<size_t>(kBag) ? m_screen->bag[slot] : m_screen->worn[slot - static_cast<size_t>(kBag)];
			if(!stack.Empty() && mine.Empty()) std::swap(stack, mine);
			else if(!stack.Empty()) rest.push_back(stack);
		}
		for(Stack& stack : rest) if(m_screen->Gain(stack) > 0) Drop(stack, at);
		m_graves.erase(m_graves.begin() + static_cast<std::ptrdiff_t>(n));
		m_before = m_screen->bag;
		++m_edits;
		Tell("survival.pack_back");
		AudioPlay("Pick Sound");
		break;
	}
}

void VoxelSurvival::Grow(float dt){
	std::vector<Place> due;
	for(auto& [at, wait] : m_growing) if((wait -= dt * (1.0f + 0.5f * m_rain.here) * voxel::weather::Growth(m_warmth)) <= 0.0f) due.push_back(at);      // 雨の日はよく育ち、寒いと遅い
	for(const Place& at : due){
		if(!m_voxel->IsLoaded(Centre(at))){ m_growing[at] = 5.0f; continue; }
		const std::string block = BlockAt(at);
		if(block == "sapling"){ if(GrowTree(at)) m_growing.erase(at); else m_growing[at] = 20.0f; continue; }
		if(block.rfind("wheat_", 0) != 0 || block == "wheat_3"){ m_growing.erase(at); continue; }
		const char next = static_cast<char>(block.back() + 1);
		m_voxel->SetBlock(Centre(at), BlockId(std::string("wheat_") + next));
		++m_edits;
		if(next == '3') m_growing.erase(at);
		else m_growing[at] = 40.0f + Random() * 40.0f;
	}
}

bool VoxelSurvival::GrowTree(const Place& at){
	const int height = 4 + static_cast<int>(Random() * 3.0f);
	for(int y = 1; y <= height + 1; ++y) if(!Open({at[0], at[1] + y, at[2]})) return false;
	const uint32_t log = BlockId("oak_log"), leaves = BlockId("oak_leaves");
	for(int y = height - 2; y <= height + 1; ++y){
		const int radius = y < height ? 2 : 1;
		for(int z = -radius; z <= radius; ++z) for(int x = -radius; x <= radius; ++x){
			const Place leaf{at[0] + x, at[1] + y, at[2] + z};
			const bool corner = std::abs(x) == radius && std::abs(z) == radius;
			if((corner && (y > height || Random() < 0.6f)) || !Open(leaf)) continue;
			m_voxel->Grow(Centre(leaf), leaves);
		}
	}
	for(int y = 0; y < height; ++y) m_voxel->Grow(Centre({at[0], at[1] + y, at[2]}), log);
	++m_edits;
	return true;
}

// ---------------------------------------------------------------- 明るさと生き物

void VoxelSurvival::BuildLight(){
	std::vector<float> glow(m_blockNames.size(), 0.0f);
	for(size_t id = 1; id < glow.size(); ++id) glow[id] = m_voxel->GlowOf(static_cast<uint32_t>(id));
	const auto id = [this](const Place& at){ const uint32_t block = m_voxel->GetBlock(Centre(at)); return block < m_blockNames.size() ? block : 0u; };
	m_light.Build(PlaceOf(m_feet), 16, 5, [&](const Place& at){ return std::clamp(static_cast<int>(std::lround(glow[id(at)] * 3.0f)), 0, 14); },
		[&](const Place& at){ const uint32_t block = id(at); return !m_solidId[block] || m_voxel->ShapeOf(block) == VoxelAPI::Shape::Leaves; });
}
int VoxelSurvival::LightAt(const Place& at){
	// 明かりのまわりだけを、その場で調べる。
	LightField field;
	field.Build(at, 8, 4, [this](const Place& one){ const uint32_t id = m_voxel->GetBlock(Centre(one)); return id ? std::clamp(static_cast<int>(std::lround(m_voxel->GlowOf(id) * 3.0f)), 0, 14) : 0; }, [this](const Place& one){ return !Solid(one); });
	return field.At(at);
}

void VoxelSurvival::Spawn(){
	int gentle = 0, hostile = 0;
	for(const Creature& beast : m_beasts) ++(beast.Hostile() ? hostile : gentle);
	const float angle = Random() * 6.2831853f, away = 16.0f + Random() * 22.0f;
	const float x = m_feet.x + std::sin(angle) * away, z = m_feet.z + std::cos(angle) * away;
	const bool night = m_clock.Night();
	// 昼の地表は草の上に羊と猪、夜の地表と暗い洞窟には影。
	Place at = PlaceOf({x, m_voxel->SurfaceHeight(x, z) + 0.5f, z});
	bool cave = false;
	if(monsters && (hostile < 4 && Random() < 0.4f)){
		Place under = PlaceOf({x, m_feet.y + 4.0f, z});
		for(int n = 0; n < 12; ++n, --under[1]) if(!Solid(under) && !Solid({under[0], under[1] + 1, under[2]}) && Solid({under[0], under[1] - 1, under[2]}) && under[1] < at[1] - 4){ at = under; cave = true; break; }
	}
	if(!m_voxel->IsLoaded(Centre(at)) || Solid(at) || Solid({at[0], at[1] + 1, at[2]}) || m_voxel->LiquidAt(Centre(at))) return;
	const Vector3 centre = Centre(at);
	const Point feet{centre.x, centre.y - 0.49f, centre.z};
	if((night || cave) && monsters){ if(hostile < (night ? 7 : 4) && LightAt(at) < 1) m_beasts.push_back(Born(Beast::Shade, feet)); return; }
	const std::string ground = BlockAt({at[0], at[1] - 1, at[2]});
	if(gentle < 7 && !night && (ground == "grass" || ground == "podzol")) m_beasts.push_back(Born(Random() < 0.6f ? Beast::Sheep : Beast::Boar, feet));
}

void VoxelSurvival::MoveCreatures(float dt){
	if((m_spawn -= dt) <= 0.0f){ m_spawn = 1.0f; if(check.empty()) Spawn(); }
	const auto solid = [this](const Place& scene){ return Solid({scene[0] - m_origin[0], scene[1] - m_origin[1], scene[2] - m_origin[2]}); };
	const Point target{m_feet.x, m_feet.y, m_feet.z};
	const bool day = m_clock.Time() > 0.02f && m_clock.Time() < 0.48f;
	for(size_t n = 0; n < m_beasts.size();){
		Creature& beast = m_beasts[n];
		const float hit = Live(beast, dt, target, !m_life.Dead(), solid, [this]{ return Random(); });
		if(hit > 0.0f && m_life.Hurt(hit * m_gifts.Less("guard")) > 0.0f){
			const float dx = m_feet.x - beast.at[0], dz = m_feet.z - beast.at[2], length = (std::max)(std::hypot(dx, dz), 0.01f);
			if(ThirdPersonCharacter* player = Player()) player->Push({dx / length * 5.0f, 3.0f, dz / length * 5.0f});
			m_hurtShown = 0.6f;
			m_hurtFrom = std::atan2(-dx, -dz);
			AudioPlay("Hurt Sound");
			if(m_life.Dead()) Die();
		}
		// 影は日の光に当たると消えていく。
		if(beast.Hostile() && day && m_voxel->SkyAt({beast.at[0], beast.at[1] + 1.5f, beast.at[2]}) > 0.9f) beast.health -= dt * 5.0f;
		if(Hot({beast.at[0], beast.at[1] + 0.2f, beast.at[2]})) beast.health -= dt * 8.0f;
		const float away = std::hypot(beast.at[0] - m_feet.x, beast.at[2] - m_feet.z);
		if(beast.health <= 0.0f || away > 70.0f || beast.at[1] < -300.0f){ m_beasts.erase(m_beasts.begin() + static_cast<std::ptrdiff_t>(n)); continue; }
		++n;
	}
}

void VoxelSurvival::Strike(size_t index, float damage){
	Creature& beast = m_beasts[index];
	if(beast.hurt > 0.25f) return;
	const bool falling = m_air && m_feet.y < m_peak - 0.2f;            // 落ちながらは強い
	beast.health -= falling ? damage * 1.5f : damage;
	beast.hurt = 0.4f;
	beast.flee = 5.0f;
	m_hitShown = 0.25f;
	const float dx = beast.at[0] - m_feet.x, dz = beast.at[2] - m_feet.z, length = (std::max)(std::hypot(dx, dz), 0.01f);
	beast.speed = {dx / length * 6.0f, 4.5f, dz / length * 6.0f};
	AudioPlay("Hit Sound");
	m_life.tired += 0.1f;
	if(beast.health <= 0.0f) Slay(index);
}

void VoxelSurvival::Slay(size_t index){
	const Creature& beast = m_beasts[index];
	const Vector3 at(beast.at[0], beast.at[1] + 0.5f, beast.at[2]);
	const auto drop = [&](const char* name, int count){ if(count > 0) Drop({m_rules.Find(name), count}, at); };
	if(beast.kind == Beast::Sheep){ drop("wool", 1); drop("meat", 1 + static_cast<int>(Random() * 2.0f)); }
	else if(beast.kind == Beast::Boar) drop("meat", 1 + static_cast<int>(Random() * 3.0f));
	else{
		drop("coal", static_cast<int>(Random() * 2.5f));
		if(!m_rules.finds.empty() && Random() < m_rules.findChance) Drop({m_rules.finds[static_cast<size_t>(Random() * static_cast<float>(m_rules.finds.size())) % m_rules.finds.size()], 1}, at);
	}
	m_beasts.erase(m_beasts.begin() + static_cast<std::ptrdiff_t>(index));
}

// ---------------------------------------------------------------- 描く

void VoxelSurvival::Draw(){
	std::vector<ScriptVoxelProp> props;
	const uint32_t white = Picture("ItemWhite"), fur = Picture("ItemFur"), outline = Picture("ItemOutline"), crack = Picture("ItemCrack");
	const auto box = [&](const Vector3& at, const Vector3& size, uint32_t image, const std::array<float, 4>& color, float yaw = 0.0f, float pitch = 0.0f, float light = 1.0f, float cut = 0.0f, uint32_t flags = 0){
		ScriptVoxelProp prop;
		prop.position = at; prop.size = size; prop.picture = image; prop.yaw = yaw; prop.pitch = pitch; prop.light = light; prop.cut = cut; prop.flags = ScriptVoxelProp::kImage | flags;
		std::copy(color.begin(), color.end(), prop.color);
		props.push_back(prop);
	};
	// 持ち物の姿: 固いブロックは小さな箱、ほかは札。
	const auto thing = [&](ItemId id, const Vector3& at, float size, float yaw, float light, float pitch = 0.0f){
		const Item& item = m_rules.Of(id);
		const uint32_t block = BlockId(item.block);
		ScriptVoxelProp prop;
		prop.position = at; prop.yaw = yaw; prop.pitch = pitch; prop.light = light;
		if(block && m_solidId[block] && item.icon.empty()){ prop.picture = block; prop.size = {size, size, size}; }
		else{
			prop.flags = ScriptVoxelProp::kCard | (item.icon.empty() ? 0u : ScriptVoxelProp::kImage);
			prop.picture = item.icon.empty() ? block : Picture(item.icon);
			prop.size = {size * 1.7f, size * 1.7f, size * 1.7f};
			prop.cut = 0.5f;
		}
		props.push_back(prop);
	};
	if(!m_hideHud && !ScreenOpen()){
		const auto frame = [&](const Place& at, const std::array<float, 4>& color){ box(Centre(at), {1.006f, 1.006f, 1.006f}, outline, color, 0, 0, 1, 0.5f, ScriptVoxelProp::kNoShadow); };
		if(!m_preview.empty()) for(const Place& at : m_preview) frame(at, {0.4f, 0.9f, 1.0f, 0.5f});
		else if(m_target.found && !m_target.plant && !m_target.body) frame(m_target.at, {0.03f, 0.03f, 0.03f, 0.0f});
	}
	m_voxel->MarkBody(m_hideHud || ScreenOpen() ? ScriptVoxelBodyHit{} : m_target.body, m_mining && m_needed > 0.0f ? std::clamp(m_progress / m_needed, 0.0f, 1.0f) : 0.0f);
	if(m_mining && !m_target.body && m_needed > 0.0f && m_progress > 0.0f) box(Centre(*m_mining), {1.008f, 1.008f, 1.008f}, crack, {1, 1, 1, 0}, 0, 0, 1, std::clamp(1.0f - m_progress / m_needed, 0.05f, 0.99f), ScriptVoxelProp::kNoShadow);
	for(const Falling& one : m_falling){ ScriptVoxelProp prop; prop.position = {one.at[0], one.at[1], one.at[2]}; prop.picture = BlockId(one.block); props.push_back(prop); }
	for(const Dropped& one : m_drops){
		const float left = kKeep - one.age;
		if(left < kWarn && std::fmod(left, 0.2f + left * 0.03f) < (0.2f + left * 0.03f) * 0.4f) continue;     // 消える前は、だんだん速く点滅する
		const float bob = std::sin(one.age * 2.4f) * 0.05f, sky = m_voxel->SkyAt({one.at[0], one.at[1], one.at[2]});
		for(int n = 0; n < (one.stack.count > 16 ? 3 : one.stack.count > 1 ? 2 : 1); ++n) thing(one.stack.item, {one.at[0] + 0.05f * static_cast<float>(n), one.at[1] + 0.1f + bob + 0.05f * static_cast<float>(n), one.at[2] + 0.05f * static_cast<float>(n)}, 0.25f, one.age * 1.2f, sky);
	}
	for(const Grave& grave : m_graves){
		const Vector3 at = Centre(grave.at);
		box({at.x, at.y - 0.2f, at.z}, {0.55f, 0.6f, 0.4f}, fur, {0.45f, 0.28f, 0.14f, 0.12f}, m_time * 0.4f);
		box({at.x, at.y + 0.16f, at.z}, {0.6f, 0.16f, 0.46f}, fur, {0.7f, 0.42f, 0.18f, 0.12f}, m_time * 0.4f);
	}
	for(const Creature& beast : m_beasts){
		const float s = std::sin(beast.yaw), c = std::cos(beast.yaw), sky = m_voxel->SkyAt({beast.at[0], beast.at[1] + 0.6f, beast.at[2]});
		for(const Part& part : PartsOf(beast)){
			std::array<float, 4> color{part.color[0], part.color[1], part.color[2], part.glow};
			if(beast.hurt > 0.0f) color = {(std::min)(color[0] + 0.5f, 1.0f), color[1] * 0.4f, color[2] * 0.4f, color[3]};
			box({beast.at[0] + c * part.at[0] + s * part.at[2], beast.at[1] + part.at[1], beast.at[2] - s * part.at[0] + c * part.at[2]}, {part.size[0], part.size[1], part.size[2]}, fur, color, beast.yaw, part.pitch, sky);
		}
	}
	// 手に持った物。
	const ThirdPersonCharacter* player = Player();
	const bool staged = player && player->Staged() > 0.25f;
	if(staged){}
	else if(player && player->IsFirstPerson() && !m_life.Dead() && !m_hideHud){
		// 一人称: 画面の右下に見える腕と、持っている物。
		const auto pose = player->GetPose();
		const Point eye = Eye();
		const float sy = std::sin(pose.yaw), cy = std::cos(pose.yaw), sp = std::sin(pose.pitch), cp = std::cos(pose.pitch);
		const HandMotion::Pose hand = m_hand.Now(HandFeel());
		const float way = handSway;
		const float sky = m_voxel->SkyAt({eye[0], eye[1], eye[2]});
		// 右・上・前 → Scene。
		const auto at = [&](float x, float y, float z){ const float flat = z * cp + y * sp; return Vector3(eye[0] + cy * x + sy * flat, eye[1] + y * cp - z * sp, eye[2] - sy * x + cy * flat); };
		if(m_carried){ ScriptVoxelProp prop; prop.position = at(hand.x * way, -0.62f + hand.y * way, 0.95f); prop.size = {0.7f, 0.7f, 0.7f}; prop.yaw = pose.yaw; prop.light = sky; prop.picture = BlockId(m_carried->block); prop.flags = ScriptVoxelProp::kNoShadow; props.push_back(prop); }
		else if(Held().Empty()) box(at(0.27f + hand.x * way, -0.25f + hand.y * way, 0.42f + hand.z * way), {0.1f, 0.1f, 0.42f}, white, {0.78f, 0.52f, 0.38f, 0.0f}, pose.yaw - 0.2f + hand.yaw * way, pose.pitch - 0.35f + hand.pitch * way, sky, 0.0f, ScriptVoxelProp::kNoShadow);
		else{
			// 握っている手と、その先の物。
			if(m_eating <= 0.0f){ box(at(0.36f + hand.x * way, -0.33f + hand.y * way, 0.36f + hand.z * way), {0.09f, 0.09f, 0.34f}, white, {0.78f, 0.52f, 0.38f, 0.0f}, pose.yaw - 0.25f + hand.yaw * way * 0.6f, pose.pitch - 0.45f + hand.pitch * way * 0.4f, sky, 0.0f, ScriptVoxelProp::kNoShadow); }
			thing(Held().item, m_eating > 0.0f ? at(0.06f, -0.16f + std::sin(m_time * 24.0f) * 0.015f, 0.4f) : at(0.3f + hand.x * way, -0.2f + hand.y * way, 0.5f + hand.z * way), 0.15f, pose.yaw + (m_eating > 0.0f ? 0.0f : 1.15f + hand.yaw * way), sky, m_eating > 0.0f ? 0.0f : hand.pitch * way);
			props.back().flags |= ScriptVoxelProp::kNoShadow;
		}
	}
	else if(const auto* body = GetComponent<TransformComponent>(); body && !m_life.Dead()){
		const float yaw = body->GetRotationEuler().y, s = std::sin(yaw), c = std::cos(yaw), swing = std::sin(m_swing * 3.14f) * 0.3f, sky = m_voxel->SkyAt({m_feet.x, m_feet.y + 1.0f, m_feet.z});
		const auto at = [&](float x, float y, float z){ return Vector3(m_feet.x + c * x + s * z, m_feet.y + y, m_feet.z - s * x + c * z); };
		// 背中の荷物: 袋、かぶせ、ポケット、留め具。
		if(m_gifts["glide"] > 0.0f){
			// 羽のマント: 落ちている間は広がる。
			const float open = player && player->IsGliding() ? 1.0f : 0.0f, walk = std::sin(m_walkedFor * 4.0f) * 0.05f;
			box(at(0.0f, 1.06f + open * 0.2f, -0.24f - open * 0.3f), {0.46f + open * 0.5f, 0.72f, 0.05f}, fur, {0.72f, 0.82f, 0.88f, 0.0f}, yaw, 0.12f + walk + open * 1.0f, sky);
			box(at(0.0f, 1.42f, -0.17f), {0.4f, 0.08f, 0.1f}, fur, {0.85f, 0.65f, 0.2f, 0.0f}, yaw, 0.0f, sky);
		}
		if(m_screen->PackSlot() >= 0){
			const int slots = m_rules.Of(m_screen->worn[static_cast<size_t>(m_screen->PackSlot())].item).pack;
			const std::array<float, 4> leather{0.42f, 0.25f, 0.13f, 0.0f}, flap{0.52f, 0.32f, 0.17f, 0.0f}, trim = slots >= 27 ? std::array{0.25f, 0.75f, 0.95f, 0.25f} : slots >= 18 ? std::array{0.75f, 0.78f, 0.8f, 0.0f} : std::array{0.75f, 0.55f, 0.28f, 0.0f};
			box(at(0.0f, 1.17f, -0.27f), {0.36f, 0.44f, 0.2f}, fur, leather, yaw, 0.0f, sky);
			box(at(0.0f, 1.35f, -0.28f), {0.4f, 0.14f, 0.25f}, fur, flap, yaw, 0.0f, sky);
			box(at(0.0f, 1.08f, -0.4f), {0.26f, 0.18f, 0.08f}, fur, flap, yaw, 0.0f, sky);
			box(at(0.0f, 1.27f, -0.42f), {0.07f, 0.1f, 0.03f}, white, trim, yaw, 0.0f, sky);
		}
		if(m_carried){ ScriptVoxelProp prop; prop.position = at(0.0f, 1.05f, 0.62f); prop.size = {0.7f, 0.7f, 0.7f}; prop.yaw = yaw; prop.light = sky; prop.picture = BlockId(m_carried->block); props.push_back(prop); }
		else if(!Held().Empty()) thing(Held().item, at(0.36f, 0.98f + swing * 0.6f, 0.24f + swing), 0.24f, yaw + 1.5708f, sky, m_eating > 0.0f ? 0.3f : 0.0f);
	}
	if(m_overlay){
		// 影が出る床: 赤 = いつでも、黄 = 夜だけ。
		if((m_lightAge -= std::fmod(m_time, 1000.0f) > 0.0f ? 0.016f : 0.0f) <= 0.0f){ m_lightAge = 0.5f; BuildLight(); }
		const Place feet = PlaceOf(m_feet);
		for(int z = -9; z <= 9 && props.size() < 480; ++z) for(int x = -9; x <= 9 && props.size() < 480; ++x) for(int y = 2; y >= -4; --y){
			const Place at{feet[0] + x, feet[1] + y, feet[2] + z};
			if(Solid(at) || !Solid({at[0], at[1] - 1, at[2]}) || Solid({at[0], at[1] + 1, at[2]}) || m_light.At(at) > 0) continue;
			const Vector3 centre = Centre(at);
			const bool open = m_voxel->SkyAt(centre) > 0.9f;
			box({centre.x, centre.y - 0.49f, centre.z}, {0.5f, 0.01f, 0.5f}, white, open ? std::array{0.9f, 0.7f, 0.1f, 0.6f} : std::array{0.9f, 0.1f, 0.08f, 0.6f}, 0, 0, 1, 0, ScriptVoxelProp::kNoShadow);
			break;
		}
	}
	props.insert(props.end(), m_props.begin(), m_props.end());          // 台の上の物と手
	DrawParticles(props);
	m_voxel->Draw(props);
}
