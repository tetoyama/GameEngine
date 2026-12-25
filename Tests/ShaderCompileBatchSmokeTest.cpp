// ShaderCompileBatch: 並列コンパイル、エラー、進み具合、途中で捨てた場合。
// CI は 1 ファイルだけを cl に渡すので、実装も一緒に取り込む。
#include "Graphics/ShaderCompileBatch.cpp"
#pragma comment(lib, "d3dcompiler.lib")

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

int main(){
	const fs::path directory = fs::temp_directory_path() / "ShaderCompileBatchSmokeTest";
	fs::create_directories(directory);
	fs::create_directories(directory / "Sub");
	std::ofstream(directory / "Common.hlsli") << "#include \"Sub/Outer.hlsli\"\n";
	std::ofstream(directory / "Sub" / "Outer.hlsli") << "#include \"Inner.hlsli\"\n#include \"../Offset.hlsli\"\nstatic const float kScale = kInner + kOffset;\n";
	std::ofstream(directory / "Sub" / "Inner.hlsli") << "static const float kInner = 1.5;\n";
	std::ofstream(directory / "Offset.hlsli") << "static const float kOffset = 0.5;\n";
	std::ofstream(directory / "Good.hlsl") << "#include \"Common.hlsli\"\nfloat4 main(float4 p : SV_Position) : SV_Target { return p * kScale; }\n";
	std::ofstream(directory / "Bad.hlsl") << "float4 main() : SV_Target { return undefinedName; }\n";

	std::vector<graphics::ShaderCompileRequest> requests;
	for(int i = 0; i < 12; ++i){
		graphics::ShaderCompileRequest request;
		request.key = "shader" + std::to_string(i);
		request.source = directory / (i == 5 ? "Bad.hlsl" : i == 7 ? "Missing.hlsl" : "Good.hlsl");
		if(i == 9){ // ファイルを使わず、文字列をそのまま
			request.source.clear();
			request.text = "float4 main() : SV_Target { return 1; }";
		}
		requests.push_back(request);
	}

	graphics::ShaderCompileBatch batch;
	assert(!batch.Active() && !batch.Done());
	assert(!batch.Start({}, true));
	assert(batch.Start(requests, true));
	assert(batch.Active());
	assert(!batch.Start(requests, true)); // 結果を受け取るまで次は始めない
	while(!batch.Done()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	const std::vector<graphics::ShaderCompileResult> results = batch.TakeResults();
	assert(!batch.Active());
	assert(graphics::BackgroundShaderProgress().total == 0);
	assert(results.size() == requests.size());
	for(size_t i = 0; i < results.size(); ++i){
		assert(results[i].key == requests[i].key); // 要求と同じ順
		assert(results[i].ok == (i != 5 && i != 7));
		assert(results[i].ok ? results[i].bytecode.size() > 4 && std::string(results[i].bytecode.data(), 4) == "DXBC" : !results[i].error.empty());
	}
	assert(results[5].error.find("undefinedName") != std::string::npos);

	// 受け取ったらまた使える。待たずに受け取ると終わるまで待つ。
	assert(batch.Start(requests, false));
	assert(batch.TakeResults().size() == requests.size());

	// 実行中に捨てても、残りを始めずに終わる。
	{
		std::vector<graphics::ShaderCompileRequest> many;
		for(int i = 0; i < 500; ++i) many.push_back(requests[0]);
		auto dropped = std::make_unique<graphics::ShaderCompileBatch>();
		assert(dropped->Start(many, true));
	}
	assert(graphics::BackgroundShaderProgress().total == 0);

	fs::remove_all(directory);
	std::puts("ShaderCompileBatchSmokeTest passed");
	return 0;
}
