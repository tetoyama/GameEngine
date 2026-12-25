// =======================================================================
//
// MaterialGraphSource.h
//
// 材質グラフ + 描画の種類 → その材質専用の HLSL と、Shader を見分ける鍵 (std のみ)。
//
// =======================================================================
#pragma once

#include <cstdio>
#include <string>

#include "MaterialGraph.h"
#include "Scene/ShaderText/ShaderSource.h"

namespace matgraph {

// 頂点の Shader か (名前が VS で終わる)。
inline bool IsVertexBase(const std::string& base){ return base.ends_with("VS"); }

// base: 差し込む先。"GBufferPS"、"StaticBatchGBufferPS"、"shadowPS"、"AutoGen/ForwardRenderingPS_1"、"commonVS" など。
inline std::string ShaderKey(const Program& program, const std::string& base){
	char hash[24]{};
	std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(shadertext::HashText(IsVertexBase(base) ? program.vertexCode : program.code)));
	return "mg1|" + base + "|" + hash;
}

inline std::string ShaderSource(const Program& program, const std::string& base, const shadertext::Reader& read, std::string& error){
	shadertext::Expander text(read);
	const bool vertex = IsVertexBase(base);
	text.Reset("// " + ShaderKey(program, base) + (vertex ? "\n#define MATERIAL_GRAPH_VERTEX 1\n" : "\n#define MATERIAL_GRAPH 1\n"));
	text.Replace("MaterialGraph/Generated.hlsli", vertex ? program.vertexCode : program.code);
	text.Include(base + ".hlsl");
	error = text.error;
	return error.empty() ? std::move(text.out) : std::string{};
}

} // namespace matgraph
