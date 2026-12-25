// =======================================================================
//
// Achievements.h
//
// 実績と統計の手元の記録 (<UserData>/Achievements.yaml)。Steam が無い環境でも同じ API で動き、
// 次に Steam で起動したとき GameRuntimeService が送り直す。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "Backends/yaml-cpp/yaml.h"

namespace game {

struct AchievementRecord {
	std::set<std::string> unlocked;
	std::map<std::string, int32_t> stats;

	// Steam の API 名に使える範囲 (英数字と _ - .)。
	static bool IsValidId(const std::string& id) {
		if(id.empty() || id.size() > 127) return false;
		for(const char c : id){
			if(!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
		}
		return true;
	}

	static AchievementRecord Load(const std::filesystem::path& path) {
		AchievementRecord record;
		try {
			std::ifstream stream(path, std::ios::binary);
			if(!stream) return record;
			const YAML::Node root = YAML::Load(stream);
			if(const YAML::Node list = root["Unlocked"]; list && list.IsSequence()){
				for(const auto& id : list) if(IsValidId(id.Scalar())) record.unlocked.insert(id.Scalar());
			}
			if(const YAML::Node stats = root["Stats"]; stats && stats.IsMap()){
				for(const auto& pair : stats) if(IsValidId(pair.first.Scalar())) record.stats[pair.first.Scalar()] = pair.second.as<int32_t>(0);
			}
		} catch(const std::exception&){}
		return record;
	}

	bool Save(const std::filesystem::path& path) const {
		YAML::Emitter out;
		out << YAML::BeginMap << YAML::Key << "Unlocked" << YAML::Value << YAML::BeginSeq;
		for(const std::string& id : unlocked) out << id;
		out << YAML::EndSeq << YAML::Key << "Stats" << YAML::Value << YAML::BeginMap;
		for(const auto& [id, value] : stats) out << YAML::Key << id << YAML::Value << value;
		out << YAML::EndMap << YAML::EndMap;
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
};

} // namespace game
