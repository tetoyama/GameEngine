#include "VoxelBlueprint.h"

#include "GameRuntime/GameScriptAPI.h"
#include "VoxelBuilder.h"

#include "DebugTools/DebugSystem.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/scriptComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/sceneManager.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace {

constexpr std::array<float, 3> kGold{1.0f, 0.72f, 0.2f}, kBlue{0.35f, 0.8f, 1.0f};
constexpr size_t kGhosts = 1200;                 // 1 度に描ける小物の数に合わせる

std::array<int, 3> Key(const Vector3& at){ return {static_cast<int>(std::floor(at.x)), static_cast<int>(std::floor(at.y)), static_cast<int>(std::floor(at.z))}; }

}

VoxelBuilder* VoxelBlueprint::Builder() const {
	const auto* component = GetComponent<ScriptComponent>();
	if(!component) return nullptr;
	const auto found = component->scripts.find("VoxelBuilder");
	return found == component->scripts.end() ? nullptr : static_cast<VoxelBuilder*>(found->second);
}

std::string VoxelBlueprint::Text(const char* key, const std::vector<std::string>& arguments) const {
	std::string text = GameAPI(GetModuleTable<ScriptGameAPI>()).Text(key);
	for(size_t n = 0; n < arguments.size(); ++n) if(const std::string mark = "{" + std::to_string(n) + "}"; text.find(mark) != std::string::npos) text.replace(text.find(mark), mark.size(), arguments[n]);
	return text;
}

void VoxelBlueprint::Say(const std::string& text){ m_said = text; m_say = 3.0f; }

void VoxelBlueprint::Show(bool active){
	if(active == m_active) return;
	m_active = active;
	m_shown.clear();
	m_say = 0.0f;
	m_from.reset();
	m_to.reset();
	m_ghostOf.clear();
	if(VoxelBuilder* builder = Builder()) builder->Plan(active);
	if(active) ListPlans();
	else VoxelAPI(GetModuleTable<ScriptVoxelAPI>(), ref).Draw({});
}

// 自分で書いた物 (building) を先に。
void VoxelBlueprint::ListPlans(){
	m_plans = VoxelAPI(GetModuleTable<ScriptVoxelAPI>(), ref).Plans();
	std::stable_sort(m_plans.begin(), m_plans.end(), [](const auto& a, const auto& b){ return (std::string(a.category) == "building") > (std::string(b.category) == "building"); });
	m_plan = std::clamp(m_plan, 0, (std::max)(static_cast<int>(m_plans.size()) - 1, 0));
	m_ghostOf.clear();
}

void VoxelBlueprint::OnUpdate(float dt){
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	VoxelBuilder* builder = Builder();
	if(!voxel || !builder || dt <= 0.0f) return;
	if(!check.empty()) Check(dt);
	if(builder->Held()){ Show(false); return; }
	if(WasPressed("Player/Plan")) Show(!m_active);
	if(!m_active) return;
	if(WasPressed("Player/NextShape")){ m_tool = static_cast<Tool>((static_cast<int>(m_tool) + 1) % 3); m_say = 0.0f; }
	if(WasPressed("Player/Undo")){
		if(voxel.UndoPlan()){ builder->Edited(); AudioPlay("Dig Sound"); }
		else Say(Text("plan.nothing_to_undo"));
	}
	const Entity camera = FindEntity(cameraName.c_str());
	const auto* eye = GetComponent<TransformComponent>(camera);
	const auto* lens = GetComponent<CameraComponent>(camera);
	if(!eye || !lens) return;
	const Vector3 forward(lens->Target.x - eye->position.x, lens->Target.y - eye->position.y, lens->Target.z - eye->position.z);
	const ScriptVoxelHit hit = voxel.Raycast(eye->position, forward, std::hypot(forward.x, forward.y, forward.z) + reach);
	m_props.clear();
	if(m_white < 0) m_white = voxel.ImageOf("ItemWhite");
	m_wait -= dt;
	if(m_tool == Tool::Range) Range(hit);
	else if(m_tool == Tool::Place) Place(hit);
	else Extend(hit, forward);
	voxel.Draw(m_props);

	constexpr const char* kTools[] = {"plan.range", "plan.place", "plan.extend"};
	std::string detail;
	if((m_say -= dt) > 0.0f) detail = m_said;
	else if(m_tool == Tool::Range){
		if(m_from && m_to) detail = Text("plan.size", {std::to_string(static_cast<int>(std::abs(m_to->x - m_from->x)) + 1), std::to_string(static_cast<int>(std::abs(m_to->y - m_from->y)) + 1 + m_raise), std::to_string(static_cast<int>(std::abs(m_to->z - m_from->z)) + 1)});
		else detail = Text("plan.corners");
	}
	else if(m_tool == Tool::Place) detail = m_plans.empty() ? Text("plan.none") : std::string(m_plans[static_cast<size_t>(m_plan)].name) + "   " + std::to_string(m_plan + 1) + " / " + std::to_string(m_plans.size());
	else detail = Text("plan.face");
	if(const std::string shown = std::string(kTools[static_cast<int>(m_tool)]) + "|" + detail; shown != m_shown){
		m_shown = shown;
		UISetText("Shape", Text(kTools[static_cast<int>(m_tool)]).c_str());
		UISetText("Block", detail.c_str());
	}
}

void VoxelBlueprint::Range(const ScriptVoxelHit& hit){
	if(hit){
		if(WasPressed("Player/Dig")){ m_from = hit.block; m_to.reset(); m_raise = 0; }
		if(WasPressed("Player/Place")){ m_to = hit.block; if(!m_from) m_from = hit.block; }
		Box(hit.block, hit.block, {1.0f, 1.0f, 1.0f}, 0.03f);
	}
	if(!m_from) return;
	if(WasPressed("Player/PreviousBlock")) m_raise = (std::min)(m_raise + 1, 120);
	if(WasPressed("Player/NextBlock")) m_raise = (std::max)(m_raise - 1, 0);
	const Vector3 to = m_to.value_or(hit ? hit.block : *m_from);
	const Vector3 low((std::min)(m_from->x, to.x), (std::min)(m_from->y, to.y), (std::min)(m_from->z, to.z)), high((std::max)(m_from->x, to.x), (std::max)(m_from->y, to.y) + static_cast<float>(m_raise), (std::max)(m_from->z, to.z));
	Box(low, high, kGold, 0.07f);
	if(!m_to || !WasPressed("Player/Keep")) return;
	std::string text;
	const uint32_t blocks = VoxelAPI(GetModuleTable<ScriptVoxelAPI>(), ref).KeepPlan(low, high, "", text);
	if(!blocks){
		Say(Text(text.find("larger") != std::string::npos ? "plan.too_large" : text.find("loaded") != std::string::npos ? "plan.too_far" : text.find("placed") != std::string::npos ? "plan.empty" : "plan.failed"));
		return;
	}
	AudioPlay("Place Sound");
	ListPlans();
	for(size_t n = 0; n < m_plans.size(); ++n) if(m_plans[n].name == text) m_plan = static_cast<int>(n);
	Say(Text("plan.kept", {text, std::to_string(blocks)}));
}

void VoxelBlueprint::Place(const ScriptVoxelHit& hit){
	if(m_plans.empty()) return;
	const int count = static_cast<int>(m_plans.size());
	if(WasPressed("Player/NextBlock")) m_plan = (m_plan + 1) % count;
	if(WasPressed("Player/PreviousBlock")) m_plan = (m_plan + count - 1) % count;
	if(WasPressed("Player/Dig")) m_turn = (m_turn + 1) & 3;
	if(!hit) return;
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	const ScriptVoxelPlan& plan = m_plans[static_cast<size_t>(m_plan)];
	if(const std::string of = std::string(plan.name) + "|" + std::to_string(m_turn); of != m_ghostOf){
		// 外から見えるマスだけを残す。
		m_ghostOf = of;
		m_ghostAt = hit.before;
		m_ghost = voxel.PlanCells(plan.name, hit.before, m_turn);
		std::set<std::array<int, 3>> solid;
		for(const ScriptVoxelCell& cell : m_ghost) if(cell.id && cell.form == 0 && voxel.ShapeOf(cell.id) == VoxelAPI::Shape::Cube) solid.insert(Key(cell.position));
		std::erase_if(m_ghost, [&](const ScriptVoxelCell& cell){
			if(!cell.id) return true;
			const std::array<int, 3> at = Key(cell.position);
			for(const auto& [x, y, z] : {std::array{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}) if(!solid.contains({at[0] + x, at[1] + y, at[2] + z})) return false;
			return true;
		});
		if(m_ghost.size() > kGhosts) m_ghost.resize(kGhosts);      // 大きな物は、下の方だけ見せる
	}
	const Vector3 shift(hit.before.x - m_ghostAt.x, hit.before.y - m_ghostAt.y, hit.before.z - m_ghostAt.z);
	Vector3 low(1e9f, 1e9f, 1e9f), high(-1e9f, -1e9f, -1e9f);
	for(const ScriptVoxelCell& cell : m_ghost){
		const Vector3 at(cell.position.x + shift.x, cell.position.y + shift.y, cell.position.z + shift.z);
		low = Vector3((std::min)(low.x, at.x), (std::min)(low.y, at.y), (std::min)(low.z, at.z));
		high = Vector3((std::max)(high.x, at.x), (std::max)(high.y, at.y), (std::max)(high.z, at.z));
		ScriptVoxelProp prop;
		prop.position = at;
		prop.size = {0.94f, 0.94f, 0.94f};
		if(cell.form == voxel::kSlab || cell.form == voxel::kTopSlab){ prop.size.y = 0.47f; prop.position.y += cell.form == voxel::kSlab ? -0.25f : 0.25f; }
		prop.picture = cell.id;
		if(voxel.ShapeOf(cell.id) == VoxelAPI::Shape::Cross){ prop.flags = ScriptVoxelProp::kCard; prop.cut = 0.5f; }
		prop.flags |= ScriptVoxelProp::kNoShadow;
		prop.color[0] = 0.7f; prop.color[1] = 0.9f; prop.color[2] = 1.1f; prop.color[3] = 0.12f;
		m_props.push_back(prop);
	}
	if(!m_ghost.empty()) Box(low, high, kBlue, 0.06f);
	if(!WasPressed("Player/Place")) return;
	if(voxel.PutPlan(plan.name, hit.before, m_turn)){
		AudioPlay("Place Sound");
		if(VoxelBuilder* builder = Builder()) builder->Edited();
	}
	else Say(Text("plan.cannot"));
}

void VoxelBlueprint::Extend(const ScriptVoxelHit& hit, const Vector3&){
	if(!hit) return;
	Box(hit.block, hit.block, kBlue, 0.05f);
	const bool pull = IsHeld("Player/Place"), push = IsHeld("Player/Dig");
	if(!pull && !push){ m_wait = 0.0f; return; }
	if(m_wait > 0.0f) return;
	m_wait = 0.3f;
	if(!VoxelAPI(GetModuleTable<ScriptVoxelAPI>(), ref).Extend(hit.block, hit.normal, pull ? 1 : -1)) return;
	AudioPlay(pull ? "Place Sound" : "Dig Sound");
	if(VoxelBuilder* builder = Builder()) builder->Edited();
}

void VoxelBlueprint::Box(const Vector3& low, const Vector3& high, const std::array<float, 3>& color, float width){
	const float from[3] = {low.x - 0.51f, low.y - 0.51f, low.z - 0.51f}, to[3] = {high.x + 0.51f, high.y + 0.51f, high.z + 0.51f};
	for(int edge = 0; edge < 12; ++edge){
		const int axis = edge / 4, u = (axis + 1) % 3, v = (axis + 2) % 3;
		float at[3], size[3] = {width, width, width};
		at[axis] = (from[axis] + to[axis]) * 0.5f;
		size[axis] = to[axis] - from[axis] + width;
		at[u] = edge & 1 ? to[u] : from[u];
		at[v] = edge & 2 ? to[v] : from[v];
		ScriptVoxelProp prop;
		prop.position = {at[0], at[1], at[2]};
		prop.size = {size[0], size[1], size[2]};
		prop.picture = static_cast<uint32_t>((std::max)(m_white, 0));
		prop.flags = ScriptVoxelProp::kImage | ScriptVoxelProp::kNoShadow;
		std::copy(color.begin(), color.end(), prop.color);
		prop.color[3] = 1.2f;
		m_props.push_back(prop);
	}
}

// 自動の確認。塔を写し、向きを変えて置き、面を伸ばし、全部戻す。書いたファイルも消す。
void VoxelBlueprint::Check(float dt){
	VoxelBuilder* builder = Builder();
	m_time += dt;
	if(m_checked || !builder->Checked() || m_time < 2.0f) return;
	m_checked = true;
	const VoxelAPI voxel(GetModuleTable<ScriptVoxelAPI>(), ref);
	const Vector3 tower = builder->checkTower, ground(std::floor(tower.x) + 0.5f, std::ceil(voxel.SurfaceHeight(tower.x, tower.z)) - 8.5f, std::floor(tower.z) + 0.5f);
	const Vector3 low(ground.x - 1.0f, ground.y, ground.z - 1.0f), high(ground.x + 1.0f, ground.y + 8.0f, ground.z + 1.0f);
	if(check != "all"){
		Show(true);
		m_tool = check == "place" ? Tool::Place : check == "extend" ? Tool::Extend : Tool::Range;
		m_from = low;
		m_to = high;
		if(m_tool == Tool::Place) for(size_t n = 0; n < m_plans.size(); ++n) if(std::string(m_plans[n].name) == "ruined_tower") m_plan = static_cast<int>(n);
		return;
	}
	int right = 0, wrong = 0;
	const auto count = [&](bool ok, const char* what){ ++(ok ? right : wrong); if(!ok && ref.GetScene()->manager->debug) ref.GetScene()->manager->debug->LOG_INFO(std::string("[voxel-blueprint] check: wrong: ") + what); };
	std::string text;
	const uint32_t blocks = voxel.KeepPlan(low, high, "check_build", text);
	count(blocks == 81 && text == "check_build", "the tower is written");
	const auto plans = voxel.Plans();
	const auto plan = std::find_if(plans.begin(), plans.end(), [](const auto& one){ return std::string(one.name) == "check_build"; });
	count(plan != plans.end() && plan->size[0] == 3 && plan->size[1] == 9 && plan->size[2] == 3 && plan->blocks == 81, "it is in the list");
	const Vector3 there(ground.x, ground.y + 30.0f, ground.z);
	const auto cells = voxel.PlanCells("check_build", there, 1);
	const Vector3 lamp(there.x + 1.0f, there.y + 5.0f, there.z);
	count(cells.size() == 81 && voxel.GetBlock(lamp) == 0u, "it can be looked at before placing");
	count(voxel.PutPlan("check_build", there, 1) == 81 && voxel.GetBlock(lamp) == voxel.Find("lamp"), "it is placed");
	count(voxel.Extend({there.x, there.y + 8.0f, there.z}, {0, 1, 0}, 2) == 18 && voxel.GetBlock({there.x + 1.0f, there.y + 10.0f, there.z + 1.0f}) == voxel.Find("brick"), "its top is pulled up");
	count(voxel.UndoPlan() && voxel.GetBlock({there.x, there.y + 9.0f, there.z}) == 0u && voxel.GetBlock(lamp) == voxel.Find("lamp"), "that is undone");
	count(voxel.UndoPlan() && voxel.GetBlock(lamp) == 0u && voxel.GetBlock({ground.x, ground.y + 1.0f, ground.z}) != 0u, "and so is the placing");
	count(!voxel.KeepPlan({ground.x, ground.y + 40.0f, ground.z}, {ground.x + 2.0f, ground.y + 42.0f, ground.z}, "check_build", text) && !text.empty(), "an empty box is refused");
	count(voxel.DropPlan("check_build") && !voxel.DropPlan("ruined_tower") && !voxel.PutPlan("check_build", there, 0), "the file is removed again");
	if(ref.GetScene()->manager->debug) ref.GetScene()->manager->debug->LOG_INFO("[voxel-blueprint] check: plans " + std::to_string(right) + " right " + std::to_string(wrong) + " wrong");
}
