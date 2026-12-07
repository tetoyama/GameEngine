// =======================================================================
//
// AssetMeta.cpp
//
// =======================================================================
#include "Assets/AssetMeta.h"
#include "Assets/AssetFileSystem.h"
#include "Assets/AssetPack.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <yaml-cpp/yaml.h>

namespace assets {
namespace {

uint64_t Fnv1a64(std::string_view text, uint64_t basis){
	uint64_t hash = basis;
	for(unsigned char c : text){
		hash ^= c;
		hash *= 0x100000001B3ull;
	}
	return hash;
}

uint64_t SplitMix64(uint64_t value){
	value += 0x9E3779B97F4A7C15ull;
	value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
	value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
	return value ^ (value >> 31);
}

int HexValue(char c){
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	if(c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

std::string Lower(std::string_view text){
	std::string result(text);
	std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
	return result;
}

bool NeedsQuotes(std::string_view value){
	if(value.empty()) return true;
	if(value.front() == ' ' || value.back() == ' ') return true;
	for(char c : value){
		if(c == ':' || c == '#' || c == '{' || c == '}' || c == '[' || c == ']' || c == ',' || c == '"' || c == '\'' || c == '\n' || c == '&' || c == '*' || c == '!' || c == '|' || c == '>' || c == '%' || c == '@' || c == '`')
			return true;
	}
	return false;
}

std::string QuoteScalar(std::string_view value){
	if(!NeedsQuotes(value)) return std::string(value);
	std::string result = "'";
	for(char c : value){
		if(c == '\'') result += "''";
		else if(c == '\n') result += ' ';
		else result += c;
	}
	result += '\'';
	return result;
}

} // namespace

// ---- AssetGuid ------------------------------------------------------------

std::string AssetGuid::ToString() const {
	char buffer[33];
	std::snprintf(buffer, sizeof(buffer), "%016llx%016llx", static_cast<unsigned long long>(high), static_cast<unsigned long long>(low));
	return std::string(buffer, 32);
}

std::optional<AssetGuid> AssetGuid::Parse(std::string_view text){
	if(text.size() != 32) return std::nullopt;
	AssetGuid guid;
	for(size_t i = 0; i < 32; ++i){
		const int value = HexValue(text[i]);
		if(value < 0) return std::nullopt;
		uint64_t& part = i < 16 ? guid.high : guid.low;
		part = (part << 4) | static_cast<uint64_t>(value);
	}
	if(!guid.IsValid()) return std::nullopt;
	return guid;
}

AssetGuid AssetGuid::FromSeed(std::string_view seed){
	AssetGuid guid;
	guid.high = SplitMix64(Fnv1a64(seed, 0xCBF29CE484222325ull));
	guid.low = SplitMix64(Fnv1a64(seed, 0x84222325CBF29CE4ull) ^ guid.high);
	if(!guid.IsValid()) guid.low = 1;
	return guid;
}

// ---- Importer / 対象判定 ---------------------------------------------------

std::string_view ImporterForPath(std::string_view path){
	const std::string extension = AssetExtension(path);
	static constexpr std::array<std::pair<std::string_view, std::string_view>, 34> kTable{ {
		{ ".png", "Texture" }, { ".jpg", "Texture" }, { ".jpeg", "Texture" }, { ".tga", "Texture" },
		{ ".dds", "Texture" }, { ".bmp", "Texture" }, { ".hdr", "Texture" }, { ".exr", "Texture" },
		{ ".fbx", "Model" }, { ".obj", "Model" }, { ".gltf", "Model" }, { ".glb", "Model" },
		{ ".dae", "Model" }, { ".pmx", "Model" }, { ".vrm", "Model" }, { ".blend", "Model" },
		{ ".mtl", "Material" }, { ".mat", "Material" },
		{ ".wav", "Audio" }, { ".ogg", "Audio" }, { ".mp3", "Audio" },
		{ ".scene", "Scene" }, { ".prefab", "Prefab" }, { ".yaml", "Data" },
		{ ".efk", "Effect" }, { ".efkefc", "Effect" }, { ".efkmodel", "Effect" }, { ".efkmat", "Effect" },
		{ ".efkcurve", "Effect" },
		{ ".ttf", "Font" }, { ".otf", "Font" }, { ".ttc", "Font" },
		// ISSUE-064: Bake 済み Probe (Bake/BakedProbeFormat.h)。
		{ ".lprobe", "BakedLighting" }, { ".rprobe", "BakedLighting" },
	} };
	for(const auto& [ext, importer] : kTable){
		if(ext == extension) return importer;
	}
	return {};
}

bool IsMetaPath(std::string_view path){
	return path.size() > kMetaExtension.size() && AssetExtension(path) == kMetaExtension;
}

std::string MetaPathFor(std::string_view assetPath){
	return std::string(assetPath) + std::string(kMetaExtension);
}

bool IsImportableAsset(std::string_view logicalPath){
	if(IsMetaPath(logicalPath) || ImporterForPath(logicalPath).empty()) return false;
	const std::string key = AssetLookupKey(logicalPath);
	if(key.rfind("asset/", 0) != 0) return false;
	if(key.rfind("asset/temp/", 0) == 0) return false;
	// Asset 直下の YAML は Engine / Application の設定ファイル。
	if(key.find('/', 6) == std::string::npos && AssetExtension(key) == ".yaml") return false;
	return true;
}

// ---- ImportSettings -------------------------------------------------------

const std::string* ImportSettings::Find(std::string_view key) const {
	for(const auto& [name, value] : m_values){
		if(name == key) return &value;
	}
	return nullptr;
}

std::string ImportSettings::GetString(std::string_view key, std::string_view fallback) const {
	const std::string* value = Find(key);
	return value ? *value : std::string(fallback);
}

bool ImportSettings::GetBool(std::string_view key, bool fallback) const {
	const std::string* value = Find(key);
	if(!value) return fallback;
	const std::string lower = Lower(*value);
	if(lower == "true" || lower == "yes" || lower == "on" || lower == "1") return true;
	if(lower == "false" || lower == "no" || lower == "off" || lower == "0") return false;
	return fallback;
}

float ImportSettings::GetFloat(std::string_view key, float fallback) const {
	const std::string* value = Find(key);
	if(!value) return fallback;
	float result = fallback;
	const auto [end, error] = std::from_chars(value->data(), value->data() + value->size(), result);
	(void)end;
	return error == std::errc() ? result : fallback;
}

void ImportSettings::Set(std::string_view key, std::string value){
	for(auto& [name, current] : m_values){
		if(name == key){ current = std::move(value); return; }
	}
	m_values.emplace_back(std::string(key), std::move(value));
}

void ImportSettings::SetFloat(std::string_view key, float value){
	char buffer[64];
	const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
	Set(key, error == std::errc() ? std::string(buffer, end) : std::string("0"));
}

TextureImportSettings TextureImportSettings::From(const ImportSettings& settings){
	TextureImportSettings result;
	result.sRGB = settings.GetBool("sRGB", result.sRGB);
	result.generateMips = settings.GetBool("GenerateMips", result.generateMips);
	result.compression = settings.GetString("Compression", result.compression);
	return result;
}

void TextureImportSettings::WriteTo(ImportSettings& settings) const {
	settings.SetBool("sRGB", sRGB);
	settings.SetBool("GenerateMips", generateMips);
	settings.Set("Compression", compression);
}

ModelImportSettings ModelImportSettings::From(const ImportSettings& settings){
	ModelImportSettings result;
	result.scale = settings.GetFloat("Scale", result.scale);
	result.upAxis = settings.GetString("UpAxis", result.upAxis);
	return result;
}

void ModelImportSettings::WriteTo(ImportSettings& settings) const {
	settings.SetFloat("Scale", scale);
	settings.Set("UpAxis", upAxis);
}

// ---- AssetMeta ------------------------------------------------------------

AssetMeta DefaultMeta(std::string_view assetPath, const AssetGuid& guid){
	AssetMeta meta;
	meta.guid = guid;
	meta.importer = std::string(ImporterForPath(assetPath));
	if(meta.importer.empty()) meta.importer = "Default";
	if(meta.importer == "Texture") TextureImportSettings{}.WriteTo(meta.settings);
	else if(meta.importer == "Model") ModelImportSettings{}.WriteTo(meta.settings);
	return meta;
}

std::string SerializeMeta(const AssetMeta& meta){
	std::string text;
	text += "FormatVersion: " + std::to_string(meta.formatVersion) + "\n";
	text += "Guid: " + meta.guid.ToString() + "\n";
	text += "Importer: " + QuoteScalar(meta.importer.empty() ? std::string("Default") : meta.importer) + "\n";
	if(meta.settings.Empty()){
		text += "Settings: {}\n";
	} else {
		text += "Settings:\n";
		for(const auto& [key, value] : meta.settings.Values())
			text += "  " + QuoteScalar(key) + ": " + QuoteScalar(value) + "\n";
	}
	return text;
}

std::optional<AssetMeta> ParseMeta(std::string_view text, std::string* error){
	try{
		const YAML::Node root = YAML::Load(std::string(text));
		if(!root.IsMap()){
			if(error) *error = "meta is not a YAML map";
			return std::nullopt;
		}
		AssetMeta meta;
		if(root["FormatVersion"]) meta.formatVersion = root["FormatVersion"].as<int>();
		const YAML::Node guid = root["Guid"];
		if(!guid || !guid.IsScalar()){
			if(error) *error = "meta has no Guid";
			return std::nullopt;
		}
		const auto parsed = AssetGuid::Parse(guid.Scalar());
		if(!parsed){
			if(error) *error = "meta Guid is not 32 hex digits: " + guid.Scalar();
			return std::nullopt;
		}
		meta.guid = *parsed;
		if(root["Importer"] && root["Importer"].IsScalar()) meta.importer = root["Importer"].Scalar();
		const YAML::Node settings = root["Settings"];
		if(settings && settings.IsMap()){
			for(const auto& pair : settings){
				if(pair.first.IsScalar() && pair.second.IsScalar())
					meta.settings.Set(pair.first.Scalar(), pair.second.Scalar());
			}
		}
		return meta;
	} catch(const std::exception& exception){
		if(error) *error = exception.what();
		return std::nullopt;
	}
}

} // namespace assets
