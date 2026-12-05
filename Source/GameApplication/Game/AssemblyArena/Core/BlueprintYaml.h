#pragma once

// Blueprint <-> YAML. Format (FormatVersion 1):
//
//   FormatVersion: 1
//   Name: Scout
//   Parts:
//     - {Type: cockpit, X: 0, Y: 1, Z: 0, Rot: 0}
//
// Loading validates the design with the build-mode rules, so a hand-edited file
// cannot produce a construct the editor could not have built. Rejected parts are
// reported as warnings and dropped.

#include "Game/AssemblyArena/Core/BuildEditor.h"

#include "Backends/yaml-cpp/yaml.h"

#include <fstream>
#include <string>
#include <vector>

namespace AssemblyArena {

inline constexpr int kBlueprintFormatVersion = 1;

inline YAML::Node EncodeBlueprint(const Blueprint& blueprint) {
	YAML::Node node;
	node["FormatVersion"] = kBlueprintFormatVersion;
	node["Name"] = blueprint.name;
	YAML::Node parts(YAML::NodeType::Sequence);
	for(const PartPlacement& part : blueprint.parts){
		YAML::Node entry;
		entry.SetStyle(YAML::EmitterStyle::Flow);
		entry["Type"] = std::string(GetPartDefinition(part.type).id);
		entry["X"] = part.cell.x;
		entry["Y"] = part.cell.y;
		entry["Z"] = part.cell.z;
		entry["Rot"] = static_cast<int>(part.rotation);
		parts.push_back(entry);
	}
	node["Parts"] = parts;
	return node;
}

inline bool DecodeBlueprint(const YAML::Node& node, Blueprint& out, std::string* error = nullptr,
	std::vector<std::string>* warnings = nullptr) {
	try {
		if(!node.IsMap()){
			if(error) *error = "blueprint is not a map";
			return false;
		}
		const int version = node["FormatVersion"] ? node["FormatVersion"].as<int>() : 0;
		if(version != kBlueprintFormatVersion){
			if(error) *error = "unsupported FormatVersion " + std::to_string(version);
			return false;
		}
		Blueprint raw;
		raw.name = node["Name"] ? node["Name"].as<std::string>() : std::string("Untitled");
		const YAML::Node parts = node["Parts"];
		if(parts && parts.IsSequence()){
			for(const YAML::Node& entry : parts){
				PartPlacement placement;
				const std::string type = entry["Type"] ? entry["Type"].as<std::string>() : std::string();
				if(!TryParsePartType(type, placement.type)){
					if(warnings) warnings->push_back("unknown part type '" + type + "'");
					continue;
				}
				placement.cell.x = entry["X"] ? entry["X"].as<int>() : 0;
				placement.cell.y = entry["Y"] ? entry["Y"].as<int>() : 0;
				placement.cell.z = entry["Z"] ? entry["Z"].as<int>() : 0;
				placement.rotation = static_cast<uint8_t>((entry["Rot"] ? entry["Rot"].as<int>() : 0) & 3);
				raw.parts.push_back(placement);
			}
		}
		out = ValidateBlueprint(raw, warnings);
		if(out.parts.empty()){
			if(error) *error = "blueprint has no cockpit";
			return false;
		}
		return true;
	} catch(const std::exception& exception){
		if(error) *error = exception.what();
		return false;
	}
}

inline bool SaveBlueprintFile(const std::string& path, const Blueprint& blueprint, std::string* error = nullptr) {
	YAML::Emitter emitter;
	emitter << EncodeBlueprint(blueprint);
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if(!file){
		if(error) *error = "cannot write " + path;
		return false;
	}
	file << emitter.c_str() << "\n";
	return static_cast<bool>(file);
}

inline bool LoadBlueprintFile(const std::string& path, Blueprint& out, std::string* error = nullptr,
	std::vector<std::string>* warnings = nullptr) {
	try {
		const YAML::Node node = YAML::LoadFile(path);
		return DecodeBlueprint(node, out, error, warnings);
	} catch(const std::exception& exception){
		if(error) *error = path + ": " + exception.what();
		return false;
	}
}

} // namespace AssemblyArena
