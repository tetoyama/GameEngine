#include "VoxelSurvival.h"

#include "ThirdPersonCharacter.h"

#include "GameRuntime/GameScriptAPI.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/environmentMapComponent.h"
#include "Scene/Component/LightComponent.h"
#include "Scene/Component/scriptComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/voxelWorldComponent.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace craft;

void VoxelSurvival::Say(const std::string& message) const {
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug) scene->manager->debug->LOG_INFO("[voxel-survival] " + message);
}
std::string VoxelSurvival::Text(const std::string& key) const { return GameAPI(GetModuleTable<ScriptGameAPI>()).Text(key.c_str()); }

ThirdPersonCharacter* VoxelSurvival::Player() const {
	const auto* component = GetComponent<ScriptComponent>();
	if(!component) return nullptr;
	const auto found = component->scripts.find("ThirdPersonCharacter");
	return found == component->scripts.end() ? nullptr : static_cast<ThirdPersonCharacter*>(found->second);
}

// ---------------------------------------------------------------- 始まりとセーブ

void VoxelSurvival::OnStart(){
	if(m_voxel) return;                                   // VoxelMenu の Begin が先に呼ばれていた
	m_voxel = std::make_unique<VoxelAPI>(GetModuleTable<ScriptVoxelAPI>(), ref);
	m_blockNames.push_back("air");
	m_solidId.push_back(false);
	std::vector<std::string> names;
	for(uint32_t id = 1; id < 255; ++id){
		const std::string name = m_voxel->Name(id);
		if(name.empty() || name == "air" || name == m_blockNames.front()) break;
		const VoxelAPI::Shape shape = m_voxel->ShapeOf(id);
		m_blockNames.push_back(name);
		m_solidId.push_back(shape == VoxelAPI::Shape::Cube || shape == VoxelAPI::Shape::Leaves);
		m_blockIds[name] = id;
		names.push_back(name);
	}
	m_rules = ItemRules::Load(m_voxel->ReadText(itemsPath.c_str()), names);
	for(const std::string& error : m_rules.errors) Say("items: " + error);
	Say(std::to_string(names.size()) + " blocks, " + std::to_string(m_rules.items.size() - 1) + " items, " + std::to_string(m_rules.recipes.size()) + " recipes");
	m_screen = std::make_unique<Screen>(m_rules);
	m_before = m_screen->bag;
	if(const auto* sun = GetComponent<LightComponent>(FindEntity(sunName.c_str()))){
		m_daySun = {sun->light.Diffuse.x, sun->light.Diffuse.y, sun->light.Diffuse.z};
		m_dayAmbient = {sun->light.Ambient.x, sun->light.Ambient.y, sun->light.Ambient.z};
	}
	if(const auto* sky = GetComponent<EnvironmentMapComponent>(FindEntity(skyName.c_str()))){ m_dayFog = sky->fogDensity; m_dayFogStart = sky->fogStart; }
	if(const auto* land = GetComponent<VoxelWorldComponent>(FindEntity(worldName.c_str()))) m_windBase = land->windDirection * 0.01745329f;
	const auto hover = [this](const std::string& widget, int slot, int recipe){
		SubscribeUI(widget.c_str(), ScriptUIEventKind::PointerEnter, [this, slot, recipe](const ScriptUIEvent&){ m_hover = slot; m_recipe = recipe; });
		SubscribeUI(widget.c_str(), ScriptUIEventKind::Select, [this, slot, recipe](const ScriptUIEvent&){ if(GameAPI(GetModuleTable<ScriptGameAPI>()).Table() && GetModuleTable<ScriptGameAPI>()->usingGamepad()){ m_hover = slot; m_recipe = recipe; } });
		SubscribeUI(widget.c_str(), ScriptUIEventKind::PointerExit, [this, slot, recipe](const ScriptUIEvent&){ if(m_hover == slot && slot >= 0) m_hover = -1; if(m_recipe == recipe && recipe >= 0) m_recipe = -1; });
		SubscribeUI(widget.c_str(), ScriptUIEventKind::Submit, [this, slot](const ScriptUIEvent&){ if(ScreenOpen() && slot >= 0) m_screen->Click(slot, Press::All); });
	};
	for(int slot = 0; slot < kSlots; ++slot) hover("Slot " + std::to_string(slot), slot, -1);
	for(int n = 0; n < 24; ++n) hover("Recipe " + std::to_string(n + 1), -1, n);
	SubscribeUI("Bag Sort", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ m_screen->Sort(false); AudioPlay("UI Sound"); });
	SubscribeUI("Bag Stow", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ if(m_screen->Stow() > 0) AudioPlay("UI Sound"); });
	for(const bool in : {true, false}) SubscribeUI(in ? "Bag In" : "Bag Out", ScriptUIEventKind::Click, [this, in](const ScriptUIEvent&){ if(m_screen->MoveAll(in) > 0) AudioPlay("UI Sound"); });
	SubscribeUI("Bag View", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){
		// 台の上での作業と、いつもの画面を切り替えて、開き直す。
		const GameAPI game(GetModuleTable<ScriptGameAPI>());
		game.SetOption("StationView", InStation() ? 0.0f : 1.0f);
		const Screen::Kind kind = m_screen->Open();
		const Place at = m_openAt;
		CloseScreen();
		OpenScreen(kind, at);
	});
	SubscribeUI("Bag Search", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ Search(true); });
	SubscribeUI("Chest Sort", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ m_screen->Sort(true); AudioPlay("UI Sound"); });
	SubscribeUI("Recipe Only", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ m_onlyPossible = !m_onlyPossible; m_page = 0; AudioPlay("UI Sound"); });
	SubscribeUI("Recipe Previous", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ m_page = (std::max)(m_page - 1, 0); });
	SubscribeUI("Recipe Next", ScriptUIEventKind::Click, [this](const ScriptUIEvent&){ ++m_page; });
}

void VoxelSurvival::Begin(const YAML::Node& state, bool survival, const Vector3& home){
	OnStart();
	CloseScreen();
	m_survival = survival;
	m_begun = true;
	m_home = home;
	const auto world = m_voxel->Current();
	if(world) m_origin = {static_cast<int>(std::lround(world->origin.x)), static_cast<int>(std::lround(world->origin.y)), static_cast<int>(std::lround(world->origin.z))};
	m_screen = std::make_unique<Screen>(m_rules);
	m_life = {};
	m_clock = {};
	m_rain = {};
	m_bed.reset(); m_carried.reset(); m_mining.reset();
	m_chests.clear(); m_tables.clear(); m_furnaces.clear(); m_growing.clear(); m_drops.clear(); m_falling.clear(); m_later.clear(); m_graves.clear(); m_undo.clear(); m_beasts.clear(); m_notes.clear();
	m_hot = 0; m_dead = 0.0f; m_air = false; m_layer = m_overlay = false; m_skyAge = 1.0f; m_biome.clear();
	m_fresh = {};
	if(ThirdPersonCharacter* player = Player()) player->AllowFlight(!survival);

	const auto place = [](const YAML::Node& node){ return Place{node[0].as<int>(), node[1].as<int>(), node[2].as<int>()}; };
	const auto stacks = [this](const YAML::Node& node, size_t size){ Slots slots(size); craft::Decode(m_rules, node, slots); return slots; };
	const auto furnace = [&](const YAML::Node& node){
		const Slots slots = stacks(node["Slots"], 3);
		Furnace one{slots[0], slots[1], slots[2]};
		one.burn = node["Burn"].as<float>(0.0f); one.burnFull = node["Full"].as<float>(0.0f); one.progress = node["Progress"].as<float>(0.0f);
		return one;
	};
	if(state && state.IsMap()) try{
		m_clock.days = state["Days"].as<double>(m_clock.days);
		m_rain.falling = state["Raining"].as<bool>(false);
		m_rain.amount = m_rain.falling ? 1.0f : 0.0f;
		if(auto* land = GetComponent<VoxelWorldComponent>(FindEntity(worldName.c_str())); land && state["Clouds"]) for(int n = 0; n < 2; ++n) land->cloudDrift[n] = state["Clouds"][n].as<float>(0.0f);
		m_rain.left = state["Weather"].as<float>(m_rain.left);
		m_life.health = std::clamp(state["Health"].as<float>(20.0f), 1.0f, Life::kFull);
		m_life.hunger = state["Hunger"].as<float>(20.0f);
		m_life.saturation = state["Saturation"].as<float>(5.0f);
		m_hot = std::clamp(state["Hot"].as<int>(0), 0, kHotbar - 1);
		craft::Decode(m_rules, state["Bag"], m_screen->bag);
		m_screen->worn = stacks(state["Worn"], kWear);
		for(size_t n = 0; n < kWear; ++n) if(!m_screen->worn[n].Empty() && (n >= m_rules.places.size() || m_rules.places[n] != m_rules.Of(m_screen->worn[n].item).wear)) m_screen->Gain(m_screen->worn[n]), m_screen->worn[n] = {};     // 決まりが変わって、そこに着けられない
		m_autoTool = state["AutoTool"].as<bool>(false);
		for(const auto& n : state["Locked"]) if(const int slot = n.as<int>(-1); slot >= 0 && slot < kBag) m_screen->lock[static_cast<size_t>(slot)] = true;
		if(state["Bed"]) m_bed = place(state["Bed"]);
		if(state["Home"]) m_home = Centre(place(state["Home"]));
		for(const auto& one : state["Chests"]) m_chests[place(one["At"])] = stacks(one["Slots"], kChestSize);
		for(const auto& one : state["Tables"]) m_tables[place(one["At"])] = stacks(one["Slots"], 9);
		for(const auto& one : state["Furnaces"]) m_furnaces[place(one["At"])] = furnace(one);
		for(const auto& one : state["Growing"]) m_growing[place(one)] = one[3].as<float>(30.0f);
		for(const auto& one : state["Packs"]) m_graves.push_back({place(one["At"]), stacks(one["Slots"], kBag + kWear)});
		if(const YAML::Node one = state["Carried"]) m_carried = Carried{one["Block"].as<std::string>(), stacks(one["Chest"], kChestSize), furnace(one["Furnace"])};
	}
	catch(const std::exception& error){ Say(std::string("could not read the state: ") + error.what()); }
	m_before = m_screen->bag;
	SetVisible("Survival HUD", m_survival);
	SetVisible("Shape", !m_survival);
	SetVisible("Block", !m_survival);
	for(const char* name : {"Bag UI", "Hurt", "Sleep", "Hurt Mark", "Hit Mark", "Dead Heading"}) SetVisible(name, false);
	m_feet = home;
	Air(0.0f);
	Weather(0.0f);
}

YAML::Node VoxelSurvival::State() const {
	YAML::Node node;
	if(!m_screen) return node;
	const auto place = [](const Place& at){ YAML::Node one; one.SetStyle(YAML::EmitterStyle::Flow); for(const int v : at) one.push_back(v); return one; };
	const auto furnace = [this](YAML::Node& one, const Furnace& from){ one["Slots"] = craft::Encode(m_rules, std::array{from.input, from.fuel, from.output}); one["Burn"] = from.burn; one["Full"] = from.burnFull; one["Progress"] = from.progress; };
	node["Days"] = m_clock.days;
	node["Raining"] = m_rain.falling;
	node["Weather"] = m_rain.left;
	if(const auto* land = GetComponent<VoxelWorldComponent>(FindEntity(worldName.c_str()))) for(const float at : land->cloudDrift) node["Clouds"].push_back(at);
	if(!m_survival) return node;
	node["Health"] = m_life.health;
	node["Hunger"] = m_life.hunger;
	node["Saturation"] = m_life.saturation;
	node["Hot"] = m_hot;
	// 画面を開いたままでも、カーソルと並べた材料を失わない。
	Slots bag = m_screen->bag;
	if(ScreenOpen()){ Slots loose; if(!m_screen->OnTable()) loose = m_screen->Grid(); loose.push_back(m_screen->cursor); for(Stack& stack : loose) if(!stack.Empty()) Add(m_rules, bag, stack); }
	node["Bag"] = craft::Encode(m_rules, bag);
	node["Worn"] = craft::Encode(m_rules, m_screen->worn);
	if(m_autoTool) node["AutoTool"] = true;
	for(int n = 0; n < kBag; ++n) if(m_screen->lock[static_cast<size_t>(n)]) node["Locked"].push_back(n);
	if(m_bed) node["Bed"] = place(*m_bed);
	node["Home"] = place(PlaceOf(m_home));
	for(const auto& [at, slots] : m_chests){ YAML::Node one; one["At"] = place(at); one["Slots"] = craft::Encode(m_rules, slots); node["Chests"].push_back(one); }
	for(const auto& [at, slots] : m_tables){
		const Slots& lying = m_screen->OnTable() && at == m_openAt ? m_screen->Grid() : slots;
		if(std::all_of(lying.begin(), lying.end(), [](const Stack& one){ return one.Empty(); })) continue;
		YAML::Node one; one["At"] = place(at); one["Slots"] = craft::Encode(m_rules, lying); node["Tables"].push_back(one);
	}
	for(const auto& [at, from] : m_furnaces){ YAML::Node one; one["At"] = place(at); furnace(one, from); node["Furnaces"].push_back(one); }
	for(const auto& [at, wait] : m_growing){ YAML::Node one = place(at); one.push_back(wait); node["Growing"].push_back(one); }
	for(const Grave& grave : m_graves){ YAML::Node one; one["At"] = place(grave.at); one["Slots"] = craft::Encode(m_rules, grave.slots); node["Packs"].push_back(one); }
	if(m_carried){ YAML::Node one, inside; one["Block"] = m_carried->block; one["Chest"] = craft::Encode(m_rules, m_carried->slots); furnace(inside, m_carried->furnace); one["Furnace"] = inside; node["Carried"] = one; }
	return node;
}

// ---------------------------------------------------------------- 毎 Frame

void VoxelSurvival::OnUpdate(float dt){
	if(!m_begun || !m_voxel || dt <= 0.0f || m_paused) return;
	const auto* transform = GetComponent<TransformComponent>();
	if(!transform) return;
	dt = (std::min)(check == "survival" ? dt * 4.0f : dt, 0.1f);      // 確認は、Debug の遅い Frame でも 1 分で終える
	m_feet = transform->position;
	m_time += dt;
	m_clock.length = dayLength;
	m_clock.Tick(dt);
	m_rain.Tick(dt, [this]{ return Random(); });
	Air(dt);
	Weather(dt);
	if(!m_survival){ if(!check.empty()) Check(dt); return; }

	m_gifts = GiftsOf(m_rules, m_screen->worn);
	if(ThirdPersonCharacter* player = Player()) player->SetBoost({1.0f + m_gifts["speed"], 1.0f + m_gifts["jump"], 1.0f + m_gifts["swim"], static_cast<int>(m_gifts["air"]), m_gifts["glide"] > 0.0f});
	for(auto& [at, furnace] : m_furnaces){
		const bool before = furnace.Burning();
		furnace.Tick(m_rules, dt);
		if(before != furnace.Burning() && m_voxel->IsLoaded(Centre(at))) m_voxel->SetBlock(Centre(at), BlockId(furnace.Burning() ? "furnace_lit" : "furnace"));
	}
	Grow(dt);
	MoveThings(dt);
	MoveCreatures(dt);
	MoveBodies(dt);
	Body(dt);
	if(m_life.Dead()){
		m_dead += dt;
		if(m_dead > 2.5f){
			m_dead = 0.0f;
			m_life = {};
			if(ThirdPersonCharacter* player = Player()) player->SetPose({m_home, 0.0f, 0.2f, false});
			SetVisible("Dead Heading", false);
			m_air = false;
		}
	}
	else if(ScreenOpen()) ScreenInput(dt);
	else if(const ThirdPersonCharacter* player = Player(); !player || player->Staged() < 0.05f) Hands(dt);      // 視点が戻りきってから
	DrawStation(dt);
	// 開いている間に容れ物が壊されたら、閉じる。
	if(ScreenOpen() && ((m_screen->Open() == Screen::Kind::Chest && !m_chests.contains(m_openAt)) || (m_screen->Open() == Screen::Kind::Furnace && !m_furnaces.contains(m_openAt)) || (m_screen->OnTable() && BlockAt(m_openAt) != "workbench"))) CloseScreen();
	if(const ThirdPersonCharacter* player = Player()){
		const auto pose = player->GetPose();
		const Feel feel = HandFeel();
		m_hand.Tick(dt, pose.yaw, pose.pitch, m_walkedFor, std::hypot(m_feet.x - m_stepFrom.x, m_feet.z - m_stepFrom.z) / dt, (m_stepFrom.y - m_feet.y) / dt, player->IsGrounded() || player->IsFlying(), m_carried ? ~0u : static_cast<uint32_t>(Held().item), feel);
	}
	Effects(dt);
	Draw();
	ShowHud(dt);
	if(ScreenOpen()) ShowScreen();
	if(!check.empty()) Check(dt);
}

void VoxelSurvival::Air(float dt){
	auto* land = GetComponent<VoxelWorldComponent>(FindEntity(worldName.c_str()));
	if(!land) return;
	const auto wind = craft::Rain::Wind(static_cast<float>(m_clock.days * m_clock.length), m_rain.amount);
	land->windDirection = (m_windBase + wind[0]) * 57.29578f;
	land->wind = wind[1];
	land->season = Year();
	land->rain = m_rain.Storm();
	if(const auto now = m_voxel->WeatherAt(m_feet.x, m_feet.z)){
		m_rain.Feel(dt > 0.0f ? dt : 100.0f, now->rain, now->cloud, now->snowing != 0);
		m_warmth = now->temperature;
	}
	land->wetness = m_rain.wet;
	const std::array press{m_feet.x, m_feet.y, m_feet.z, 0.95f};
	std::copy(press.begin(), press.end(), land->press);
}

// 光・空・霧・雨を、時刻に合わせる。日の向きは 1 秒ごとに動かす (影の画像と空の画像の作り直しを減らす)。
void VoxelSurvival::Weather(float dt){
	if((m_skyAge += dt) < 1.0f && dt > 0.0f) return;
	m_skyAge = 0.0f;
	const SkyLook look = LookOf(m_clock.Time(), (std::max)(m_rain.here * (m_rain.snow ? 0.75f : 1.0f), m_rain.cloud * m_rain.amount * 0.6f));
	if(auto* sun = GetComponent<LightComponent>(FindEntity(sunName.c_str()))){
		sun->light.Direction = {look.direction[0], look.direction[1], look.direction[2], 0.0f};
		sun->light.Diffuse = {m_daySun[0] * look.sun[0], m_daySun[1] * look.sun[1], m_daySun[2] * look.sun[2], 1.0f};
		sun->light.Ambient = {m_dayAmbient[0] * look.ambient[0], m_dayAmbient[1] * look.ambient[1], m_dayAmbient[2] * look.ambient[2], 1.0f};
		sun->dirty = true;
		// 向きは Entity の回転からも読まれる。
		if(auto* transform = GetComponent<TransformComponent>(FindEntity(sunName.c_str()))) transform->SetRotationEuler(Vector3(std::asin(std::clamp(-look.direction[1], -1.0f, 1.0f)), std::atan2(look.direction[0], look.direction[2]), 0.0f));
	}
	const auto* land = GetComponent<VoxelWorldComponent>(FindEntity(worldName.c_str()));
	if(auto* sky = GetComponent<EnvironmentMapComponent>(FindEntity(skyName.c_str()))){
		sky->intensity = look.sky;
		sky->sunDisc = look.disc;
		sky->haze = look.haze;
		sky->cloudAmount = look.cloud * (land && land->clouds > 0.0f ? 0.3f : 1.0f);      // 四角い雲があれば、空の画像の雲は薄く
		sky->fogDensity = m_dayFog * look.fog;
		sky->fogStart = m_dayFogStart * look.fogStart;
	}
}

// 体: 落ちた高さ、水、歩いた分の空腹。
void VoxelSurvival::Body(float dt){
	ThirdPersonCharacter* player = Player();
	if(!player || m_life.Dead()) return;
	const bool wet = m_voxel->LiquidAt({m_feet.x, m_feet.y + 0.9f, m_feet.z}) != 0, under = m_voxel->LiquidAt({m_feet.x, m_feet.y + 1.6f, m_feet.z}) != 0;
	player->Swim(wet);
	if(!player->IsFlying()) if(const auto flow = m_voxel->FlowAt({m_feet.x, m_feet.y + 0.2f, m_feet.z}); flow && std::hypot(flow->velocity.x, flow->velocity.z) > 0.05f) player->Push({flow->velocity.x * dt * 5.0f, 0.0f, flow->velocity.z * dt * 5.0f});
	const float before = m_life.health;
	if(player->IsGrounded() || wet || player->IsFlying()){
		if(m_air && !wet && m_peak - m_feet.y > 3.0f) m_life.Fall(m_peak - m_feet.y, m_gifts.Less("fall"));
		m_air = false;
		m_peak = m_feet.y;
	}
	else{ if(!m_air && WasPressed("Player/Jump")) ++m_jumps; m_air = true; m_peak = m_feet.y > m_last.y + 0.001f ? m_feet.y : (std::max)(m_peak, m_feet.y); if(player->IsGliding()) m_peak = (std::min)(m_peak, m_feet.y + 2.0f); }     // 空中で跳び直したら、そこから数える
	const float moved = std::hypot(m_feet.x - m_last.x, m_feet.z - m_last.z);
	m_last = m_feet;
	if(moved < 2.0f && player->IsGrounded()) m_walkedFor = std::fmod(m_walkedFor + moved, 1000.0f);
	if(moved < 2.0f) (IsHeld("Player/Walk") ? m_walked : m_ran) += moved;
	// 溶岩: 触れている間は大けが。出ても 4 秒は燃え、水か雨で消える。
	if(Hot({m_feet.x, m_feet.y + 0.15f, m_feet.z}) || Hot({m_feet.x, m_feet.y + 0.9f, m_feet.z})){ m_life.Hurt(4.0f); m_burning = 4.0f; }
	else if(m_burning > 0.0f){
		if(m_voxel->LiquidAt({m_feet.x, m_feet.y + 0.3f, m_feet.z}) || (m_rain.here > 0.3f && m_warmth > 0.0f && m_voxel->SkyAt({m_feet.x, m_feet.y + 1.9f, m_feet.z}) > 0.95f)){
			m_burning = 0.0f;
			Steam({m_feet.x, m_feet.y + 0.6f, m_feet.z}, 10);
		}
		else{
			if(std::floor(m_burning) != std::floor(m_burning - dt)) m_life.Hurt(1.0f);
			m_burning -= dt;
		}
	}
	for(const Vector3 side : {Vector3(0.45f, 0, 0), Vector3(-0.45f, 0, 0), Vector3(0, 0, 0.45f), Vector3(0, 0, -0.45f)}) if(BlockAt(PlaceOf({m_feet.x + side.x, m_feet.y + 0.6f, m_feet.z + side.z})) == "cactus"){ m_life.Hurt(1.0f); break; }
	m_life.Tick(dt, {m_walked, m_ran * 0.35f, m_jumps, under, 1.0f + m_gifts["breath"], 1.0f + m_gifts["heal"]});
	m_walked = m_ran = 0.0f;
	m_jumps = 0;
	if(m_life.health < before - 0.01f){
		m_hurtShown = 0.45f;
		AudioPlay("Hurt Sound");
		GameAPI(GetModuleTable<ScriptGameAPI>()).Rumble(0.5f, 0.3f, 0.15f);
	}
	if(m_life.Dead()) Die();
}

void VoxelSurvival::Die(){
	Say("died");
	m_burning = 0.0f;
	CloseScreen();
	SetVisible("Dead Heading", true);
	if(!keepItems){
		// 持っていた物は、並びのまま 1 つの荷物になる。拾えば元のマスへ戻る。
		Grave grave{PlaceOf({m_feet.x, m_feet.y + 0.5f, m_feet.z}), m_screen->bag};
		for(Stack& one : m_screen->worn) grave.slots.push_back(std::exchange(one, {}));
		if(std::any_of(grave.slots.begin(), grave.slots.end(), [](const Stack& stack){ return !stack.Empty(); })) m_graves.push_back(std::move(grave));
		m_screen->bag.assign(kBag, {});
	}
	m_before = m_screen->bag;
	++m_edits;
}

void VoxelSurvival::Sleep(const Place& bed){
	m_bed = bed;
	const Vector3 centre = Centre(bed);
	m_home = Vector3(centre.x, centre.y + 0.55f, centre.z);
	++m_edits;
	if(!m_clock.Night() && m_rain.here < 0.5f){ Tell("survival.bed_set"); return; }
	for(const Creature& beast : m_beasts) if(beast.Hostile() && std::hypot(beast.at[0] - m_feet.x, beast.at[2] - m_feet.z) < 10.0f){ Tell("survival.not_safe"); return; }
	if(m_clock.Night()) m_clock.SkipToMorning();
	m_rain.falling = false;
	m_rain.left = 600.0f;
	m_rain.amount = 0.0f;
	std::erase_if(m_beasts, [](const Creature& beast){ return beast.Hostile(); });
	m_skyAge = 1.0f;
	SetVisible("Sleep", true);
	m_dimmed = true;
	m_title = 1.2f;
	Tell("survival.morning");
}

void VoxelSurvival::Tell(const std::string& key, ItemId item, int count){
	if(item){
		// 同じ物は 1 行にまとめる。
		for(Note& note : m_notes) if(note.item == item){ note.count += count; note.left = 4.0f; return; }
		m_notes.push_back({"", item, count, 4.0f});
		if(m_notes.size() > 5) m_notes.erase(m_notes.begin());
		return;
	}
	m_message = Text(key);
	m_messageLeft = 3.0f;
}

// ---------------------------------------------------------------- 手

Point VoxelSurvival::Eye() const {
	const auto* eye = GetComponent<TransformComponent>(FindEntity(cameraName.c_str()));
	return eye ? Point{eye->position.x, eye->position.y, eye->position.z} : Point{m_feet.x, m_feet.y + 1.6f, m_feet.z};
}

// 画面の真ん中に見えている物。固体のほかに、手前の草花・たいまつ・作物も拾う。
VoxelSurvival::Target VoxelSurvival::Aim(float back) const {
	Target target;
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	if(!lens) return target;
	const Point eye = Eye();
	Vector3 forward(lens->Target.x - eye[0], lens->Target.y - eye[1], lens->Target.z - eye[2]);
	const float length = (std::max)(std::hypot(forward.x, forward.y, forward.z), 1.0e-4f);
	forward = Vector3(forward.x / length, forward.y / length, forward.z / length);
	target.hit = m_voxel->Raycast({eye[0], eye[1], eye[2]}, forward, length + back);
	if(const auto body = m_voxel->RaycastBody({eye[0], eye[1], eye[2]}, forward, target.hit ? target.hit.distance : length + back); body && body.id < m_blockNames.size()){
		target.body = body;
		target.at = {body.cell[0], body.cell[1] + (1 << 22), body.cell[2]};
		target.block = m_blockNames[body.id];
		target.found = true;
		target.hit = {};
		target.hit.distance = body.distance;               // 当たりは無いが、手前の物を隠す距離には使う
		return target;
	}
	const float end = target.hit ? target.hit.distance : length + back;
	std::optional<Place> last;
	for(float t = (std::max)(length - 0.6f, 0.0f); t < end; t += 0.08f){
		const Vector3 point(eye[0] + forward.x * t, eye[1] + forward.y * t, eye[2] + forward.z * t);
		const Place at = PlaceOf(point);
		if(last && *last == at) continue;
		last = at;
		const uint32_t id = m_voxel->GetBlock(point);
		if(!id || m_voxel->ShapeOf(id) != VoxelAPI::Shape::Cross) continue;
		target.at = at; target.block = m_blockNames[id]; target.found = target.plant = true;
		return target;
	}
	if(target.hit){ target.at = PlaceOf(target.hit.block); target.block = BlockAt(target.at); target.found = !target.block.empty(); }
	return target;
}

void VoxelSurvival::AfterUse(const Stack& used){
	if(!Held().Empty() || used.Empty()) return;
	if(m_rules.Of(used.item).uses > 0){ AudioPlay("Dig Sound"); }
	if(m_screen->Refill(m_hot, used)) m_before = m_screen->bag;       // 補った分は「拾った」と数えない
}

void VoxelSurvival::Hands(float dt){
	m_wait -= dt;
	m_strike -= dt;
	m_swing = m_hand.Left();
	if(m_hand.Struck() && m_mining && m_target.found && m_progress > 0.0f){
		// 当たった所から、かけら。重い道具ほど、手が一瞬止まる。
		const ScriptVoxelBodyHit& body = m_target.body;
		const Vector3 at = body ? body.point : m_target.hit.point, away = body ? body.normal : m_target.hit.normal;
		if(body || m_target.hit) Chips({at.x + away.x * 0.06f, at.y + away.y * 0.06f, at.z + away.z * 0.06f}, m_target.block, 3, away, 1.7f, 0.12f);
		m_hand.Stop(0.035f + 0.03f * HandFeel().weight, 0.5f + 0.7f * HandFeel().weight);
		AudioPlay("Tap Sound");
	}
	for(int n = 0; n < kHotbar; ++n) if(WasPressed(("Player/Hot" + std::to_string(n + 1)).c_str())){ m_hot = n; m_toolBack = -1; m_eating = 0.0f; }
	if(WasPressed("Player/NextBlock")){ m_hot = (m_hot + 1) % kHotbar; m_eating = 0.0f; }
	if(WasPressed("Player/PreviousBlock")){ m_hot = (m_hot + kHotbar - 1) % kHotbar; m_eating = 0.0f; }
	if(WasPressed("Player/Bag")){ OpenScreen(Screen::Kind::Bag, {}); return; }
	if(WasPressed("Player/Pack")){ OpenPack(); return; }
	if(WasPressed("Player/AutoTool")){ m_autoTool = !m_autoTool; Tell(m_autoTool ? "survival.auto_tool_on" : "survival.auto_tool_off"); }
	if(WasPressed("Player/Pick") && m_target.found){
		// 見ているブロックを手に取る。同じ物が無ければ、それが落とす物を。
		const Mining& mining = m_rules.MiningOf(m_target.block);
		int slot = m_screen->Pick(m_rules.Find(m_target.block), m_hot);
		if(slot < 0 && !mining.drops.empty()) slot = m_screen->Pick(mining.drops.front().item, m_hot);
		if(slot >= 0){ m_hot = slot; m_before = m_screen->bag; m_eating = 0.0f; }
	}
	if(WasPressed("Player/Layer")){ m_layer = !m_layer; Tell(m_layer ? "survival.layer_on" : "survival.layer_off"); }
	if(WasPressed("Player/Undo")) UndoPlace();
	if(WasPressed("Player/Overlay")){ m_overlay = !m_overlay; m_lightAge = 0.0f; }
	if(WasPressed("Player/HideHud")){ m_hideHud = !m_hideHud; }
	if(WasPressed("Player/NextShape")){ m_form = (m_form + 1) % 3; static const char* const names[] = {"shape.block", "shape.slab", "shape.stairs"}; Tell(names[m_form]); }
	if(WasPressed("Player/Stow")){
		int moved = 0;
		const bool back = IsHeld("Player/Walk");           // 歩き + しまう: 逆に、手元の減っている山を満たす
		if(Slots* pack = m_screen->Pack(); back && pack) moved += m_screen->Restock(*pack);
		for(const Place& at : ChestsNear(m_feet)) moved += back ? m_screen->Restock(m_chests[at]) : m_screen->Stow(m_chests[at]);
		Tell(back ? (moved ? "survival.restocked" : "survival.nothing_to_restock") : moved ? "survival.stowed" : "survival.nothing_to_stow");
		if(moved){ ++m_edits; m_before = m_screen->bag; AudioPlay("Place Sound"); }
	}
	if(auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()))){
		if(m_fov <= 0.0f) m_fov = lens->FOV;
		lens->FOV += ((IsHeld("Player/Zoom") ? m_fov * 0.28f : m_fov) - lens->FOV) * (1.0f - std::exp(-14.0f * dt));
	}
	if(WasPressed("Player/Drop") && !Held().Empty()){
		Stack one = Held();
		if(!IsHeld("Player/Walk")) one.count = 1;
		if((Held().count -= one.count) <= 0) Held() = {};
		Drop(one, {m_feet.x, m_feet.y + 1.3f, m_feet.z}, true);
		m_before = m_screen->bag;
	}

	m_target = Aim(Reach());
	m_preview.clear();
	if(m_layer && !m_rules.Of(Held().item).block.empty() && !Held().Empty()) m_preview = LayerFor(m_target);

	const bool dig = IsHeld("Player/Dig"), use = IsHeld("Player/Place");
	if(!dig && m_toolBack >= 0) m_hot = std::exchange(m_toolBack, -1);        // 掘り終えたら、元の物に持ち替える
	// 壊れそうな道具は、1 度だけ知らせる。
	if(const int uses = m_rules.Of(Held().item).uses; uses > 0 && !Held().Empty() && (uses - Held().wear) * 10 <= uses){ if(!m_warned){ m_warned = true; Tell("survival.almost_broken"); } }
	else m_warned = false;
	// 敵が前にいれば、掘るより先にたたく。草は素通し。
	if(dig && m_strike <= 0.0f){
		const Point eye = Eye();
		const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
		size_t best = m_beasts.size();
		float nearest = m_target.found && !m_target.plant ? m_target.hit.distance : 100.0f;
		if(lens){
			const Point to{lens->Target.x - eye[0], lens->Target.y - eye[1], lens->Target.z - eye[2]};
			const float length = (std::max)(std::hypot(to[0], to[1], to[2]), 1.0e-4f);
			for(size_t n = 0; n < m_beasts.size(); ++n){
				const Creature& beast = m_beasts[n];
				if(std::hypot(beast.at[0] - m_feet.x, beast.at[1] - m_feet.y, beast.at[2] - m_feet.z) > 3.4f) continue;
				// 視線と体の真ん中の近さ。
				const Point middle{beast.at[0] - eye[0], beast.at[1] + beast.Height() * 0.5f - eye[1], beast.at[2] - eye[2]};
				const float along = (middle[0] * to[0] + middle[1] * to[1] + middle[2] * to[2]) / length;
				const float away = std::hypot(middle[0] - to[0] / length * along, middle[2] - to[2] / length * along), high = std::abs(middle[1] - to[1] / length * along);
				if(along > 0.0f && along < nearest && away < beast.Width() + 0.3f && high < beast.Height() * 0.5f + 0.25f){ best = n; nearest = along; }
			}
		}
		if(best < m_beasts.size()){
			const Stack used = Held();
			Strike(best, m_rules.Of(used.item).damage * (1.0f + m_gifts["damage"]));
			m_strike = 0.45f;
			Swing();
			if(Wear(m_rules, Held())) AfterUse(used);
			m_before = m_screen->bag;
			m_mining.reset();
			return;
		}
	}
	if(dig && m_strike <= 0.0f && m_target.found) Mine(dt, m_target);
	else { m_mining.reset(); m_progress = 0.0f; }
	if(use) Eat(dt);
	else m_eating = 0.0f;
	if(!use){ if(!dig) m_wait = (std::min)(m_wait, 0.0f); return; }
	if(m_wait > 0.0f || m_eating > 0.0f) return;
	m_wait = 0.22f;
	if(m_target.body){
		// 空の手なら押す。重い物は、少ししか動かない。
		const Vector3 way = Ahead();
		const float length = (std::max)(std::hypot(way.x, way.z), 1.0e-4f);
		if(Held().Empty() && m_voxel->PushBody(m_target.body.body, m_target.body.point, {way.x / length * 700.0f, 120.0f, way.z / length * 700.0f})){ Swing(); AudioPlay("Tap Sound"); m_wait = 0.4f; }
		return;
	}
	if(WasPressed("Player/Place") && Use(m_target)){ Swing(); return; }
	PlaceBlock(m_target);
}

void VoxelSurvival::Mine(float dt, const Target& target){
	if(!m_mining || *m_mining != target.at){
		m_mining = target.at;
		m_progress = 0.0f;
		if(const int best = m_autoTool ? m_screen->BestTool(target.block, m_hot) : m_hot; best != m_hot){ if(m_toolBack < 0) m_toolBack = m_hot; m_hot = best; }
	}
	const float needed = DigSeconds(target.block);
	m_needed = needed;
	if(needed < 0.0f) return;
	if(m_swing <= 0.0f){ Swing(); }
	if(m_wait > 0.0f) return;
	m_progress += dt;
	if(m_progress < needed) return;
	const std::string block = target.block;
	const Stack used = Held();
	if(target.body){
		const bool all = IsHeld("Player/Vein") && m_rules.Harvests(block, used);
		if(all ? ChopBody(target.body) > 0 : DigBody(target.body, &Held())) AudioPlay("Dig Sound");
		AfterUse(used);
		m_mining.reset();
		m_progress = 0.0f;
		m_wait = 0.06f;
		return;
	}
	std::vector<Around> vein;
	// つながった同じ物をまとめて。道具が合う時だけ。
	if(IsHeld("Player/Vein") && m_rules.Harvests(block, used)) vein = Vein(target.at, veinLimit, [&](const Place& at){ return m_rules.Kin(BlockAt(at), block); });
	if(Dig(target.at, &Held(), true, vein.size() > 1)) AudioPlay("Dig Sound");
	for(size_t n = 1; n < vein.size(); ++n) m_later.push_back({vein[n].at, 0.05f * static_cast<float>(vein[n].step), block, 0});
	AfterUse(used);
	m_mining.reset();
	m_progress = 0.0f;
	m_wait = needed <= 0.0f ? 0.15f : 0.06f;
}

std::vector<VoxelSurvival::Place> VoxelSurvival::ChestsNear(const Vector3& position) const {
	std::vector<Place> found;
	for(const auto& [at, slots] : m_chests){
		const Vector3 centre = Centre(at);
		if(std::abs(centre.x - position.x) < 7.0f && std::abs(centre.y - position.y) < 5.0f && std::abs(centre.z - position.z) < 7.0f) found.push_back(at);
	}
	return found;
}

void VoxelSurvival::OpenPack(){
	if(!m_screen->Pack()){ Tell("survival.no_pack"); return; }
	OpenScreen(Screen::Kind::Pack, {});
}

void VoxelSurvival::OpenScreen(Screen::Kind kind, const Place& at){
	m_openAt = at;
	m_screen->nearby.clear();
	for(const Place& chest : ChestsNear(m_feet)) m_screen->nearby.push_back(&m_chests[chest]);
	if(kind == Screen::Kind::Chest && m_chests[at].empty()) m_chests[at].resize(kChestSize);
	m_screen->OpenAs(kind, kind == Screen::Kind::Furnace ? &m_furnaces[at] : nullptr, kind == Screen::Kind::Chest ? &m_chests[at] : nullptr, kind == Screen::Kind::Workbench && BlockAt(at) == "workbench" ? &m_tables[at] : nullptr);
	if(kind == Screen::Kind::Chest){ m_lidAt = at; const Vector3 centre = Centre(at); const float x = centre.x - m_feet.x, z = centre.z - m_feet.z; m_lidAhead = std::abs(x) > std::abs(z) ? Vector3(x > 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f) : Vector3(0.0f, 0.0f, z > 0.0f ? 1.0f : -1.0f); }
	m_station = StageAt(at, kind);
	if(m_toolBack >= 0) m_hot = std::exchange(m_toolBack, -1);
	m_query.clear();
	m_hover = m_recipe = m_lastClick = -1;
	m_page = 0;
	m_drag.clear();
	m_mining.reset();
	m_eating = 0.0f;
	SetVisible("Bag UI", true);
	GameAPI(GetModuleTable<ScriptGameAPI>()).SetCursorLocked(false);
	AudioPlay("UI Sound");
	ShowScreen();
}

void VoxelSurvival::CloseScreen(){
	if(!ScreenOpen()) return;
	Search(false);
	for(const Stack& stack : m_screen->Close()) Drop(stack, {m_feet.x, m_feet.y + 1.3f, m_feet.z}, true);
	m_before = m_screen->bag;
	m_fresh = {};
	m_wait = 0.3f;
	++m_edits;
	LeaveStation();
	if(const auto table = m_tables.find(m_openAt); table != m_tables.end() && std::all_of(table->second.begin(), table->second.end(), [](const Stack& one){ return one.Empty(); })) m_tables.erase(table);
	SetVisible("Bag UI", false);
	if(!m_paused && check.empty()) GameAPI(GetModuleTable<ScriptGameAPI>()).SetCursorLocked(true);
}

// 置くより先に、ブロックを使う。歩き (しゃがみ) の間は使わずに置く。
bool VoxelSurvival::Use(const Target& target){
	const bool quiet = IsHeld("Player/Walk");
	const Stack used = Held();
	const Item& item = m_rules.Of(used.item);
	// 液体をくむ。
	if(item.name == "bucket"){
		const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
		const Point eye = Eye();
		if(lens){
			const Point to{lens->Target.x - eye[0], lens->Target.y - eye[1], lens->Target.z - eye[2]};
			const float length = (std::max)(std::hypot(to[0], to[1], to[2]), 1.0e-4f), end = target.hit ? target.hit.distance + 0.1f : length + Reach();
			for(float t = length; t < end; t += 0.1f){
				const Vector3 point(eye[0] + to[0] / length * t, eye[1] + to[1] / length * t, eye[2] + to[2] / length * t);
				const uint32_t liquid = m_voxel->LiquidAt(point);
				if(!liquid) continue;
				if(const auto flow = m_voxel->FlowAt(point); flow && !flow->source) continue;      // くめるのは水源だけ
				const std::string full = m_blockNames[liquid] == "lava" ? "lava_bucket" : "water_bucket";
				auto cell = m_voxel->GetCell(point);
				if(!cell) return false;
				if(cell->id == liquid) cell->id = 0;
				cell->liquid = 0;
				if(!m_voxel->SetCell(*cell)) return false;
				if(--Held().count <= 0) Held() = {};
				Stack made{m_rules.Find(full), 1};
				if(Held().Empty()) Held() = made;
				else if(m_screen->Gain(made) > 0) Drop(made, m_feet);
				m_before = m_screen->bag;
				Changed(PlaceOf(point));
				Touch(point);
				AudioPlay("Place Sound");
				return true;
			}
		}
		return false;
	}
	if(!target.found) return false;
	const std::string& block = target.block;
	const Vector3 centre = Centre(target.at);
	const auto touch = [&]{ Touch(target.hit && !target.plant ? Vector3(centre.x + target.hit.normal.x * 0.5f, centre.y + target.hit.normal.y * 0.5f, centre.z + target.hit.normal.z * 0.5f) : centre); };
	// 空の手で、しゃがんで: 中身ごと持ち上げる。
	if(quiet && Held().Empty() && !m_carried && (block == "chest" || block == "furnace" || block == "furnace_lit")){
		Carried carried;
		carried.block = block == "chest" ? "chest" : "furnace";
		if(const auto found = m_chests.find(target.at); found != m_chests.end()){ carried.slots = std::move(found->second); m_chests.erase(found); }
		if(const auto found = m_furnaces.find(target.at); found != m_furnaces.end()){ carried.furnace = found->second; m_furnaces.erase(found); }
		m_carried = std::move(carried);
		m_voxel->Break(Centre(target.at));
		Changed(target.at);
		AudioPlay("Dig Sound");
		return true;
	}
	if(quiet || m_carried) return false;
	if(block == "workbench" || block == "chest" || block == "bed" || block == "wheat_3" || block == "furnace" || block == "furnace_lit" || item.tool == "hoe") touch();
	if(block == "workbench"){ OpenScreen(Screen::Kind::Workbench, target.at); return true; }
	if(block == "furnace" || block == "furnace_lit"){ OpenScreen(Screen::Kind::Furnace, target.at); return true; }
	if(block == "chest"){ OpenScreen(Screen::Kind::Chest, target.at); return true; }
	if(block == "bed"){ Sleep(target.at); return true; }
	// 実った麦は、刈って植え直す。
	if(block == "wheat_3"){
		auto drops = m_rules.Drops(block, Held(), [this]{ return Random(); });
		const ItemId seeds = m_rules.Find("seeds");
		for(Stack& stack : drops) if(stack.item == seeds){ --stack.count; break; }
		for(const Stack& stack : drops) if(!stack.Empty()) Drop(stack, Centre(target.at));
		m_voxel->SetBlock(Centre(target.at), BlockId("wheat_0"));
		m_growing[target.at] = 40.0f + Random() * 40.0f;
		++m_edits;
		AudioPlay("Dig Sound");
		return true;
	}
	if(item.tool == "hoe" && (block == "grass" || block == "dirt" || block == "podzol") && Open({target.at[0], target.at[1] + 1, target.at[2]})){
		const Place above{target.at[0], target.at[1] + 1, target.at[2]};
		if(const std::string plant = BlockAt(above); !plant.empty() && m_blockIds.contains(plant) && m_voxel->ShapeOf(BlockId(plant)) == VoxelAPI::Shape::Cross) Dig(above, nullptr, true);
		m_voxel->SetBlock(Centre(target.at), BlockId("farmland"));
		if(Wear(m_rules, Held())) AfterUse(used);
		m_before = m_screen->bag;
		++m_edits;
		AudioPlay("Dig Sound");
		return true;
	}
	return false;
}

std::vector<VoxelSurvival::Place> VoxelSurvival::LayerFor(const Target& target) const {
	if(!target.found || target.plant || !target.hit) return {};
	const Place face{static_cast<int>(std::lround(target.hit.normal.x)), static_cast<int>(std::lround(target.hit.normal.y)), static_cast<int>(std::lround(target.hit.normal.z))};
	const Place first{target.at[0] + face[0], target.at[1] + face[1], target.at[2] + face[2]};
	const int limit = (std::min)(layerLimit, Count(m_screen->bag, Held().item));
	return Layer(first, face, limit, 6, [&](const Place& at){ return BlockAt(at) == target.block; }, [&](const Place& at){
		const Vector3 centre = Centre(at);
		const bool body = std::abs(centre.x - m_feet.x) < 0.8f && std::abs(centre.z - m_feet.z) < 0.8f && centre.y > m_feet.y - 0.45f && centre.y < m_feet.y + 2.3f;
		return !body && Open(at);
	});
}

void VoxelSurvival::PlaceBlock(const Target& target){
	const auto* lens = GetComponent<CameraComponent>(FindEntity(cameraName.c_str()));
	if(!lens) return;
	const Point eye = Eye();
	const Vector3 look(lens->Target.x - eye[0], lens->Target.y - eye[1], lens->Target.z - eye[2]);
	const Stack used = Held();
	const Item& item = m_rules.Of(used.item);
	const std::string block = m_carried ? m_carried->block : !item.plant.empty() ? item.plant : item.name == "water_bucket" ? "water" : item.name == "lava_bucket" ? "lava" : item.block;
	if(block.empty() || (!m_carried && used.Empty())) return;
	const uint32_t id = BlockId(block);
	const bool plain = m_carried || !item.plant.empty() || !m_solidId[id] || block == "chest" || block == "furnace" || block == "workbench" || block == "bed" || block == "glass";

	if(m_layer && !m_carried && !plain && !m_preview.empty()){
		Undo undo{{}, used.item, block};
		for(const Place& at : m_preview) if(Count(m_screen->bag, used.item) > 0 && Put(at, block)){
			// 先に持ち物から、最後に手元から使う。
			if(!Take(std::span(m_screen->bag).subspan(kHotbar), used.item, 1)) Take(m_screen->bag, used.item, 1);
			undo.placed.push_back(at);
		}
		if(!undo.placed.empty()){ m_undo.push_back(std::move(undo)); if(m_undo.size() > 3) m_undo.erase(m_undo.begin()); AudioPlay("Place Sound"); Swing(); }
		AfterUse(used);
		m_before = m_screen->bag;
		m_wait = 0.4f;
		return;
	}

	std::optional<ScriptVoxelCell> cell;
	if(m_voxel->ShapeOf(id) == VoxelAPI::Shape::Liquid){
		// 違う液体の面へは、その手前のマスに注ぐ。
		const float length = (std::max)(std::hypot(look.x, look.y, look.z), 1.0e-4f), end = target.hit ? target.hit.distance : length + Reach();
		std::optional<Place> last;
		for(float t = length; t < end; t += 0.1f){
			const Vector3 point(eye[0] + look.x / length * t, eye[1] + look.y / length * t, eye[2] + look.z / length * t);
			const Place at = PlaceOf(point);
			const uint32_t liquid = m_voxel->LiquidAt(point);
			if(!liquid){ last = at; continue; }
			if(liquid == id || !last) break;
			if(*last == at) ++(*last)[1];
			if(Open(*last) && !m_voxel->LiquidAt(Centre(*last))) cell = m_voxel->GetCell(Centre(*last));
			if(cell){ cell->id = id; cell->form = 0; }
			break;
		}
	}
	if(cell){}
	else if(target.found && target.plant && m_rules.MiningOf(target.block).hardness <= 0.0f && target.block.rfind("wheat", 0) != 0 && target.block != "torch" && target.block != "sapling"){
		// 草は、置く物に場所をゆずる。
		cell = m_voxel->GetCell(Centre(target.at));
		if(cell){ cell->id = id; cell->form = 0; }
	}
	else if(target.hit) cell = m_voxel->Aim(target.hit, look, id, plain ? VoxelBuild::Block : static_cast<VoxelBuild>(m_form));
	else{
		// 何も無い方へ: 支えのある、いちばん手前のマス。橋を架けられる。
		const float length = (std::max)(std::hypot(look.x, look.y, look.z), 1.0e-4f);
		const auto at = Bridge({eye[0], eye[1], eye[2]}, {look.x / length, look.y / length, look.z / length}, length, length + Reach(), [this](const Place& scene){ return m_voxel->GetBlock({static_cast<float>(scene[0]) + 0.5f, static_cast<float>(scene[1]) + 0.5f, static_cast<float>(scene[2]) + 0.5f}) != 0 && !Open(PlaceOf({static_cast<float>(scene[0]) + 0.5f, static_cast<float>(scene[1]) + 0.5f, static_cast<float>(scene[2]) + 0.5f})); });
		if(at){ cell = m_voxel->GetCell({static_cast<float>((*at)[0]) + 0.5f, static_cast<float>((*at)[1]) + 0.5f, static_cast<float>((*at)[2]) + 0.5f}); if(cell){ if(m_voxel->ShapeOf(cell->id) == VoxelAPI::Shape::Liquid) cell->liquid = cell->id; cell->id = id; cell->form = 0; } }
	}
	if(!cell) return;
	const Vector3 at = cell->position;
	const Place place = PlaceOf(at);
	const bool inside = m_solidId[id] && std::abs(at.x - m_feet.x) < 0.8f && std::abs(at.z - m_feet.z) < 0.8f && at.y > m_feet.y - 0.45f && at.y < m_feet.y + 2.3f;
	if(inside || !Supported(place, block)) return;
	if(m_solidId[id]) for(const Creature& beast : m_beasts) if(std::abs(at.x - beast.at[0]) < 0.5f + beast.Width() && std::abs(at.z - beast.at[2]) < 0.5f + beast.Width() && at.y > beast.at[1] - 0.45f && at.y < beast.at[1] + beast.Height() + 0.5f) return;
	if(m_voxel->ShapeOf(id) == VoxelAPI::Shape::Liquid){ cell->liquid = 0; cell->form = 0; }
	if(!m_voxel->SetCell(*cell)) return;
	AudioPlay("Place Sound");
	Swing();
	Touch(at);
	++m_edits;
	if(m_carried){
		if(m_carried->block == "chest"){ m_chests[place] = m_carried->slots; m_chests[place].resize(kChestSize); }
		else m_furnaces[place] = m_carried->furnace;
		m_carried.reset();
	}
	else{
		if(item.name == "water_bucket" || item.name == "lava_bucket") Held() = {m_rules.Find("bucket"), 1};
		else if(--Held().count <= 0) Held() = {};
		if(block == "chest") m_chests[place].resize(kChestSize);
		if(block == "furnace") m_furnaces[place];
		if(block == "wheat_0" || block == "sapling") m_growing[place] = (block == "sapling" ? 90.0f : 40.0f) * (0.7f + Random() * 0.8f);
		AfterUse(used);
	}
	m_before = m_screen->bag;
	Changed(place);
}

void VoxelSurvival::UndoPlace(){
	if(m_undo.empty()){ Tell("survival.nothing_to_undo"); return; }
	const Undo undo = std::move(m_undo.back());
	m_undo.pop_back();
	Stack back{undo.item, 0};
	for(const Place& at : undo.placed) if(BlockAt(at) == undo.block && m_voxel->Break(Centre(at))){ ++back.count; Changed(at); }      // 掘られた所や替わった所は、そのまま
	while(back.count > 0){
		Stack some{undo.item, (std::min)(back.count, m_rules.StackSize(back))};
		back.count -= some.count;
		if(m_screen->Gain(some) > 0) Drop(some, m_feet);
	}
	m_before = m_screen->bag;
	AudioPlay("Dig Sound");
}

void VoxelSurvival::Eat(float dt){
	const Stack used = Held();
	const Item& item = m_rules.Of(used.item);
	if(used.Empty() || item.food <= 0.0f || !m_life.Hungry()){ m_eating = 0.0f; return; }
	if((m_eating += dt) < 1.3f) return;
	m_life.Eat(item);
	if(--Held().count <= 0) Held() = {};
	AfterUse(used);
	m_before = m_screen->bag;
	m_eating = 0.0f;
	m_wait = 0.3f;
	AudioPlay("Place Sound");
}

// ---------------------------------------------------------------- 自動の確認

void VoxelSurvival::Check(float dt){
	m_checkTime += dt;
	const auto count = [&](bool ok, const char* what){ ++(ok ? m_right : m_wrong); if(!ok) Say(std::string("check: wrong: ") + what); };
	const auto next = [&]{ ++m_step; m_checkTime = 0.0f; };
	const auto give = [&](const char* name, int amount){ Stack stack{m_rules.Find(name), amount}; Add(m_rules, m_screen->bag, stack); };
	const auto have = [&](const char* name){ return Count(m_screen->bag, m_rules.Find(name)); };
	if(check != "survival"){                               // 写真用
		if(m_step > 0){
			if(check == "chips" && m_target.hit){             // 目の前を掘り続けているように見せる
				if(!m_hand.Swinging()) Swing();
				const Vector3 at = m_target.hit.point, away = m_target.hit.normal;
				if(m_checkTime > 0.3f){ m_checkTime = 0.0f; Chips({at.x + away.x * 0.06f, at.y, at.z + away.z * 0.06f}, m_target.block, 10, away, 2.0f, 0.4f); }
				return;
			}
			if(check == "meet"){                              // 溶岩が広がった後で、隣に水源を置く
				if(m_step == 1 && m_checkTime > 5.0f){ m_voxel->SetBlock(Centre(m_checkAt), BlockId("water")); next(); }
				return;
			}
			// 近くの木を横へ倒す。
			if(check != "fell" || m_step > 1 || m_checkTime < 0.8f) return;
			const Vector3 way = Ahead();
			if(m_voxel->Fell(Centre(m_checkAt), {way.z, 0.0f, -way.x}) < 1) Say("check: wrong: no tree fell");
			next();
			return;
		}
		if(check == "flow" || check == "lava" || check == "meet"){                              // 石の段の上に水源を 1 つ置く
			const Vector3 way = Ahead();
			const float yaw = std::atan2(way.x, way.z);
			const Place at = PlaceOf({m_feet.x + std::sin(yaw) * 9.0f, m_feet.y + 0.5f, m_feet.z + std::cos(yaw) * 9.0f});
			const bool alongX = std::abs(way.x) > std::abs(way.z);
			const int sign = (alongX ? way.x : way.z) > 0.0f ? 1 : -1;
			for(int side = -6; side <= 6; ++side) for(int deep = -5; deep <= 5; ++deep) for(int y = -2; y < 9; ++y){
				const int tall = deep < -2 ? 0 : deep < 1 ? 2 : 4;
				m_voxel->SetBlock(Centre({at[0] + (alongX ? deep * sign : side), at[1] + y, at[2] + (alongX ? side : deep * sign)}), y < tall ? BlockId("stone") : 0u);
			}
			const auto top = [&](int side){ return Place{at[0] + (alongX ? 3 * sign : side), at[1] + 4, at[2] + (alongX ? side : 3 * sign)}; };
			m_voxel->SetBlock(Centre(top(check == "meet" ? -3 : 0)), BlockId(check == "flow" ? "water" : "lava"));
			m_checkAt = top(1);
		}
		if(check == "chips"){
			const Vector3 way = Ahead();
			const float yaw = std::atan2(way.x, way.z);
			const Place at = PlaceOf({m_feet.x + std::sin(yaw) * 2.6f, m_feet.y + 0.5f, m_feet.z + std::cos(yaw) * 2.6f});
			for(int z = -1; z <= 1; ++z) for(int x = -1; x <= 1; ++x) for(int y = 0; y < 3; ++y) m_voxel->SetBlock(Centre({at[0] + x, at[1] + y, at[2] + z}), BlockId(y == 2 ? "grass" : "stone"));
		}
		if(check == "fell"){
			// 太い枝の無い、まっすぐな幹を探す。
			const Place here = PlaceOf(m_feet);
			float best = 1.0e9f;
			for(int x = -24; x <= 24; ++x) for(int z = -24; z <= 24; ++z){
				const Vector3 at(m_feet.x + static_cast<float>(x), 0.0f, m_feet.z + static_cast<float>(z));
				const Place top = PlaceOf({at.x, m_voxel->SurfaceHeight(at.x, at.z) - 0.5f, at.z});
				for(int y = top[1]; y > top[1] - 24; --y) if(m_rules.Is(BlockAt({top[0], y, top[2]}), "#logs") && !m_rules.Is(BlockAt({top[0], y - 1, top[2]}), "#logs") && Solid({top[0], y - 1, top[2]}) && !m_rules.Is(BlockAt({top[0], y - 1, top[2]}), "#leaves")){
					const float score = std::abs(std::hypot(static_cast<float>(x), static_cast<float>(z)) - 14.0f) + std::abs(static_cast<float>(y - here[1])) * 3.0f;
					if(score < best){ best = score; m_checkAt = {top[0], y, top[2]}; }
				}
			}
			const Vector3 tree = Centre(m_checkAt);
			const float yaw = std::atan2(tree.x - m_feet.x, tree.z - m_feet.z), x = tree.x - std::sin(yaw) * 11.0f, z = tree.z - std::cos(yaw) * 11.0f;
			if(ThirdPersonCharacter* player = Player()) player->SetPose({Vector3(x, m_voxel->SurfaceHeight(x, z) + 0.05f, z), yaw, -0.05f, false});
		}
		m_clock.days = check == "noon" ? 0.2 : check == "evening" ? 0.47 : check == "night" ? 0.72 : check == "morning" ? 0.03 : 0.14;
		if(check == "rain" || check == "winter" || check == "storm"){ m_rain.falling = true; m_rain.amount = check == "storm" ? 0.55f : 1.0f; m_rain.wet = check == "rain" ? 1.0f : 0.0f; m_rain.left = 1000.0f; }
		// 雲を、写したい所で降る位置まで流す。storm は、見ている先の遠くで降らせる。
		if(auto* land = GetComponent<VoxelWorldComponent>(FindEntity(worldName.c_str())); land && m_rain.falling){
			const float yaw = Player() ? Player()->GetPose().yaw : 0.0f, far_ = check == "storm" ? 420.0f : 0.0f;
			land->rain = m_rain.Storm();
			float best = -1.0f;
			std::array<float, 2> chosen{};
			for(int n = 0; n < 1600; ++n){
				land->cloudDrift[0] = static_cast<float>(n % 40) * 70.0f;
				land->cloudDrift[1] = static_cast<float>(n / 40) * 70.0f;
				const auto there = m_voxel->WeatherAt(m_feet.x + std::sin(yaw) * far_, m_feet.z + std::cos(yaw) * far_), here = m_voxel->WeatherAt(m_feet.x, m_feet.z);
				const float value = !there || !here ? -1.0f : far_ > 0.0f ? there->rain - here->rain * 2.0f : there->rain;
				if(value > best){ best = value; chosen = {land->cloudDrift[0], land->cloudDrift[1]}; }
			}
			std::copy(chosen.begin(), chosen.end(), land->cloudDrift);
			m_rain.here = check == "storm" ? 0.0f : 1.0f;
		}
		// 季節: 1 年の何日目かを、真ん中の日に合わせる。
		static const std::map<std::string, double> seasons{{"spring", 0.05}, {"summer", 0.3}, {"autumn", 0.63}, {"winter", 0.86}};
		if(const auto season = seasons.find(check); season != seasons.end()) m_clock.days += std::floor((season->second + 0.9) * yearLength);
		m_skyAge = 1.0f;
		for(const auto& [name, amount] : {std::pair{"stone_pickaxe", 1}, {"iron_axe", 1}, {"wood_sword", 1}, {"cobble", 42}, {"planks", 64}, {"torch", 16}, {"bread", 5}, {"oak_log", 12}, {"water_bucket", 1}, {"iron", 9}, {"coal", 23}, {"sapling", 3}, {"wheat", 7}, {"crystal_shard", 4}, {"glass", 10}, {"wool", 3}, {"stick", 14}}) give(name, amount);
		m_life.health = 15.0f;
		m_life.hunger = 13.0f;
		m_before = m_screen->bag;
		if(check == "spill"){                              // 足元の前に、かぶさる順の違うブロックを混ぜて敷く
			static const char* const kinds[] = {"stone", "dirt", "grass", "sand", "gravel", "moss", "snow", "podzol"};
			const Place at = PlaceOf(m_feet);
			for(int x = -1; x <= 8; ++x) for(int z = -8; z <= 1; ++z) for(int y = -1; y < 5; ++y) m_voxel->SetBlock(Centre({at[0] + x, at[1] + y, at[2] + z}), y >= 0 ? 0u : BlockId(kinds[(((x + 1) / 2) * 3 + ((z + 8) / 2) * 5) % 8]));
		}
		if(check == "bag") OpenScreen(Screen::Kind::Bag, {});
		if(check == "craft") OpenScreen(Screen::Kind::Workbench, {});
		const auto fill = [&](Slots& slots){ size_t n = 0; for(const auto& [name, amount] : {std::pair{"iron", 31}, {"coal", 64}, {"coal", 12}, {"granite_bricks", 48}, {"glass", 20}, {"bread", 9}, {"wool", 17}, {"crystal_shard", 6}, {"oak_log", 40}, {"raw_gold", 5}, {"marble_tiles", 64}}) if(n < slots.size()) slots[n++] = {m_rules.Find(name), amount}; };
		const auto wear = [&](const char* name){ Slots one{{m_rules.Find(name), 1}}; for(size_t n = 0; n < m_rules.places.size(); ++n) if(m_screen->worn[n].Empty() && m_rules.places[n] == m_rules.Of(one[0].item).wear){ m_screen->worn[n] = one[0]; return; } };
		if(check != "first" && check != "hand" && check != "look") wear("iron_backpack");
		if(check == "wear"){ for(const char* name : {"diver_mask", "heart_pendant", "miner_gloves", "magnet_ring", "heal_ring", "spring_belt", "runner_boots"}) wear(name); for(const char* name : {"feather_cloak", "ember_gloves", "guard_pendant", "long_belt", "spring_boots"}) give(name, 1); OpenScreen(Screen::Kind::Bag, {}); m_hover = kWorn; }
		if(check == "table" || check == "stove"){
			const float yaw = Player() ? Player()->GetPose().yaw : 0.0f;
			Place at = PlaceOf({m_feet.x + std::sin(yaw) * 1.8f, m_feet.y + 0.6f, m_feet.z + std::cos(yaw) * 1.8f});
			for(int z = -4; z <= 4; ++z) for(int x = -4; x <= 4; ++x) for(int y = 0; y < 4; ++y) m_voxel->SetBlock(Centre({at[0] + x, at[1] + y, at[2] + z}), 0u);
			m_voxel->SetBlock(Centre(at), BlockId(check == "table" ? "workbench" : "furnace"));
			if(check == "table"){ Slots& top = m_tables[at]; top.resize(9); for(const int n : {0, 1, 2}) top[static_cast<size_t>(n)] = {m_rules.Find("iron"), 2}; for(const int n : {4, 7}) top[static_cast<size_t>(n)] = {m_rules.Find("stick"), 3}; }
			else{ Furnace& one = m_furnaces[at]; one.input = {m_rules.Find("raw_iron"), 7}; one.fuel = {m_rules.Find("coal"), 5}; one.output = {m_rules.Find("iron"), 3}; }
			OpenScreen(check == "table" ? Screen::Kind::Workbench : Screen::Kind::Furnace, at);
		}
		if(check == "pack"){ fill(*m_screen->Pack()); OpenScreen(Screen::Kind::Pack, {}); }
		if(check == "chest" || check == "look"){
			// 目の前の箱: chest は開き、look は見るだけ。
			const float yaw = Player() ? Player()->GetPose().yaw : 0.0f;
			const float aside = check == "chest" ? -1.6f : 0.0f;          // 画面に隠れない所
			Place at = PlaceOf({m_feet.x + std::sin(yaw) * 3.0f + std::cos(yaw) * aside, m_feet.y + 0.5f, m_feet.z + std::cos(yaw) * 3.0f - std::sin(yaw) * aside});
			for(int y = 0; y < (check == "chest" ? 1 : 3); ++y) m_voxel->SetBlock(Centre({at[0], at[1] + y, at[2]}), BlockId("chest"));
			for(int y = 0; y < 3; ++y){ m_chests[{at[0], at[1] + y, at[2]}].resize(kChestSize); fill(m_chests[{at[0], at[1] + y, at[2]}]); }
			if(check == "chest") OpenScreen(Screen::Kind::Chest, at);
		}
		if((check == "first" || check == "hand" || check == "chips") && Player()) Player()->SetFirstPerson(true);
		if(check == "beasts" || check == "night") for(int n = 0; n < 3; ++n) m_beasts.push_back(Born(check == "night" ? Beast::Shade : n == 1 ? Beast::Boar : Beast::Sheep, {m_feet.x + 3.0f + static_cast<float>(n) * 1.5f, m_feet.y + 1.5f, m_feet.z - 5.5f + static_cast<float>(n) * 1.8f}));
		next();
		return;
	}
	if(m_checkTime < 0.6f) return;
	const Place feet = PlaceOf(m_feet);
	switch(m_step){
	case 0: {                                              // 木を切り、作業台まで作る
		const int at = static_cast<int>(std::floor(m_voxel->SurfaceHeight(m_feet.x + 3.0f, m_feet.z))) - m_origin[1];
		m_checkAt = {feet[0] + 3, at + 20, feet[2]};       // 地形に触れない空の上に、小さな庭を作る
		for(int x = -3; x <= 3; ++x) for(int z = -3; z <= 3; ++z) for(int y = 0; y < 9; ++y) m_voxel->SetBlock(Centre({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2] + z}), y ? 0u : BlockId("grass"));
		const Place tree{m_checkAt[0], m_checkAt[1] + 1, m_checkAt[2]};
		m_voxel->SetBlock(Centre(tree), BlockId("sapling"));
		m_growing[tree] = 0.01f;
		count(m_rules.errors.empty(), "the rules have no mistakes");
		next();
		break;
	}
	case 1: {
		const Place tree{m_checkAt[0], m_checkAt[1] + 1, m_checkAt[2]};
		count(BlockAt(tree) == "oak_log", "a sapling grows into a tree");
		for(int y = 7; y >= 0; --y) if(BlockAt({tree[0], tree[1] + y, tree[2]}) == "oak_log") Dig({tree[0], tree[1] + y, tree[2]}, &Held(), true);
		int logs = 0;
		for(const Dropped& one : m_drops) if(m_rules.Of(one.stack.item).name == "oak_log") logs += one.stack.count;
		count(logs >= 4, "logs drop and pile up");
		count(!m_later.empty(), "leaves without a trunk start to fall");
		give("oak_log", 5);
		OpenScreen(Screen::Kind::Bag, {});
		const auto make = [&](const char* name){ for(const Recipe& recipe : m_rules.recipes) if(m_rules.Of(recipe.result.item).name == name && m_screen->Fill(recipe)){ m_screen->Shift(kResult); return true; } return false; };
		count(make("planks") && make("planks") && make("planks") && make("stick") && make("workbench") && have("workbench") == 1, "logs become a workbench");
		count(!make("wood_pickaxe"), "a pickaxe needs the workbench");
		CloseScreen();
		OpenScreen(Screen::Kind::Workbench, {});
		count(make("wood_pickaxe") && have("wood_pickaxe") == 1, "a pickaxe from the workbench");
		CloseScreen();
		next();
		break;
	}
	case 2: {                                              // 葉が散り終わるのを待つ
		if(m_checkTime < 4.0f) return;
		int leaves = 0;
		for(int x = -3; x <= 3; ++x) for(int z = -3; z <= 3; ++z) for(int y = 1; y < 9; ++y) leaves += BlockAt({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2] + z}) == "oak_leaves";
		count(leaves == 0, "all loose leaves are gone");
		// 砂は落ち、草は支えを失うと散る。
		const Place sand{m_checkAt[0] + 1, m_checkAt[1] + 1, m_checkAt[2]};
		for(int y = 0; y < 3; ++y) m_voxel->SetBlock(Centre({sand[0], sand[1] + y, sand[2]}), BlockId(y ? "sand" : "stone"));
		m_voxel->SetBlock(Centre({m_checkAt[0], m_checkAt[1] + 1, m_checkAt[2]}), BlockId("poppy"));
		Stack pick{m_rules.Find("wood_pickaxe"), 1};
		Dig({sand[0], sand[1], sand[2]}, &pick, true);
		Dig(m_checkAt, nullptr, false);
		count(pick.wear == 1, "tools wear");
		count(BlockAt({m_checkAt[0], m_checkAt[1] + 1, m_checkAt[2]}).empty(), "a flower needs soil");
		// まとめて掘る。
		for(int x = -3; x <= -1; ++x) for(int z = -3; z <= 0; ++z) m_voxel->SetBlock(Centre({m_checkAt[0] + x, m_checkAt[1] + 1, m_checkAt[2] + z}), BlockId("coal_ore"));
		Held() = {m_rules.Find("iron_pickaxe"), 1};
		for(const Around& one : Vein({m_checkAt[0] - 2, m_checkAt[1] + 1, m_checkAt[2] - 1}, veinLimit, [&](const Place& at){ return BlockAt(at) == "coal_ore"; })) m_later.push_back({one.at, 0.05f * static_cast<float>(one.step), "coal_ore", 0});
		next();
		break;
	}
	case 3: {
		if(m_checkTime < 1.5f) return;
		count(BlockAt({m_checkAt[0] + 1, m_checkAt[1] + 1, m_checkAt[2]}) == "sand" && BlockAt({m_checkAt[0] + 1, m_checkAt[1] + 2, m_checkAt[2]}) == "sand" && BlockAt({m_checkAt[0] + 1, m_checkAt[1] + 3, m_checkAt[2]}).empty(), "sand falls");
		count(BlockAt({m_checkAt[0] - 3, m_checkAt[1] + 1, m_checkAt[2] - 3}).empty() && Held().wear == 12, "a vein is dug one after another");
		// かまど。
		const Place at{m_checkAt[0] + 2, m_checkAt[1] + 1, m_checkAt[2] + 2};
		m_voxel->SetBlock(Centre(at), BlockId("furnace"));
		Furnace& furnace = m_furnaces[at];
		furnace.input = {m_rules.Find("raw_iron"), 2};
		furnace.fuel = {m_rules.Find("coal"), 1};
		furnace.progress = furnace.Seconds(m_rules) - 0.3f;
		// 松明の明かり。
		const Place torch{m_checkAt[0] - 2, m_checkAt[1] + 1, m_checkAt[2] + 2};
		m_voxel->SetBlock(Centre(torch), BlockId("torch"));
		count(LightAt({torch[0] + 2, torch[1], torch[2]}) > 5, "a torch lights the floor");
		next();
		break;
	}
	case 4: {
		const Place at{m_checkAt[0] + 2, m_checkAt[1] + 1, m_checkAt[2] + 2};
		count(m_furnaces[at].output.count == 1 && BlockAt(at) == "furnace_lit", "the furnace burns");
		Dig(at, &Held(), true);
		count(!m_furnaces.contains(at), "a broken furnace gives its contents back");
		// 保存して読み直す。
		m_screen->bag[20] = {m_rules.Find("bread"), 3};
		m_life.hunger = 11.0f;
		m_screen->worn[static_cast<size_t>(std::find(m_rules.places.begin(), m_rules.places.end(), "back") - m_rules.places.begin())] = {m_rules.Find("backpack"), 1};
		m_tables[feet].resize(9);
		m_tables[feet][4] = {m_rules.Find("stick"), 2};
		(*m_screen->Pack())[4] = {m_rules.Find("coal"), 21};
		const Slots before = m_screen->bag;
		const YAML::Node worn = YAML::Load(YAML::Dump(State()));
		const Vector3 home = m_home;
		Begin(worn, true, home);
		count(m_screen->Pack() && Count(*m_screen->Pack(), m_rules.Find("coal")) == 21, "the backpack comes back with its contents");
		count(m_tables.contains(feet) && m_tables[feet][4].count == 2, "things on a workbench stay there");
		m_tables.clear();
		count(m_screen->bag == before && std::abs(m_life.hunger - 11.0f) < 0.01f, "the bag comes back");
		m_life.Eat(m_rules.Of(m_rules.Find("bread")));
		count(m_life.hunger == 16.0f, "bread fills");
		// 死ぬと荷物が残り、触れると元のマスへ戻る。
		m_life.health = 1.0f;
		m_life.sinceHurt = 10.0f;
		m_life.Hurt(5.0f);
		Die();
		count(m_graves.size() == 1 && have("bread") == 0 && !m_screen->Pack(), "a pack stays where you fall");
		next();
		break;
	}
	case 5:
		if(m_checkTime < 4.0f) return;
		count(!m_life.Dead() && m_graves.empty() && m_screen->bag[20].count == 3 && m_screen->Pack() && Count(*m_screen->Pack(), m_rules.Find("coal")) == 21, "touching the pack brings everything back");
		m_beasts.push_back(Born(Beast::Boar, {m_feet.x + 2.0f, m_feet.y + 0.5f, m_feet.z}));
		for(int n = 0; n < 12 && !m_beasts.empty(); ++n){ m_beasts.back().hurt = 0.0f; Strike(m_beasts.size() - 1, 4.0f); }
		count(m_beasts.empty(), "animals can be hunted");
		m_clock.days = 1.7;
		m_beasts.clear();
		Sleep(feet);
		count(!m_clock.Night(), "sleeping skips the night");
		// 育った木を、根元で切って倒す。
		m_checkAt = {feet[0] + 3, m_checkAt[1], feet[2]};
		for(int x = -14; x <= 14; ++x) for(int z = -14; z <= 14; ++z) for(int y = 0; y < 12; ++y) m_voxel->SetBlock(Centre({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2] + z}), y ? 0u : BlockId("stone"));
		m_drops.clear();
		for(int n = 0; n < 20 && !GrowTree({m_checkAt[0], m_checkAt[1] + 1, m_checkAt[2]}); ++n){}
		next();
		break;
	case 6: {
		if(m_checkTime < 1.0f) return;
		const Place trunk{m_checkAt[0], m_checkAt[1] + 1, m_checkAt[2]};
		count(Dig(trunk, nullptr, true) && BlockAt({trunk[0], trunk[1] + 1, trunk[2]}).empty(), "a felled tree leaves the world");
		const auto bodies = m_voxel->Bodies();
		count(bodies.size() == 1 && bodies[0].blocks >= 3 && bodies[0].leaves > 20 && std::abs(bodies[0].mass - 600.0f * static_cast<float>(bodies[0].blocks) - 20.0f * static_cast<float>(bodies[0].leaves)) < 5.0f, "the tree becomes one body with the mass of its blocks");
		if(!bodies.empty()){ m_checkBody = bodies[0].body; m_checkHeight = bodies[0].position.y; }
		next();
		break;
	}
	case 7: {                                              // 倒れて、床の上に横たわる
		const auto bodies = m_voxel->Bodies();
		if(!bodies.empty() && !bodies[0].asleep && m_checkTime < 20.0f) return;
		if(!bodies.empty() && !bodies[0].asleep) Say("check: the tree still moves: held " + std::to_string(bodies[0].held) + " height " + std::to_string(bodies[0].position.y - m_checkHeight) + " speed " + std::to_string(std::hypot(bodies[0].velocity.x, bodies[0].velocity.y, bodies[0].velocity.z)));
		const float floor_ = Centre(m_checkAt).y + 0.5f;
		count(bodies.size() == 1 && bodies[0].asleep && !bodies[0].held && bodies[0].position.y < m_checkHeight - 1.5f && bodies[0].position.y > floor_, "the tree falls over and lies on the ground");
		if(bodies.empty()){ next(); break; }
		// 保存して読み直しても、同じ所にある。
		const std::string saved = m_voxel->Save();
		count(m_voxel->Load(saved) && m_voxel->Bodies().size() == 1 && std::abs(m_voxel->Bodies()[0].position.y - bodies[0].position.y) < 0.01f && m_voxel->Bodies()[0].blocks == bodies[0].blocks, "a lying tree is saved");
		next();
		break;
	}
	case 8: {
		if(m_checkTime < 2.0f) return;
		const auto bodies = m_voxel->Bodies();
		if(bodies.empty()){ next(); break; }
		// 真上から視線を下ろして、幹を掘る。
		const auto hit = m_voxel->RaycastBody({bodies[0].position.x, bodies[0].position.y + 6.0f, bodies[0].position.z}, {0.0f, -1.0f, 0.0f}, 12.0f);
		count(static_cast<bool>(hit), "a lying tree can be aimed at");
		const ScriptVoxelTouch touch = m_voxel->TouchBody(bodies[0].position, 1.5f);
		ScriptVoxelBodyHit log;
		log.body = touch.body; log.id = touch.id; log.centre = touch.centre;
		std::copy(std::begin(touch.cell), std::end(touch.cell), log.cell);
		m_drops.clear();
		count(touch && DigBody(log, nullptr) && !m_drops.empty(), "a log is dug out of a lying tree");
		uint32_t left = 0;
		for(const auto& one : m_voxel->Bodies()) left += one.blocks;
		count(left == bodies[0].blocks - 1, "the rest stays in one or two bodies");
		const ScriptVoxelTouch more = m_voxel->TouchBody(touch.centre, 1.6f);
		log.body = more.body; log.id = more.id; log.centre = more.centre;
		std::copy(std::begin(more.cell), std::end(more.cell), log.cell);
		if(more) ChopBody(log);
		count(more && m_voxel->Bodies().size() < 2, "a trunk is chopped up at once");
		// 丸太は置いた面から伸びる向き。切ると、隣に年輪が出る。
		{
			const uint32_t wood = BlockId("oak_log");
			const Vector3 at{m_feet.x, m_feet.y + 14.0f, m_feet.z}, beside{at.x + 1.0f, at.y, at.z};
			ScriptVoxelCell cell{at, wood, voxel::MakeLog({0, false, false}), 0}, other = cell;
			other.position = beside;
			m_voxel->SetCell(cell);
			m_voxel->SetCell(other);
			m_voxel->SetBlock(at, 0u);
			const auto left = m_voxel->GetCell(beside);
			count(left && left->id == wood && left->form == voxel::MakeLog({0, true, false}), "cut wood shows its rings");
			m_voxel->SetBlock(beside, 0u);
		}
		next();
		break;
	}
	case 9: {                                              // 溶岩を流し、水と氷に触れさせる
		m_checkAt = {feet[0], feet[1] + 24, feet[2]};
		for(int x = -7; x <= 7; ++x) for(int z = -2; z <= 2; ++z) for(int y = 0; y < 4; ++y) m_voxel->SetBlock(Centre({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2] + z}), y == 0 || std::abs(x) == 7 || std::abs(z) == 2 ? BlockId("stone") : 0u);
		const auto put = [&](int x, int y, const char* name){ m_voxel->SetBlock(Centre({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2]}), BlockId(name)); };
		put(-6, 1, "lava");
		put(3, 1, "stone");                                // 仕切り。右の部屋には溶岩と氷
		for(const int z : {-1, 1}) m_voxel->SetBlock(Centre({m_checkAt[0] + 3, m_checkAt[1] + 1, m_checkAt[2] + z}), BlockId("stone"));
		put(6, 1, "lava");
		put(6, 2, "ice");
		m_wentHot = false;
		next();
		break;
	}
	case 10: {
		const auto at = [&](int x, int y){ return BlockAt({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2]}); };
		if(!m_wentHot){
			if(at(-3, 1) != "lava" && m_checkTime < 60.0f) return;
			count(at(-3, 1) == "lava" && at(-2, 1).empty(), "lava spreads three cells");
			count(at(6, 1) == "obsidian" && at(6, 2) == "water", "ice melts on lava, and the lava hardens");
			m_voxel->SetBlock(Centre({m_checkAt[0] + 1, m_checkAt[1] + 1, m_checkAt[2]}), BlockId("water"));
			m_wentHot = true;
			m_checkTime = 0.0f;
			return;
		}
		if(at(-3, 1) != "cobble" && m_checkTime < 40.0f) return;
		count(at(-3, 1) == "cobble" && at(-6, 1) == "lava", "water turns flowing lava into cobblestone");
		m_voxel->SetBlock(Centre({m_checkAt[0] - 6, m_checkAt[1] + 1, m_checkAt[2]}), 0u);
		for(int x = -7; x <= 7; ++x) for(int z = -2; z <= 2; ++z) for(int y = 3; y >= 0; --y) m_voxel->SetBlock(Centre({m_checkAt[0] + x, m_checkAt[1] + y, m_checkAt[2] + z}), 0u);
		next();
		break;
	}
	case 11:
		Say("check: survival " + std::to_string(m_right) + " right " + std::to_string(m_wrong) + " wrong");
		next();
		break;
	default: break;
	}
}
