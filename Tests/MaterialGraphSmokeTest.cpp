// 材質グラフ: 変換・保存・間違いの報告と、全ノードの HLSL が差し込み先ごとに通るか。
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <windows.h>
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")

#include "Engine/Scene/MaterialGraph/MaterialGraphSource.h"
#include "Engine/Scene/MaterialGraph/MaterialGraphYaml.h"

using namespace matgraph;

namespace {

#define CHECK(condition) do{ if(!(condition)){ std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); std::exit(1); } }while(false)

bool Read(const std::string& path, std::string& text){
	std::ifstream file("Source/Shader/" + path, std::ios::binary);
	if(!file) return false;
	text.assign(std::istreambuf_iterator<char>(file), {});
	return true;
}

int Pin(const NodeType& type, const char* name){ return FindPin(type.inputs, name); }

void CompileHlsl(const Program& program, const std::string& base){
	std::string error;
	const std::string text = ShaderSource(program, base, Read, error);
	if(text.empty()){
		std::fprintf(stderr, "%s: %s\n", base.c_str(), error.c_str());
		std::exit(1);
	}
	ID3DBlob* code = nullptr;
	ID3DBlob* messages = nullptr;
	if(FAILED(D3DCompile(text.data(), text.size(), base.c_str(), nullptr, nullptr, "main", IsVertexBase(base) ? "vs_5_0" : "ps_5_0", D3DCOMPILE_SKIP_OPTIMIZATION, 0, &code, &messages))){
		std::fprintf(stderr, "%s\n%s\n", base.c_str(), messages ? static_cast<const char*>(messages->GetBufferPointer()) : "compile failed");
		std::exit(1);
	}
	code->Release();
	if(messages) messages->Release();
}

// 使われないノードは Shader に入らず、値を変えても作り直しにならない。
void TestProgram(){
	Graph graph = Graph::Default();
	const NodeType& surface = *graph.nodes[0].type;
	const int color = graph.Add(*FindType("Color")).id;
	graph.Find(color)->name = "Tint";
	graph.Add(*FindType("Voronoi"));
	CHECK(graph.Connect(color, 0, 0, Pin(surface, "BaseColor")));
	const Program first = Compile(graph);
	CHECK(first.Ok() && first.outputs == WritesBaseColor);
	CHECK(first.used[1] && !first.used[2] && first.code.find("Voronoi") == std::string::npos);
	CHECK(first.values.size() == 2 && first.values[0].parameter == "Tint" && first.values[1].parameter.empty());
	graph.Find(color)->values[0] = {0.1f, 0.2f, 0.3f, 1.0f};
	CHECK(ShaderKey(Compile(graph), "GBufferPS") == ShaderKey(first, "GBufferPS"));
	CHECK(ShaderKey(first, "shadowPS") != ShaderKey(first, "GBufferPS"));
}

void TestSizes(){
	Graph graph = Graph::Default();
	const int position = graph.Add(*FindType("WorldPosition")).id;
	const int number = graph.Add(*FindType("Number")).id;
	const int multiply = graph.Add(*FindType("Multiply")).id;
	CHECK(graph.Connect(position, 0, multiply, 0) && graph.Connect(number, 0, multiply, 1));
	CHECK(graph.Connect(multiply, 0, 0, Pin(*graph.nodes[0].type, "Opacity")));
	Program program = Compile(graph);
	CHECK(program.Ok() && program.sizes.at(multiply) == 3 && program.outputs == WritesOpacity);
}

// 後ろの画面を読むグラフだと分かる (描く順が変わる)。つないでいなければ、ふつうの材質のまま。
void TestSceneColor(){
	Graph graph = Graph::Default();
	const int scene = graph.Add(*FindType("SceneColor")).id;
	CHECK(!Compile(graph).readsScene);
	CHECK(graph.Connect(scene, 0, 0, Pin(*graph.nodes[0].type, "Emissive")));
	const Program program = Compile(graph);
	CHECK(program.Ok() && program.readsScene && program.outputs == WritesEmissive);
	for(const char* base : {"GBufferPS", "StaticBatchGBufferPS", "shadowPS", "AutoGen/ForwardRenderingPS_0", "AutoGen/ForwardRenderingPS_1"}) CompileHlsl(program, base);
}

void TestMistakes(){
	Graph graph = Graph::Default();
	const int a = graph.Add(*FindType("OneMinus")).id;
	const int b = graph.Add(*FindType("OneMinus")).id;
	CHECK(graph.Connect(a, 0, b, 0));
	CHECK(!graph.Connect(b, 0, a, 0) && !graph.Connect(a, 0, a, 0) && !graph.Connect(a, 5, b, 0));
	CHECK(graph.Connect(b, 0, 0, 0));
	graph.Find(a)->inputs[0] = {b, 0};   // ファイルを手で書き換えた輪
	CHECK(!Compile(graph).Ok());
	graph.Remove(a);
	CHECK(graph.Find(b)->inputs[0].node == -1 && Compile(graph).Ok());

	Graph loaded;
	std::string error;
	CHECK(!Decode(YAML::Load("MaterialGraph: 1\nNodes: [{ID: 0, Type: Output}, {ID: 1, Type: Nothing}]"), loaded, error) && error.find("Nothing") != std::string::npos);
	CHECK(!Decode(YAML::Load("MaterialGraph: 1\nNodes: [{ID: 0, Type: Output, Inputs: {BaseColor: [1, Wrong]}}, {ID: 1, Type: Color}]"), loaded, error));
	CHECK(!Decode(YAML::Load("Nodes: 3"), loaded, error));

	Graph many = Graph::Default();
	int last = many.Add(*FindType("Number")).id;
	for(int index = 0; index < MATERIAL_GRAPH_VALUE_MAX + 4; ++index){
		const int add = many.Add(*FindType("Add")).id;
		many.Connect(last, 0, add, 0);
		last = add;
	}
	many.Connect(last, 0, 0, 0);
	CHECK(!Compile(many).Ok());
}

// 全種類のノードを、出力ごとにつないで通す。
void TestEveryNode(){
	Graph all = Graph::Default();
	int sum = all.Add(*FindType("Number")).id;
	int pictures = 0;
	for(const NodeType& type : types::kAll){
		if(type.outputs.empty()) continue;
		if(type.image) ++pictures;
		const int id = all.Add(type).id;
		for(std::size_t output = 0; output < type.outputs.size(); ++output){
			const int add = all.Add(*FindType("Add")).id;
			CHECK(all.Connect(sum, 0, add, 0) && all.Connect(id, static_cast<int>(output), add, 1));
			sum = add;
		}
		// 値の数の上限を超える前に、ここまでの分を通す。
		if(Compile(all).values.size() < 60) {
			for(int input = 0; input < 8; ++input) all.Connect(sum, 0, 0, input);
			if(Compile(all).values.size() < 60 && &type != &types::kAll[std::size(types::kAll) - 1]) continue;
		}
		for(int input = 0; input < 8; ++input) all.Connect(sum, 0, 0, input);
		const Program program = Compile(all);
		if(!program.Ok()) std::fprintf(stderr, "%s\n", program.error.c_str());
		CHECK(program.Ok());
		CompileHlsl(program, "GBufferPS");
		CompileHlsl(program, "commonVS");
		all = Graph::Default();
		sum = all.Add(*FindType("Number")).id;
	}
	CHECK(pictures == 3);
}

void TestRoundTrip(const Graph& graph){
	Graph loaded;
	std::string error;
	std::stringstream text;
	text << Encode(graph);
	if(!Decode(YAML::Load(text.str()), loaded, error)) std::fprintf(stderr, "%s\n", error.c_str());
	CHECK(error.empty() && ShaderKey(Compile(loaded), "x") == ShaderKey(Compile(graph), "x"));
	std::stringstream again;
	again << Encode(loaded);
	CHECK(text.str() == again.str());
}

void TestSamples(){
	int count = 0;
	for(const auto& entry : std::filesystem::directory_iterator("Templates/MaterialGallery/Asset/MaterialGraph")){
		if(entry.path().extension() != kExtension) continue;
		Graph graph;
		std::string error;
		if(!Load(entry.path(), graph, error)) std::fprintf(stderr, "%s: %s\n", entry.path().string().c_str(), error.c_str());
		CHECK(error.empty());
		TestRoundTrip(graph);
		const Program program = Compile(graph);
		CHECK(program.Ok());
		for(const char* base : {"GBufferPS", "StaticBatchGBufferPS", "shadowPS", "AutoGen/ForwardRenderingPS_1"}) CompileHlsl(program, base);
		if((program.outputs & WritesOffset) != 0) CompileHlsl(program, "commonVS");
		++count;
	}
	CHECK(count >= 7);
}

} // namespace

int main(){
	TestProgram();
	TestSizes();
	TestSceneColor();
	TestMistakes();
	TestEveryNode();
	TestSamples();
	std::puts("MaterialGraphSmokeTest passed");
}
