// 資産の再読み込み (ISSUE-054) の通しテスト。CI では動かさない (Debug の Engine が要る)。
//
//   Tools/Verify/Invoke-SmokeTest.ps1 -Test AssetHotReloadE2ETest
//
// 非表示のエディタに立方体を 3 つ並べ、動かしたままファイルを書き換えて、画面の色が変わることを確かめる。
//   左   テクスチャ (一時ファイルに書いて置き換える)。壊れた画像では前の絵のまま
//   中央 OBJ の .mtl
//   右   Material Shader (Source/Shader/Material/HotReloadProbe.hlsli)。コンパイルエラーでは前の Shader のまま
// 確認用の Shader と生成物 (Source/Shader/AutoGenHotReloadTest) は最後に消す。
//
// smoke: libs ws2_32.lib
// smoke: memory 12288
// smoke: timeout 900
#include <functional>
#include "McpTestClient.h"

#include <array>
#include <cmath>

#define STB_IMAGE_IMPLEMENTATION
#pragma warning(push, 0)
#include "Backends/ImGui/stb_image.h"
#pragma warning(pop)

using namespace mcp_test;

namespace {

const fs::path kProbe = kRepository / "Source/Shader/Material/HotReloadProbe.hlsli";
const fs::path kGenerated = kRepository / "Source/Shader/AutoGenHotReloadTest";
using Color = std::array<double, 3>;
using Bands = std::array<Color, 3>;

void Write(const fs::path& path, const std::string& text){ std::ofstream(path, std::ios::binary | std::ios::trunc) << text; }
std::string Read(const fs::path& path){
	std::ifstream file(path, std::ios::binary);
	std::string text((std::istreambuf_iterator<char>(file)), {});
	std::erase(text, '\r');
	return text;
}
std::string Utf8(const fs::path& path){
	const std::u8string text = path.generic_u8string();
	return std::string(text.begin(), text.end());
}
void Replace(std::string& text, const std::string& from, const std::string& to){
	const size_t at = text.find(from);
	if(at == std::string::npos) throw std::runtime_error("not found: " + from);
	text.replace(at, from.size(), to);
}

// 16 x 16 の単色 TGA。
std::string Tga(int r, int g, int b){
	std::string data(18, '\0');
	data[2] = 2; data[12] = 16; data[14] = 16; data[16] = 24;
	for(int i = 0; i < 256; ++i) data += {static_cast<char>(b), static_cast<char>(g), static_cast<char>(r)};
	return data;
}
void WriteProbe(const std::string& color, const std::string& end = ";"){
	Write(kProbe, "#ifndef MATERIAL_FUNC_HLSLI\n#include \"MaterialFunc.hlsli\"\n#endif\n\n// Tests/AssetHotReloadE2ETest.cpp\n"
		"float4 ShadeMaterial_HotReloadProbe(MaterialInput input)\n{\n    return float4(input.baseColor.rgb * float3(" + color + "), 1.0)" + end + "\n}\n");
}

double Seconds(std::chrono::steady_clock::time_point start){ return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); }

class Test {
public:
	Test(Bridge& bridge, fs::path work) : m_Bridge(bridge), m_Work(std::move(work)){}

	Json Call(const std::string& method, const Json& arguments = Json::object()){
		const Json reply = m_Bridge.Result("tools/call", {{"name", method}, {"arguments", arguments}});
		if(reply["isError"] == true) throw std::runtime_error(method + ": " + reply["content"][0]["text"].get<std::string>());
		return reply["structuredContent"];
	}
	void Cube(const std::string& name, double x, int shader, bool textured, const std::string& texture, const std::string& model){
		Call("entity.create", {{"name", name}, {"position", {x, 0, 0}}, {"scale", {1.6, 1.6, 1.6}}, {"strict", true}, {"components", {
			{{"component", "MaterialComponent"}, {"fields", {{"ShaderID", shader}, {"Material", {{"BaseColor", {{"x", 1}, {"y", 1}, {"z", 1}, {"w", 1}}}, {"UseDiffuseTexture", textured}}}}}},
			{{"component", "TextureComponent"}, {"fields", {{"FilePath", texture}}}},
			{{"component", "ModelRendererComponent"}, {"fields", {{"FilePath", model}}}}}}});
	}
	// 書き換えて、その種類の記録が出るまで待つ。
	void Change(const std::string& kind, bool ok, const std::function<void()>& write){
		const Json since = Call("assets.hotReload.status")["lastSeq"];
		write();
		// エンジンはフレームごとに返事をするので、返事までの最長時間が「画面が止まった時間」になる。
		const auto start = std::chrono::steady_clock::now();
		m_Stall = m_Elapsed = 0.0;
		Json records;
		for(int i = 0; i < 4500; ++i, std::this_thread::sleep_for(20ms)){
			const auto asked = std::chrono::steady_clock::now();
			records = Call("assets.hotReload.status", {{"since", since}})["records"];
			m_Stall = (std::max)(m_Stall, Seconds(asked));
			m_Elapsed = Seconds(start);
			for(const Json& record : records) if(record["kind"] == kind && record["ok"] == ok) return;
		}
		throw std::runtime_error("no " + kind + " record: " + records.dump());
	}
	// プレイヤー画面の左・中央・右の平均の色。
	Bands Colors(){
		const fs::path path = m_Work / "view.png";
		std::this_thread::sleep_for(1500ms);
		for(int i = 0; i < 30; ++i, std::this_thread::sleep_for(500ms)){
			try { Call("capture.view", {{"view", "player"}, {"path", Utf8(path)}}); }
			catch(const std::exception&){ continue; }           // 読み込んだ直後はまだ描かれていない
			const std::string file = [&]{ std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); }();
			int width = 0, height = 0, channels = 0;
			stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(file.data()), static_cast<int>(file.size()), &width, &height, &channels, 3);
			if(!pixels) continue;
			Bands bands{};
			for(int band = 0; band < 3; ++band){
				int count = 0;
				for(int y = height * 42 / 100; y < height * 58 / 100; y += 2) for(int x = width * (band * 4 + 1) / 12; x < width * (band * 4 + 3) / 12; x += 2, ++count){
					for(int c = 0; c < 3; ++c) bands[band][c] += pixels[(y * width + x) * 3 + c];
				}
				for(double& c : bands[band]) c /= count;
			}
			stbi_image_free(pixels);
			std::printf("      ");
			for(const Color& c : bands) std::printf(" (%.0f, %.0f, %.0f)", c[0], c[1], c[2]);
			std::puts("");
			return bands;
		}
		throw std::runtime_error("capture.view failed");
	}

	double Stall() const { return m_Stall; }
	double Elapsed() const { return m_Elapsed; }

private:
	Bridge& m_Bridge;
	fs::path m_Work;
	double m_Stall = 0.0, m_Elapsed = 0.0;   // 直前の Change の、最長の停止と全体の時間 (秒)
};

bool Is(const Color& color, int channel){
	for(int c = 0; c < 3; ++c) if(c != channel && color[channel] < color[c] + 30) return false;
	return true;
}
bool Same(const Color& a, const Color& b){
	for(int c = 0; c < 3; ++c) if(std::abs(a[c] - b[c]) > 8) return false;
	return true;
}

void Run(){
	const fs::path work = fs::temp_directory_path() / "AssetHotReloadE2ETest", project = work / "project", asset = project / "Asset";
	fs::remove_all(work);
	fs::create_directories(work);
	fs::copy(kRepository / "Templates/BlankProject", project, fs::copy_options::recursive);
	fs::create_directories(asset / "Texture");
	fs::create_directories(asset / "Model");
	Write(asset / "Texture/Probe.tga", Tga(230, 20, 20));
	std::string obj = Read(kRepository / "Asset/Model/cube.obj");
	Replace(obj, "mtllib cube.mtl", "mtllib Probe.mtl");
	Write(asset / "Model/Probe.obj", obj);
	Write(asset / "Model/Probe.mtl", "newmtl Material\nKd 1 0 0\n");
	std::string config = Read(asset / "EngineConfig.yaml");
	Replace(config, "ShaderPath: Source/Shader/AutoGen\n", "ShaderPath: Source/Shader/AutoGenHotReloadTest\n");
	Replace(config, "RimToonShader.hlsli: ShadeMaterial_RimToon\n", "RimToonShader.hlsli: ShadeMaterial_RimToon\n      HotReloadProbe.hlsli: ShadeMaterial_HotReloadProbe\n");
	Write(asset / "EngineConfig.yaml", config);
	fs::create_directories(kGenerated);
	fs::copy_file(kRepository / "Source/Shader/AutoGen/ShadowDepthBias.hlsli", kGenerated / "ShadowDepthBias.hlsli", fs::copy_options::overwrite_existing);
	WriteProbe("1.0, 0.1, 0.1");

	Bridge bridge(BuildBridge(), L"--port 1 --no-cache");
	bridge.Result("initialize", {{"protocolVersion", "2025-06-18"}});
	const Json launched = bridge.Result("tools/call", {{"name", "engine_launch"}, {"arguments", {{"project", Utf8(project)}}}});
	Check(launched["isError"] == false, "engine_launch");
	Test test(bridge, work);
	test.Call("assets.hotReload.set", {{"enabled", true}});
	const Json status = test.Call("assets.hotReload.status");
	Check(status["available"] == true && status["enabled"] == true, "hot reload is on");

	test.Call("scene.new", {{"name", "HotReload"}, {"template", "empty"}});
	test.Call("entity.create", {{"name", "Camera"}, {"position", {0, 0, -5}}, {"components", {{{"component", "CameraComponent"},
		{"fields", {{"isLock", true}, {"Target", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"FOV", 1}, {"Look", {{"Enabled", false}}}}}}}}});
	test.Cube("Texture", -2, 0, true, "Asset/Texture/Probe.tga", "Asset/Model/cube.obj");
	test.Cube("Mtl", 0, 0, false, "Asset/Texture/white.tga", "Asset/Model/Probe.obj");
	test.Cube("Shader", 2, 5, false, "Asset/Texture/white.tga", "Asset/Model/cube.obj");
	const Bands before = test.Colors();
	Check(Is(before[0], 0) && Is(before[1], 0) && Is(before[2], 0), "all three cubes start red");

	test.Change("texture", true, [&]{
		Write(asset / "Texture/Probe.tga.tmp", Tga(20, 220, 20));
		fs::rename(asset / "Texture/Probe.tga.tmp", asset / "Texture/Probe.tga");
	});
	Check(Is(test.Colors()[0], 1), "a new texture shows without a restart");
	test.Change("texture", false, [&]{ Write(asset / "Texture/Probe.tga", "not a picture"); });
	Check(Is(test.Colors()[0], 1), "a damaged texture keeps the previous picture");

	test.Change("material", true, [&]{ Write(asset / "Model/Probe.mtl", "newmtl Material\nKd 0 0 1\n"); });
	Check(Is(test.Colors()[1], 2), "a new .mtl shows without a restart");

	test.Change("material-shader", true, [&]{ WriteProbe("0.1, 0.1, 1.0"); });
	std::printf("      shader: %.2f s to replace, longest stall %.3f s\n", test.Elapsed(), test.Stall());
	Check(test.Stall() < 0.25, "the editor keeps running while the shader compiles");
	const Bands shader = test.Colors();
	Check(Is(shader[2], 2), "a new material shader shows without a restart");
	const Json cursor = test.Call("log.tail", {{"since", 0}, {"limit", 1}})["last"];
	test.Change("material-shader", false, [&]{ WriteProbe("0.1, 1.0, 0.1", ""); });
	const std::string log = test.Call("log.tail", {{"since", cursor}, {"limit", 500}, {"minLevel", 4}})["entries"].dump();
	Check(log.find("compile failed") != std::string::npos, "the compile error is in the log");
	Check(Same(test.Colors()[2], shader[2]), "a shader with an error keeps the previous one");
	Check(bridge.Result("tools/call", {{"name", "engine_quit"}})["isError"] == false, "engine_quit");
	std::error_code ignored;
	fs::remove_all(work, ignored);
}

} // namespace

int main(){
	WSADATA data;
	if(WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
	int result = 0;
	try {
		Run();
		std::puts("AssetHotReloadE2ETest: PASS");
	}
	catch(const std::exception& error){
		std::printf("FAILED: %s\n", error.what());
		result = 1;
	}
	std::error_code ignored;
	fs::remove(kProbe, ignored);
	fs::remove_all(kGenerated, ignored);
	return result;
}
