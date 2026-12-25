// =======================================================================
//
// PostGraphShaderSource.h
//
// 描画手順 1 つ (Step::Kind::Stack) → その並び専用の HLSL (std のみ)。
//
//   ・ノードの Shader (Nodes/*.hlsli と自作ノード) を順に呼ぶだけの一直線の main を作る。
//     どのノードかを選ぶ所は HLSL のコンパイラが消し、ノードをまたいで計算をまとめる。
//   ・調整値は cbuffer のまま。値を動かしても作り直さない。作り直すのは並びが変わった時だけ。
//   ・#include は自分で展開する。D3DCompile に渡すのは 1 本の文字列で、これが変われば中身が変わったと分かる。
//
// =======================================================================
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "PostGraphCompiler.h"
#include "Scene/ShaderText/ShaderSource.h"

namespace postgraph {

// 値で中身が変わらないように見えて、決めておくと速くなる選択肢 (トーンマップの種類など)。
inline bool FixedMode(int code){ return code == POST_OP_TONE_MAP || code == POST_OP_BLEND; }

// 同じ文字列なら同じ Shader でよい。元の HLSL が無くても作れる (書き出したゲームが保存済みの Shader を探す鍵)。
inline std::string ShaderKey(const Step& step, const std::vector<Node>& nodes){
	std::string key = "v1";
	for(const PostOp& op : step.ops){
		const int code = static_cast<int>(op.Head.x);
		key += "|" + std::to_string(code);
		if(code == POST_OP_CUSTOM) key += ":" + nodes[static_cast<std::size_t>(op.Head.y)].shader;
		else if(op.Head.y != 0.0f) key += "," + std::to_string(static_cast<int>(op.Head.y));
		if(op.Head.z != 0.0f) key += "w" + std::to_string(static_cast<int>(op.Head.z));
		if(op.Head.w != 0.0f) key += "c" + std::to_string(static_cast<int>(op.Head.w));
		if(FixedMode(code)) key += "m" + std::to_string(static_cast<int>(op.A.x));
	}
	return key;
}

using ShaderReader = shadertext::Reader;
// 自作ノードのファイル名 (拡張子なし) → 相対パス。無ければ空。
using ShaderLocator = std::function<std::string(const std::string& name)>;

// 作った HLSL を読みやすくするための名前。
inline std::string OpName(int code){
#define POST_OP_NAME(name) case name: return #name;
	switch(code){
	POST_OP_NAME(POST_OP_LOAD)
	POST_OP_NAME(POST_OP_SRC_DEPTH)
	POST_OP_NAME(POST_OP_SRC_NORMAL)
	POST_OP_NAME(POST_OP_SRC_ALBEDO)
	POST_OP_NAME(POST_OP_SRC_COLOR)
	POST_OP_NAME(POST_OP_SRC_GRADIENT)
	POST_OP_NAME(POST_OP_SRC_NOISE)
	POST_OP_NAME(POST_OP_SRC_IMAGE)
	POST_OP_NAME(POST_OP_SRC_GBUFFER)
	POST_OP_NAME(POST_OP_EXPOSURE)
	POST_OP_NAME(POST_OP_COLOR_ADJUST)
	POST_OP_NAME(POST_OP_LIFT_GAMMA_GAIN)
	POST_OP_NAME(POST_OP_COLOR_FILTER)
	POST_OP_NAME(POST_OP_TONE_MAP)
	POST_OP_NAME(POST_OP_INVERT)
	POST_OP_NAME(POST_OP_POSTERIZE)
	POST_OP_NAME(POST_OP_GRADIENT_MAP)
	POST_OP_NAME(POST_OP_THRESHOLD)
	POST_OP_NAME(POST_OP_LUT)
	POST_OP_NAME(POST_OP_VIGNETTE)
	POST_OP_NAME(POST_OP_FILM_GRAIN)
	POST_OP_NAME(POST_OP_OUTLINE)
	POST_OP_NAME(POST_OP_SCANLINES)
	POST_OP_NAME(POST_OP_DITHER)
	POST_OP_NAME(POST_OP_FOG)
	POST_OP_NAME(POST_OP_CUSTOM)
	POST_OP_NAME(POST_OP_BLEND)
	POST_OP_NAME(POST_OP_BLOOM_ADD)
	POST_OP_NAME(POST_OP_DOF_MIX)
	POST_OP_NAME(POST_OP_SCALE_BY)
	default: return std::to_string(code);
	}
#undef POST_OP_NAME
}

class ShaderWriter {
public:
	ShaderWriter(ShaderReader read, ShaderLocator locate) : m_text(std::move(read)), m_locate(std::move(locate)){}

	// 失敗なら空。error に理由が入る。
	std::string Write(const Step& step, const std::vector<Node>& nodes, std::string& error){
		m_text.Reset("// " + ShaderKey(step, nodes) + "\n#define POST_FUSED 1\n");
		Include("PostGraph/PostStack.hlsli");
		Include("PostGraph/PostNode.hlsli");

		std::string body = "float4 main(PS_IN In) : SV_Target\n{\n    PostStack stack = BeginStack();\n    float2 uv = In.TexCoord;\n    float2 pixel = In.Position.xy;\n    PostOp op;\n";
		int depth = 0;
		int custom = 0;
		for(std::size_t index = 0; index < step.ops.size(); ++index){
			const PostOp& op = step.ops[index];
			const int code = static_cast<int>(op.Head.x);
			const int slot = static_cast<int>(op.Head.y);
			const int inputs = static_cast<int>(op.Head.w);
			if(code == POST_OP_CUSTOM){
				const std::string space = "Node" + std::to_string(custom);
				const std::string& shader = nodes[static_cast<std::size_t>(slot)].shader;
				int arguments = inputs;
				if(!AddCustom(shader, space, custom++, arguments)) break;
				body += "    // " + shader + "\n";
				// 一番上の色が最後の入力。その前の入力は、その下に順に積まれている。
				body += "    stack.top = float4(" + space + "::PixelNode(";
				for(int input = 0; input < arguments; ++input){
					if(input >= inputs){ body += "(float3) 0.0f, "; continue; }   // 使われず、ピンにならなかった入力
					body += (input + 1 == inputs ? std::string("stack.top") : "stack.below" + std::to_string(depth - inputs + 1 + input)) + ".rgb, ";
				}
				body += "uv), 1.0f);\n";
				if(inputs > 1) body += "    stack.depth -= " + std::to_string(inputs - 1) + ";\n";
				depth -= inputs - 1;
				continue;
			}
			body += "    op = PostOps[" + std::to_string(index) + "];\n";
			if(FixedMode(code)) body += "    op.A.x = " + std::to_string(static_cast<int>(op.A.x)) + ";\n";
			body += "    RunNode(stack, op, " + OpName(code) + ", " + std::to_string(slot) + ", " +
				std::to_string(static_cast<int>(op.Head.z)) + ", " + std::to_string(inputs) + ", uv, pixel);\n";
			if(code < 20) ++depth;
			else if(code >= POST_OP_BLEND) depth -= code == POST_OP_BLEND && slot > 0 ? 2 : 1;
		}
		m_text.out += "#line 1 \"generated main\"\n" + body + "    return EndStack(stack);\n}\n";
		error = m_text.error;
		return m_text.error.empty() ? m_text.out : std::string{};
	}

private:
	using Expander = shadertext::Expander;
	void Include(const std::string& path){ m_text.Include(path); }

	// 名前がぶつからないよう、ノードごとに名前空間と変数の cbuffer を分ける。
	bool AddCustom(const std::string& name, const std::string& space, int index, int& arguments){
		const std::string path = m_locate(name);
		std::string text;
		if(path.empty()){
			if(m_text.error.empty()) m_text.error = "no source for the node shader '" + name + "' in Source/Shader";
			return false;
		}
		if(!m_text.Read(path, text)) return false;
		// PIXEL_NODE_n の n が、PixelNode に渡す色の数。
		const std::size_t macro = text.find("\nPIXEL_NODE_");
		const char digit = macro == std::string::npos || macro + 12 >= text.size() ? 0 : text[macro + 12];
		if(digit < '1' || digit > '4' || text.find("register(t") != std::string::npos || text.find("register(s") != std::string::npos){
			if(m_text.error.empty()) m_text.error = path + " reads textures itself, so it stays a draw pass of its own";
			return false;
		}
		arguments = digit - '0';
		// 共通の計算は名前空間の外へ 1 回だけ置く。
		for(std::size_t at = 0; at < text.size();){
			const std::size_t end = (std::min)(text.find('\n', at), text.size());
			if(const std::string included = Expander::IncludedPath(std::string_view(text).substr(at, end - at)); !included.empty()) Include(Expander::Join(Expander::Directory(path), included));
			at = end + 1;
		}
		m_text.out += "#undef NODE_SLOT\n#define NODE_SLOT b" + std::to_string(10 + index) + "\nnamespace " + space + "\n{\n";
		m_text.Append(path, text, [](const std::string&){});
		m_text.out += "}\n";
		return true;
	}

	ShaderLocator m_locate;
	shadertext::Expander m_text;
};

} // namespace postgraph
