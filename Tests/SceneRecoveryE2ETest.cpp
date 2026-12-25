// 保存していない編集の自動保存と復元の通しテスト。CI では動かさない (Debug の Engine が要る)。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test SceneRecoveryE2ETest
//
// 編集してから Engine を強制終了し、次の起動で編集が戻ること、元のファイルが変わっていないことを確かめる。
//
// smoke: libs ws2_32.lib
// smoke: memory 12288
// smoke: timeout 600
#include "McpTestClient.h"

using namespace mcp_test;

namespace {

constexpr int kPort = 47391;

std::string Text(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(file)), {});
}

// Engine 1 回分。閉じ方 (強制終了 / 正常終了) を選べるように、Bridge を通さずに起動する。
class Engine {
public:
	explicit Engine(const fs::path& project, const std::wstring& autosave = L"1"){
		std::wstring line = L"\"" + (kRepository / "GameEngine/x64/Debug/GameEngine.exe").wstring() + L"\" --engine-root \"" + kRepository.wstring() +
			L"\" --project \"" + project.wstring() + L"\" --hidden --automation --automation-port " + std::to_wstring(kPort) + L" --autosave-seconds " + autosave;
		STARTUPINFOW startup{ sizeof(startup) };
		if(!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, kRepository.c_str(), &startup, &m_process)) throw std::runtime_error("the engine did not start");
		m_bridge = std::make_unique<Bridge>(BuildBridge(), L"--no-cache --port " + std::to_wstring(kPort));
		m_bridge->Result("initialize", {{"protocolVersion", "2025-06-18"}});
		for(int i = 0; ; ++i){
			std::this_thread::sleep_for(500ms);
			try { Call("scene.list"); break; }
			catch(const std::exception&){ if(i > 240) throw; }
		}
	}
	~Engine(){ Kill(); }

	Json Call(const std::string& method, const Json& arguments = Json::object()){
		const Json reply = m_bridge->Result("tools/call", {{"name", method}, {"arguments", arguments}});
		if(reply["isError"] == true) throw std::runtime_error(method + ": " + reply["content"][0]["text"].get<std::string>());
		return reply["structuredContent"];
	}
	Json Recovery(const std::string& action = "status"){ return Call("scene.recovery", {{"action", action}}); }
	bool WaitCopied(bool copied){
		for(int i = 0; i < 100; ++i, std::this_thread::sleep_for(100ms)) if(Recovery()["copied"] == copied) return true;
		return false;
	}
	bool Has(const std::string& name){ return !Call("entity.query", {{"name", name}})["entities"].empty(); }
	void State(const std::string& state){
		for(int i = 0; i < 200; ++i, std::this_thread::sleep_for(50ms)) if(Call("play.state")["state"] == state) return;
		throw std::runtime_error("the play state did not become " + state);
	}
	void Kill(){
		if(!m_process.hProcess) return;
		TerminateProcess(m_process.hProcess, 1);
		Close();
	}
	void Quit(){
		Call("engine_quit");
		if(WaitForSingleObject(m_process.hProcess, 30000) != WAIT_OBJECT_0) throw std::runtime_error("the engine did not exit");
		Close();
	}

private:
	void Close(){
		WaitForSingleObject(m_process.hProcess, 10000);
		CloseHandle(m_process.hThread);
		CloseHandle(m_process.hProcess);
		m_process = {};
		m_bridge.reset();
	}
	PROCESS_INFORMATION m_process{};
	std::unique_ptr<Bridge> m_bridge;
};

void Run(){
	const fs::path work = fs::temp_directory_path() / "SceneRecoveryE2ETest", project = work / "project";
	fs::remove_all(work);
	fs::create_directories(work);
	fs::copy(kRepository / "Templates/StarterScene", project, fs::copy_options::recursive);
	const fs::path scene = project / "Asset/Scene/Main.scene", recovery = project / "Library/Recovery";
	const auto copies = [&]{ return fs::exists(recovery) ? std::distance(fs::directory_iterator(recovery), fs::directory_iterator()) : 0; };
	const Json open = {{"path", "Asset/Scene/Main.scene"}};
	const std::string original = Text(scene);

	{
		Engine engine(project);
		engine.Call("scene.load", open);
		Check(engine.Recovery()["unsaved"] == false, "a freshly opened scene has no unsaved edits");
		engine.Call("entity.create", {{"name", "RecoverMe"}});
		Check(engine.Recovery()["unsaved"] == true && engine.WaitCopied(true), "an edit is copied after a pause");
		engine.Kill();
	}
	Check(Text(scene) == original, "the scene file is untouched by the copy");
	{
		Engine engine(project);
		const Json status = engine.Recovery();
		Check(status["found"].size() == 1 && !status["time"].get<std::string>().empty(), "the next start finds the edits");
		engine.Kill();                                    // 答える前にまた落ちても、失わない
	}
	{
		Engine engine(project);
		Check(engine.Recovery("restore")["found"].empty() && engine.Has("RecoverMe"), "the edits come back");
		Check(engine.Recovery()["unsaved"] == true && Text(scene) == original, "restored edits are unsaved and the file is unchanged");
		engine.Call("scene.save");
		Check(Text(scene).find("RecoverMe") != std::string::npos, "saving writes to the original file");
		Check(engine.WaitCopied(false) && copies() == 0, "saving removes the copy");

		// 取り消しの待ち時間より前に再生を始めても、開始時の写しが残る。
		engine.Call("entity.create", {{"name", "BeforePlay"}});
		engine.Call("play.start");
		engine.State("playing");
		Check(engine.Recovery()["copied"] == true, "starting play copies the edits");
		engine.Kill();
	}
	{
		Engine engine(project);
		engine.Recovery("restore");
		Check(engine.Has("BeforePlay") && engine.Has("RecoverMe"), "edits made just before play come back");
		// 名前を変えて保存した後も、再生を止めれば編集中の状態へ戻る。
		engine.Call("scene.new", {{"name", "Untitled"}});
		engine.Call("scene.saveAs", {{"path", "Asset/Scene/Renamed.scene"}});
		engine.Call("entity.create", {{"name", "AfterRename"}});
		engine.Call("play.start");
		engine.State("playing");
		engine.Call("play.stop");
		engine.State("stopped");
		Check(engine.Has("AfterRename"), "stopping play after a rename keeps the edits");
		engine.Quit();
	}
	Check(copies() == 0, "a normal exit leaves no copy");
	{
		Engine engine(project);
		Check(engine.Recovery()["found"].empty(), "nothing is offered after a normal exit");
		engine.Quit();
	}
	std::error_code ignored;
	fs::remove_all(work, ignored);
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	try {
		Run();
		std::puts("SceneRecoveryE2ETest: PASS");
		return 0;
	}
	catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		return 1;
	}
}
