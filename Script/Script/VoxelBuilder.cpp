#include "VoxelBuilder.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Voxel/VoxelScriptAPI.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

void VoxelBuilder::Say(const std::string& message) const {
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug) scene->manager->debug->LOG_INFO("[voxel-builder] " + message);
}

void VoxelBuilder::OnStart(){
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	for(const std::string& name : blocks) if(!voxel.Find(name.c_str())) Say("no such block: " + name);
	Select(0);
	NextShape(0);
}

void VoxelBuilder::Select(int step){
	if(blocks.empty()) return;
	const int count = static_cast<int>(blocks.size());
	m_selected = ((m_selected + step) % count + count) % count;
	UISetText("Block", ("@block." + blocks[static_cast<size_t>(m_selected)]).c_str());
}

void VoxelBuilder::Plan(bool planning){
	m_planning = planning;
	if(planning) return;
	Select(0);
	NextShape(0);
}

void VoxelBuilder::NextShape(int step){
	constexpr const char* kNames[3] = {"@shape.block", "@shape.slab", "@shape.stairs"};
	m_shape = (m_shape + step) % 3;
	UISetText("Shape", kNames[m_shape]);
}

void VoxelBuilder::Choose(const std::string& block, int shape){
	if(const auto found = std::find(blocks.begin(), blocks.end(), block); found != blocks.end()) m_selected = static_cast<int>(found - blocks.begin());
	m_shape = std::clamp(shape, 0, 2);
	Select(0);
	NextShape(0);
}

// 変えた後、手が止まってから書く。
void VoxelBuilder::Save(const VoxelAPI& voxel, float dt){
	if(saveSlot.empty()) return;
	const GameAPI game(GetModuleTable<ScriptGameAPI>());
	if(!m_loaded){
		m_loaded = true;
		if(const auto data = game.Load(saveSlot.c_str())) Say(voxel.Load(*data) ? "loaded " + saveSlot : "could not load " + saveSlot);
	}
	if(m_unsaved < 0.0f || (m_unsaved += dt) < 1.0f) return;
	m_unsaved = -1.0f;
	if(!game.Save(saveSlot.c_str(), voxel.Save())) Say("could not save " + saveSlot);
}

void VoxelBuilder::OnUpdate(float dt){
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	const auto* transform = GetComponent<TransformComponent>();
	if(!voxel || !transform || dt <= 0.0f || m_held) return;      // dt 0 = ポーズ中
	const Vector3 feet = transform->position;
	if(const std::string biome = voxel.Biome(feet.x, feet.z); biome != m_biome){
		m_biome = biome;
		UISetText("Biome", ("@biome." + biome).c_str());
	}
	m_time += dt;
	if(checkAt > 0.0f && !m_checked && m_time >= checkAt && Loaded(voxel, checkPit) && Loaded(voxel, checkTower)) Check(voxel);
	Save(voxel, dt);
	if(m_planning) return;

	if(WasPressed("Player/NextBlock")) Select(1);
	if(WasPressed("Player/PreviousBlock")) Select(-1);
	if(WasPressed("Player/NextShape")) NextShape(1);
	m_wait -= dt;
	const bool dig = IsHeld("Player/Dig"), place = IsHeld("Player/Place");
	if(!dig && !place){ m_wait = 0.0f; return; }
	const Entity camera = FindEntity(cameraName.c_str());
	const auto* eye = GetComponent<TransformComponent>(camera);
	const auto* lens = GetComponent<CameraComponent>(camera);
	if(m_wait > 0.0f || !eye || !lens || blocks.empty()) return;

	// カメラはキャラクターの後ろにあるので、その分だけ遠くまで調べる。
	const Vector3 forward(lens->Target.x - eye->position.x, lens->Target.y - eye->position.y, lens->Target.z - eye->position.z);
	const float back = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
	const ScriptVoxelHit hit = voxel.Raycast(eye->position, forward, back + reach);
	if(const auto body = voxel.RaycastBody(eye->position, forward, hit ? hit.distance : back + reach)){      // 倒れた木
		if(dig && voxel.BreakBody(body)){ AudioPlay("Dig Sound"); m_unsaved = 0.0f; ++m_edits; }
		m_wait = repeat;
		return;
	}
	if(!hit) return;
	bool changed = false;
	if(dig){
		if(changed = voxel.Fell(hit.block, forward) >= 0; changed) AudioPlay("Dig Sound");
	}
	else if(const auto cell = voxel.Aim(hit, forward, voxel.Find(blocks[static_cast<size_t>(m_selected)].c_str()), static_cast<VoxelBuild>(m_shape))){
		// 自分の体と重なる所には置けない。足元のスラブを丸ごとにするのは、段差として上がれる。
		const Vector3 at = cell->position;
		const bool inside = std::abs(at.x - feet.x) < 0.8f && std::abs(at.z - feet.z) < 0.8f && at.y > feet.y - 0.45f && at.y < feet.y + 2.3f;
		if(changed = !inside && voxel.SetCell(*cell); changed) AudioPlay("Place Sound");
	}
	if(changed){ m_unsaved = 0.0f; ++m_edits; }
	m_wait = repeat;
}

// 確認で触る範囲 (縦横 ±8 m、高さ ±16 m) の地形が、読み込み終わっているか。
bool VoxelBuilder::Loaded(const VoxelAPI& voxel, const Vector3& at) const {
	const float ground = voxel.SurfaceHeight(at.x, at.z);
	for(int y = -1; y <= 1; ++y) for(int z = -1; z <= 1; ++z) for(int x = -1; x <= 1; ++x)
		if(!voxel.GetCell({at.x + static_cast<float>(x) * 8.0f, ground + static_cast<float>(y) * 16.0f, at.z + static_cast<float>(z) * 8.0f})) return false;
	return true;
}

// 自動の確認: 5 × 5 × 6 m の穴を掘り、光る塔を建てて、立てる高さで確かめる。
void VoxelBuilder::Check(const VoxelAPI& voxel){
	m_checked = true;
	const Vector3 pit(std::floor(checkPit.x) + 0.5f, 0.0f, std::floor(checkPit.z) + 0.5f), tower(std::floor(checkTower.x) + 0.5f, 0.0f, std::floor(checkTower.z) + 0.5f);
	const float ground = std::floor(voxel.SurfaceHeight(pit.x, pit.z)), base = std::ceil(voxel.SurfaceHeight(tower.x, tower.z));
	int dug = 0, placed = 0;
	for(int y = 4; y >= -6; --y) for(int z = -2; z <= 2; ++z) for(int x = -2; x <= 2; ++x) dug += voxel.SetBlock({pit.x + static_cast<float>(x), ground + static_cast<float>(y) + 0.5f, pit.z + static_cast<float>(z)}, 0);
	const uint32_t brick = voxel.Find("brick"), lamp = voxel.Find("lamp");
	for(int y = 0; y < 9; ++y) for(int z = -1; z <= 1; ++z) for(int x = -1; x <= 1; ++x){
		const bool corner = x != 0 && z != 0, light = y == 5 && !corner;
		placed += voxel.SetBlock({tower.x + static_cast<float>(x), base + static_cast<float>(y) + 0.5f, tower.z + static_cast<float>(z)}, light ? lamp : brick);
	}
	char text[128];
	std::snprintf(text, sizeof(text), "check: dug %d placed %d pit %.0f tower %.0f", dug, placed, voxel.SurfaceHeight(pit.x, pit.z) - ground, voxel.SurfaceHeight(tower.x, tower.z) - base);
	Say(text);
	CheckShapes(voxel);
}

// 木を除いた地面の高さ。
float VoxelBuilder::Ground(const VoxelAPI& voxel, float x, float z) const {
	float y = voxel.SurfaceHeight(x, z);
	for(int n = 0; n < 40; ++n, y = std::ceil(y) - 1.0f){
		const auto cell = voxel.GetCell({x, y - 0.25f, z});
		if(!cell) break;
		const std::string name = voxel.Name(cell->id);
		if(cell->id != 0 && name.find("leaves") == std::string::npos && name.find("needles") == std::string::npos && name.find("log") == std::string::npos) break;
	}
	return y;
}

// 塔の東に、西へ上る階段と見晴らし台、その奥に水を張った石段を、手で置く時と同じ道筋 (Raycast → Aim → SetCell) で作る。
void VoxelBuilder::CheckShapes(const VoxelAPI& voxel){
	const float x0 = std::floor(checkTower.x) + 0.5f, z0 = std::floor(checkTower.z) + 0.5f, base = std::ceil(Ground(voxel, x0 + 5.0f, z0)) + 0.5f;
	const uint32_t brick = voxel.Find("brick"), framed = voxel.Find("framed_brick"), planks = voxel.Find("planks"), water = voxel.Find("water");
	const auto at = [&](const Vector3& position){ return voxel.GetCell(position).value_or(ScriptVoxelCell{}); };
	int right = 0, wrong = 0;
	const auto count = [&](bool ok){ ok ? ++right : ++wrong; };
	const auto fill = [&](float x, float y, float z, uint32_t id, uint32_t form = 0, uint32_t liquid = 0){ voxel.SetCell({{x, y, z}, id, form, liquid}); };
	for(int z = -1; z <= 1; ++z) for(int x = 2; x <= 5; ++x) for(int y = -3; y <= 6; ++y) fill(x0 + static_cast<float>(x), base + static_cast<float>(y), z0 + static_cast<float>(z), y < 0 || y < 4 - x ? brick : 0);
	// 真上から見下ろして置く。look は水平の向き。
	const auto put = [&](float x, float z, uint32_t id, VoxelBuild build, const Vector3& look) -> std::optional<ScriptVoxelCell> {
		const auto cell = voxel.Aim(voxel.Raycast({x, base + 6.0f, z}, {0, -1, 0}, 10.0f), look, id, build);
		if(!cell || !voxel.SetCell(*cell)) return std::nullopt;
		return voxel.GetCell(cell->position);
	};
	for(int z = -1; z <= 1; ++z){
		const float row = z0 + static_cast<float>(z);
		for(int x = 3; x <= 4; ++x){
			const auto cell = put(x0 + static_cast<float>(x), row, brick, VoxelBuild::Stairs, {-1, 0, 0});
			count(cell && cell->form == voxel::MakeStairs({voxel::Facing::West}) && std::abs(cell->position.y - (base + static_cast<float>(4 - x))) < 0.1f);
		}
		auto cell = put(x0 + 2.0f, row, planks, VoxelBuild::Slab, {-1, 0, 0});
		count(cell && cell->form == voxel::kSlab);
	}
	// スラブ 2 枚で丸ごとになり、壊せば消える。
	put(x0 + 2.0f, z0, planks, VoxelBuild::Slab, {-1, 0, 0});
	const Vector3 top(x0 + 2.0f, base + 2.0f, z0);
	auto cell = voxel.GetCell(top);
	count(cell && cell->id == planks && cell->form == 0);
	count(voxel.Break(top) && at(top).id == 0);
	put(x0 + 2.0f, z0, planks, VoxelBuild::Slab, {-1, 0, 0});
	// 水の中へ置いた階段は水に浸かり、壊すと水が残る。
	const Vector3 pool(x0 + 3.0f, base, z0 + 3.0f);
	for(int z = -1; z <= 1; ++z) for(int x = -1; x <= 1; ++x) for(int y = -2; y <= 5; ++y)
		fill(pool.x + static_cast<float>(x), base + static_cast<float>(y), pool.z + static_cast<float>(z), y < 0 ? framed : y == 0 ? (x == 0 && z == 0 ? water : framed) : 0);
	cell = put(pool.x, pool.z, brick, VoxelBuild::Stairs, {0, 0, 1});
	count(cell && cell->liquid == water && voxel::IsStairs(static_cast<voxel::State>(cell->form)));
	count(voxel.LiquidAt({pool.x, base + 0.2f, pool.z - 0.3f}) == water && voxel.LiquidAt({pool.x, base + 0.2f, pool.z + 0.3f}) == 0);
	count(voxel.Break(pool) && at(pool).id == water);
	put(pool.x, pool.z, brick, VoxelBuild::Stairs, {0, 0, 1});
	// 保存して消し、戻す。
	const std::string data = voxel.Save();
	fill(pool.x, pool.y, pool.z, 0);
	count(voxel.Load(data) && at(pool).liquid == water);
	Say("check: shapes " + std::to_string(right) + " right " + std::to_string(wrong) + " wrong, saved " + std::to_string(data.size()) + " bytes");
}
