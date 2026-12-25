// =======================================================================
//
// MaterialGraphYaml.h
//
// `.matgraph` の読み書き。
//   MaterialGraph: 1
//   Nodes:
//     - ID: 0
//       Type: Output
//       Position: [420, 80]
//       Inputs: {BaseColor: [3, Out]}      # つないだ相手の ID と出力の名前
//     - ID: 3
//       Type: Color
//       Name: Tint                         # 付けると、材質ごとに変えられる
//       Values: {Color: [1, 0.5, 0.2]}     # 既定と違う物だけ
//
// =======================================================================
#pragma once

#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "Backends/yaml-cpp/yaml.h"

#include "MaterialGraph.h"

namespace matgraph {

inline constexpr const char* kExtension = ".matgraph";

// 0.08 を 0.0799999982 と書かない (元の値に戻せる一番短い書き方)。
inline std::string ShortNumber(float value){
	char text[32]{};
	const auto end = std::to_chars(text, text + sizeof(text), value).ptr;
	return std::string(text, end);
}

inline YAML::Node Encode(const Graph& graph){
	YAML::Node root;
	root["MaterialGraph"] = 1;
	for(const Node& node : graph.nodes){
		YAML::Node item;
		item["ID"] = node.id;
		item["Type"] = node.type->name;
		YAML::Node position;
		position.push_back(static_cast<int>(node.x));
		position.push_back(static_cast<int>(node.y));
		position.SetStyle(YAML::EmitterStyle::Flow);
		item["Position"] = position;
		if(!node.name.empty()) item["Name"] = node.name;
		if(node.type->modes){
			const char* mode = node.type->modes;
			for(int index = 0; index < node.mode && *mode; ++index) mode += std::strlen(mode) + 1;
			item["Mode"] = mode;
		}
		if(node.type->image) item["Image"] = node.image;
		if(node.type->text) item["Code"] = node.code;
		YAML::Node values;
		YAML::Node inputs;
		for(std::size_t index = 0; index < node.inputs.size(); ++index){
			const Pin& pin = node.type->inputs[index];
			const Link& link = node.inputs[index];
			if(const Node* source = link.node >= 0 ? graph.Find(link.node) : nullptr){
				YAML::Node pair;
				pair.push_back(link.node);
				pair.push_back(source->type->outputs[link.output].name);
				pair.SetStyle(YAML::EmitterStyle::Flow);
				inputs[pin.name] = pair;
			}
			if(pin.source || node.values[index] == pin.value) continue;
			YAML::Node value;
			for(int part = 0; part < (pin.size > 0 ? pin.size : 4); ++part) value.push_back(ShortNumber(node.values[index][part]));
			value.SetStyle(YAML::EmitterStyle::Flow);
			values[pin.name] = value;
		}
		if(values.size() > 0) item["Values"] = values;
		if(inputs.size() > 0) item["Inputs"] = inputs;
		root["Nodes"].push_back(item);
	}
	return root;
}

// 知らないノードがあれば false (黙って捨てると、保存した時に消えてしまう)。
inline bool Decode(const YAML::Node& root, Graph& graph, std::string& error){
	try{
		if(!root.IsMap() || !root["MaterialGraph"] || !root["Nodes"]){
			error = "not a material graph";
			return false;
		}
		Graph loaded;
		for(const YAML::Node& item : root["Nodes"]){
			const std::string name = item["Type"].as<std::string>();
			const NodeType* type = FindType(name);
			if(!type){
				error = "unknown node type '" + name + "'";
				return false;
			}
			if(loaded.nodes.empty() != (name == "Output")){
				error = "the first node must be the only Output";
				return false;
			}
			Node& node = loaded.Add(*type);
			const int id = item["ID"].as<int>();
			for(const Node& other : loaded.nodes) if(&other != &node && other.id == id){
				error = "node ID " + std::to_string(id) + " is used twice";
				return false;
			}
			node.id = id;
			if(item["Position"]){
				node.x = item["Position"][0].as<float>();
				node.y = item["Position"][1].as<float>();
			}
			node.name = item["Name"].as<std::string>("");
			node.image = item["Image"].IsDefined() && item["Image"].IsMap() ? item["Image"]["path"].as<std::string>("") : item["Image"].as<std::string>("");
			node.code = item["Code"].as<std::string>(node.code);
			if(type->modes && item["Mode"]){
				const std::string wanted = item["Mode"].as<std::string>();
				int index = 0;
				for(const char* mode = type->modes; *mode; mode += std::strlen(mode) + 1, ++index) if(wanted == mode) node.mode = index;
			}
			if(const YAML::Node values = item["Values"]; values && values.IsMap()){
				for(const auto& entry : values){
					const int pin = FindPin(type->inputs, entry.first.as<std::string>());
					if(pin < 0) continue;
					if(entry.second.IsScalar()) node.values[pin].fill(entry.second.as<float>());
					else for(std::size_t part = 0; part < entry.second.size() && part < 4; ++part) node.values[pin][part] = entry.second[part].as<float>();
				}
			}
		}
		if(loaded.nodes.empty() || loaded.nodes[0].id != 0){
			error = "no Output node with ID 0";
			return false;
		}
		std::size_t at = 0;
		for(const YAML::Node& item : root["Nodes"]){
			Node& node = loaded.nodes[at++];
			const YAML::Node inputs = item["Inputs"];
			if(!inputs || !inputs.IsMap()) continue;
			for(const auto& entry : inputs){
				const std::string pinName = entry.first.as<std::string>();
				const int pin = FindPin(node.type->inputs, pinName);
				const Node* source = loaded.Find(entry.second[0].as<int>());
				const int output = source ? FindPin(source->type->outputs, entry.second[1].as<std::string>()) : -1;
				if(pin < 0 || output < 0){
					error = std::string("bad link into ") + node.type->name + "." + pinName;
					return false;
				}
				node.inputs[pin] = {source->id, output};
			}
		}
		graph = std::move(loaded);
		return true;
	} catch(const YAML::Exception& e){
		error = e.what();
		return false;
	}
}

inline bool Load(const std::filesystem::path& path, Graph& graph, std::string& error){
	std::ifstream file(path, std::ios::binary);
	if(!file){
		error = "cannot open the file";
		return false;
	}
	std::stringstream text;
	text << file.rdbuf();
	try{
		return Decode(YAML::Load(text.str()), graph, error);
	} catch(const YAML::Exception& e){
		error = e.what();
		return false;
	}
}

inline bool Save(const std::filesystem::path& path, const Graph& graph, std::string& error){
	std::error_code made;
	std::filesystem::create_directories(path.parent_path(), made);
	std::filesystem::path temporary = path;
	temporary += L".tmp";
	{
		std::ofstream file(temporary, std::ios::binary);
		file << Encode(graph) << "\n";
		if(!file){
			error = "cannot write the file";
			return false;
		}
	}
	std::error_code moved;
	std::filesystem::rename(temporary, path, moved);
	if(moved){
		std::filesystem::remove(temporary, made);
		error = moved.message();
		return false;
	}
	return true;
}

} // namespace matgraph
