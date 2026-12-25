// カメラのポストエフェクトグラフのコンパイラ: まとめ・間引き・素通し・色空間の規則を守るか。
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <windows.h>
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")

#include "Engine/Scene/PostGraph/PostGraphShaderSource.h"

using namespace postgraph;

namespace {

#define CHECK(condition) do{ if(!(condition)){ std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); std::exit(1); } }while(false)

struct Graph {
	std::vector<Node> nodes;
	int Add(PostNodeKind kind, std::vector<int> inputs){
		Node node;
		node.kind = kind;
		node.inputs = std::move(inputs);
		node.values = DefaultPostNodeValues(kind);
		nodes.push_back(std::move(node));
		return static_cast<int>(nodes.size()) - 1;
	}
	Node& operator[](int index){ return nodes[index]; }
};

int Count(const Plan& plan, Step::Kind kind){
	int count = 0;
	for(const Step& step : plan.steps) count += step.kind == kind;
	return count;
}

bool HasOp(const Step& step, int code){
	for(const PostOp& op : step.ops) if(static_cast<int>(op.Head.x) == code) return true;
	return false;
}

// 積む・下ろすの帳尻と上限。
void CheckStacks(const Plan& plan){
	for(std::size_t index = 0; index < plan.steps.size(); ++index){
		const Step& step = plan.steps[index];
		for(const Texture& texture : step.textures) CHECK(texture.kind != Texture::Kind::Step || texture.index < static_cast<int>(index));
		if(step.kind != Step::Kind::Stack) continue;
		CHECK(step.ops.size() <= POST_MAX_OPS && step.textures.size() <= POST_MAX_TEXTURES);
		int depth = 0;
		for(const PostOp& op : step.ops){
			const int code = static_cast<int>(op.Head.x);
			if(code < 20) ++depth;
			if(code == POST_OP_CUSTOM){
				CHECK(op.Head.w >= 1.0f && static_cast<int>(op.Head.w) <= depth);
				depth -= static_cast<int>(op.Head.w) - 1;
			}
			if(code >= POST_OP_BLEND) depth -= code == POST_OP_BLEND && op.Head.y > 0.5f ? 2 : 1;
			CHECK(depth >= 1 && depth <= POST_MAX_DEPTH);
			if(code == POST_OP_LOAD || code == POST_OP_SRC_IMAGE || code == POST_OP_LUT) CHECK(static_cast<std::size_t>(op.Head.y) < step.textures.size());
		}
		CHECK(depth == 1);
	}
}

// 新しいカメラのグラフ: Bloom の後は 1 回 + AA。
void DefaultChain(){
	Graph g;
	const int exposure = g.Add(PostNodeKind::Exposure, {kScreen});
	const int bloom = g.Add(PostNodeKind::Bloom, {exposure});
	const int adjust = g.Add(PostNodeKind::ColorAdjust, {bloom});
	const int vignette = g.Add(PostNodeKind::Vignette, {adjust});
	const int tone = g.Add(PostNodeKind::ToneMap, {vignette});
	const int aa = g.Add(PostNodeKind::AntiAliasing, {tone});
	g[exposure].values[0] = 1.0f;
	g[adjust].values[0] = 1.05f;

	Plan plan = Compile(g.nodes, aa);
	CheckStacks(plan);
	CHECK(plan.steps.size() == 3 && Count(plan, Step::Kind::Bloom) == 1 && Count(plan, Step::Kind::Stack) == 1);
	CHECK(plan.output == 2 && plan.steps[2].kind == Step::Kind::AntiAlias);
	// Bloom は元の絵を読み、しきい値だけに露出を使う。
	CHECK(plan.steps[0].textures[0].kind == Texture::Kind::Screen && plan.steps[0].values[3] == 2.0f);
	CHECK(plan.activeNodes == 6);

	// TAA が動く間は AA を省く。
	Options temporal;
	temporal.temporal = true;
	plan = Compile(g.nodes, aa, temporal);
	CheckStacks(plan);
	CHECK(plan.steps.size() == 2 && plan.output == 1 && !plan.used[aa]);

	// 何も変えない値は描かない。
	g[bloom].values[0] = 0.0f;
	g[aa].enabled = false;
	plan = Compile(g.nodes, aa);
	CHECK(plan.steps.size() == 1 && !plan.used[bloom]);
}

void DeadAndDisabled(){
	Graph g;
	const int blur = g.Add(PostNodeKind::Blur, {kScreen});
	const int tone = g.Add(PostNodeKind::ToneMap, {kScreen});
	const int invert = g.Add(PostNodeKind::Invert, {tone});
	Plan plan = Compile(g.nodes, invert);
	CHECK(!plan.used[blur] && Count(plan, Step::Kind::Filter) == 0 && plan.steps.size() == 1);

	// 途中を無効にしても、前の効果は残る。
	g[invert].enabled = false;
	plan = Compile(g.nodes, invert);
	CHECK(plan.steps.size() == 1 && HasOp(plan.steps[0], POST_OP_TONE_MAP) && !HasOp(plan.steps[0], POST_OP_INVERT));

	// 何も無いグラフ: 表示色ならそのまま、HDR なら sRGB へ直すだけ。
	Options display;
	display.linear = false;
	CHECK(Compile({}, kScreen, display).steps.empty() && Compile({}, kScreen, display).output == kNone);
	plan = Compile({}, kScreen);
	CHECK(plan.steps.size() == 1 && HasOp(plan.steps[0], POST_OP_TONE_MAP));

	// 二重のトーンマップは 1 回。
	const int again = g.Add(PostNodeKind::ToneMap, {tone});
	plan = Compile(g.nodes, again);
	int tones = 0;
	for(const PostOp& op : plan.steps[0].ops) tones += static_cast<int>(op.Head.x) == POST_OP_TONE_MAP;
	CHECK(tones == 1);

	// Editor View では色と明るさだけ。
	Options scene;
	scene.sceneView = true;
	const int pixel = g.Add(PostNodeKind::Pixelate, {tone});
	CHECK(Count(Compile(g.nodes, pixel, scene), Step::Kind::Filter) == 0);
	CHECK(Count(Compile(g.nodes, pixel), Step::Kind::Filter) == 1);
}

void BlendsFuse(){
	Graph g;
	const int tone = g.Add(PostNodeKind::ToneMap, {kScreen});
	const int color = g.Add(PostNodeKind::Color, {});
	const int depth = g.Add(PostNodeKind::Depth, {});
	const int mask = g.Add(PostNodeKind::Threshold, {depth});
	const int blend = g.Add(PostNodeKind::Blend, {tone, color, mask});
	Plan plan = Compile(g.nodes, blend);
	CheckStacks(plan);
	CHECK(plan.steps.size() == 1 && StepNeeds(plan.steps[0]) == NeedsDepth);

	// B が空なら A がそのまま出る。
	g[blend].inputs[1] = kNone;
	plan = Compile(g.nodes, blend);
	CHECK(plan.steps.size() == 1 && !HasOp(plan.steps[0], POST_OP_BLEND));

	// 枝分かれして何度も使う結果は 1 回だけ計算する。
	const int blur = g.Add(PostNodeKind::Blur, {tone});
	const int glow = g.Add(PostNodeKind::Blend, {tone, blur, kNone});
	plan = Compile(g.nodes, glow);
	CheckStacks(plan);
	int tones = 0;
	for(const Step& step : plan.steps) tones += step.kind == Step::Kind::Stack && HasOp(step, POST_OP_TONE_MAP);
	CHECK(tones == 1);
}

// どれだけ大きくても上限を超えない。
void LargeGraphs(){
	Graph g;
	int last = kScreen;
	for(int index = 0; index < 90; ++index){
		last = g.Add(PostNodeKind::ColorFilter, {last});
		g[last].values[0] = 0.9f;
	}
	CheckStacks(Compile(g.nodes, last));

	// 深い Blend の木 (3 段、葉 27 枚)。
	Graph tree;
	std::vector<int> level;
	for(int index = 0; index < 27; ++index) level.push_back(tree.Add(index % 3 == 0 ? PostNodeKind::Image : PostNodeKind::Gradient, {}));
	while(level.size() > 1){
		std::vector<int> next;
		for(std::size_t index = 0; index + 2 < level.size(); index += 3){
			next.push_back(tree.Add(PostNodeKind::Blend, {level[index], level[index + 1], level[index + 2]}));
		}
		level = next;
	}
	CheckStacks(Compile(tree.nodes, level[0]));

	// 露出を大量に並べた後の Bloom。
	Graph chain;
	last = kScreen;
	for(int index = 0; index < 40; ++index){
		last = chain.Add(PostNodeKind::Exposure, {last});
		chain[last].values[0] = 0.1f;
	}
	last = chain.Add(PostNodeKind::Bloom, {last});
	CheckStacks(Compile(chain.nodes, last));

	// 輪になっていても止まる。
	Graph loop;
	loop.Add(PostNodeKind::Invert, {1});
	loop.Add(PostNodeKind::Invert, {0});
	CheckStacks(Compile(loop.nodes, 0));
}

// 全種類が単独で通る。
void EveryKind(){
	for(const PostNodeType& type : postnode::kTypes){
		Graph g;
		const int extra = g.Add(PostNodeKind::Gradient, {});
		std::vector<int> inputs(type.inputs.size(), kScreen);
		if(type.kind == PostNodeKind::Blend) inputs = {kScreen, extra, kNone};
		const int node = g.Add(type.kind, inputs);
		Options options;
		options.previews = true;
		const Plan plan = Compile(g.nodes, node, options);
		CheckStacks(plan);
		CHECK(plan.output >= 0 && plan.output < static_cast<int>(plan.steps.size()));
		CHECK(FindPostNode(type.name) == &type);
		for(const PostParam& param : type.params) CHECK(param.slot + (param.type == PostParamType::Color ? 3 : 1) <= kPostNodeValueCount);
	}
}

// GBuffer の出力と、自作ノードへの入れ方。
void GBufferInputs(){
	Graph g;
	const int buffers = g.Add(PostNodeKind::GBuffer, {});
	const int fog = g.Add(PostNodeKind::Shader, {kScreen, buffers, kNone, buffers});
	g[fog].outputs = {0, 2, 0, 6};
	g[fog].shader = "HeightFog";
	Plan plan = Compile(g.nodes, fog);
	CheckStacks(plan);
	CHECK(Count(plan, Step::Kind::Shader) == 1);
	const Step& step = plan.steps[0];
	CHECK(step.textures.size() == 4 && step.textures[0].kind == Texture::Kind::Screen);
	CHECK((step.textures[1] == Texture{Texture::Kind::GBuffer, 2}) && step.textures[2].kind == Texture::Kind::None && (step.textures[3] == Texture{Texture::Kind::GBuffer, 6}));

	// 書き方の約束を守ったノードは、前後と同じ描画に入る。
	g[fog].pixel = true;
	const int tone = g.Add(PostNodeKind::ToneMap, {fog});
	const int invert = g.Add(PostNodeKind::Invert, {tone});
	Options fuse;
	fuse.fuseShaders = true;
	plan = Compile(g.nodes, invert, fuse);
	CheckStacks(plan);
	CHECK(plan.steps.size() == 1 && HasOp(plan.steps[0], POST_OP_CUSTOM) && StepNeeds(plan.steps[0]) == (4u | NeedsDepth));

	// 縮小して描くノードと、確認用の表示ではまとめない。
	g[fog].scale = 0.5f;
	CHECK(Count(Compile(g.nodes, invert, fuse), Step::Kind::Shader) == 1);
	g[fog].scale = 1.0f;
	fuse.separate = true;
	plan = Compile(g.nodes, invert, fuse);
	CHECK(plan.steps.size() == 3 && Count(plan, Step::Kind::Shader) == 1);

	// 自作ノードが多くても、1 回分の上限で分ける。
	fuse.separate = false;
	int last = kScreen;
	for(int index = 0; index < 11; ++index){
		last = g.Add(PostNodeKind::Shader, {last, buffers, buffers});
		g[last].outputs = {0, 2, 6};
		g[last].shader = "HeightFog";
		g[last].pixel = true;
	}
	plan = Compile(g.nodes, last, fuse);
	CheckStacks(plan);
	for(const Step& each : plan.steps) CHECK(CustomCount(each.ops) <= kMaxFusedShaders);
	CHECK(plan.steps.size() == 3);
}

bool ReadShader(const std::string& path, std::string& text){
	std::ifstream file("Source/Shader/" + path, std::ios::binary);
	if(!file) return false;
	text.assign(std::istreambuf_iterator<char>(file), {});
	return true;
}

// 作った HLSL が、どのノードでも警告なしに本物のコンパイラを通るか。
void BuildShaders(const std::vector<Node>& nodes, int output, Options options = {}){
	options.fuseShaders = true;
	const Plan plan = Compile(nodes, output, options);
	CheckStacks(plan);
	ShaderWriter writer(ReadShader, [](const std::string& name){ return "PostEffect/" + name + ".hlsl"; });
	for(const Step& step : plan.steps){
		if(step.kind != Step::Kind::Stack) continue;
		std::string error;
		const std::string text = writer.Write(step, nodes, error);
		if(text.empty()) std::fprintf(stderr, "%s\n", error.c_str());
		CHECK(!text.empty() && text.find("\n#include \"") == std::string::npos);
		ID3DBlob* code = nullptr;
		ID3DBlob* messages = nullptr;
		const HRESULT hr = D3DCompile(text.data(), text.size(), "graph", nullptr, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
		if(FAILED(hr)) std::fprintf(stderr, "%s\n%s\n", ShaderKey(step, nodes).c_str(), messages ? static_cast<const char*>(messages->GetBufferPointer()) : "");
		CHECK(SUCCEEDED(hr));
		if(code) code->Release();
		if(messages) messages->Release();
	}
}

void GeneratedShaders(){
	for(const PostNodeType& type : postnode::kTypes){
		if(type.kind == PostNodeKind::Shader) continue;
		Graph g;
		const int mask = g.Add(PostNodeKind::Noise, {});
		const int extra = g.Add(PostNodeKind::Gradient, {});
		std::vector<int> inputs(type.inputs.size(), kScreen);
		if(type.kind == PostNodeKind::Blend) inputs = {kScreen, extra, mask};
		BuildShaders(g.nodes, g.Add(type.kind, inputs));
	}

	// 同じ自作ノード 2 つを、間に内蔵ノードを挟んで 1 本に。変数はノードごとに別。
	Graph g;
	const int buffers = g.Add(PostNodeKind::GBuffer, {});
	const auto fog = [&](int input, bool connected){
		const int node = g.Add(PostNodeKind::Shader, {input, connected ? buffers : kNone, buffers});
		g[node].outputs = {0, 2, 6};
		g[node].shader = "HeightFog";
		g[node].pixel = true;
		return node;
	};
	const int first = fog(kScreen, true);
	const int tone = g.Add(PostNodeKind::ToneMap, {first});
	const int second = fog(tone, false);
	const int blend = g.Add(PostNodeKind::Blend, {tone, second, kNone});
	BuildShaders(g.nodes, blend);
	const int alone = g.Add(PostNodeKind::ToneMap, {second});
	Options fuse;
	fuse.fuseShaders = true;
	Plan plan = Compile(g.nodes, alone, fuse);
	CHECK(plan.steps.size() == 1 && CustomCount(plan.steps[0].ops) == 2);
	BuildShaders(g.nodes, alone);

	// 値を動かしても鍵は同じ。選択肢と並びを変えれば別の Shader。
	Graph values;
	const int adjust = values.Add(PostNodeKind::ColorAdjust, {kScreen});
	const int map = values.Add(PostNodeKind::ToneMap, {adjust});
	values[adjust].values[0] = 1.1f;
	const std::string key = ShaderKey(Compile(values.nodes, map).steps[0], values.nodes);
	values[adjust].values[0] = 1.3f;
	CHECK(ShaderKey(Compile(values.nodes, map).steps[0], values.nodes) == key);
	values[map].values[0] = values[map].values[0] > 0.5f ? 0.0f : 1.0f;
	CHECK(ShaderKey(Compile(values.nodes, map).steps[0], values.nodes) != key);

	// 元ファイルが無ければ、理由を返して諦める。
	std::string error;
	ShaderWriter broken([](const std::string&, std::string&){ return false; }, [](const std::string&){ return std::string{}; });
	CHECK(broken.Write(plan.steps[0], g.nodes, error).empty() && !error.empty());
}

} // namespace

int main(){
	DefaultChain();
	DeadAndDisabled();
	BlendsFuse();
	LargeGraphs();
	EveryKind();
	GBufferInputs();
	GeneratedShaders();
	std::printf("PostGraphCompilerSmokeTest passed\n");
	return 0;
}
