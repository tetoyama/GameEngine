// 再生中に処理が間に合わなくなっても、エディタが固まらないことの通しテスト。CI では動かさない (Debug の Engine が要る)。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test PlayRecoveryE2ETest
//
// 遅れを FixedUpdate の回数で取り戻すと、その分さらに遅れ、停止が 6 秒、11 秒、17 秒 … と延びて戻らなくなる。
// 物理の多い Shardfall を実時間で再生し (--play は固定 Step なので使わない)、始まった後に長く止まらないことを確かめる。
//
// smoke: libs ws2_32.lib
// smoke: memory 12288
// smoke: timeout 400
#include "McpTestClient.h"

using namespace mcp_test;

namespace {

void Run(){
	const fs::path work = fs::temp_directory_path() / "PlayRecoveryE2ETest", project = work / "project";
	fs::remove_all(work);
	fs::create_directories(work);
	fs::copy(kRepository / "Templates/Shardfall", project, fs::copy_options::recursive);

	Bridge bridge(BuildBridge(), L"--port 1 --no-cache");
	bridge.Result("initialize", {{"protocolVersion", "2025-06-18"}});
	const auto call = [&](const std::string& method, const Json& arguments = Json::object()){
		Json reply = bridge.Result("tools/call", {{"name", method}, {"arguments", arguments}});
		if(reply["isError"] == true) throw std::runtime_error(method + ": " + reply["content"][0]["text"].get<std::string>());
		return reply["structuredContent"];
	};
	const std::u8string path = project.generic_u8string();
	call("engine_launch", {{"project", std::string(path.begin(), path.end())}});
	call("scene.load", {{"path", "Asset/Scene/Autopilot.scene"}});
	call("play.start");
	for(int i = 0; i < 100 && call("play.state")["state"] != "playing"; ++i) std::this_thread::sleep_for(50ms);

	// エンジンはフレームごとに返事をするので、返事までの時間が「止まった時間」になる。
	double worst = 0.0;
	const auto start = std::chrono::steady_clock::now();
	while(std::chrono::steady_clock::now() - start < 30s){
		const auto asked = std::chrono::steady_clock::now();
		call("play.state");
		worst = (std::max)(worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - asked).count());
		std::this_thread::sleep_for(50ms);
	}
	std::printf("      longest stop during play %.2f s\n", worst);
	Check(worst < 2.0, "the editor keeps answering during heavy play");
	call("play.stop");
	call("engine_quit");
	std::error_code ignored;
	fs::remove_all(work, ignored);
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	try {
		Run();
		std::puts("PlayRecoveryE2ETest: PASS");
		return 0;
	}
	catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		return 1;
	}
}
