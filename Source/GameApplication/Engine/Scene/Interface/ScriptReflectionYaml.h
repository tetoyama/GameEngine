// =======================================================================
//
// ScriptReflectionYaml.h
//
// ScriptValue ⇔ YAML (ISSUE-069)。Script の Encode / Decode (Scene 保存・読み込みと
// ホットリロード時の状態引き継ぎ) で使う。
//
//   int / float / bool / string : スカラー (従来と同じ)
//   Vector2 / 3 / 4             : {x, y[, z[, w]]}          (読み込みは [x, y, ...] も可)
//   Color                       : {r, g, b, a}              (読み込みは [r, g, b, a] も可)
//   enum                        : 名前 (Run)                 (読み込みは整数も可)
//   Entity                      : Entity index (0 = 無し。Transform の Parent と同じ)
//   Asset                       : 論理パス。Scene ファイルでは AssetDatabase が {guid, path} に置き換える
//                                 (読み込みは {guid, path} の path も可)
//   配列                        : 上の要素の Sequence
//
// 読めない値は既定値に戻さず、そのフィールドを読み飛ばす (他のフィールドは読む)。
//
// =======================================================================
#pragma once

#include <string>

#include <backends/yaml-cpp/yaml.h>

#include "ScriptReflection.h"

namespace script_yaml {

inline YAML::Node ToYaml(const ScriptValue& value, std::string_view enumNames){
	switch(value.type){
	case ScriptParameterType::Integer: return YAML::Node(value.intValue);
	case ScriptParameterType::Float: return YAML::Node(value.floatValue);
	case ScriptParameterType::Boolean: return YAML::Node(value.boolValue);
	case ScriptParameterType::String:
	case ScriptParameterType::Asset: return YAML::Node(value.text);
	case ScriptParameterType::Vector2:
	case ScriptParameterType::Vector3:
	case ScriptParameterType::Vector4: {
		static const char* keys[] = { "x", "y", "z", "w" };
		YAML::Node node(YAML::NodeType::Map);
		const int components = ScriptVectorComponents(value.type);
		for(int index = 0; index < components; ++index) node[keys[index]] = value.vector[index];
		node.SetStyle(YAML::EmitterStyle::Flow);
		return node;
	}
	case ScriptParameterType::Color: {
		static const char* keys[] = { "r", "g", "b", "a" };
		YAML::Node node(YAML::NodeType::Map);
		for(int index = 0; index < 4; ++index) node[keys[index]] = value.vector[index];
		node.SetStyle(YAML::EmitterStyle::Flow);
		return node;
	}
	case ScriptParameterType::Enum: {
		const std::string_view name = script_enum::NameAt(enumNames, static_cast<size_t>((std::max)(value.intValue, 0)));
		if(value.intValue >= 0 && !name.empty()) return YAML::Node(std::string(name));
		return YAML::Node(value.intValue);
	}
	case ScriptParameterType::Entity: return YAML::Node(value.entity);
	case ScriptParameterType::Array: {
		YAML::Node node(YAML::NodeType::Sequence);
		for(const ScriptValue& element : value.elements) node.push_back(ToYaml(element, enumNames));
		if(IsScriptLegacyType(value.elementType) || value.elementType == ScriptParameterType::Entity){
			node.SetStyle(YAML::EmitterStyle::Flow);
		}
		return node;
	}
	default:
		return YAML::Node{};
	}
}

inline bool ReadVector(const YAML::Node& node, const char* const* keys, int components, float* out){
	if(node.IsSequence()){
		if(static_cast<int>(node.size()) < components) return false;
		for(int index = 0; index < components; ++index) out[index] = node[index].as<float>();
		return true;
	}
	if(node.IsMap()){
		for(int index = 0; index < components; ++index){
			const YAML::Node component = node[keys[index]];
			if(component) out[index] = component.as<float>();
		}
		return true;
	}
	return false;
}

// 例外は呼び出し側 (DecodeField) で受ける。
inline bool FromYaml(const YAML::Node& node, ScriptParameterType type, ScriptParameterType elementType,
	std::string_view enumNames, ScriptValue& out){
	if(!node) return false;
	out = ScriptValue::Default(type);
	switch(type){
	case ScriptParameterType::Integer:
		if(!node.IsScalar()) return false;
		out.intValue = node.as<int>();
		return true;
	case ScriptParameterType::Float:
		if(!node.IsScalar()) return false;
		out.floatValue = node.as<float>();
		return true;
	case ScriptParameterType::Boolean:
		if(!node.IsScalar()) return false;
		out.boolValue = node.as<bool>();
		return true;
	case ScriptParameterType::String:
		if(!node.IsScalar() && !node.IsNull()) return false;
		out.text = node.IsNull() ? std::string{} : node.as<std::string>();
		return true;
	case ScriptParameterType::Asset:
		if(node.IsNull()) { out.text.clear(); return true; }
		if(node.IsMap()){
			// Scene ファイルの GUID 参照が解決されずに届いた場合は保存時のパスを使う。
			const YAML::Node path = node["path"];
			out.text = path && path.IsScalar() ? path.as<std::string>() : std::string{};
			return true;
		}
		if(!node.IsScalar()) return false;
		out.text = node.as<std::string>();
		return true;
	case ScriptParameterType::Vector2:
	case ScriptParameterType::Vector3:
	case ScriptParameterType::Vector4: {
		static const char* keys[] = { "x", "y", "z", "w" };
		return ReadVector(node, keys, ScriptVectorComponents(type), out.vector);
	}
	case ScriptParameterType::Color: {
		static const char* keys[] = { "r", "g", "b", "a" };
		return ReadVector(node, keys, 4, out.vector);
	}
	case ScriptParameterType::Enum: {
		if(!node.IsScalar()) return false;
		const std::string text = node.as<std::string>();
		const int32_t found = script_enum::Find(enumNames, text);
		if(found >= 0){
			out.intValue = found;
			return true;
		}
		out.intValue = node.as<int>();
		return out.intValue >= 0 && static_cast<size_t>(out.intValue) < script_enum::Count(enumNames);
	}
	case ScriptParameterType::Entity:
		if(!node.IsScalar()) return false;
		out.entity = node.as<uint32_t>();
		return true;
	case ScriptParameterType::Array: {
		out.elementType = elementType;
		if(node.IsNull()) return true;
		if(!node.IsSequence()) return false;
		for(const YAML::Node& item : node){
			ScriptValue element;
			if(!FromYaml(item, elementType, ScriptParameterType::Integer, enumNames, element)) return false;
			out.elements.push_back(std::move(element));
		}
		return true;
	}
	default:
		return false;
	}
}

// node[descriptor.name] にフィールドの値を書く。
inline void EncodeField(YAML::Node& node, const ScriptFieldDescriptor& descriptor, const void* field){
	if(!descriptor.get || !field) return;
	ScriptValue value;
	descriptor.get(field, value);
	node[descriptor.name] = ToYaml(value, descriptor.enumNames);
}

// node[descriptor.name] があれば読む。読めなければそのフィールドは変えずに false。
inline bool DecodeField(const YAML::Node& node, const ScriptFieldDescriptor& descriptor, void* field){
	if(!descriptor.set || !field || !node || !node.IsMap()) return false;
	const YAML::Node item = node[descriptor.name];
	if(!item) return false;
	try {
		ScriptValue value;
		if(!FromYaml(item, descriptor.type, descriptor.elementType, descriptor.enumNames, value)) return false;
		return descriptor.set(field, value);
	} catch(...){
		return false;
	}
}

} // namespace script_yaml
