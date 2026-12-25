// =======================================================================
//
// PostGraphCompiler.h
//
// ノードグラフ → 描画手順 (std のみ、GPU 非依存)。
//
//   ・ScreenOutput から逆にたどり、画面に出ないノードは描かない
//   ・無効なノードと、何も変えない設定のノード (露出 0、周辺減光 0 など) は素通しする
//   ・1 画素で完結するノードは、枝分かれや Blend も含めて 1 回の描画にまとめる
//   ・露出は Bloom の後ろへ送り、Bloom のためだけの描画をなくす
//   ・大きなぼかしは縮小して計算する
//   ・色空間 (リニア HDR / 表示色) を追い、トーンマップの付け忘れも補う
//
// テクスチャの使い回しと GPU 計測は RenderFrameGraph が行う。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "PostNodeTypes.h"
#include "Shader/common.hlsl"
#include "Shader/postGraphDefine.h"

namespace postgraph {

inline constexpr int kScreen = -2;   // ScreenInput
inline constexpr int kNone = -1;

struct Node {
	PostNodeKind kind = PostNodeKind::Shader;
	bool enabled = true;
	std::vector<int> inputs;         // ノード番号 / kScreen / kNone
	std::vector<int> outputs;        // inputs と同じ並び: 相手の何番目の出力か (省略 = 0)
	PostNodeValues values{};
	float scale = 1.0f;              // Shader のみ
	bool ready = true;               // Shader / 画像を読めた
	bool pixel = false;              // Shader: 自分の画素だけを使う (PostNode.hlsli の書き方)
	std::string shader;              // Shader: ファイル名 (拡張子なし)
};

struct Options {
	bool linear = true;              // ScreenInput がリニア HDR
	bool temporal = false;           // TAA が動いている
	bool sceneView = false;          // Editor View: 色と明るさのノードだけを掛ける
	bool previews = false;
	bool fuseShaders = false;        // 自作ノードも前後とまとめる (グラフから作った Shader が要る)
	bool separate = false;           // 確認用: まとめずに 1 ノードずつ描く
	int outputPin = 0;               // 画面につながる出力の番号
};

enum class Domain { Linear, Display, Data };

struct Texture {
	enum class Kind { Screen, Step, Image, GBuffer, None } kind = Kind::Screen;
	int index = 0;                   // Step 番号 / 画像を持つノード番号 / GBuffer の番号
	friend bool operator==(const Texture&, const Texture&) = default;
};

struct Step {
	enum class Kind { Stack, Filter, Bloom, AutoExposure, AntiAlias, MotionBlur, Shader } kind = Kind::Stack;
	int node = kNone;
	std::vector<Texture> textures;
	std::vector<PostOp> ops;         // Filter は [0] だけを使う
	int filter = 0;
	float scale = 1.0f;
	bool display = false;            // 入力が表示色
	PostNodeValues values{};
};

// Bit n = GBuffer の n 番目 (kGBufferOut の並び)。
enum Needs : unsigned { NeedsAlbedo = 1u, NeedsNormal = 2u, NeedsDepth = 64u };
inline constexpr int kGBufferAlbedo = 0;
inline constexpr int kGBufferParam = 5;
inline constexpr int kGBufferCount = static_cast<int>(std::size(postnode::kGBufferOut));

struct Preview { int node = kNone; Step step; };

struct Plan {
	std::vector<Step> steps;
	int output = kNone;              // 最後に描く Step。kNone なら SceneColor をそのまま見せる
	std::vector<char> used;          // ノードごと: 画面に影響するか
	std::vector<Preview> previews;
	int activeNodes = 0;
};

inline constexpr int kMaxFusedShaders = 4;   // 1 回の描画にまとめる自作ノード。変数の cbuffer が b10..b13

inline int CustomCount(const std::vector<PostOp>& ops){
	int count = 0;
	for(const PostOp& op : ops) count += static_cast<int>(op.Head.x) == POST_OP_CUSTOM;
	return count;
}

inline unsigned StepNeeds(const Step& step){
	unsigned needs = 0;
	for(const PostOp& op : step.ops){
		switch(static_cast<int>(op.Head.x)){
		case POST_OP_SRC_DEPTH: case POST_OP_FOG: needs |= NeedsDepth; break;
		case POST_OP_SRC_NORMAL: needs |= NeedsNormal; break;
		case POST_OP_SRC_ALBEDO: needs |= NeedsAlbedo; break;
		case POST_OP_SRC_GBUFFER: needs |= 1u << static_cast<int>(op.Head.y); break;
		case POST_OP_OUTLINE: needs |= NeedsDepth | NeedsNormal; break;
		default: break;
		}
	}
	if(step.kind == Step::Kind::Filter && step.filter == POST_FILTER_DEPTH_OF_FIELD) needs |= NeedsDepth;
	return needs;
}

class Compiler {
public:
	Compiler(const std::vector<Node>& nodes, int output, const Options& options)
		: m_nodes(nodes), m_options(options), m_memo(nodes.size()), m_state(nodes.size(), 0), m_uses(nodes.size(), 0){
		m_plan.used.assign(nodes.size(), 0);
		CountUses(output);

		Value result = Input(output, options.outputPin);
		if(result.domain == Domain::Linear){
			// トーンマップが無いグラフでも、画面には sRGB で出す。
			result = Append(std::move(result), Op(POST_OP_TONE_MAP, {3.0f}));
			result.domain = Domain::Display;
		}
		if(result.IsPlainTexture() && result.textures[0].kind == Texture::Kind::Step &&
			m_plan.steps[result.textures[0].index].scale == 1.0f){
			m_plan.output = result.textures[0].index;
		}
		else if(!(result.IsPlainTexture() && result.textures[0].kind == Texture::Kind::Screen)){
			m_plan.output = Emit(result, output);
		}
		if(options.previews) AddPreviews();
		for(std::size_t index = 0; index < nodes.size(); ++index) m_plan.activeNodes += m_plan.used[index];
	}

	Plan Take(){ return std::move(m_plan); }

private:
	struct Value {
		std::vector<PostOp> ops;
		std::vector<Texture> textures;
		int depth = 1;               // 計算の途中で積む色の最大数
		Domain domain = Domain::Data;
		bool IsPlainTexture() const { return ops.size() == 1 && static_cast<int>(ops[0].Head.x) == POST_OP_LOAD; }
	};

	static PostOp Op(int code, const PostNodeValues& v = {}, int argument = 0, int work = POST_WORK_AS_IS, int convert = 0){
		PostOp op{};
		op.Head = {static_cast<float>(code), static_cast<float>(argument), static_cast<float>(work), static_cast<float>(convert)};
		op.A = {v[0], v[1], v[2], v[3]};
		op.B = {v[4], v[5], v[6], v[7]};
		op.C = {v[8], v[9], v[10], v[11]};
		return op;
	}

	Value Load(Texture texture, Domain domain) const {
		Value value;
		value.ops.push_back(Op(POST_OP_LOAD));
		value.textures.push_back(texture);
		value.domain = domain;
		return value;
	}
	Value Screen() const { return Load({}, m_options.linear ? Domain::Linear : Domain::Display); }

	const Node* Find(int index) const {
		return index >= 0 && index < static_cast<int>(m_nodes.size()) ? &m_nodes[index] : nullptr;
	}
	int Source(const Node& node, std::size_t slot) const { return slot < node.inputs.size() ? node.inputs[slot] : kNone; }
	int Pin(const Node& node, std::size_t slot) const { return slot < node.outputs.size() ? node.outputs[slot] : 0; }
	Value In(const Node& node, std::size_t slot){ return Input(Source(node, slot), Pin(node, slot)); }
	bool IsGBuffer(int index) const {
		const Node* node = Find(index);
		return node && node->kind == PostNodeKind::GBuffer && !Bypassed(*node);
	}

	// 何も変えないノードか。
	bool Bypassed(const Node& node) const {
		const PostNodeType& type = PostNodeInfo(node.kind);
		if(!node.enabled || !node.ready || (m_options.sceneView && !type.sceneView)) return true;
		const auto& v = node.values;
		const auto zero = [](float value){ return std::abs(value) < 1.0e-5f; };
		const auto one = [&](float value){ return zero(value - 1.0f); };
		switch(node.kind){
		case PostNodeKind::Exposure: return zero(v[0]);
		case PostNodeKind::ColorAdjust: return one(v[0]) && one(v[1]) && zero(v[2]) && zero(v[3]) && zero(v[4]) && one(v[5]);
		case PostNodeKind::LiftGammaGain:
			return zero(v[0]) && zero(v[1]) && zero(v[2]) && one(v[4]) && one(v[5]) && one(v[6]) && one(v[8]) && one(v[9]) && one(v[10]);
		case PostNodeKind::ColorFilter: return zero(v[3]) || (one(v[0]) && one(v[1]) && one(v[2]));
		case PostNodeKind::GradientMap: return zero(v[3]);
		case PostNodeKind::Invert: case PostNodeKind::Lut: case PostNodeKind::Bloom: case PostNodeKind::Vignette:
		case PostNodeKind::ChromaticAberration: case PostNodeKind::MotionBlur: case PostNodeKind::FilmGrain: case PostNodeKind::Blur:
		case PostNodeKind::DirectionalBlur: case PostNodeKind::RadialBlur: case PostNodeKind::Sharpen: return zero(v[0]);
		case PostNodeKind::LensDistortion: return zero(v[0]) && one(v[1]);
		case PostNodeKind::DepthOfField: case PostNodeKind::Outline: return zero(v[3]);
		case PostNodeKind::Scanlines: return zero(v[1]);
		case PostNodeKind::Fog: return zero(v[2]);
		// TAA は自分で輪郭を締めるため、このノードの仕事が残らない。
		case PostNodeKind::AntiAliasing: return m_options.temporal || (v[0] < 0.5f && zero(v[1]));
		case PostNodeKind::ToneMap: return !m_options.linear;
		case PostNodeKind::Blend: return zero(v[1]) || Source(node, 1) == kNone;
		default: return false;
		}
	}

	void CountUses(int index){
		const Node* node = Find(index);
		if(!node) return;
		if(++m_uses[index] > 1) return;
		if(Bypassed(*node)){
			CountUses(Source(*node, 0));
			return;
		}
		for(const int input : node->inputs) CountUses(input);
	}

	static bool Fits(const Value& a, const Value& b, std::size_t extraOps){
		return a.ops.size() + b.ops.size() + extraOps <= POST_MAX_OPS && CustomCount(a.ops) + CustomCount(b.ops) <= kMaxFusedShaders &&
			a.textures.size() + b.textures.size() <= POST_MAX_TEXTURES && (std::max)(a.depth, b.depth + 1) <= POST_MAX_DEPTH;
	}

	// b の計算を a の後ろへつなぐ。結果は a, b の順に積まれる。
	static Value Concat(Value a, const Value& b){
		for(PostOp op : b.ops){
			const int code = static_cast<int>(op.Head.x);
			if(code == POST_OP_LOAD || code == POST_OP_SRC_IMAGE || code == POST_OP_LUT){
				const int slot = AddTexture(a, b.textures[static_cast<std::size_t>(op.Head.y)]);
				op.Head.y = static_cast<float>(slot);
			}
			a.ops.push_back(op);
		}
		a.depth = (std::max)(a.depth, b.depth + 1);
		return a;
	}

	static int AddTexture(Value& value, Texture texture){
		const auto found = std::find(value.textures.begin(), value.textures.end(), texture);
		if(found != value.textures.end()) return static_cast<int>(found - value.textures.begin());
		value.textures.push_back(texture);
		return static_cast<int>(value.textures.size()) - 1;
	}

	Value Append(Value value, const PostOp& op, int node = kNone){
		// 出力のトーンマップを足す分も残す。
		if(value.ops.size() + 2 > POST_MAX_OPS) value = Flatten(std::move(value), node);
		value.ops.push_back(op);
		return value;
	}

	int Emit(const Value& value, int node){
		Step step;
		step.kind = Step::Kind::Stack;
		step.node = node;
		step.textures = value.textures;
		step.ops = value.ops;
		return AddStep(std::move(step));
	}
	int AddStep(Step step){
		m_plan.steps.push_back(std::move(step));
		return static_cast<int>(m_plan.steps.size()) - 1;
	}

	// 途中の計算を 1 枚の絵にする。
	Value Flatten(Value value, int node){
		if(value.IsPlainTexture()) return value;
		return Load({Texture::Kind::Step, Emit(value, node)}, value.domain);
	}

	// 出力ごとに違う値なので、ノードの結果としては覚えない。Preview には先頭の出力を使う。
	Value GBuffer(int index, int pin){
		pin = std::clamp(pin, 0, kGBufferCount - 1);
		m_plan.used[index] = 1;
		const auto value = [](int channel){
			Value result;
			result.ops.push_back(Op(POST_OP_SRC_GBUFFER, {}, channel));
			result.domain = channel == kGBufferAlbedo ? Domain::Display : Domain::Data;
			return result;
		};
		m_memo[index] = value(kGBufferAlbedo);
		m_state[index] = 2;
		return value(pin);
	}

	Value Input(int index, int pin = 0){
		const Node* node = Find(index);
		if(!node) return Screen();
		if(IsGBuffer(index)) return GBuffer(index, pin);
		if(m_state[index] == 1) return Screen();   // 循環
		if(m_state[index] == 0){
			m_state[index] = 1;
			Value value = Evaluate(index, *node);
			if(m_options.separate && !Bypassed(*node)) value = Flatten(std::move(value), index);
			// 何度も使う結果は 1 回だけ計算する。
			if(m_uses[index] > 1 && (!value.textures.empty() || CustomCount(value.ops) > 0)) value = Flatten(std::move(value), index);
			m_memo[index] = std::move(value);
			m_state[index] = 2;
		}
		return m_memo[index];
	}

	// 表示色のまま使うと変わってしまう計算 (露出、色調整) はリニアで行う。
	static int Work(const Value& value){ return value.domain == Domain::Display ? POST_WORK_FROM_DISPLAY : POST_WORK_AS_IS; }

	Value Filter(int index, const Node& node, Value input, int filter, float scale, PostNodeValues values, int argument = 0){
		input = Flatten(std::move(input), Source(node, 0));
		Step step;
		step.kind = Step::Kind::Filter;
		step.node = index;
		step.textures = input.textures;
		step.filter = filter;
		step.scale = scale;
		step.ops.push_back(Op(0, values, argument));
		return Load({Texture::Kind::Step, AddStep(std::move(step))}, input.domain);
	}

	Value Evaluate(int index, const Node& node){
		if(Bypassed(node)) return In(node, 0);
		m_plan.used[index] = 1;
		const auto& v = node.values;
		const auto source = [&](int code, Domain domain){
			Value value;
			value.ops.push_back(Op(code, v));
			value.domain = domain;
			return value;
		};
		const auto simple = [&](int code, PostNodeValues values, bool linear = false){
			Value value = In(node, 0);
			const int work = linear ? Work(value) : POST_WORK_AS_IS;
			return Append(std::move(value), Op(code, values, 0, work), index);
		};

		switch(node.kind){
		case PostNodeKind::Depth: return source(POST_OP_SRC_DEPTH, Domain::Data);
		case PostNodeKind::Normal: return source(POST_OP_SRC_NORMAL, Domain::Data);
		case PostNodeKind::Albedo: return source(POST_OP_SRC_ALBEDO, Domain::Display);
		case PostNodeKind::Color: return source(POST_OP_SRC_COLOR, Domain::Display);
		case PostNodeKind::Gradient: return source(POST_OP_SRC_GRADIENT, Domain::Display);
		case PostNodeKind::Noise: return source(POST_OP_SRC_NOISE, Domain::Data);
		case PostNodeKind::Image: {
			Value value = source(POST_OP_SRC_IMAGE, Domain::Display);
			value.textures.push_back({Texture::Kind::Image, index});
			return value;
		}

		case PostNodeKind::Exposure: return simple(POST_OP_EXPOSURE, {std::exp2(std::clamp(v[0], -10.0f, 10.0f))}, true);
		case PostNodeKind::ColorAdjust: return simple(POST_OP_COLOR_ADJUST, v, true);
		case PostNodeKind::LiftGammaGain: return simple(POST_OP_LIFT_GAMMA_GAIN, v, true);
		case PostNodeKind::ColorFilter: return simple(POST_OP_COLOR_FILTER, v, true);
		case PostNodeKind::Vignette: return simple(POST_OP_VIGNETTE, v, true);
		case PostNodeKind::Fog: return simple(POST_OP_FOG, v, true);
		case PostNodeKind::Outline: return simple(POST_OP_OUTLINE, v, true);
		case PostNodeKind::Scanlines: return simple(POST_OP_SCANLINES, v, true);
		// 0..1 の表示色で考えるノード。HDR のまま来たら先に表示色へ直す。
		case PostNodeKind::Invert: return Shown(index, node, POST_OP_INVERT, v);
		case PostNodeKind::Posterize: return Shown(index, node, POST_OP_POSTERIZE, v);
		case PostNodeKind::GradientMap: return Shown(index, node, POST_OP_GRADIENT_MAP, v);
		case PostNodeKind::Threshold: {
			Value value = Shown(index, node, POST_OP_THRESHOLD, v);
			value.domain = Domain::Data;
			return value;
		}
		case PostNodeKind::FilmGrain: return Shown(index, node, POST_OP_FILM_GRAIN, v);
		case PostNodeKind::Dither: return Shown(index, node, POST_OP_DITHER, v);
		case PostNodeKind::Lut: {
			Value value = Displayed(In(node, 0), index);
			if(value.textures.size() >= POST_MAX_TEXTURES) value = Flatten(std::move(value), index);
			const int slot = AddTexture(value, {Texture::Kind::Image, index});
			return Append(std::move(value), Op(POST_OP_LUT, v, slot), index);
		}
		case PostNodeKind::ToneMap: {
			Value value = In(node, 0);
			if(value.domain != Domain::Linear) return value;   // 二重に掛けない
			value = Append(std::move(value), Op(POST_OP_TONE_MAP, v), index);
			value.domain = Domain::Display;
			return value;
		}

		case PostNodeKind::Bloom: return Bloom(index, node);
		case PostNodeKind::AutoExposure: {
			Value value = In(node, 0);
			if(value.domain != Domain::Linear) return value;
			value = Flatten(std::move(value), Source(node, 0));
			Step step;
			step.kind = Step::Kind::AutoExposure;
			step.node = index;
			step.textures = value.textures;
			step.values = v;
			return Pair(std::move(value), Load({Texture::Kind::Step, AddStep(std::move(step))}, Domain::Data), Op(POST_OP_SCALE_BY), index);
		}
		case PostNodeKind::DepthOfField: {
			Value sharp = Flatten(In(node, 0), Source(node, 0));
			const Value blurred = Filter(index, node, sharp, POST_FILTER_DEPTH_OF_FIELD, 0.5f, v);
			return Pair(std::move(sharp), blurred, Op(POST_OP_DOF_MIX, v), index);
		}

		case PostNodeKind::Blur: {
			const float scale = v[0] > 24.0f ? 0.25f : v[0] > 6.0f ? 0.5f : 1.0f;
			Value first = Filter(index, node, In(node, 0), POST_FILTER_BLUR, scale, {v[0], 1.0f, 0.0f});
			return Filter(index, node, std::move(first), POST_FILTER_BLUR, scale, {v[0], 0.0f, 1.0f});
		}
		case PostNodeKind::DirectionalBlur: {
			const float angle = v[1] * 0.01745329f;
			return Filter(index, node, In(node, 0), POST_FILTER_BLUR, 1.0f, {v[0], std::cos(angle), -std::sin(angle), 1.0f});
		}
		case PostNodeKind::RadialBlur: return Filter(index, node, In(node, 0), POST_FILTER_RADIAL_BLUR, 1.0f, v);
		case PostNodeKind::ChromaticAberration: return Filter(index, node, In(node, 0), POST_FILTER_CHROMATIC, 1.0f, v);
		case PostNodeKind::LensDistortion: return Filter(index, node, In(node, 0), POST_FILTER_LENS_DISTORTION, 1.0f, v);
		case PostNodeKind::Pixelate: return Filter(index, node, In(node, 0), POST_FILTER_PIXELATE, 1.0f, v);
		case PostNodeKind::Sharpen: return Filter(index, node, In(node, 0), POST_FILTER_SHARPEN, 1.0f, v);
		case PostNodeKind::MotionBlur: {
			Value input = Flatten(In(node, 0), Source(node, 0));
			Step step;
			step.kind = Step::Kind::MotionBlur;
			step.node = index;
			step.textures = input.textures;
			step.values = v;
			return Load({Texture::Kind::Step, AddStep(std::move(step))}, input.domain);
		}
		case PostNodeKind::AntiAliasing: {
			Value input = Flatten(Displayed(In(node, 0), index), Source(node, 0));
			Step step;
			step.kind = Step::Kind::AntiAlias;
			step.node = index;
			step.textures = input.textures;
			step.values = v;
			return Load({Texture::Kind::Step, AddStep(std::move(step))}, input.domain);
		}
		case PostNodeKind::Blend: {
			Value a = In(node, 0);
			Value b = In(node, 1);
			const bool masked = Source(node, 2) != kNone;
			const int convert = a.domain == Domain::Linear && b.domain == Domain::Display ? POST_CONVERT_TO_LINEAR
				: a.domain == Domain::Display && b.domain == Domain::Linear ? POST_CONVERT_TO_DISPLAY : POST_CONVERT_NONE;
			const PostOp op = Op(POST_OP_BLEND, v, masked ? 1 : 0, POST_WORK_AS_IS, convert);
			if(!masked) return Pair(std::move(a), b, op, index);
			Value mask = In(node, 2);
			if(!Fits(a, b, 2)){ a = Flatten(std::move(a), index); b = Flatten(std::move(b), index); }
			const Domain domain = a.domain;
			Value both = Concat(std::move(a), b);
			// Mask は 3 つ目に積む。
			if(both.ops.size() + mask.ops.size() + 2 > POST_MAX_OPS || both.textures.size() + mask.textures.size() > POST_MAX_TEXTURES ||
				mask.depth + 2 > POST_MAX_DEPTH || CustomCount(both.ops) + CustomCount(mask.ops) > kMaxFusedShaders) mask = Flatten(std::move(mask), index);
			if(both.ops.size() + 3 > POST_MAX_OPS || both.textures.size() + 1 > POST_MAX_TEXTURES){
				// ここまで大きいグラフでは A と B を先に絵にする。
				Value flatA = Flatten(In(node, 0), index);
				both = Concat(std::move(flatA), Flatten(In(node, 1), index));
			}
			const int depth = (std::max)(both.depth, mask.depth + 2);
			both = Concat(std::move(both), mask);
			both.depth = depth;
			both.ops.push_back(op);
			both.domain = domain;
			return both;
		}
		case PostNodeKind::Shader: {
			if(auto fused = Fuse(index, node)) return std::move(*fused);
			Step step;
			step.kind = Step::Kind::Shader;
			step.node = index;
			step.scale = std::clamp(node.scale, 0.1f, 1.0f);
			step.display = !m_options.linear;
			Domain domain = step.display ? Domain::Display : Domain::Linear;
			for(std::size_t slot = 0; slot < node.inputs.size(); ++slot){
				// GBuffer は写しを作らず、元のテクスチャをそのまま渡す。
				if(IsGBuffer(node.inputs[slot]) && !(node.pixel && Pin(node, slot) == kGBufferParam)){   // Param は整数なので、色として読むノードには写しを渡す
					const int channel = std::clamp(Pin(node, slot), 0, kGBufferCount - 1);
					if(slot == 0) domain = GBuffer(node.inputs[slot], channel).domain;
					else GBuffer(node.inputs[slot], channel);
					step.display = slot == 0 ? true : step.display;
					step.textures.push_back({Texture::Kind::GBuffer, channel});
					continue;
				}
				// 2 つ目以降のつながっていない入力は空のまま (Shader では 0 が読める)。
				if(slot > 0 && node.inputs[slot] == kNone){
					step.textures.push_back({Texture::Kind::None, 0});
					continue;
				}
				const Value input = Flatten(In(node, slot), index);
				step.textures.push_back(input.textures[0]);
				if(slot == 0){
					domain = input.domain;
					step.display = input.domain != Domain::Linear;
				}
			}
			return Load({Texture::Kind::Step, AddStep(std::move(step))}, domain);
		}
		default: return In(node, 0);
		}
	}

	// 自作ノードを命令の 1 つにする。入力を順に積み、1 つにまとめる。できない形なら空。
	std::optional<Value> Fuse(int index, const Node& node){
		const std::size_t count = node.inputs.size();
		if(!m_options.fuseShaders || m_options.separate || !node.pixel || node.scale < 1.0f || count == 0 || count > POST_MAX_DEPTH) return std::nullopt;
		std::vector<Value> values;
		for(std::size_t slot = 0; slot < count; ++slot){
			if(slot > 0 && node.inputs[slot] == kNone){
				Value black;
				black.ops.push_back(Op(POST_OP_SRC_COLOR));
				values.push_back(std::move(black));
			}
			else values.push_back(In(node, slot));
		}
		// 上限を超えるなら、長い入力から先に絵にする。
		for(;;){
			std::size_t ops = 1, textures = 0;
			int custom = 1, depth = 1;
			for(std::size_t slot = 0; slot < count; ++slot){
				ops += values[slot].ops.size();
				textures += values[slot].textures.size();
				custom += CustomCount(values[slot].ops);
				depth = (std::max)(depth, values[slot].depth + static_cast<int>(slot));
			}
			if(ops + 1 <= POST_MAX_OPS && textures <= POST_MAX_TEXTURES && custom <= kMaxFusedShaders && depth <= POST_MAX_DEPTH) break;
			const auto longest = std::max_element(values.begin(), values.end(), [](const Value& a, const Value& b){ return a.ops.size() < b.ops.size(); });
			if(longest->ops.size() <= 1) return std::nullopt;
			*longest = Flatten(std::move(*longest), index);
		}
		Value result = std::move(values[0]);
		int depth = result.depth;
		for(std::size_t slot = 1; slot < count; ++slot){
			depth = (std::max)(depth, values[slot].depth + static_cast<int>(slot));
			result = Concat(std::move(result), values[slot]);
		}
		result.depth = depth;
		result.ops.push_back(Op(POST_OP_CUSTOM, {}, index, POST_WORK_AS_IS, static_cast<int>(count)));
		return result;
	}

	// HDR なら「トーンマップなしの表示色」にする。
	Value Displayed(Value value, int index){
		if(value.domain != Domain::Linear) return value;
		value = Append(std::move(value), Op(POST_OP_TONE_MAP, {3.0f}), index);
		value.domain = Domain::Display;
		return value;
	}
	Value Shown(int index, const Node& node, int code, const PostNodeValues& values){
		return Append(Displayed(In(node, 0), index), Op(code, values), index);
	}

	// a と b を積んで op で 1 つにまとめる。
	Value Pair(Value a, Value b, const PostOp& op, int index){
		if(!Fits(a, b, 2)) b = Flatten(std::move(b), index);
		if(!Fits(a, b, 2)) a = Flatten(std::move(a), index);
		const Domain domain = a.domain;
		Value value = Concat(std::move(a), b);
		value.ops.push_back(op);
		value.domain = domain;
		return value;
	}

	Value Bloom(int index, const Node& node){
		const auto& v = node.values;
		Value input = In(node, 0);
		// 露出だけが掛かっているなら、(色 + 光) x 露出 = 色 x 露出 + 光 x 露出 なので、元の絵から光を取れる。
		std::vector<PostOp> later;
		float exposure = 1.0f;
		while(later.size() < 8 && input.ops.size() > 1 && static_cast<int>(input.ops.back().Head.x) == POST_OP_EXPOSURE &&
			static_cast<int>(input.ops.back().Head.z) == POST_WORK_AS_IS){
			exposure *= input.ops.back().A.x;
			later.insert(later.begin(), input.ops.back());
			input.ops.pop_back();
		}
		if(!input.IsPlainTexture()){
			input.ops.insert(input.ops.end(), later.begin(), later.end());
			later.clear();
			exposure = 1.0f;
			input = Flatten(std::move(input), Source(node, 0));
		}
		Step step;
		step.kind = Step::Kind::Bloom;
		step.node = index;
		step.textures = input.textures;
		step.values = v;
		step.values[3] = exposure;
		Value value = Pair(std::move(input), Load({Texture::Kind::Step, AddStep(std::move(step))}, Domain::Linear), Op(POST_OP_BLOOM_ADD, v), index);
		value.ops.insert(value.ops.end(), later.begin(), later.end());
		return value;
	}

	void AddPreviews(){
		for(std::size_t index = 0; index < m_nodes.size(); ++index){
			if(!m_plan.used[index] || m_state[index] != 2) continue;
			Preview preview;
			preview.node = static_cast<int>(index);
			preview.step.node = preview.node;
			preview.step.ops = m_memo[index].ops;
			preview.step.textures = m_memo[index].textures;
			preview.step.display = m_memo[index].domain != Domain::Linear;
			m_plan.previews.push_back(std::move(preview));
		}
	}

	const std::vector<Node>& m_nodes;
	Options m_options;
	std::vector<Value> m_memo;
	std::vector<char> m_state;           // 0: 未計算、1: 計算中、2: 済み
	std::vector<int> m_uses;
	Plan m_plan;
};

// output: ScreenOutput につながるノード番号 (kScreen / kNone なら ScreenInput をそのまま使う)。
inline Plan Compile(const std::vector<Node>& nodes, int output, const Options& options = {}){
	return Compiler(nodes, output, options).Take();
}

} // namespace postgraph
