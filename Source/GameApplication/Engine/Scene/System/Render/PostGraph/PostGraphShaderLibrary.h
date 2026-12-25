// =======================================================================
//
// PostGraphShaderLibrary.h
//
// ポストエフェクトのグラフから作った Shader の置き場 (Library/PostGraph)。
// 保存・裏でのコンパイル・作り直しは GeneratedShaderLibrary が行う。まだ無い間は PostStackPS で描く。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "Scene/PostGraph/PostGraphShaderSource.h"
#include "System/Render/GeneratedShaderLibrary.h"

class DebugLogService;

class PostGraphShaderLibrary {
public:
	// Source/Shader のどれかが変わった (AssetHotReloadService から)。
	void SourceChanged(){ m_library.SourceChanged(); }
	// Frame の先頭で呼ぶ。できた Shader を受け取り、溜まった要求を始める。
	void Update(ID3D11Device* device, DebugLogService* debug){ (void)m_library.Update(device, debug); }
	// request が false なら、できている物を探すだけ。
	Microsoft::WRL::ComPtr<ID3D11PixelShader> Find(const postgraph::Step& step, const std::vector<postgraph::Node>& nodes, bool request = true);
	// 作れないと分かっている (コンパイルエラーなど) 並びか。
	bool Failed(const postgraph::Step& step, const std::vector<postgraph::Node>& nodes) const { return m_library.Failed(postgraph::ShaderKey(step, nodes)); }
	std::string Source(const postgraph::Step& step, const std::vector<postgraph::Node>& nodes) const;

	// 書き出しの時に、足りない物をまとめて作る。作った数を返す。
	static int Precompile(const std::vector<postgraph::Plan>& plans, const std::vector<postgraph::Node>& nodes,
		const std::filesystem::path& cache, std::vector<std::string>& errors);

private:
	GeneratedShaderLibrary m_library{L"PostGraph", "Post-process graph"};
};
