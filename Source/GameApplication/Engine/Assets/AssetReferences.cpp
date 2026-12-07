// =======================================================================
//
// AssetReferences.cpp
//
// =======================================================================
#include "Assets/AssetReferences.h"
#include "Assets/AssetFileSystem.h"
#include "Assets/AssetPack.h"

#include <algorithm>
#include <yaml-cpp/yaml.h>

namespace assets {
namespace {

constexpr const char* kGuidKey = "guid";
constexpr const char* kPathKey = "path";

// 資産パスになり得るスカラーか (長さ・改行の足切り)。実際の判定は lookup が行う。
bool CandidateScalar(const std::string& value){
	return value.size() >= 5 && value.size() <= 1024 && value.find('\n') == std::string::npos;
}

std::vector<std::string> MapKeys(const YAML::Node& node){
	std::vector<std::string> keys;
	for(const auto& pair : node){
		if(pair.first.IsScalar()) keys.push_back(pair.first.Scalar());
	}
	return keys;
}

void EncodeNode(YAML::Node node, const PathToGuid& lookup, ReferenceStats& stats){
	auto encodeChild = [&](YAML::Node child) -> std::optional<YAML::Node> {
		if(child.IsScalar()){
			const std::string& value = child.Scalar();
			if(!CandidateScalar(value)) return std::nullopt;
			if(auto guid = lookup(value)){
				++stats.converted;
				return MakeAssetReference(*guid, value);
			}
			return std::nullopt;
		}
		if((child.IsMap() && !IsAssetReference(child)) || child.IsSequence()) EncodeNode(child, lookup, stats);
		return std::nullopt;
	};
	if(node.IsMap()){
		for(const std::string& key : MapKeys(node)){
			if(key == "Component") continue;
			if(auto replacement = encodeChild(node[key])) node[key] = *replacement;
		}
	} else if(node.IsSequence()){
		for(size_t i = 0; i < node.size(); ++i){
			if(auto replacement = encodeChild(node[i])) node[i] = *replacement;
		}
	}
}

std::string ResolveReference(const YAML::Node& reference, const GuidToPath& lookup, ReferenceStats& stats){
	const std::string hint = ReferencePathHint(reference);
	const auto guid = ReferenceGuid(reference);
	if(guid){
		if(auto current = lookup(*guid)){
			++stats.resolved;
			// 同じ資産を指していれば保存時の表記をそのまま使う (Resource cache key などを変えない)。
			if(!hint.empty() && AssetLookupKey(hint) == AssetLookupKey(*current)) return hint;
			++stats.moved;
			return *current;
		}
		stats.unresolvedGuids.push_back(guid->ToString());
	}
	++stats.unresolved;
	return hint;
}

void ResolveNode(YAML::Node node, const GuidToPath& lookup, ReferenceStats& stats){
	if(node.IsMap()){
		for(const std::string& key : MapKeys(node)){
			YAML::Node child = node[key];
			if(IsAssetReference(child)) node[key] = ResolveReference(child, lookup, stats);
			else if(child.IsMap() || child.IsSequence()) ResolveNode(child, lookup, stats);
		}
	} else if(node.IsSequence()){
		for(size_t i = 0; i < node.size(); ++i){
			YAML::Node child = node[i];
			if(IsAssetReference(child)) node[i] = ResolveReference(child, lookup, stats);
			else if(child.IsMap() || child.IsSequence()) ResolveNode(child, lookup, stats);
		}
	}
}

// ---- MigrateSceneText -----------------------------------------------------

struct Target {
	int line = 0;
	int column = 0;
	std::string value;
	AssetGuid guid;
};

void CollectTargets(const YAML::Node& node, const PathToGuid& lookup, std::vector<Target>& out){
	auto visit = [&](const YAML::Node& child){
		if(child.IsScalar()){
			const std::string& value = child.Scalar();
			if(!CandidateScalar(value)) return;
			if(auto guid = lookup(value)) out.push_back({ child.Mark().line, child.Mark().column, value, *guid });
		} else if((child.IsMap() && !IsAssetReference(child)) || child.IsSequence()){
			CollectTargets(child, lookup, out);
		}
	};
	if(node.IsMap()){
		for(const auto& pair : node){
			if(pair.first.IsScalar() && pair.first.Scalar() == "Component") continue;
			visit(pair.second);
		}
	} else if(node.IsSequence()){
		for(const auto& child : node) visit(child);
	}
}

bool FlowUnsafe(std::string_view raw){
	for(char c : raw){
		if(c == ',' || c == '[' || c == ']' || c == '{' || c == '}' || c == '#' || c == '"' || c == '\'') return true;
	}
	return raw.find(": ") != std::string_view::npos || raw.empty() || raw.front() == ' ' || raw.back() == ' ';
}

std::string SingleQuoted(std::string_view raw){
	std::string result = "'";
	for(char c : raw){ if(c == '\'') result += "''"; else result += c; }
	return result + "'";
}

// line の byte offset から始まるスカラー token の長さ。合わなければ 0。
size_t TokenLength(std::string_view text, size_t offset, const std::string& value){
	if(offset >= text.size()) return 0;
	const char first = text[offset];
	if(first == '\''){
		size_t i = offset + 1;
		while(i < text.size() && text[i] != '\n'){
			if(text[i] == '\''){
				if(i + 1 < text.size() && text[i + 1] == '\''){ i += 2; continue; }
				return i + 1 - offset;
			}
			++i;
		}
		return 0;
	}
	if(first == '"'){
		size_t i = offset + 1;
		while(i < text.size() && text[i] != '\n'){
			if(text[i] == '\\'){ i += 2; continue; }
			if(text[i] == '"') return i + 1 - offset;
			++i;
		}
		return 0;
	}
	return text.compare(offset, value.size(), value) == 0 ? value.size() : 0;
}

} // namespace

bool IsAssetReference(const YAML::Node& node){
	if(!node.IsMap() || node.size() < 1 || node.size() > 2) return false;
	const YAML::Node guid = node[kGuidKey];
	if(!guid || !guid.IsScalar()) return false;
	if(node.size() == 2){
		const YAML::Node path = node[kPathKey];
		if(!path || !path.IsScalar()) return false;
	}
	return true;
}

std::optional<AssetGuid> ReferenceGuid(const YAML::Node& node){
	if(!IsAssetReference(node)) return std::nullopt;
	return AssetGuid::Parse(node[kGuidKey].Scalar());
}

std::string ReferencePathHint(const YAML::Node& node){
	if(!node.IsMap()) return {};
	const YAML::Node path = node[kPathKey];
	return path && path.IsScalar() ? path.Scalar() : std::string{};
}

YAML::Node MakeAssetReference(const AssetGuid& guid, std::string_view pathHint){
	YAML::Node node(YAML::NodeType::Map);
	node[kGuidKey] = guid.ToString();
	if(!pathHint.empty()) node[kPathKey] = std::string(pathHint);
	node.SetStyle(YAML::EmitterStyle::Flow);
	return node;
}

bool IsSceneDocument(const YAML::Node& root){
	if(!root.IsMap()) return false;
	const YAML::Node entities = root["Entities"];
	return entities && entities.IsSequence();
}

int SceneDocumentVersion(const YAML::Node& root){
	if(!root.IsMap()) return kSceneFormatVersionLegacy;
	const YAML::Node version = root["FormatVersion"];
	if(!version || !version.IsScalar()) return kSceneFormatVersionLegacy;
	try { return version.as<int>(); } catch(const YAML::Exception&){ return kSceneFormatVersionLegacy; }
}

ReferenceStats EncodeAssetReferences(YAML::Node entities, const PathToGuid& lookup){
	ReferenceStats stats;
	if(lookup) EncodeNode(entities, lookup, stats);
	return stats;
}

ReferenceStats ResolveAssetReferences(YAML::Node node, const GuidToPath& lookup){
	ReferenceStats stats;
	const GuidToPath safe = lookup ? lookup : GuidToPath([](const AssetGuid&){ return std::optional<std::string>{}; });
	ResolveNode(node, safe, stats);
	return stats;
}

namespace {
std::optional<std::string> MigrateSceneTextImpl(std::string_view text, const PathToGuid& lookup, ReferenceStats* stats, std::string* error);
}

std::optional<std::string> MigrateSceneText(std::string_view text, const PathToGuid& lookup, ReferenceStats* stats, std::string* error){
	try{
		return MigrateSceneTextImpl(text, lookup, stats, error);
	} catch(const std::exception& exception){
		if(error) *error = std::string("migration failed: ") + exception.what();
		return std::nullopt;
	}
}

namespace {
std::optional<std::string> MigrateSceneTextImpl(std::string_view text, const PathToGuid& lookup, ReferenceStats* stats, std::string* error){
	YAML::Node root;
	try { root = YAML::Load(std::string(text)); }
	catch(const std::exception& exception){
		if(error) *error = exception.what();
		return std::nullopt;
	}
	if(!IsSceneDocument(root)) return std::nullopt;

	std::vector<Target> targets;
	if(lookup) CollectTargets(root["Entities"], lookup, targets);

	// 行頭の byte offset。yaml-cpp の Mark は UTF-8 入力を byte 単位で数える (BOM は数えない)。
	const size_t bom = text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
		static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF ? 3 : 0;
	std::vector<size_t> lineStart{ bom };
	for(size_t i = bom; i < text.size(); ++i){
		if(text[i] == '\n') lineStart.push_back(i + 1);
	}
	const bool crlf = text.find("\r\n") != std::string_view::npos;
	const std::string newline = crlf ? "\r\n" : "\n";

	struct Edit { size_t offset; size_t length; std::string replacement; };
	std::vector<Edit> edits;
	ReferenceStats local;
	for(const Target& target : targets){
		if(target.line < 0 || static_cast<size_t>(target.line) >= lineStart.size()){ ++local.skipped; continue; }
		size_t offset = lineStart[target.line] + static_cast<size_t>(std::max(0, target.column));
		size_t length = TokenLength(text, offset, target.value);
		if(length == 0){
			// 位置がずれていたら同じ行の中で探す。
			const size_t lineEnd = std::min(text.size(), static_cast<size_t>(target.line) + 1 < lineStart.size() ? lineStart[target.line + 1] : text.size());
			const std::string_view line = text.substr(lineStart[target.line], lineEnd - lineStart[target.line]);
			const size_t found = line.find(target.value);
			if(found == std::string_view::npos || line.find(target.value, found + 1) != std::string_view::npos){ ++local.skipped; continue; }
			offset = lineStart[target.line] + found;
			length = target.value.size();
		}
		std::string raw(text.substr(offset, length));
		if(raw.front() != '\'' && raw.front() != '"' && FlowUnsafe(raw)) raw = SingleQuoted(raw);
		edits.push_back({ offset, length, "{guid: " + target.guid.ToString() + ", path: " + raw + "}" });
		++local.converted;
	}

	// FormatVersion: 既存なら値を差し替え、無ければ先頭に足す。
	const YAML::Node version = root["FormatVersion"];
	if(version && version.IsScalar()){
		const size_t line = static_cast<size_t>(std::max(0, version.Mark().line));
		const size_t offset = line < lineStart.size() ? lineStart[line] + static_cast<size_t>(std::max(0, version.Mark().column)) : std::string::npos;
		if(offset != std::string::npos && text.compare(offset, version.Scalar().size(), version.Scalar()) == 0)
			edits.push_back({ offset, version.Scalar().size(), std::to_string(kSceneFormatVersion) });
	} else {
		edits.push_back({ bom, 0, "FormatVersion: " + std::to_string(kSceneFormatVersion) + newline });
	}

	std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b){ return a.offset > b.offset; });
	std::string result(text);
	size_t previousStart = std::string::npos;
	for(const Edit& edit : edits){
		// 同じ位置 / 重なる差し替え (YAML alias など) は 1 つだけ適用する。
		if(edit.offset > result.size() || (previousStart != std::string::npos && edit.offset + edit.length > previousStart && edit.length > 0)){
			++local.skipped;
			if(local.converted > 0) --local.converted;
			continue;
		}
		result.replace(edit.offset, edit.length, edit.replacement);
		previousStart = edit.offset;
	}
	if(stats) *stats = std::move(local);
	return result;
}
} // namespace

// ---- AssetGuidIndex -------------------------------------------------------

void AssetGuidIndex::Add(const AssetGuid& guid, std::string path){
	if(guid.IsValid()) m_paths.emplace(guid, std::move(path));
}

size_t AssetGuidIndex::BuildFrom(const AssetFileSystem& files){
	for(const auto& source : files.Sources()){
		for(const std::string& metaPath : source->ListMetaFiles()){
			auto blob = source->Read(metaPath);
			if(!blob) continue;
			auto meta = ParseMeta(blob->Text());
			if(!meta) continue;
			Add(meta->guid, NormalizeAssetPath(std::string_view(metaPath).substr(0, metaPath.size() - kMetaExtension.size())));
		}
	}
	return m_paths.size();
}

std::optional<std::string> AssetGuidIndex::Find(const AssetGuid& guid) const {
	auto found = m_paths.find(guid);
	if(found == m_paths.end()) return std::nullopt;
	return found->second;
}

} // namespace assets
