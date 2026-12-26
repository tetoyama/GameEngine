// VoxelSurvival の、台の上でじかに作業する見せ方と、手の動き。
//
//   ・作業台とかまどは、カメラが寄って、材料が世界の中 (台の上、火の前) に置かれる。押すマスは、画面の部品をその物の上へ重ねて使うので、
//     まとめて移す・配る・集めるなどの操作は、いつもの画面と同じに働く。
//   ・さえぎる物があって寄れない所と、画面の「いつもの画面」で切り替えた時は、普通の画面で開く。
//   ・手は、触った所へ伸びて戻る。操作は手を待たない。
#include "VoxelSurvival.h"

#include "ThirdPersonCharacter.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/UIComponents.h"

#include <algorithm>
#include <cmath>

using namespace craft;

namespace {

Vector3 Mix(const Vector3& a, const Vector3& b, float k){ return Vector3(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k); }
Vector3 Far(const Vector3& from, const Vector3& way, float metres){ return Vector3(from.x + way.x * metres, from.y + way.y * metres, from.z + way.z * metres); }
float Dot(const Vector3& a, const Vector3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
Vector3 Cross(const Vector3& a, const Vector3& b){ return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
Vector3 Unit(const Vector3& a){ const float length = (std::max)(std::hypot(a.x, a.y, a.z), 1.0e-5f); return Vector3(a.x / length, a.y / length, a.z / length); }
Vector3 Right(const Vector3& ahead){ return Vector3(ahead.z, 0.0f, -ahead.x); }
const Vector3 kUp(0.0f, 1.0f, 0.0f);

} // namespace

// 触る所へ手を伸ばす。
void VoxelSurvival::Touch(const Vector3& at){ m_touch = at; m_touched = 0.0f; }

Vector3 VoxelSurvival::StationSpot(int slot) const {
	const Vector3 centre = Centre(m_stationAt), & ahead = m_stationAhead, side = Right(ahead);
	const auto at = [&](float x, float y, float z){ return Vector3(centre.x + side.x * x + ahead.x * z, centre.y + y, centre.z + side.z * x + ahead.z * z); };
	if(slot >= kGrid && slot < kResult) return at(static_cast<float>((slot - kGrid) % 3 - 1) * 0.29f, 0.56f, static_cast<float>(1 - (slot - kGrid) / 3) * 0.29f);
	if(slot == kResult) return at(0.78f, 0.72f, 0.0f);
	if(slot == kSmeltIn) return at(0.0f, 0.68f, -0.2f);
	if(slot == kSmeltFuel) return at(0.0f, -0.08f, -0.64f);
	return at(0.78f, 0.05f, -0.55f);
}

bool VoxelSurvival::StageAt(const Place& at, Screen::Kind kind){
	const bool table = kind == Screen::Kind::Workbench, furnace = kind == Screen::Kind::Furnace;
	if(!stationView || check == "survival" || (!table && !furnace) || GameAPI(GetModuleTable<ScriptGameAPI>()).Option("StationView", 1.0f) < 0.5f) return false;
	const std::string block = BlockAt(at);
	if(table ? block != "workbench" : block.rfind("furnace", 0) != 0) return false;
	ThirdPersonCharacter* player = Player();
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	if(!player || !lens) return false;
	const Vector3 centre = Centre(at);
	const float x = centre.x - m_feet.x, z = centre.z - m_feet.z;
	const Vector3 ahead = std::abs(x) > std::abs(z) ? Vector3(x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f) : Vector3(0.0f, 0.0f, z > 0.0f ? 1.0f : -1.0f);
	const Vector3 side = Right(ahead);
	const Vector3 start = table ? Vector3(centre.x - ahead.x * 1.0f, centre.y + 2.1f, centre.z - ahead.z * 1.0f) : Vector3(centre.x - ahead.x * 2.9f, centre.y + 1.15f, centre.z - ahead.z * 2.9f);
	const Vector3 spot = table ? Vector3(centre.x, centre.y + 0.55f, centre.z) : Vector3(centre.x - ahead.x * 0.4f, centre.y + 0.26f, centre.z - ahead.z * 0.4f);
	// 持ち物の画面の上の、空いた所に台が見える所。縦は向きで、横は目の位置で合わせる (横を向くと、台が傾いて見える)。
	const float slope = std::tan((m_fov > 0.0f ? m_fov : lens->FOV) * 0.5f), px = (table ? 180.0f : 120.0f) / 360.0f * slope, py = 205.0f / 360.0f * slope;
	const Vector3 way(spot.x - start.x, spot.y - start.y, spot.z - start.z);
	const float down = std::atan2(way.y, Dot(way, ahead)) - std::atan(py);
	const Vector3 look(ahead.x * std::cos(down), std::sin(down), ahead.z * std::cos(down));
	// 目から台の左右の端まで、何もない事。ふさがっていたら、横へのずれを減らして試す。
	if(Solid({at[0], at[1] + 1, at[2]}) && table) return false;
	Vector3 eye;
	bool clear = false;
	for(const float share : {1.0f, 0.5f, 0.0f}){
		if(clear || (table && share < 0.5f)) break;
		eye = Far(start, side, -px * share * Dot(way, look));
		clear = true;
		for(const float edge : {-0.45f, 0.0f, 0.45f}) for(const float high : {0.0f, table ? 0.0f : 0.25f}) for(int n = 0; n <= 16 && clear; ++n) if(const Place one = PlaceOf(Mix(eye, Far(Far(spot, side, edge), kUp, high), static_cast<float>(n) / 16.0f)); one != at && Solid(one)) clear = false;
	}
	if(!clear) return false;
	m_stationAt = at;
	m_stationAhead = ahead;
	m_stageEye = eye;
	m_stageLook = look;
	m_stationBefore.clear();
	player->Stage(eye, Far(eye, look, 1.0f));
	return true;
}

// 画面のマスを、世界の物の上へ重ねる。カメラが移る間も付いて行く。
void VoxelSurvival::ShowStation(){
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	if(!lens) return;
	const Point from = Eye();
	const Vector3 eye(from[0], from[1], from[2]), look = Unit(Vector3(lens->Target.x - eye.x, lens->Target.y - eye.y, lens->Target.z - eye.z)), side = Unit(Cross(kUp, look)), up = Cross(look, side);
	// 画面の部品の座標: 幅 1280・高さ 720 を基準に、面積で合わせる (UICanvasScaler の Match 0.5)。
	const float half = 0.5f * std::sqrt(1280.0f * 720.0f / (std::max)(m_voxel->ViewAspect(), 0.1f)), slope = std::tan(lens->FOV * 0.5f);
	const auto place = [&](const std::string& name, const Vector3& at, float width, float height){
		auto* rect = GetComponent<UIRectComponent>(Find(name));
		if(!rect) return;
		m_places.try_emplace(name, std::array{rect->rect.anchoredPosition.x, rect->rect.anchoredPosition.y, rect->rect.sizeDelta.x, rect->rect.sizeDelta.y});
		const Vector3 way(at.x - eye.x, at.y - eye.y, at.z - eye.z);
		const float depth = (std::max)(Dot(way, look), 0.05f);
		rect->rect.anchoredPosition = {Dot(way, side) / depth / slope * half, -Dot(way, up) / depth / slope * half};
		rect->rect.sizeDelta = {width, height};
	};
	for(int slot = kGrid; slot < kChest; ++slot) if(m_screen->Has(slot)){
		const std::string name = "Slot " + std::to_string(slot);
		place(name, StationSpot(slot), 56.0f, 56.0f);
		if(auto* back = GetComponent<UIImageComponent>(Find(name))) back->color.a = slot == m_hover ? 0.3f : m_screen->At(slot).Empty() ? 0.16f : 0.0f;
	}
	const auto put = [&](const char* name, float x, float y, float width, float height){
		if(auto* rect = GetComponent<UIRectComponent>(Find(name))){ m_places.try_emplace(name, std::array{rect->rect.anchoredPosition.x, rect->rect.anchoredPosition.y, rect->rect.sizeDelta.x, rect->rect.sizeDelta.y}); rect->rect.anchoredPosition = {x, y}; rect->rect.sizeDelta = {width, height}; }
	};
	put("Bag Panel", 130.0f, 114.0f, 520.0f, 348.0f);
	put("Bag Search", -50.0f, -42.0f, 150.0f, 26.0f);
	put("Bag View", 120.0f, -42.0f, 150.0f, 26.0f);
	SetVisible("Craft Arrow", false);
	SetVisible("Furnace Flame", false);
	SetVisible("Bag Heading", false);
	if(auto* dim = GetComponent<UIImageComponent>(Find("Bag UI"))) dim->color.a = 0.12f;
	if(m_screen->Open() == Screen::Kind::Furnace) place("Furnace Arrow", Mix(StationSpot(kSmeltIn), StationSpot(kSmeltOut), 0.5f), 60.0f, 14.0f);
}

void VoxelSurvival::LeaveStation(){
	if(!m_station) return;
	m_station = false;
	if(ThirdPersonCharacter* player = Player()) player->Unstage();
	for(const auto& [name, was] : m_places) if(auto* rect = GetComponent<UIRectComponent>(Find(name))){ rect->rect.anchoredPosition = {was[0], was[1]}; rect->rect.sizeDelta = {was[2], was[3]}; }
	m_places.clear();
	for(int slot = kGrid; slot < kChest; ++slot) if(auto* back = GetComponent<UIImageComponent>(Find("Slot " + std::to_string(slot)))) back->color.a = 0.95f;
	SetVisible("Craft Arrow", true);
	SetVisible("Furnace Flame", true);
	SetVisible("Bag Heading", true);
	if(auto* dim = GetComponent<UIImageComponent>(Find("Bag UI"))) dim->color.a = 0.45f;
}

// 台の上の物、チェストのふた、伸びる手。
void VoxelSurvival::DrawStation(float dt){
	m_props.clear();
	const uint32_t white = Picture("ItemWhite"), fur = Picture("ItemFur");
	const auto box = [&](const Vector3& at, const Vector3& size, uint32_t image, const std::array<float, 4>& color, float yaw, float pitch, float light, uint32_t flags = ScriptVoxelProp::kImage){
		ScriptVoxelProp prop;
		prop.position = at; prop.size = size; prop.picture = image; prop.yaw = yaw; prop.pitch = pitch; prop.light = light; prop.flags = flags;
		std::copy(color.begin(), color.end(), prop.color);
		m_props.push_back(prop);
	};
	// 固いブロックは小さな箱、ほかは平らに置いた札。
	const auto lay = [&](ItemId id, const Vector3& at, float size, float yaw, float pitch, float light){
		const Item& item = m_rules.Of(id);
		const uint32_t block = BlockId(item.block);
		ScriptVoxelProp prop;
		prop.position = at; prop.yaw = yaw; prop.light = light;
		if(block && m_solidId[block] && item.icon.empty()){ prop.picture = block; prop.size = {size, size, size}; }
		else{ prop.flags = ScriptVoxelProp::kCard | (item.icon.empty() ? 0u : ScriptVoxelProp::kImage); prop.picture = item.icon.empty() ? block : Picture(item.icon); prop.size = {size * 1.6f, size * 1.6f, size * 1.6f}; prop.pitch = pitch; prop.cut = 0.5f; }
		m_props.push_back(prop);
	};
	const auto sky = [&](const Vector3& at){ return m_voxel->SkyAt(at); };

	// 作業台に置いたままの物は、離れても見える。
	for(const auto& [at, slots] : m_tables){
		const bool here = m_station && at == m_stationAt;
		const Vector3 centre = Centre(at);
		if(!here && std::hypot(centre.x - m_feet.x, centre.y - m_feet.y, centre.z - m_feet.z) > 24.0f) continue;
		const Slots& lying = here || (m_screen->OnTable() && at == m_openAt) ? m_screen->Grid() : slots;
		const Vector3 ahead = here ? m_stationAhead : Vector3(0.0f, 0.0f, 1.0f), side = Right(ahead);
		const float yaw = std::atan2(ahead.x, ahead.z), light = sky({centre.x, centre.y + 1.0f, centre.z});
		for(int n = 0; n < 9 && n < static_cast<int>(lying.size()); ++n) if(const Stack& one = lying[static_cast<size_t>(n)]; !one.Empty()){
			const float x = static_cast<float>(n % 3 - 1) * 0.29f, z = static_cast<float>(1 - n / 3) * 0.29f;
			for(int k = 0; k < (one.count > 16 ? 3 : one.count > 1 ? 2 : 1); ++k){
				const float lift = static_cast<float>(k) * 0.02f;
				const bool solid = BlockId(m_rules.Of(one.item).block) && m_rules.Of(one.item).icon.empty() && m_solidId[BlockId(m_rules.Of(one.item).block)];
				lay(one.item, {centre.x + side.x * x + ahead.x * z + lift * 0.6f, centre.y + (solid ? 0.58f + lift * 4.0f : 0.515f + lift), centre.z + side.z * x + ahead.z * z}, 0.15f, yaw + lift * 6.0f, 1.5708f, light);
			}
		}
	}
	if(m_station){
		const float light = sky({Centre(m_stationAt).x, Centre(m_stationAt).y + 1.0f, Centre(m_stationAt).z}), yaw = std::atan2(m_stationAhead.x, m_stationAhead.z);
		if(const Stack made = m_screen->At(kResult); !made.Empty()){ Vector3 at = StationSpot(kResult); at.y += std::sin(m_time * 2.2f) * 0.025f; lay(made.item, at, 0.2f, m_time * 1.1f, 0.0f, light); }
		if(m_screen->Open() == Screen::Kind::Furnace) for(const int slot : {kSmeltIn, kSmeltFuel, kSmeltOut}) if(const Stack one = m_screen->At(slot); !one.Empty()) lay(one.item, StationSpot(slot), 0.17f, slot == kSmeltOut ? m_time * 1.1f : yaw, slot == kSmeltFuel ? 0.0f : 0.25f, light);
		// 変わったマスへ手が伸びる。
		std::vector<Stack> now;
		for(int slot = kGrid; slot < kChest; ++slot) now.push_back(slot == kResult ? Stack{} : m_screen->At(slot));
		if(m_stationBefore.size() == now.size()) for(size_t n = 0; n < now.size(); ++n) if(now[n].item != m_stationBefore[n].item || now[n].count > m_stationBefore[n].count){ Touch(StationSpot(kGrid + static_cast<int>(n))); if(!now[n].Empty()) AudioPlay("Tap Sound"); break; }
		m_stationBefore = std::move(now);
	}

	// チェストのふた: 開くと、手前から持ち上がる。
	const bool open = m_screen->Open() == Screen::Kind::Chest && m_openAt == m_lidAt;
	m_lid += ((open ? 1.0f : 0.0f) - m_lid) * (1.0f - std::exp(-11.0f * dt));
	if(m_lid > 0.02f && BlockAt(m_lidAt) == "chest"){
		const Vector3 centre = Centre(m_lidAt), & ahead = m_lidAhead;
		const float angle = m_lid * 1.15f, c = std::cos(angle) * 0.47f, s = std::sin(angle) * 0.47f, light = sky({centre.x, centre.y + 1.0f, centre.z}), yaw = std::atan2(ahead.x, ahead.z);
		box({centre.x, centre.y + 0.5f, centre.z}, {0.8f, 0.012f, 0.8f}, white, {0.03f, 0.02f, 0.015f, 0.0f}, yaw, 0.0f, light);
		box({centre.x + ahead.x * (0.47f - c), centre.y + 0.56f + s, centre.z + ahead.z * (0.47f - c)}, {0.94f, 0.12f, 0.94f}, BlockId("chest"), {1.0f, 1.0f, 1.0f, 0.0f}, yaw, angle, light, 0u);
	}

	if(check == "hand"){ const Point eye = Eye(); if(ThirdPersonCharacter* player = Player()){ const float yaw = player->GetPose().yaw; m_touch = {eye[0] + std::sin(yaw) * 1.4f, eye[1] - 0.3f, eye[2] + std::cos(yaw) * 1.4f}; m_touched = 0.45f; } }     // 写真用: 伸ばした所で止める
	// 手。肩から触る所まで、袖と手の 2 つの箱。
	m_touched = (std::min)(m_touched + dt / 0.42f, 1.0f);
	const ThirdPersonCharacter* player = Player();
	const bool staged = m_station && player && player->Staged() > 0.6f, first = player && player->IsFirstPerson() && player->Staged() < 0.05f;
	if(m_life.Dead() || m_hideHud || (!staged && (!first || m_touched >= 1.0f))) return;
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	if(!lens) return;
	const Point from = Eye();
	const Vector3 eye(from[0], from[1], from[2]), look = Unit(Vector3(lens->Target.x - eye.x, lens->Target.y - eye.y, lens->Target.z - eye.z)), side = Unit(Cross(kUp, look)), up = Cross(look, side);
	const auto view = [&](float x, float y, float z){ return Far(Far(Far(eye, side, x), up, y), look, z); };
	const float reachOut = std::sin((std::min)(m_touched, 1.0f) * 3.1415926f), light = sky(eye);
	const float thick = staged ? 1.0f : 0.72f;
	const auto arm = [&](const Vector3& shoulder, const Vector3& hand){
		const Vector3 way(hand.x - shoulder.x, hand.y - shoulder.y, hand.z - shoulder.z), ahead = Unit(way);
		const float length = std::hypot(way.x, way.y, way.z), yaw = std::atan2(ahead.x, ahead.z), pitch = -std::asin(std::clamp(ahead.y, -1.0f, 1.0f));
		box(Far(shoulder, ahead, length * 0.42f), {0.105f * thick, 0.105f * thick, length * 0.84f}, fur, {0.95f, 0.36f, 0.08f, 0.0f}, yaw, pitch, light, ScriptVoxelProp::kImage | ScriptVoxelProp::kNoShadow);
		box(Far(shoulder, ahead, length * 0.92f), {0.09f * thick, 0.085f * thick, length * 0.16f + 0.04f}, white, {0.78f, 0.52f, 0.38f, 0.0f}, yaw, pitch, light, ScriptVoxelProp::kImage | ScriptVoxelProp::kNoShadow);
	};
	if(staged){
		// 台の手前に両手を構え、触る所に近い方が伸びる。
		const Vector3 centre = Centre(m_stationAt), across = Right(m_stationAhead);
		const bool table = m_screen->Open() == Screen::Kind::Workbench;
		const float x = Dot(Vector3(m_touch.x - centre.x, 0.0f, m_touch.z - centre.z), across);
		for(const float hand : {-1.0f, 1.0f}){
			const Vector3 rest = Far(Far(Vector3(centre.x, centre.y + (table ? 0.55f : 0.3f), centre.z), m_stationAhead, table ? -0.5f : -0.95f), across, hand * 0.42f);
			const Vector3 shoulder = Far(Far(rest, m_stationAhead, -0.42f), kUp, table ? 0.12f : -0.32f);
			const bool mine = (x >= 0.0f) == (hand > 0.0f);
			arm(Far(shoulder, across, hand * 0.1f), mine && m_touched < 1.0f ? Mix(rest, Far(m_touch, kUp, 0.05f), reachOut) : rest);
		}
		return;
	}
	// 一人称: 左手が画面の外から伸びて、触って、戻る。
	const Vector3 shoulder = view(-0.34f, -0.42f, 0.12f), rest = view(-0.3f, -0.5f, 0.3f);
	const Vector3 way(m_touch.x - eye.x, m_touch.y - eye.y, m_touch.z - eye.z);
	const Vector3 goal = Far(eye, Unit(way), (std::min)(std::hypot(way.x, way.y, way.z) - 0.06f, 0.95f));
	arm(shoulder, Mix(rest, goal, reachOut));
}
