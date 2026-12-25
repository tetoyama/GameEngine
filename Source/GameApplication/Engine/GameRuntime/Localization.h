// =======================================================================
//
// Localization.h
//
// 文字列表。<AssetDirectory>/Localization/<言語>.yaml (ja.yaml, en.yaml, zh-Hans.yaml ...)。
//
//   LanguageName: 日本語          設定画面に出す名前 (省略時はファイル名)
//   menu:
//     start: ゲームを始める       キーは "menu.start"
//     lives: "残り {0}"           {0} {1} ... は Format() で置き換える
//
// 検索順: 現在の言語 → Fallback 言語 (en) → キーそのもの (抜けが画面で分かる)。
// UITextComponent / RuntimeTextComponent の文字列を "@menu.start" にすると表示時に置き換わる
// ("@@" で始めれば "@" の文字)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Backends/yaml-cpp/yaml.h"

namespace game {

class Localization {
public:
	struct Language {
		std::string code;
		std::string name;
		std::unordered_map<std::string, std::string> entries;
	};

	static constexpr const char* kFallback = "en";

	// 読めたファイル数。壊れたファイルは errors に入れて飛ばす。
	int LoadDirectory(const std::filesystem::path& directory, std::vector<std::string>* errors = nullptr) {
		std::map<std::string, Language> languages;
		std::error_code ec;
		for(std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)){
			const std::filesystem::path& path = it->path();
			if(path.extension() != ".yaml") continue;
			const std::u8string stem = path.stem().u8string();
			Language language;
			language.code.assign(stem.begin(), stem.end());
			try {
				std::ifstream stream(path, std::ios::binary);
				const YAML::Node root = YAML::Load(stream);
				if(!root.IsMap()) throw std::runtime_error("the root must be a map");
				language.name = root["LanguageName"] ? root["LanguageName"].as<std::string>() : language.code;
				for(const auto& pair : root){
					const std::string key = pair.first.as<std::string>();
					if(key != "LanguageName") Flatten(key, pair.second, language.entries);
				}
			} catch(const std::exception& exception){
				if(errors) errors->push_back(language.code + ".yaml: " + exception.what());
				continue;
			}
			languages.emplace(language.code, std::move(language));
		}
		m_languages = std::move(languages);
		++m_revision;
		if(!m_languages.contains(m_current)) m_current = Pick(m_current);
		return static_cast<int>(m_languages.size());
	}

	bool Empty() const { return m_languages.empty(); }
	const std::string& Current() const { return m_current; }
	// 言語か表が変わるたびに増える (文字列を画像化している側の更新判定)。
	uint64_t Revision() const { return m_revision; }

	std::vector<const Language*> Languages() const {
		std::vector<const Language*> result;
		for(const auto& [code, language] : m_languages) result.push_back(&language);
		return result;
	}

	bool SetLanguage(const std::string& code) {
		if(!m_languages.contains(code)) return false;
		if(m_current != code){
			m_current = code;
			++m_revision;
		}
		return true;
	}

	// "ja-JP" のような希望から、ある言語を選ぶ: 完全一致 → "ja" → "ja-*" → en → 先頭。
	std::string Pick(std::string_view wanted) const {
		if(m_languages.empty()) return {};
		const std::string exact(wanted);
		if(m_languages.contains(exact)) return exact;
		const std::string base = exact.substr(0, exact.find_first_of("-_"));
		if(!base.empty()){
			if(m_languages.contains(base)) return base;
			for(const auto& [code, language] : m_languages) if(code.starts_with(base + "-")) return code;
		}
		return m_languages.contains(kFallback) ? std::string(kFallback) : m_languages.begin()->first;
	}

	const std::string* Find(const std::string& key) const {
		if(const std::string* text = FindIn(m_current, key)) return text;
		return FindIn(kFallback, key);
	}

	std::string Translate(const std::string& key) const {
		const std::string* text = Find(key);
		return text ? *text : key;
	}

	// Component の文字列を表示用に直す ("@key" / "@@literal" / そのまま)。
	std::string Resolve(const std::string& text) const {
		if(text.size() < 2 || text[0] != '@') return text;
		if(text[1] == '@') return text.substr(1);
		return Translate(text.substr(1));
	}

	static std::string Format(std::string_view text, const std::vector<std::string>& arguments) {
		std::string result;
		for(size_t i = 0; i < text.size(); ++i){
			if(text[i] == '{'){
				size_t end = i + 1, index = 0;
				while(end < text.size() && text[end] >= '0' && text[end] <= '9' && end - i < 4) index = index * 10 + static_cast<size_t>(text[end++] - '0');
				if(end > i + 1 && end < text.size() && text[end] == '}' && index < arguments.size()){
					result += arguments[index];
					i = end;
					continue;
				}
			}
			result += text[i];
		}
		return result;
	}

	// 他の言語にあって code に無いキー (翻訳漏れの検査用)。
	std::vector<std::string> MissingKeys(const std::string& code) const {
		std::vector<std::string> missing;
		const auto target = m_languages.find(code);
		if(target == m_languages.end()) return missing;
		for(const auto& [other, language] : m_languages){
			for(const auto& [key, text] : language.entries) if(!target->second.entries.contains(key)) missing.push_back(key);
		}
		std::sort(missing.begin(), missing.end());
		missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
		return missing;
	}

private:
	static void Flatten(const std::string& key, const YAML::Node& node, std::unordered_map<std::string, std::string>& entries) {
		if(node.IsMap()){
			for(const auto& pair : node) Flatten(key + "." + pair.first.as<std::string>(), pair.second, entries);
		} else if(node.IsScalar()){
			entries[key] = node.Scalar();
		}
	}

	const std::string* FindIn(const std::string& code, const std::string& key) const {
		const auto language = m_languages.find(code);
		if(language == m_languages.end()) return nullptr;
		const auto entry = language->second.entries.find(key);
		return entry == language->second.entries.end() ? nullptr : &entry->second;
	}

	std::map<std::string, Language> m_languages;
	std::string m_current;
	uint64_t m_revision = 0;
};

} // namespace game
