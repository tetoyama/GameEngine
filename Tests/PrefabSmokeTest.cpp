// =======================================================================
//
// PrefabSmokeTest.cpp
//
// ISSUE-056: Prefab の Override / Apply / 入れ子 / Variant / ソース変更の伝搬。
// Engine Service を使わず、PrefabDocument (YAML 文書モデル) をファイル経由で検証する。
//   1. 入れ子 (Car が Wheel を含む) と Variant (SportsCar は Car の Variant) の保存・読込と展開
//   2. Scene のインスタンス (Source + Override + PrefabMember) の保存・読込 (Flatten)
//   3. インスタンスの変更 → Diff → 保存 → 読込で同じ状態に戻る
//   4. ソース (Wheel) の変更がインスタンスへ伝搬し、Override は保たれる
//   5. Apply: Override を Variant / 入れ子 Entry / 普通の Entry へ書き込む
//   6. 旧形式 (ISSUE-056 以前) の Prefab / Scene も読める (Relink)
//   7. 循環参照・ソース欠落でも落ちず、Override を失わない
//
// =======================================================================
#include "Engine/Scene/Prefab/PrefabDocument.cpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool condition, const char* what){
	if(!condition){
		std::fprintf(stderr, "FAIL: %s\n", what);
		++failures;
	}
}

std::filesystem::path g_root;

void WriteText(const std::string& logical, const std::string& text){
	const std::filesystem::path path = g_root / logical;
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	file << text;
}

void WriteNode(const std::string& logical, const YAML::Node& node){
	YAML::Emitter out;
	out << node;
	WriteText(logical, out.c_str());
}

YAML::Node ReadNode(const std::string& logical){
	return YAML::LoadFile((g_root / logical).string());
}

// エディタの Loader と同じく、パスから文書を読む (ここではファイルを毎回読む)。
prefab::DocumentLoader FileLoader(){
	return [](const std::string& path) -> std::optional<YAML::Node> {
		std::string relative = path;
		for(char& c : relative) if(c == '\\') c = '/';
		const std::filesystem::path file = g_root / relative;
		if(!std::filesystem::exists(file)) return std::nullopt;
		try { return YAML::LoadFile(file.string()); } catch(...) { return std::nullopt; }
	};
}

const char* kWheel =
	"FormatVersion: 2\n"
	"Entities:\n"
	"  - LocalID: 0\n"
	"    Components:\n"
	"      - Component: NameComponent\n"
	"        Name: Wheel\n"
	"      - Component: TransformComponent\n"
	"        Position: {x: 0, y: 0, z: 0}\n"
	"        Scale: {x: 1, y: 1, z: 1}\n"
	"        Parent: 0\n"
	"      - Component: ModelRendererComponent\n"
	"        FilePath: Asset/Model/wheel.obj\n"
	"  - LocalID: 1\n"
	"    PrefabParent: 0\n"
	"    Components:\n"
	"      - Component: NameComponent\n"
	"        Name: Hub\n"
	"      - Component: TransformComponent\n"
	"        Position: {x: 0, y: 1, z: 0}\n"
	"        Parent: 0\n"
	"      - Component: LightComponent\n"
	"        Intensity: 1\n";

// Car: ルート + 入れ子の Wheel (LocalID 1、名前と位置を Override) + Wheel の Hub の下に Bolt。
const char* kCar =
	"FormatVersion: 2\n"
	"Entities:\n"
	"  - LocalID: 0\n"
	"    Components:\n"
	"      - Component: NameComponent\n"
	"        Name: Car\n"
	"      - Component: TransformComponent\n"
	"        Position: {x: 0, y: 0, z: 0}\n"
	"        Parent: 0\n"
	"  - LocalID: 1\n"
	"    PrefabParent: 0\n"
	"    PrefabInstance:\n"
	"      Source: Asset/Prefab/Wheel.prefab\n"
	"      Modifications:\n"
	"        - {Target: 0, Component: NameComponent, Property: Name, Value: FrontWheel}\n"
	"        - {Target: 0, Component: TransformComponent, Property: Position, Value: {x: 1, y: 0, z: 0}}\n"
	"  - LocalID: 2\n"
	"    PrefabParent: 1/1\n"
	"    Components:\n"
	"      - Component: NameComponent\n"
	"        Name: Bolt\n"
	"      - Component: TransformComponent\n"
	"        Position: {x: 0, y: 0, z: 0}\n"
	"        Parent: 0\n";

// SportsCar: Car の Variant。Hub の明るさを Override し、ルートに Audio を追加。
const char* kSportsCar =
	"FormatVersion: 2\n"
	"Entities:\n"
	"  - LocalID: 0\n"
	"    PrefabInstance:\n"
	"      Source: Asset\\Prefab\\Car.prefab\n"
	"      Modifications:\n"
	"        - {Target: 1/1, Component: LightComponent, Property: Intensity, Value: 5}\n"
	"      AddedComponents:\n"
	"        - Target: 0\n"
	"          Data: {Component: AudioComponent, Volume: 0.5}\n";

std::string Name(const prefab::ExpandedEntity* entity){
	if(!entity) return "<null>";
	const YAML::Node* name = entity->FindComponent("NameComponent");
	return name ? (*name)["Name"].as<std::string>() : std::string("<no name>");
}

float Float(const prefab::ExpandedEntity* entity, const char* component, const char* key, const char* sub = nullptr){
	if(!entity) return -9999.0f;
	const YAML::Node* node = entity->FindComponent(component);
	if(!node) return -9999.0f;
	const YAML::Node value = (*node)[key];
	if(!value) return -9999.0f;
	return sub ? value[sub].as<float>() : value.as<float>();
}

// Flatten 後の Scene 文書から、エディタの PrefabSystem::CaptureInstance と同じ形の「今の状態」を作る。
prefab::Expanded Capture(const YAML::Node& scene, uint32_t rootNumber, const std::string& rootId){
	std::map<uint32_t, YAML::Node> byNumber;
	for(const YAML::Node& entry : scene["Entities"]) byNumber[entry["Entity"].as<uint32_t>()] = entry;
	auto componentsOf = [](const YAML::Node& entry, std::string* link, uint32_t* parent){
		std::vector<YAML::Node> list;
		for(const YAML::Node& component : entry["Components"]){
			const std::string type = component["Component"].as<std::string>();
			if(type == prefab::kLinkComponent){ if(link) *link = component["Id"].as<std::string>(); continue; }
			if(type == prefab::kInstanceComponent) continue;
			if(type == "TransformComponent" && parent) *parent = component["Parent"].as<uint32_t>();
			list.push_back(YAML::Clone(component));
		}
		return list;
	};
	prefab::Expanded current;
	current.rootId = rootId;
	std::map<uint32_t, std::string> idOf{ { rootNumber, rootId } };
	// 親が先に来るとは限らないので、親が決まるまで繰り返す。
	std::vector<std::pair<uint32_t, uint32_t>> pending;
	for(const auto& [number, entry] : byNumber){
		std::string link;
		uint32_t parent = 0;
		auto list = componentsOf(entry, &link, &parent);
		if(number == rootNumber){
			current.entities.insert(current.entities.begin(), { rootId, "", list });
		} else if(!link.empty()){
			idOf[number] = link;
			current.entities.push_back({ link, "", list });
			pending.emplace_back(number, parent);
		}
	}
	for(const auto& [number, parent] : pending){
		if(auto* entity = current.Find(idOf[number])) entity->parent = idOf.count(parent) ? idOf[parent] : rootId;
	}
	return current;
}

uint32_t ParentOf(const YAML::Node& scene, uint32_t number){
	for(const YAML::Node& entry : scene["Entities"]){
		if(entry["Entity"].as<uint32_t>() != number) continue;
		for(const YAML::Node& component : entry["Components"]){
			if(component["Component"].as<std::string>() == "TransformComponent") return component["Parent"].as<uint32_t>();
		}
	}
	return 0xFFFFFFFFu;
}

YAML::Node EntryOf(const YAML::Node& scene, uint32_t number){
	for(const YAML::Node& entry : scene["Entities"]){
		if(entry["Entity"].as<uint32_t>() == number) return entry;
	}
	return YAML::Node();
}

uint32_t NumberByName(const YAML::Node& scene, const std::string& name){
	for(const YAML::Node& entry : scene["Entities"]){
		for(const YAML::Node& component : entry["Components"]){
			if(component["Component"].as<std::string>() == "NameComponent" && component["Name"].as<std::string>() == name){
				return entry["Entity"].as<uint32_t>();
			}
		}
	}
	return 0;
}

std::string LinkOf(const YAML::Node& entry){
	for(const YAML::Node& component : entry["Components"]){
		if(component["Component"].as<std::string>() == prefab::kLinkComponent) return component["Id"].as<std::string>();
	}
	return {};
}

void TestNestingAndVariant(){
	const auto loader = FileLoader();
	std::string error;
	auto car = prefab::ExpandPrefab("Asset/Prefab/Car.prefab", loader, &error);
	Check(car.has_value(), "Car expands");
	if(!car) return;
	Check(car->rootId == "0", "Car root id");
	Check(car->entities.size() == 4, "Car has root, wheel, hub, bolt");
	Check(Name(car->Find("1")) == "FrontWheel", "nested wheel root is the entry id with its name override");
	Check(Float(car->Find("1"), "TransformComponent", "Position", "x") == 1.0f, "nested position override");
	Check(car->Find("1") && car->Find("1")->parent == "0", "nested root parent is the entry parent");
	Check(car->Find("1/1") && car->Find("1/1")->parent == "1", "nested child id and parent");
	Check(Name(car->Find("1/1")) == "Hub", "nested child keeps its source name");
	Check(car->Find("2") && car->Find("2")->parent == "1/1", "entity under a nested member");
	Check(car->Find("1") && car->Find("1")->FindComponent("ModelRendererComponent"), "nested components copied");
	Check(car->DependsOn("asset/prefab/wheel.prefab"), "Car depends on Wheel");

	auto sports = prefab::ExpandPrefab("Asset/Prefab/SportsCar.prefab", loader, &error);
	Check(sports.has_value(), "variant expands");
	if(!sports) return;
	Check(sports->rootId == "0", "variant root id");
	Check(sports->entities.size() == 4, "variant has the base entities");
	Check(Name(sports->Find("0")) == "Car", "variant root is the base root");
	Check(Name(sports->Find("0/1")) == "FrontWheel", "variant keeps the base nested override");
	Check(Float(sports->Find("0/1/1"), "LightComponent", "Intensity") == 5.0f, "variant override on a nested member");
	Check(Float(car->Find("1/1"), "LightComponent", "Intensity") == 1.0f, "base is unchanged by the variant");
	Check(sports->Find("0") && sports->Find("0")->FindComponent("AudioComponent"), "variant added component");
	Check(sports->DependsOn("asset/prefab/car.prefab") && sports->DependsOn("asset/prefab/wheel.prefab"), "variant dependencies are transitive");
	Check(sports->warnings.empty(), "variant expands without warnings");
}

// Scene: SportsCar のインスタンス (Entity 10) + 子 0/1 の Entity 番号 (11) + 子 0/1 の下に追加した普通の Entity (20)。
void WriteSceneWithInstance(){
	YAML::Node scene;
	scene["FormatVersion"] = 2;
	YAML::Node entities(YAML::NodeType::Sequence);

	YAML::Node instance;
	instance["Entity"] = 10;
	YAML::Node block;
	block["Source"] = "Asset/Prefab/SportsCar.prefab";
	block["Parent"] = 0;
	prefab::Overrides overrides;
	overrides.modifications.push_back({ "0", "TransformComponent", "Position", YAML::Load("{x: 5, y: 0, z: -2}") });
	overrides.modifications.push_back({ "0/2", "NameComponent", "Name", YAML::Node("Bolt2") });
	overrides.removedComponents.push_back({ "0/1", "ModelRendererComponent" });
	prefab::WriteOverrides(overrides, block);
	instance[prefab::kInstanceKey] = block;
	entities.push_back(instance);

	YAML::Node member;
	member["Entity"] = 11;
	member[prefab::kMemberKey]["Instance"] = 10;
	member[prefab::kMemberKey]["Id"] = "0/1";
	entities.push_back(member);

	YAML::Node added = YAML::Load(
		"Entity: 20\n"
		"Components:\n"
		"  - Component: NameComponent\n"
		"    Name: Sticker\n"
		"  - Component: TransformComponent\n"
		"    Position: {x: 0, y: 0, z: 0}\n"
		"    Parent: 11\n");
	entities.push_back(added);
	scene["Entities"] = entities;
	WriteNode("Asset/Scene/Garage.scene", scene);
}

void TestSceneInstanceSaveLoad(){
	WriteSceneWithInstance();
	YAML::Node scene = ReadNode("Asset/Scene/Garage.scene");
	Check(prefab::HasPrefabInstances(scene), "saved scene has a prefab instance");
	const prefab::FlattenStats stats = prefab::FlattenSceneDocument(scene, FileLoader());
	Check(stats.instances == 1 && stats.unresolved == 0, "instance flattened");
	Check(stats.entities == 4, "instance produced 4 entities");
	Check(!prefab::HasPrefabInstances(scene), "flattened scene has no instance entries");
	Check(scene["Entities"].size() == 5, "4 instance entities + 1 added entity");

	const YAML::Node root = EntryOf(scene, 10);
	Check(root && root["Components"].size() == 4, "root has name, transform, audio, PrefabComponent");
	bool rootHasPrefab = false;
	for(const YAML::Node& component : root["Components"]){
		if(component["Component"].as<std::string>() == prefab::kInstanceComponent){
			rootHasPrefab = component["FilePath"].as<std::string>() == "Asset/Prefab/SportsCar.prefab";
		}
		if(component["Component"].as<std::string>() == "TransformComponent"){
			Check(component["Position"]["x"].as<float>() == 5.0f, "root position override");
			Check(component["Parent"].as<uint32_t>() == 0, "root parent from the instance block");
		}
	}
	Check(rootHasPrefab, "root carries PrefabComponent with the source path");

	const YAML::Node wheel = EntryOf(scene, 11);
	Check(wheel && LinkOf(wheel) == "0/1", "member keeps its entity number and link id");
	Check(ParentOf(scene, 11) == 10, "member parent remapped to the instance root number");
	bool wheelHasModel = false;
	for(const YAML::Node& component : wheel["Components"]){
		if(component["Component"].as<std::string>() == "ModelRendererComponent") wheelHasModel = true;
	}
	Check(!wheelHasModel, "removed component override applied");
	Check(ParentOf(scene, 20) == 11, "added entity stays under the member");
	const uint32_t bolt = NumberByName(scene, "Bolt2");
	Check(bolt != 0, "name override on a nested-prefab child entity");
	const uint32_t hub = NumberByName(scene, "Hub");
	Check(hub != 0 && hub != 10 && hub != 11 && hub != 20, "new member gets an unused entity number");
	Check(ParentOf(scene, bolt) == hub, "bolt is under the hub");
	Check(ParentOf(scene, hub) == 11, "hub is under the wheel");
}

void TestDiffRoundTrip(){
	const auto loader = FileLoader();
	YAML::Node scene = ReadNode("Asset/Scene/Garage.scene");
	prefab::FlattenSceneDocument(scene, loader);
	auto baseline = prefab::ExpandPrefab("Asset/Prefab/SportsCar.prefab", loader);
	Check(baseline.has_value(), "baseline expands");
	if(!baseline) return;

	// 読み込んだままの状態の差分 = 保存した Override。
	prefab::Expanded current = Capture(scene, 10, baseline->rootId);
	prefab::Overrides overrides = prefab::Diff(*baseline, current);
	Check(overrides.modifications.size() == 2, "diff finds the two saved modifications");
	Check(overrides.removedComponents.size() == 1, "diff finds the removed component");
	Check(overrides.addedComponents.empty() && overrides.removedEntities.empty(), "diff has no other overrides");

	// エディタで編集: Hub の位置を変え、Hub の Light を削除し、Bolt を削除、Wheel に Collider を追加。
	if(auto* hub = current.Find("0/1/1")){
		(*hub->FindComponent("TransformComponent"))["Position"]["y"] = 7.5f;
		std::erase_if(hub->components, [](const YAML::Node& c){ return c["Component"].as<std::string>() == "LightComponent"; });
	}
	std::erase_if(current.entities, [](const prefab::ExpandedEntity& e){ return e.id == "0/2"; });
	if(auto* wheel = current.Find("0/1")){
		wheel->components.push_back(YAML::Load("{Component: ColliderComponent, isDynamic: false}"));
		// Parent は Diff の対象外。
		(*wheel->FindComponent("TransformComponent"))["Parent"] = 999;
	}
	overrides = prefab::Diff(*baseline, current);
	Check(overrides.Count() == 6, "edited instance has 6 overrides");
	Check(overrides.ForTarget("0/1/1").modifications.size() == 1, "hub position is a modification");
	Check(overrides.ForTarget("0/1/1").removedComponents.size() == 1, "hub light removal");
	Check(overrides.removedEntities.size() == 1 && overrides.removedEntities[0] == "0/2", "bolt removal");
	Check(overrides.ForTarget("0/1").addedComponents.size() == 1, "wheel collider addition");

	// 保存 → 読込で同じ状態になる。
	YAML::Node saved;
	saved["FormatVersion"] = 2;
	YAML::Node entities(YAML::NodeType::Sequence);
	YAML::Node instance;
	instance["Entity"] = 10;
	YAML::Node block;
	block["Source"] = "Asset/Prefab/SportsCar.prefab";
	block["Parent"] = 0;
	prefab::WriteOverrides(overrides, block);
	instance[prefab::kInstanceKey] = block;
	entities.push_back(instance);
	saved["Entities"] = entities;
	WriteNode("Asset/Scene/Garage2.scene", saved);

	YAML::Node reloaded = ReadNode("Asset/Scene/Garage2.scene");
	prefab::FlattenSceneDocument(reloaded, loader);
	prefab::Expanded again = Capture(reloaded, 10, baseline->rootId);
	const prefab::Overrides second = prefab::Diff(*baseline, again);
	Check(second.Count() == overrides.Count(), "overrides survive save/load");
	Check(again.Find("0/2") == nullptr, "removed entity stays removed after load");
	Check(again.Find("0/1/1") && Float(again.Find("0/1/1"), "TransformComponent", "Position", "y") == 7.5f, "modified value after load");
	Check(again.Find("0/1/1") && !again.Find("0/1/1")->FindComponent("LightComponent"), "removed component after load");
	Check(again.Find("0/1") && again.Find("0/1")->FindComponent("ColliderComponent"), "added component after load");

	// Revert All 相当: Override 無しで展開すればソースと同じ (差分ゼロ)。
	prefab::Expanded reverted = *baseline;
	Check(prefab::Diff(*baseline, reverted).Empty(), "no overrides after revert");
}

void TestPropagation(){
	const auto loader = FileLoader();
	// ソースの Wheel を変更: Hub の位置 (未 Override) を変え、新しい子 Cap を足す。ルートの名前も変える (Car 側で Override 済み)。
	YAML::Node wheel = ReadNode("Asset/Prefab/Wheel.prefab");
	wheel["Entities"][1]["Components"][1]["Position"]["y"] = 3;
	wheel["Entities"][0]["Components"][0]["Name"] = "WheelV2";
	wheel["Entities"].push_back(YAML::Load(
		"LocalID: 2\n"
		"PrefabParent: 0\n"
		"Components:\n"
		"  - Component: NameComponent\n"
		"    Name: Cap\n"
		"  - Component: TransformComponent\n"
		"    Position: {x: 0, y: 0, z: 0}\n"
		"    Parent: 0\n"));
	WriteNode("Asset/Prefab/Wheel.prefab", wheel);

	YAML::Node scene = ReadNode("Asset/Scene/Garage.scene");
	prefab::FlattenSceneDocument(scene, loader);
	const uint32_t hub = NumberByName(scene, "Hub");
	float hubY = -1.0f;
	float intensity = -1.0f;
	for(const YAML::Node& component : EntryOf(scene, hub)["Components"]){
		const std::string type = component["Component"].as<std::string>();
		if(type == "TransformComponent") hubY = component["Position"]["y"].as<float>();
		if(type == "LightComponent") intensity = component["Intensity"].as<float>();
	}
	Check(hubY == 3.0f, "source change propagates through nesting and variant");
	Check(intensity == 5.0f, "variant override wins over the source");
	Check(NumberByName(scene, "FrontWheel") == 11, "nested name override kept after the source change");
	Check(NumberByName(scene, "WheelV2") == 0, "overridden source value does not leak");
	const uint32_t cap = NumberByName(scene, "Cap");
	Check(cap != 0 && ParentOf(scene, cap) == 11, "new source entity appears in the instance");
	Check(LinkOf(EntryOf(scene, cap)) == "0/1/2", "new source entity id");
	Check(NumberByName(scene, "Bolt2") != 0 && ParentOf(scene, 20) == 11, "instance overrides and added entities survive");
}

void TestApply(){
	const auto loader = FileLoader();
	// SportsCar のインスタンスの Override を SportsCar (Variant) へ Apply → Variant の Entry に入り、Car は変わらない。
	YAML::Node variant = YAML::Clone(ReadNode("Asset/Prefab/SportsCar.prefab"));
	prefab::Overrides overrides;
	overrides.modifications.push_back({ "0/1/1", "TransformComponent", "Position", YAML::Load("{x: 0, y: 9, z: 0}") });
	overrides.modifications.push_back({ "0", "AudioComponent", "Volume", YAML::Node(0.25) });
	overrides.removedEntities.push_back("0/2");
	const prefab::ApplyResult result = prefab::ApplyOverridesToDocument(variant, overrides, loader);
	Check(result.applied == 3 && result.skipped == 0, "apply to variant");
	WriteNode("Asset/Prefab/SportsCar.prefab", variant);
	auto sports = prefab::ExpandPrefab("Asset/Prefab/SportsCar.prefab", loader);
	Check(sports && Float(sports->Find("0/1/1"), "TransformComponent", "Position", "y") == 9.0f, "applied value in the variant");
	Check(sports && Float(sports->Find("0"), "AudioComponent", "Volume") == 0.25f, "apply edits the variant's added component");
	Check(sports && sports->Find("0/2") == nullptr, "applied entity removal");
	auto car = prefab::ExpandPrefab("Asset/Prefab/Car.prefab", loader);
	Check(car && Float(car->Find("1/1"), "TransformComponent", "Position", "y") == 3.0f, "base untouched by applying to the variant");
	Check(car && car->Find("2") != nullptr, "base keeps the entity removed in the variant");

	// Car のインスタンスから Car へ Apply: 普通の Entry は直接、入れ子 Entry は Override に入る。
	YAML::Node carDocument = YAML::Clone(ReadNode("Asset/Prefab/Car.prefab"));
	prefab::Overrides carOverrides;
	carOverrides.modifications.push_back({ "2", "NameComponent", "Name", YAML::Node("BigBolt") });
	carOverrides.modifications.push_back({ "1/1", "LightComponent", "Intensity", YAML::Node(2) });
	carOverrides.modifications.push_back({ "1", "TransformComponent", "Position", YAML::Load("{x: -1, y: 0, z: 0}") });
	carOverrides.addedComponents.push_back({ "0", YAML::Load("{Component: AudioListenerComponent}") });
	const prefab::ApplyResult carResult = prefab::ApplyOverridesToDocument(carDocument, carOverrides, loader);
	Check(carResult.applied == 4, "apply to the base");
	Check(carDocument["Entities"][2]["Components"][0]["Name"].as<std::string>() == "BigBolt", "plain entry edited in place");
	const prefab::Overrides nested = prefab::ReadOverrides(carDocument["Entities"][1][prefab::kInstanceKey]);
	Check(nested.modifications.size() == 3, "nested entry gets one new modification and one replaced");
	WriteNode("Asset/Prefab/Car.prefab", carDocument);
	car = prefab::ExpandPrefab("Asset/Prefab/Car.prefab", loader);
	Check(car && Float(car->Find("1"), "TransformComponent", "Position", "x") == -1.0f, "replaced nested modification");
	Check(car && Float(car->Find("1/1"), "LightComponent", "Intensity") == 2.0f, "new nested modification");
	Check(car && car->Find("0")->FindComponent("AudioListenerComponent"), "added component applied to the base");
	auto wheel = prefab::ExpandPrefab("Asset/Prefab/Wheel.prefab", loader);
	Check(wheel && Float(wheel->Find("1"), "LightComponent", "Intensity") == 1.0f, "nested source untouched");
	// Variant は Car の変更を受け取り、自分の Override (Intensity 5) を保つ。
	sports = prefab::ExpandPrefab("Asset/Prefab/SportsCar.prefab", loader);
	Check(sports && Float(sports->Find("0/1/1"), "LightComponent", "Intensity") == 5.0f, "variant override kept after base apply");
	Check(sports && sports->Find("0")->FindComponent("AudioListenerComponent"), "base apply propagates to the variant");
}

void TestLegacy(){
	const auto loader = FileLoader();
	// ISSUE-056 以前の SavePrefab: FormatVersion 無し、整数の PrefabParent、ルートに PrefabComponent。
	WriteText("Asset/Prefab/Legacy.prefab",
		"Entities:\n"
		"  - LocalID: 0\n"
		"    Components:\n"
		"      - Component: NameComponent\n"
		"        Name: Tower\n"
		"      - Component: TransformComponent\n"
		"        Position: {x: 0, y: 0, z: 0}\n"
		"        Parent: 0\n"
		"      - Component: PrefabComponent\n"
		"        FilePath: Asset/Prefab/Legacy.prefab\n"
		"  - LocalID: 1\n"
		"    PrefabParent: 0\n"
		"    Components:\n"
		"      - Component: NameComponent\n"
		"        Name: Top\n"
		"      - Component: TransformComponent\n"
		"        Position: {x: 0, y: 2, z: 0}\n"
		"        Parent: 0\n"
		"  - LocalID: 2\n"
		"    PrefabParent: 0\n"
		"    Components:\n"
		"      - Component: NameComponent\n"
		"        Name: Base\n"
		"      - Component: TransformComponent\n"
		"        Position: {x: 0, y: 0, z: 0}\n"
		"        Parent: 0\n");
	auto legacy = prefab::ExpandPrefab("Asset/Prefab/Legacy.prefab", loader);
	Check(legacy && legacy->entities.size() == 3, "legacy prefab expands");
	Check(legacy && !legacy->Find("0")->FindComponent("PrefabComponent"), "PrefabComponent stripped from the source");

	// 旧 Scene: インスタンスを全 Component で保存 (子の順序はソースと逆、Base は名前を変えていない)。
	WriteText("Asset/Scene/Legacy.scene",
		"Entities:\n"
		"  - Entity: 3\n"
		"    Components:\n"
		"      - Component: NameComponent\n"
		"        Name: Tower\n"
		"      - Component: TransformComponent\n"
		"        Position: {x: 4, y: 0, z: 0}\n"
		"        Parent: 0\n"
		"      - Component: PrefabComponent\n"
		"        FilePath: Asset/Prefab/Legacy.prefab\n"
		"  - Entity: 5\n"
		"    Components:\n"
		"      - Component: NameComponent\n"
		"        Name: Base\n"
		"      - Component: TransformComponent\n"
		"        Position: {x: 0, y: 0, z: 0}\n"
		"        Parent: 3\n"
		"  - Entity: 4\n"
		"    Components:\n"
		"      - Component: NameComponent\n"
		"        Name: Top\n"
		"      - Component: TransformComponent\n"
		"        Position: {x: 0, y: 2, z: 0}\n"
		"        Parent: 3\n");
	YAML::Node scene = ReadNode("Asset/Scene/Legacy.scene");
	Check(prefab::FlattenSceneDocument(scene, loader).instances == 0, "legacy scene has nothing to flatten");
	Check(scene["Entities"].size() == 3, "legacy scene entities kept");
	Check(prefab::RelinkLegacyInstances(scene, loader) == 2, "legacy members relinked");
	Check(LinkOf(EntryOf(scene, 4)) == "1" && LinkOf(EntryOf(scene, 5)) == "2", "relinked by name");
	Check(prefab::RelinkLegacyInstances(scene, loader) == 0, "relink is idempotent");
	const prefab::Overrides overrides = prefab::Diff(*legacy, Capture(scene, 3, legacy->rootId));
	Check(overrides.Count() == 1 && overrides.modifications[0].property == "Position", "only the root position is an override");
}

void TestCycleAndMissing(){
	const auto loader = FileLoader();
	WriteText("Asset/Prefab/A.prefab",
		"Entities:\n"
		"  - LocalID: 0\n"
		"    Components: [{Component: NameComponent, Name: A}]\n"
		"  - LocalID: 1\n"
		"    PrefabParent: 0\n"
		"    PrefabInstance: {Source: Asset/Prefab/B.prefab}\n");
	WriteText("Asset/Prefab/B.prefab",
		"Entities:\n"
		"  - LocalID: 0\n"
		"    Components: [{Component: NameComponent, Name: B}]\n"
		"  - LocalID: 1\n"
		"    PrefabParent: 0\n"
		"    PrefabInstance: {Source: Asset/Prefab/A.prefab}\n");
	auto a = prefab::ExpandPrefab("Asset/Prefab/A.prefab", loader);
	Check(a.has_value(), "cyclic prefab still expands");
	Check(a && a->entities.size() == 2, "cycle entry skipped");
	Check(a && !a->warnings.empty(), "cycle reported");

	YAML::Node scene = YAML::Load(
		"Entities:\n"
		"  - Entity: 7\n"
		"    PrefabInstance:\n"
		"      Source: Asset/Prefab/Gone.prefab\n"
		"      Parent: 2\n"
		"      Modifications: [{Target: 0, Component: NameComponent, Property: Name, Value: Kept}]\n"
		"  - Entity: 8\n"
		"    PrefabMember: {Instance: 7, Id: 1}\n");
	const prefab::FlattenStats stats = prefab::FlattenSceneDocument(scene, loader);
	Check(stats.unresolved == 1, "missing source reported");
	Check(scene["Entities"].size() == 1, "placeholder entity for a missing source");
	bool kept = false;
	for(const YAML::Node& component : scene["Entities"][0]["Components"]){
		if(component["Component"].as<std::string>() == prefab::kInstanceComponent){
			const prefab::Overrides o = prefab::ReadOverrides(component["Unresolved"]);
			kept = o.modifications.size() == 1 && component["Unresolved"]["Parent"].as<int>() == 2;
		}
	}
	Check(kept, "overrides of a missing prefab are preserved");
}

void TestValuesEqual(){
	Check(prefab::ValuesEqual(YAML::Load("[1, 2.0, -0]"), YAML::Load("[1.0, 2, 0]")), "numeric formatting ignored");
	Check(prefab::ValuesEqual(YAML::Load("0.1"), YAML::Load("0.100000001")), "float round trip tolerated");
	Check(!prefab::ValuesEqual(YAML::Load("0.1"), YAML::Load("0.2")), "different numbers");
	Check(!prefab::ValuesEqual(YAML::Load("{x: 1}"), YAML::Load("{x: 1, y: 2}")), "different maps");
	Check(prefab::ValuesEqual(YAML::Load("{x: 1, y: abc}"), YAML::Load("{y: abc, x: 1}")), "map order ignored");
	Check(prefab::IsIgnoredProperty("TransformComponent", "Parent"), "transform parent ignored");
	Check(prefab::NormalizePath(".\\Asset\\Prefab\\A.prefab") == "asset/prefab/a.prefab", "path normalization");
}

} // namespace

int main(){
	g_root = std::filesystem::temp_directory_path() / ("GameEnginePrefabSmoke-" + std::to_string(std::filesystem::file_time_type::clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(g_root);
	WriteText("Asset/Prefab/Wheel.prefab", kWheel);
	WriteText("Asset/Prefab/Car.prefab", kCar);
	WriteText("Asset/Prefab/SportsCar.prefab", kSportsCar);

	try {
		TestValuesEqual();
		TestNestingAndVariant();
		TestSceneInstanceSaveLoad();
		TestDiffRoundTrip();
		TestPropagation();
		TestApply();
		TestLegacy();
		TestCycleAndMissing();
	} catch(const std::exception& exception){
		std::fprintf(stderr, "FAIL: exception %s\n", exception.what());
		++failures;
	}

	std::error_code ec;
	std::filesystem::remove_all(g_root, ec);
	if(failures != 0){
		std::fprintf(stderr, "PrefabSmokeTest: %d failure(s)\n", failures);
		return 1;
	}
	std::printf("PrefabSmokeTest: OK\n");
	return 0;
}
