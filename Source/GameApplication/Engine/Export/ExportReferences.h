// =======================================================================
//
// ExportReferences.h
//
// ゲームの書き出しで、Project の外 (Engine 同梱) の資産のうち何が使われているかをファイルの中身から集める。
// 書式を解釈せず "Asset/..." の並びを拾うので、Scene / Prefab / Material / Input / DLL の文字列に同じ関数が使える。
// OS / Engine Service に依存しない (Tests/GameExportSmokeTest.cpp が単体で使う)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace gameexport {

inline std::string LowerAscii(std::string text){
	for(char& c : text) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	return text;
}

inline std::string Extension(std::string_view path){
	const size_t dot = path.find_last_of('.');
	const size_t slash = path.find_last_of("/\\");
	if(dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) return {};
	return LowerAscii(std::string(path.substr(dot)));
}

inline bool EndsText(char c){
	return static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '\'' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?';
}

// 内容から "Asset/..." を拾う。区切りは / と \ (YAML の \\ も) を '/' 1 つに直す。
// 引用符の無い YAML では値の終わりが決まらないので、exists が true になるまで後ろの区切りで縮める。
// どこまで縮めても無ければ missing へ (拡張子のあるものだけ、引用符・行末までの形で)。
inline std::set<std::string> CollectAssetPaths(std::string_view text, const std::function<bool(const std::string&)>& exists,
	std::set<std::string>* missing = nullptr){
	std::set<std::string> found;
	constexpr std::string_view kRoot = "Asset";
	for(size_t at = text.find(kRoot); at != std::string_view::npos; at = text.find(kRoot, at + 1)){
		if(at > 0){
			const char before = text[at - 1];
			if((before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9') || before == '_') continue;
		}
		size_t cursor = at + kRoot.size();
		if(cursor >= text.size() || (text[cursor] != '/' && text[cursor] != '\\')) continue;
		std::string path(kRoot);
		for(; cursor < text.size() && !EndsText(text[cursor]) && path.size() < 512; ++cursor){
			const char c = text[cursor] == '\\' ? '/' : text[cursor];
			if(c == '/' && path.back() == '/') continue;
			path += c;
		}
		const std::string whole = path;
		bool resolved = false;
		while(path.size() > kRoot.size() + 1){
			if(exists(path)){
				found.insert(path);
				resolved = true;
				break;
			}
			const size_t cut = path.find_last_of(" ,}]):;#");
			if(cut == std::string::npos || cut <= kRoot.size()) break;
			path.resize(cut);
		}
		if(!resolved && missing){
			const std::string extension = Extension(whole);
			if(extension.size() >= 3 && extension.size() <= 13 && extension.find(' ') == std::string::npos) missing->insert(whole);
		}
	}
	return found;
}

// モデル (.fbx / .obj / .mtl / .gltf) が参照する画像・.mtl・.bin のファイル名 (フォルダは書き出した人の環境のものなので捨てる)。
inline std::set<std::string> CollectSiblingNames(std::string_view content){
	std::set<std::string> names;
	const std::string lower = LowerAscii(std::string(content));
	for(const std::string_view extension : { ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".tif", ".mtl", ".bin" }){
		for(size_t at = lower.find(extension); at != std::string::npos; at = lower.find(extension, at + 1)){
			const size_t end = at + extension.size();
			if(end < lower.size() && ((lower[end] >= 'a' && lower[end] <= 'z') || (lower[end] >= '0' && lower[end] <= '9'))) continue;
			size_t begin = at;
			while(begin > 0 && at - begin < 200 && !EndsText(content[begin - 1]) && content[begin - 1] != '/' && content[begin - 1] != '\\' &&
				content[begin - 1] != ':') --begin;
			std::string name(content.substr(begin, end - begin));
			// "map_Kd wood floor.png": どこからが名前か分からないので、前の語を落とした形も候補にする。
			for(;;){
				if(name.size() > extension.size()) names.insert(name);
				const size_t space = name.find(' ');
				if(space == std::string::npos) break;
				name.erase(0, space + 1);
			}
		}
	}
	return names;
}

// exe / dll (x64) が起動時に必要とする DLL の名前。遅延読み込みは含まない。x64 の PE でなければ空。
inline std::set<std::string> CollectImportedDlls(std::string_view image){
	std::set<std::string> names;
	auto read = [&](size_t at, auto& value){
		if(at > image.size() || image.size() - at < sizeof(value)) return false;
		std::memcpy(&value, image.data() + at, sizeof(value));
		return true;
	};
	std::uint32_t header = 0, signature = 0, table = 0;
	std::uint16_t sections = 0, optionalSize = 0, magic = 0;
	if(!image.starts_with("MZ") || !read(0x3C, header) || !read(header, signature) || signature != 0x4550 || !read(header + 6, sections) ||
		!read(header + 20, optionalSize) || !read(header + 24, magic) || magic != 0x20B || !read(header + 24 + 120, table) || table == 0) return names;
	auto offset = [&](std::uint32_t address) -> size_t {
		for(size_t i = 0, at = size_t{header} + 24 + optionalSize; i < sections; ++i, at += 40){
			std::uint32_t start = 0, size = 0, raw = 0;
			if(read(at + 12, start) && read(at + 16, size) && read(at + 20, raw) && address >= start && address - start < size) return size_t{raw} + (address - start);
		}
		return image.size();
	};
	for(size_t at = offset(table);; at += 20){
		std::uint32_t name = 0;
		if(!read(at + 12, name) || name == 0) break;
		const size_t begin = offset(name), end = image.find('\0', begin);
		if(begin >= image.size() || end == std::string_view::npos) break;
		names.insert(LowerAscii(std::string(image.substr(begin, end - begin))));
	}
	return names;
}

// Effekseer のファイルが、この名前のファイルを使うか (中の相対パスは UTF-16)。
inline bool EffectMentions(std::string_view effect, std::string_view fileName){
	std::string wide;
	for(const char c : fileName){ wide += c; wide += '\0'; }
	return !fileName.empty() && (effect.find(wide) != std::string_view::npos || effect.find(fileName) != std::string_view::npos);
}

// 権利の確認が要る種類か (画像・音・モデル・エフェクト・フォント)。
inline bool NeedsOrigin(std::string_view extension){
	static const std::set<std::string, std::less<>> kMedia = { ".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp", ".hdr", ".exr", ".wav", ".mp3", ".ogg", ".flac",
		".fbx", ".obj", ".gltf", ".glb", ".pmx", ".x", ".dae", ".efk", ".efkefc", ".efkmodel", ".ttf", ".ttc", ".otf" };
	return kMedia.contains(extension);
}
// recorded は ASSET_ORIGINS.yaml の Path。/ で終わればフォルダの中すべて。
inline bool OriginRecorded(std::string_view path, const std::vector<std::string>& recorded){
	const std::string name = LowerAscii(std::string(path));
	for(const std::string& entry : recorded){
		const std::string known = LowerAscii(entry);
		if(known.empty()) continue;
		if(known.back() == '/' ? name.starts_with(known) : name == known) return true;
	}
	return false;
}

} // namespace gameexport
