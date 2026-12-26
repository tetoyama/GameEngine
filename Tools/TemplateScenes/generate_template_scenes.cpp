// Templates/<名前>/Asset/Scene/*.scene のうち、手で書くには大きいものを書き出す。
//
//   build_template_scenes.ps1                 全部
//   build_template_scenes.ps1 -Name Shardfall そのテンプレートだけ
//   build_template_scenes.ps1 -AddMenu a.scene エディタで作ったシーンに、ポーズ・設定・操作の割り当て画面を足す (もうあれば何もしない)
//   build_template_scenes.ps1 -AddMenu a.scene エディタで作ったシーンに、ポーズ・設定・操作の割り当て画面を足す (もうあれば何もしない)
//
// シーンは生成物だがコミットする (Hub と検証は生成せずにそのまま開く)。乱数の種は固定なので、何度実行しても同じ内容になる。
//   game_scenes.cpp  Shardfall / AssemblyArena
//   test_scenes.cpp  検証用テンプレート
//   garden_scene.cpp LanternGarden
//   pixel_scene.cpp  PixelPlatformer
//   third_person_scene.cpp ThirdPerson
//   voxel_scene.cpp       VoxelWorld
//   parkour_scene.cpp     Parkour
//   multiplayer_scene.cpp Multiplayer
//   racing_scene.cpp      NightApex の 2 〜 4 番目のコース (Main.scene はエディタで編集し、変えたら作り直す)
// PrismRun / ToppleYard / MaterialGallery / StarterScene のシーンはエディタで編集する。
#include "ui_writer.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace scenes {

namespace {
struct Pass { std::string shader; double param[4]; double scale; };
const std::map<std::string, Pass> kPasses = {
	{"SSAO", {"SSAO", {0.6, 0.03, 1.6, 0}, 0.5}},
	{"AOBlur", {"Blur", {1.5, 0, 0, 0}, 0.5}},
	{"AOComposite", {"SSAOComposite", {0, 0, 0, 0}, 1}},
	{"SSR", {"SSR", {32, 0.25, 0.6, 0}, 1}},
	{"BrightPass", {"BrightPass", {0.9, 0.45, 0, 0}, 0.25}},
	{"BloomBlur", {"Blur", {2, 0, 0, 0}, 0.25}},
	{"Bloom", {"CompositeBloom", {0.2, 0, 0, 0}, 1}},
	{"Fog", {"DepthFog", {18, 110, 0.85, 1.3}, 1}},
	{"DOF", {"DepthBlur", {6, 0, 0, 0}, 1}},
};
struct Step { std::string pass; std::vector<std::string> inputs; };  // "in" = 前の段の結果
const std::map<std::string, std::vector<Step>> kGroups = {
	{"SSAO", {{"SSAO", {"in"}}, {"AOBlur", {"SSAO"}}, {"AOComposite", {"in", "AOBlur"}}}},
	{"SSR", {{"SSR", {"in"}}}},
	{"Bloom", {{"BrightPass", {"in"}}, {"BloomBlur", {"BrightPass"}}, {"Bloom", {"in", "BloomBlur"}}}},
	{"Fog", {{"Fog", {"in"}}}},
	{"DOF", {{"DOF", {"in"}}}},
};
}

std::string PostEffectGraph(const std::vector<std::string>& groups){
	if(groups.empty()) return {};
	constexpr int kScreenIn = -1, kScreenOut = -2;
	int nextPin = 3;                           // 1 = 画面入力, 2 = 画面出力
	int previous = kScreenIn, link = 0, node = 0;
	std::vector<int> outputs;
	std::string effects, links;
	auto connect = [&](int from, int to, int pin){
		links += "          - ID: " + Num(++link) + "\n            StartNode: " + Num(from) + "\n            EndNode: " + Num(to) +
			"\n            StartAttr: " + Num(from < 0 ? -1 : outputs[from]) + "\n            EndAttr: " + Num(pin) + "\n";
	};
	for(const std::string& group : groups){
		std::map<std::string, int> local;
		int last = previous;
		for(const Step& step : kGroups.at(group)){
			const Pass& pass = kPasses.at(step.pass);
			std::string pins;
			std::vector<int> inputPins;
			for(size_t i = 0; i < step.inputs.size(); ++i){
				inputPins.push_back(nextPin);
				pins += (i ? ", " : "") + Num(nextPin++);
			}
			outputs.push_back(nextPin++);
			effects += "          - Name: " + step.pass + "\n            Enabled: true\n            VS: Asset/Shader/PostEffectVS.cso\n"
				"            PS: Asset/Shader/" + pass.shader + ".cso\n            NodePos: {x: " + Num(-1600 + 260 * node) + ", y: " + Num(60 * (node % 3)) +
				"}\n            InputPins: [" + pins + "]\n            OutputPin: " + Num(outputs.back()) +
				"\n            Param: " + Xyzw({pass.param[0], pass.param[1], pass.param[2]}, pass.param[3]) +
				"\n            ResolutionScale: " + Num(pass.scale) + "\n            MipLevels: 1\n";
			for(size_t i = 0; i < step.inputs.size(); ++i){
				connect(step.inputs[i] == "in" ? previous : local.at(step.inputs[i]), node, inputPins[i]);
			}
			local[step.pass] = last = node++;
		}
		previous = last;
	}
	connect(previous, kScreenOut, 2);
	return "        nextLinkId: " + Num(link + 1) + "\n        nextPinId: " + Num(nextPin) + "\n        PostEffects:\n" + effects +
		"        PostEffectLinks:\n" + links +
		"        ScreenInput:\n          Name: \"\"\n          NodePos: {x: -1900, y: 0}\n          OutputPin: 1\n"
		"        ScreenOutput:\n          Name: \"\"\n          NodePos: {x: 900, y: 0}\n          InputPins: [2]\n";
}

} // namespace scenes

// エディタで作ったシーンの末尾に、ポーズ画面一式を足す。
static int AddMenu(const std::filesystem::path& path){
	std::ifstream input(path, std::ios::binary);
	std::string text{std::istreambuf_iterator<char>(input), {}};
	input.close();
	if(text.find("Entities:") == std::string::npos){
		std::cerr << "not a scene: " << path.string() << "\n";
		return 1;
	}
	if(text.find("Name: Pause UI") != std::string::npos){
		std::cout << path.filename().string() << ": already has a menu\n";
		return 0;
	}
	int last = 0;
	std::istringstream lines(text);
	for(std::string line; std::getline(lines, line);) if(line.starts_with("  - Entity: ")) last = (std::max)(last, std::atoi(line.c_str() + 12));
	scenes::Scene menu(last + 1);
	scenes::PauseScreens(menu, {});
	if(!text.ends_with('\n')) text += '\n';
	std::ofstream output(path, std::ios::binary);
	output << text << menu.Body();
	if(!output.flush()) return 1;
	std::cout << path.filename().string() << ": menu added\n";
	return 0;
}

int main(int argc, char** argv){
	if(argc < 2){
		std::cerr << "usage: generate_template_scenes <Templates folder> [template...]\n";
		return 2;
	}
	if(std::strcmp(argv[1], "--add-menu") == 0){
		int result = 0;
		for(int i = 2; i < argc; ++i) result |= AddMenu(argv[i]);
		return result;
	}
	const std::filesystem::path root = argv[1];
	std::vector<scenes::Output> outputs = scenes::GameScenes();
	for(scenes::Output& output : scenes::TestScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::GardenScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::PixelScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::ThirdPersonScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::VoxelScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::ParkourScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::MultiplayerScenes()) outputs.push_back(std::move(output));
	for(scenes::Output& output : scenes::RacingScenes(root)) outputs.push_back(std::move(output));
	int written = 0;
	for(const scenes::Output& output : outputs){
		const std::string name = output.path.substr(0, output.path.find('/'));
		bool wanted = argc == 2;
		for(int i = 2; i < argc; ++i) wanted = wanted || name == argv[i];
		if(!wanted) continue;
		const std::filesystem::path path = root / output.path;
		std::filesystem::create_directories(path.parent_path());
		const scenes::Scene scene = output.build ? output.build() : scenes::Scene();
		std::ofstream file(path, std::ios::binary);
		file << (output.prefab ? output.prefab() : scene.Text());
		if(!file.flush()){
			std::cerr << "cannot write " << output.path << "\n";
			return 1;
		}
		std::cout << output.path << ": " << scene.NextId() - 1 << " entities\n";
		++written;
	}
	if(written == 0){
		std::cerr << "no such template\n";
		return 2;
	}
	return 0;
}
