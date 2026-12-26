// =======================================================================
//
// HotReloadRules.h
//
// ISSUE-054。変更されたファイルを「何として読み直すか」に分ける規則と、依存を調べる小さな解析。
// OS / Engine Service に依存しない (Tests/FileWatchDebounceSmokeTest.cpp が単体で使う)。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/FileWatchDebounce.h"

namespace assets::hotreload {

enum class Category {
	Ignore,          // 資産でない (imgui.ini, ログ, 生成物など)
	Folder,          // 拡張子の無いパス。フォルダの作成・移動・削除とみなす (Database を走査し直す)
	Meta,            // <資産>.meta (Import 設定・GUID)
	Texture,         // png jpg tga dds bmp hdr exr
	Model,           // fbx obj gltf glb dae pmx vrm blend
	ModelMaterial,   // .mtl (OBJ のマテリアル。参照している Model を読み直す)
	MaterialAsset,   // .mat (予約。読み込む Loader がまだ無い)
	CompiledShader,  // .cso (Asset/Shader。MSBuild FxCompile の出力)
	ShaderSource,    // Shader Root の .hlsl / .hlsli / .h / .fx / .fxh
	OtherAsset,      // そのほかの資産 (音・Scene・Prefab・Font・Effect)。Database の更新だけ
};

inline const char* ToString(Category category){
	switch(category){
	case Category::Ignore: return "ignore";
	case Category::Folder: return "folder";
	case Category::Meta: return "meta";
	case Category::Texture: return "texture";
	case Category::Model: return "model";
	case Category::ModelMaterial: return "material";
	case Category::MaterialAsset: return "material-asset";
	case Category::CompiledShader: return "compiled-shader";
	case Category::ShaderSource: return "shader";
	case Category::OtherAsset: return "asset";
	}
	return "unknown";
}

inline std::wstring LowerExtension(const std::filesystem::path& path){
	std::wstring extension = path.extension().wstring();
	for(wchar_t& c : extension){
		if(c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
	}
	return extension;
}

// Shader Root の中で、Engine が自分で書く生成物のフォルダ (RenderSystem の ShaderPath 既定 "AutoGen")。
// ここの変更に反応すると、再コンパイル → 書き込み → 再コンパイルの繰り返しになる。
inline bool IsGeneratedShaderPath(const std::filesystem::path& path, const std::filesystem::path& shaderRoot){
	const std::filesystem::path relative = path.lexically_normal().lexically_relative(shaderRoot.lexically_normal());
	for(const std::filesystem::path& part : relative){
		std::wstring name = part.wstring();
		for(wchar_t& c : name){
			if(c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
		}
		if(name.rfind(L"autogen", 0) == 0) return true;
	}
	return false;
}

// isShaderRoot: Engine の Source/Shader を監視している Root か (それ以外は Asset Root)。
inline Category Classify(const std::filesystem::path& path, bool isShaderRoot, const std::filesystem::path& shaderRoot = {}){
	if(filewatch::IsTemporaryFileName(path)) return Category::Ignore;
	const std::wstring extension = LowerExtension(path);
	if(isShaderRoot){
		if(!shaderRoot.empty() && IsGeneratedShaderPath(path, shaderRoot)) return Category::Ignore;
		if(extension == L".hlsl" || extension == L".hlsli" || extension == L".h" || extension == L".fx" || extension == L".fxh"){
			return Category::ShaderSource;
		}
		return Category::Ignore;
	}
	if(extension.empty()) return Category::Folder;
	if(extension == L".meta") return Category::Meta;
	if(extension == L".png" || extension == L".jpg" || extension == L".jpeg" || extension == L".tga" ||
		extension == L".dds" || extension == L".bmp" || extension == L".hdr" || extension == L".exr"){
		return Category::Texture;
	}
	if(extension == L".fbx" || extension == L".obj" || extension == L".gltf" || extension == L".glb" ||
		extension == L".dae" || extension == L".pmx" || extension == L".vrm" || extension == L".blend"){
		return Category::Model;
	}
	if(extension == L".mtl") return Category::ModelMaterial;
	if(extension == L".mat") return Category::MaterialAsset;
	if(extension == L".cso") return Category::CompiledShader;
	if(extension == L".wav" || extension == L".ogg" || extension == L".mp3" || extension == L".scene" ||
		extension == L".prefab" || extension == L".clip" || extension == L".efk" || extension == L".efkefc" || extension == L".efkmodel" ||
		extension == L".efkmat" || extension == L".efkcurve" || extension == L".ttf" || extension == L".otf" ||
		extension == L".ttc"){
		return Category::OtherAsset;
	}
	// .yaml は資産 (Data) だが、Asset 直下の設定ファイルや Editor が頻繁に書くものも含むので Database 更新もしない。
	return Category::Ignore;
}

// `#include "file"` の file を順に返す (`<...>` は Shader では使わないので見ない)。コメントの中は飛ばす。
inline std::vector<std::string> ParseShaderIncludes(std::string_view text){
	// コメントを空白に置き換えた写しを作る (改行は残す)。文字列の中の // は消さない。
	std::string code(text);
	for(size_t i = 0; i + 1 < code.size(); ++i){
		if(code[i] == '"'){
			const size_t close = code.find_first_of("\"\n", i + 1);
			if(close == std::string::npos) break;
			i = close;
		} else if(code[i] == '/' && code[i + 1] == '/'){
			while(i < code.size() && code[i] != '\n') code[i++] = ' ';
		} else if(code[i] == '/' && code[i + 1] == '*'){
			code[i] = ' ';
			code[i + 1] = ' ';
			i += 2;
			while(i < code.size() && !(code[i] == '*' && i + 1 < code.size() && code[i + 1] == '/')){
				if(code[i] != '\n') code[i] = ' ';
				++i;
			}
			if(i < code.size()) code[i] = ' ';
			if(i + 1 < code.size()) code[i + 1] = ' ';
			++i;
		}
	}
	std::vector<std::string> includes;
	size_t lineStart = 0;
	while(lineStart < code.size()){
		size_t lineEnd = code.find('\n', lineStart);
		if(lineEnd == std::string::npos) lineEnd = code.size();
		const std::string_view line(code.data() + lineStart, lineEnd - lineStart);
		lineStart = lineEnd + 1;
		size_t i = line.find_first_not_of(" \t");
		if(i == std::string_view::npos || line[i] != '#') continue;
		i = line.find_first_not_of(" \t", i + 1);
		if(i == std::string_view::npos || line.compare(i, 7, "include") != 0) continue;
		i = line.find_first_not_of(" \t", i + 7);
		if(i == std::string_view::npos || line[i] != '"') continue;
		const size_t close = line.find('"', i + 1);
		if(close == std::string_view::npos) continue;
		includes.emplace_back(line.substr(i + 1, close - i - 1));
	}
	return includes;
}

// OBJ の `mtllib a.mtl [b.mtl ...]` の名前を順に返す。
inline std::vector<std::string> ParseObjMaterialLibraries(std::string_view text){
	std::vector<std::string> libraries;
	size_t lineStart = 0;
	while(lineStart < text.size()){
		size_t lineEnd = text.find('\n', lineStart);
		if(lineEnd == std::string_view::npos) lineEnd = text.size();
		std::string_view line = text.substr(lineStart, lineEnd - lineStart);
		lineStart = lineEnd + 1;
		while(!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
		while(!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
		if(line.size() < 7 || line.compare(0, 6, "mtllib") != 0 || (line[6] != ' ' && line[6] != '\t')) continue;
		line.remove_prefix(7);
		// 名前に空白を含む mtl は 1 つとして扱う (Blender の出力はこの形)。
		while(!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
		if(!line.empty()) libraries.emplace_back(line);
	}
	return libraries;
}

// FxCompile の Shader 種別を名前から推定する (Source/Shader の命名規則: *PS / *VS / *CS)。
// 0 = 不明, 'p' = Pixel, 'v' = Vertex, 'c' = Compute
inline char ShaderStageFromName(const std::filesystem::path& file){
	std::wstring stem = file.stem().wstring();
	for(wchar_t& c : stem){
		if(c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
	}
	if(stem.size() >= 2){
		const std::wstring suffix = stem.substr(stem.size() - 2);
		if(suffix == L"PS") return 'p';
		if(suffix == L"VS") return 'v';
		if(suffix == L"CS") return 'c';
	}
	return 0;
}

} // namespace assets::hotreload
