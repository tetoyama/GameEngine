// =======================================================================
//
// GeneratedShaderLibrary.h
//
// グラフから作った Shader の置き場 (材質グラフは頂点の Shader も作る)。ポストエフェクトと材質のグラフが共有する。
//
//   ・鍵が同じなら同じ Shader。鍵は元の HLSL が無くても作れる物にする (書き出したゲームは保存済みの物だけで動く)。
//   ・Find は待たない。まだ無ければ裏でコンパイルを始めて nullptr を返す。wait = true ならその場で作る。
//   ・できた物は Library/<folder> に保存し、次からはコンパイルしない。
//   ・元の HLSL が変われば作り直す。その間は前の Shader を使い続ける。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "Graphics/ShaderCompileBatch.h"

class DebugLogService;

class GeneratedShaderLibrary {
public:
	// 展開し終えた HLSL を返す。失敗なら空で、error に理由。
	using Writer = std::function<std::string(std::string& error)>;

	// folder: Library の中の保存先。label: ログに出す名前。
	GeneratedShaderLibrary(const wchar_t* folder, std::string label) : m_folder(folder), m_label(std::move(label)){}

	void SourceChanged(){ m_sourceChanged = true; }
	// Frame の先頭で呼ぶ。できた Shader を受け取り、溜まった要求を始める。結果 (失敗も) を受け取ったら true。
	bool Update(ID3D11Device* device, DebugLogService* debug);
	bool Ready() const noexcept { return m_device != nullptr; }
	Microsoft::WRL::ComPtr<ID3D11PixelShader> Find(const std::string& key) const;
	Microsoft::WRL::ComPtr<ID3D11PixelShader> Find(const std::string& key, const Writer& writer, bool wait = false);
	Microsoft::WRL::ComPtr<ID3D11VertexShader> FindVertex(const std::string& key, const Writer& writer, bool wait = false);
	bool Failed(const std::string& key) const;
	// 最後のコンパイルエラー。無ければ空。
	const std::string& Error(const std::string& key) const;

	// その場でコンパイルして cache へ書く (書き出し用、Device は使わない)。作ったら true。
	static bool Precompile(const std::string& key, const Writer& writer, const std::filesystem::path& cache, std::vector<std::string>& errors, bool vertex = false);
	// Source/Shader からの相対パスを読む。
	static bool ReadSource(const std::string& path, std::string& text);

private:
	struct Entry {
		Writer writer;                         // 作り直し用
		std::uint64_t content = 0;             // 展開した HLSL の Hash
		bool vertex = false;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;
		std::string error;
		bool failed = false;
		bool Made() const noexcept { return shader || vertexShader; }
	};
	Entry& FindEntry(const std::string& key, const Writer& writer, bool wait, bool vertex);
	bool Create(Entry& entry, const void* bytes, std::size_t size);
	void Request(const std::string& key, Entry& entry, bool wait);
	bool Accept(const std::string& key, Entry& entry, bool ok, const std::vector<char>& bytecode, const std::string& error);
	std::filesystem::path CacheRoot() const;

	std::wstring m_folder;
	std::string m_label;
	std::unordered_map<std::string, Entry> m_entries;
	std::vector<graphics::ShaderCompileRequest> m_pending;
	std::unique_ptr<graphics::ShaderCompileBatch> m_batch;
	ID3D11Device* m_device = nullptr;
	DebugLogService* m_debug = nullptr;
	bool m_sourceChanged = false;
};
