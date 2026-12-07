// =======================================================================
//
// InputActionsYaml.cpp
//
// =======================================================================
#include "Platform/InputSystem/InputActionsYaml.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>

#include <yaml-cpp/yaml.h>

namespace input {
namespace {

void SetError(std::string* error, std::string message){
	if(error) *error = std::move(message);
}

std::string Utf8(const std::filesystem::path& path){
	const std::u8string text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::vector<std::string> ReadPathList(const YAML::Node& node){
	std::vector<std::string> paths;
	if(!node) return paths;
	if(node.IsScalar()){
		paths.push_back(node.as<std::string>());
	} else if(node.IsSequence()){
		for(const YAML::Node& item : node) if(item.IsScalar()) paths.push_back(item.as<std::string>());
	}
	return paths;
}

bool ReadDeadzone(const YAML::Node& node, float& min, float& max){
	if(!node) return false;
	if(node.IsSequence() && node.size() == 2){
		min = node[0].as<float>();
		max = node[1].as<float>();
		return true;
	}
	if(node.IsMap()){
		if(node["Min"]) min = node["Min"].as<float>();
		if(node["Max"]) max = node["Max"].as<float>();
		return true;
	}
	if(node.IsScalar()){
		min = node.as<float>();
		return true;
	}
	return false;
}

bool ReadBinding(const YAML::Node& node, InputBinding& out, std::string& error){
	if(node.IsScalar()){
		out.path = node.as<std::string>();
		return true;
	}
	if(!node.IsMap()){
		error = "binding must be a map or a path";
		return false;
	}
	if(node["Composite"] && !ParseCompositeType(node["Composite"].as<std::string>(), out.composite)){
		error = "unknown composite '" + node["Composite"].as<std::string>() + "'";
		return false;
	}
	if(node["Path"]) out.path = node["Path"].as<std::string>();
	if(node["Modifier"]) out.modifier = node["Modifier"].as<std::string>();
	if(node["Scale"]) out.scale = node["Scale"].as<float>();
	if(node["Normalize"]) out.normalize = node["Normalize"].as<bool>();
	if(ReadDeadzone(node["Deadzone"], out.deadzoneMin, out.deadzoneMax)) out.hasDeadzone = true;
	for(int part = 0; part < CompositePartCount(out.composite); ++part){
		out.parts[static_cast<size_t>(part)] = ReadPathList(node[CompositePartName(out.composite, part)]);
	}
	if(out.composite == CompositeType::None && out.path.empty()){
		error = "binding has no Path";
		return false;
	}
	return true;
}

void EmitPathList(YAML::Emitter& out, const std::vector<std::string>& paths){
	if(paths.size() == 1){
		out << paths.front();
		return;
	}
	out << YAML::Flow << YAML::BeginSeq;
	for(const std::string& path : paths) out << path;
	out << YAML::EndSeq;
}

std::string PartToText(int part){
	if(part == kPathPart) return "Path";
	if(part == kModifierPart) return "Modifier";
	return std::to_string(part);
}

bool PartFromText(const YAML::Node& node, int& part){
	if(!node) { part = kPathPart; return true; }
	const std::string text = node.as<std::string>();
	if(text == "Path" || text.empty()) { part = kPathPart; return true; }
	if(text == "Modifier") { part = kModifierPart; return true; }
	for(CompositeType type : { CompositeType::Vector2D, CompositeType::Axis1D }){
		const int index = ParseCompositePart(type, text);
		if(index >= 0) { part = index; return true; }
	}
	try {
		part = std::stoi(text);
	} catch(...) {
		return false;
	}
	return part >= 0 && part < kMaxCompositeParts;
}

bool ReadTextFile(const std::filesystem::path& path, std::string& text, std::string* error){
	std::ifstream file(path, std::ios::binary);
	if(!file){
		SetError(error, "cannot open " + Utf8(path));
		return false;
	}
	std::ostringstream buffer;
	buffer << file.rdbuf();
	text = buffer.str();
	return true;
}

bool WriteTextFile(const std::filesystem::path& path, const std::string& text, std::string* error){
	std::error_code ec;
	if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if(!file){
		SetError(error, "cannot write " + Utf8(path));
		return false;
	}
	file << text;
	return static_cast<bool>(file);
}

} // namespace

bool ParseInputActionsYaml(std::string_view text, InputActionAsset& out, std::string* error){
	out = InputActionAsset{};
	try {
		const YAML::Node root = YAML::Load(std::string(text));
		if(!root || !root.IsMap()){
			SetError(error, "root must be a map");
			return false;
		}
		if(root["FormatVersion"] && root["FormatVersion"].as<int>() > kInputActionsFormatVersion){
			SetError(error, "unsupported FormatVersion");
			return false;
		}
		if(root["Name"]) out.name = root["Name"].as<std::string>();
		const YAML::Node maps = root["Maps"];
		if(!maps || !maps.IsSequence()){
			SetError(error, "Maps must be a sequence");
			return false;
		}
		for(const YAML::Node& mapNode : maps){
			InputActionMap map;
			if(!mapNode["Name"]){
				SetError(error, "map without Name");
				return false;
			}
			map.name = mapNode["Name"].as<std::string>();
			if(mapNode["Enabled"]) map.enabledByDefault = mapNode["Enabled"].as<bool>();
			if(const YAML::Node actions = mapNode["Actions"]; actions && actions.IsSequence()){
				for(const YAML::Node& actionNode : actions){
					InputAction action;
					if(!actionNode["Name"]){
						SetError(error, "action without Name in map " + map.name);
						return false;
					}
					action.name = actionNode["Name"].as<std::string>();
					if(actionNode["Type"] && !ParseActionType(actionNode["Type"].as<std::string>(), action.type)){
						SetError(error, "unknown Type for action " + action.name);
						return false;
					}
					if(actionNode["PressPoint"]) action.pressPoint = actionNode["PressPoint"].as<float>();
					ReadDeadzone(actionNode["Deadzone"], action.deadzoneMin, action.deadzoneMax);
					if(const YAML::Node bindings = actionNode["Bindings"]; bindings && bindings.IsSequence()){
						for(const YAML::Node& bindingNode : bindings){
							InputBinding binding;
							std::string bindingError;
							if(!ReadBinding(bindingNode, binding, bindingError)){
								SetError(error, map.name + "/" + action.name + ": " + bindingError);
								return false;
							}
							action.bindings.push_back(std::move(binding));
						}
					}
					map.actions.push_back(std::move(action));
				}
			}
			out.maps.push_back(std::move(map));
		}
		return true;
	} catch(const std::exception& exception){
		SetError(error, exception.what());
		return false;
	}
}

std::string WriteInputActionsYaml(const InputActionAsset& asset){
	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "FormatVersion" << YAML::Value << kInputActionsFormatVersion;
	if(!asset.name.empty()) out << YAML::Key << "Name" << YAML::Value << asset.name;
	out << YAML::Key << "Maps" << YAML::Value << YAML::BeginSeq;
	for(const InputActionMap& map : asset.maps){
		out << YAML::BeginMap;
		out << YAML::Key << "Name" << YAML::Value << map.name;
		if(!map.enabledByDefault) out << YAML::Key << "Enabled" << YAML::Value << false;
		out << YAML::Key << "Actions" << YAML::Value << YAML::BeginSeq;
		for(const InputAction& action : map.actions){
			out << YAML::BeginMap;
			out << YAML::Key << "Name" << YAML::Value << action.name;
			out << YAML::Key << "Type" << YAML::Value << ActionTypeName(action.type);
			if(action.pressPoint != 0.5f) out << YAML::Key << "PressPoint" << YAML::Value << action.pressPoint;
			if(action.deadzoneMin != 0.2f || action.deadzoneMax != 0.95f){
				out << YAML::Key << "Deadzone" << YAML::Value << YAML::Flow << YAML::BeginSeq << action.deadzoneMin << action.deadzoneMax << YAML::EndSeq;
			}
			out << YAML::Key << "Bindings" << YAML::Value << YAML::BeginSeq;
			for(const InputBinding& binding : action.bindings){
				out << YAML::BeginMap;
				if(binding.composite == CompositeType::None){
					out << YAML::Key << "Path" << YAML::Value << binding.path;
				} else {
					out << YAML::Key << "Composite" << YAML::Value << CompositeTypeName(binding.composite);
					for(int part = 0; part < CompositePartCount(binding.composite); ++part){
						out << YAML::Key << CompositePartName(binding.composite, part) << YAML::Value;
						EmitPathList(out, binding.parts[static_cast<size_t>(part)]);
					}
					if(binding.composite == CompositeType::Vector2D && !binding.normalize){
						out << YAML::Key << "Normalize" << YAML::Value << false;
					}
				}
				if(!binding.modifier.empty()) out << YAML::Key << "Modifier" << YAML::Value << binding.modifier;
				if(binding.scale != 1.0f) out << YAML::Key << "Scale" << YAML::Value << binding.scale;
				if(binding.hasDeadzone){
					out << YAML::Key << "Deadzone" << YAML::Value << YAML::Flow << YAML::BeginSeq << binding.deadzoneMin << binding.deadzoneMax << YAML::EndSeq;
				}
				out << YAML::EndMap;
			}
			out << YAML::EndSeq;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::EndMap;
	return std::string(out.c_str()) + "\n";
}

bool LoadInputActionsFile(const std::filesystem::path& path, InputActionAsset& out, std::string* error){
	std::string text;
	if(!ReadTextFile(path, text, error)) return false;
	if(!ParseInputActionsYaml(text, out, error)) return false;
	if(out.name.empty()) out.name = Utf8(path.stem());
	return true;
}

bool SaveInputActionsFile(const std::filesystem::path& path, const InputActionAsset& asset, std::string* error){
	return WriteTextFile(path, WriteInputActionsYaml(asset), error);
}

bool ParseBindingOverridesYaml(std::string_view text, std::vector<BindingOverride>& out, std::string* error){
	out.clear();
	try {
		const YAML::Node root = YAML::Load(std::string(text));
		if(!root || root.IsNull()) return true;
		if(!root.IsMap()){
			SetError(error, "root must be a map");
			return false;
		}
		const YAML::Node overrides = root["Overrides"];
		if(!overrides) return true;
		if(!overrides.IsSequence()){
			SetError(error, "Overrides must be a sequence");
			return false;
		}
		for(const YAML::Node& node : overrides){
			BindingOverride o;
			if(!node["Map"] || !node["Action"]){
				SetError(error, "override without Map / Action");
				return false;
			}
			o.map = node["Map"].as<std::string>();
			o.action = node["Action"].as<std::string>();
			o.binding = node["Binding"] ? node["Binding"].as<int>() : 0;
			if(!PartFromText(node["Part"], o.part)){
				SetError(error, "bad Part for " + o.map + "/" + o.action);
				return false;
			}
			o.path = node["Path"] ? node["Path"].as<std::string>() : std::string{};
			out.push_back(std::move(o));
		}
		return true;
	} catch(const std::exception& exception){
		SetError(error, exception.what());
		return false;
	}
}

std::string WriteBindingOverridesYaml(const std::vector<BindingOverride>& overrides){
	YAML::Emitter out;
	out << YAML::BeginMap;
	out << YAML::Key << "FormatVersion" << YAML::Value << kInputActionsFormatVersion;
	out << YAML::Key << "Overrides" << YAML::Value << YAML::BeginSeq;
	for(const BindingOverride& o : overrides){
		out << YAML::Flow << YAML::BeginMap;
		out << YAML::Key << "Map" << YAML::Value << o.map;
		out << YAML::Key << "Action" << YAML::Value << o.action;
		out << YAML::Key << "Binding" << YAML::Value << o.binding;
		out << YAML::Key << "Part" << YAML::Value << PartToText(o.part);
		out << YAML::Key << "Path" << YAML::Value << o.path;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::EndMap;
	return std::string(out.c_str()) + "\n";
}

bool LoadBindingOverridesFile(const std::filesystem::path& path, std::vector<BindingOverride>& out, std::string* error){
	std::string text;
	if(!ReadTextFile(path, text, error)) return false;
	return ParseBindingOverridesYaml(text, out, error);
}

bool SaveBindingOverridesFile(const std::filesystem::path& path, const std::vector<BindingOverride>& overrides, std::string* error){
	return WriteTextFile(path, WriteBindingOverridesYaml(overrides), error);
}

int LoadInputActionsDirectory(const std::filesystem::path& directory, InputActionSystem& system, std::vector<std::string>* errors){
	std::error_code ec;
	if(!std::filesystem::is_directory(directory, ec)) return 0;
	std::vector<std::filesystem::path> files;
	for(const auto& entry : std::filesystem::directory_iterator(directory, ec)){
		if(entry.is_regular_file(ec) && entry.path().extension() == kInputActionsExtension) files.push_back(entry.path());
	}
	std::sort(files.begin(), files.end());
	int loaded = 0;
	for(const std::filesystem::path& file : files){
		InputActionAsset asset;
		std::string error;
		if(!LoadInputActionsFile(file, asset, &error)){
			if(errors) errors->push_back(Utf8(file.filename()) + ": " + error);
			continue;
		}
		system.AddAsset(asset);
		++loaded;
	}
	return loaded;
}

} // namespace input
