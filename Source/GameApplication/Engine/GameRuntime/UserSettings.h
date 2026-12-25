// =======================================================================
//
// UserSettings.h
//
// プレイヤーごとの設定 (<UserData>/Settings.yaml)。Project の設定 (ApplicationConfig.yaml) は書き換えない。
// 壊れた値は読み飛ばして既定値を使う (設定ファイルのせいで起動できなくならないように)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "Backends/yaml-cpp/yaml.h"

namespace game {

struct UserSettings {
	int width = 0;               // 0 = Project の既定
	int height = 0;
	bool fullscreen = false;
	bool vsync = true;
	std::string language;        // 空 = OS / Steam の言語
	std::map<std::string, float> volumes; // Mixer Group 名 → 0..1
	std::map<std::string, float> options; // ゲームが決める設定 (マウスの感度など)。名前 → 値

	bool operator==(const UserSettings&) const = default;

	static UserSettings Load(const std::filesystem::path& path, UserSettings defaults = {}) {
		YAML::Node root;
		try {
			std::ifstream stream(path, std::ios::binary);
			if(!stream) return defaults;
			root = YAML::Load(stream);
		} catch(const std::exception&){
			return defaults;
		}
		if(!root.IsMap()) return defaults;
		UserSettings settings = defaults;
		Read(root, "Width", settings.width);
		Read(root, "Height", settings.height);
		Read(root, "Fullscreen", settings.fullscreen);
		Read(root, "VSync", settings.vsync);
		Read(root, "Language", settings.language);
		if(settings.width < 320 || settings.width > 16384 || settings.height < 200 || settings.height > 16384){
			settings.width = defaults.width;
			settings.height = defaults.height;
		}
		if(const YAML::Node volumes = root["Volumes"]; volumes && volumes.IsMap()){
			for(const auto& pair : volumes){
				float value = 1.0f;
				try { value = pair.second.as<float>(); } catch(const std::exception&){ continue; }
				if(std::isfinite(value)) settings.volumes[pair.first.Scalar()] = (std::clamp)(value, 0.0f, 1.0f);
			}
		}
		if(const YAML::Node options = root["Options"]; options && options.IsMap()){
			for(const auto& pair : options){
				try {
					if(const float value = pair.second.as<float>(); std::isfinite(value)) settings.options[pair.first.Scalar()] = value;
				} catch(const std::exception&){}
			}
		}
		return settings;
	}

	bool Save(const std::filesystem::path& path) const {
		YAML::Emitter out;
		out << YAML::BeginMap;
		if(width > 0 && height > 0) out << YAML::Key << "Width" << YAML::Value << width << YAML::Key << "Height" << YAML::Value << height;
		out << YAML::Key << "Fullscreen" << YAML::Value << fullscreen;
		out << YAML::Key << "VSync" << YAML::Value << vsync;
		if(!language.empty()) out << YAML::Key << "Language" << YAML::Value << language;
		if(!volumes.empty()){
			out << YAML::Key << "Volumes" << YAML::Value << YAML::BeginMap;
			for(const auto& [group, volume] : volumes) out << YAML::Key << group << YAML::Value << volume;
			out << YAML::EndMap;
		}
		if(!options.empty()){
			out << YAML::Key << "Options" << YAML::Value << YAML::BeginMap;
			for(const auto& [name, value] : options) out << YAML::Key << name << YAML::Value << value;
			out << YAML::EndMap;
		}
		out << YAML::EndMap;
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		std::filesystem::path temporary = path;
		temporary += ".tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			stream << out.c_str() << "\n";
			if(!stream.good()) return false;
		}
		std::filesystem::rename(temporary, path, ec);
		return !ec;
	}

private:
	template<typename T>
	static void Read(const YAML::Node& root, const char* key, T& value) {
		try { if(root[key]) value = root[key].as<T>(); } catch(const std::exception&){}
	}
};

} // namespace game
