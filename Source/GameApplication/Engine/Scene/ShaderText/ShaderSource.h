// =======================================================================
//
// ShaderSource.h
//
// HLSL の #include を自分で展開して 1 本の文字列にする (std のみ)。
// D3DCompile に渡すのはこの 1 本だけなので、文字列が変われば中身が変わったと分かる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <string_view>

namespace shadertext {

inline std::uint64_t HashText(std::string_view text){
	std::uint64_t hash = 14695981039346656037ull;
	for(const char c : text) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
	return hash;
}

// Source/Shader からの相対パス ("PostGraph/PostStack.hlsli") を読む。無ければ false。
using Reader = std::function<bool(const std::string& path, std::string& text)>;

class Expander {
public:
	explicit Expander(Reader read) : m_read(std::move(read)){}

	std::string out;
	std::string error;

	void Reset(std::string first){
		out = std::move(first);
		error.clear();
		m_included.clear();
		m_open.clear();
	}

	// path の代わりに text を入れる。
	void Replace(const std::string& path, std::string text){
		m_replacedPath = path;
		m_replacedText = std::move(text);
	}

	bool Read(const std::string& path, std::string& text){
		if(m_read(path, text)) return true;
		if(error.empty()) error = "cannot read Source/Shader/" + path;
		return false;
	}

	// どのファイルも、効くのは 1 回だけ。#if の中の #include は無効かもしれないので、次に来た時にもう一度展開する
	// (二重に効かないよう、ファイルごとの印で包む)。
	void Include(const std::string& path){
		if(m_included.contains(path) || !m_open.insert(path).second) return;
		if(m_conditional == 0) m_included.insert(path);
		char mark[40]{};
		std::snprintf(mark, sizeof(mark), "SHADER_ONCE_%016llx", static_cast<unsigned long long>(HashText(path)));
		out += std::string("#ifndef ") + mark + "\n#define " + mark + "\n";
		if(!m_replacedPath.empty() && path == m_replacedPath) out += "#line 1 \"generated\"\n" + m_replacedText;
		else if(std::string text; Read(path, text)) Append(path, text, [&](const std::string& included){ Include(included); });
		out += "\n#endif\n";
		m_open.erase(path);
	}

	template<class OnInclude>
	void Append(const std::string& path, const std::string& text, OnInclude&& include){
		out += "#line 1 \"" + path + "\"\n";
		int number = 0;
		// ファイル全体を包む #ifndef 印 / #define 印 は、条件に数えない。
		const int outer = m_conditional;
		int depth = 0;
		int directives = 0;
		bool guarded = false;
		std::string guard;
		for(std::size_t at = 0; at < text.size();){
			std::size_t end = text.find('\n', at);
			if(end == std::string::npos) end = text.size();
			std::string_view line(text.data() + at, end - at);
			if(!line.empty() && line.back() == '\r') line.remove_suffix(1);
			++number;
			at = end + 1;
			if(const std::string_view directive = Directive(line); !directive.empty()){
				++directives;
				if(directive.starts_with("if")){
					++depth;
					if(directives == 1 && directive.starts_with("ifndef ")) guard = Word(directive.substr(7));
				}
				else if(directive.starts_with("endif")) --depth;
				else if(directives == 2 && directive.starts_with("define ")) guarded = !guard.empty() && Word(directive.substr(7)) == guard;
			}
			if(const std::string included = IncludedPath(line); !included.empty()){
				m_conditional = outer + (std::max)(0, depth - (guarded ? 1 : 0));
				include(Join(Directory(path), included));
				m_conditional = outer;
				out += "#line " + std::to_string(number + 1) + " \"" + path + "\"\n";
				continue;
			}
			if(line.find("#pragma once") != std::string_view::npos) continue;
			out.append(line);
			out += '\n';
		}
	}

	static std::string Directory(const std::string& path){
		const std::size_t slash = path.find_last_of('/');
		return slash == std::string::npos ? std::string{} : path.substr(0, slash + 1);
	}
	static std::string Join(const std::string& directory, std::string path){
		std::string base = directory;
		for(char& c : path) if(c == '\\') c = '/';
		while(path.starts_with("../") || path.starts_with("./")){
			if(path.starts_with("./")){ path.erase(0, 2); continue; }
			path.erase(0, 3);
			base = base.empty() ? base : Directory(base.substr(0, base.size() - 1));
		}
		return base + path;
	}
	// #include "x" の行なら x。
	static std::string IncludedPath(std::string_view line){
		const std::size_t start = line.find_first_not_of(" \t");
		if(start == std::string_view::npos || line[start] != '#') return {};
		const std::size_t word = line.find_first_not_of(" \t", start + 1);
		if(word == std::string_view::npos || line.substr(word, 7) != "include") return {};
		const std::size_t open = line.find('"', word);
		const std::size_t close = open == std::string_view::npos ? open : line.find('"', open + 1);
		return close == std::string_view::npos ? std::string{} : std::string(line.substr(open + 1, close - open - 1));
	}

private:
	// 前処理の行なら # の後ろ。
	static std::string_view Directive(std::string_view line){
		std::size_t at = line.find_first_not_of(" \t");
		if(at == std::string_view::npos || line[at] != '#') return {};
		at = line.find_first_not_of(" \t", at + 1);
		return at == std::string_view::npos ? std::string_view{} : line.substr(at);
	}
	static std::string Word(std::string_view text){
		const std::size_t start = text.find_first_not_of(" \t");
		if(start == std::string_view::npos) return {};
		return std::string(text.substr(start, text.find_first_of(" \t/", start) - start));
	}

	Reader m_read;
	std::set<std::string> m_included;
	std::set<std::string> m_open;        // 展開の途中 (互いに #include するファイルで止まらなくならないように)
	int m_conditional = 0;               // 今の #include を囲む #if の数
	std::string m_replacedPath;
	std::string m_replacedText;
};

} // namespace shadertext
