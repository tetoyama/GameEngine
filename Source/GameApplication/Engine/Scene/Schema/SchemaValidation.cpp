// =======================================================================
//
// SchemaValidation.cpp
//
// =======================================================================
#include "Scene/Schema/SchemaValidation.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <unordered_set>

namespace schema {

namespace {

std::string FormatNumber(double value){
	std::ostringstream stream;
	stream << value;
	return stream.str();
}

void Report(
	std::vector<Diagnostic>& out,
	Severity severity,
	const char* code,
	std::string message,
	const std::string& path,
	const YAML::Node& node
){
	Diagnostic diagnostic;
	diagnostic.severity = severity;
	diagnostic.code = code;
	diagnostic.message = std::move(message);
	diagnostic.path = path;
	if(node.IsDefined()){
		const YAML::Mark mark = node.Mark();
		if(mark.line >= 0){
			diagnostic.line = mark.line + 1;
			diagnostic.column = mark.column + 1;
		}
	}
	out.push_back(std::move(diagnostic));
}

std::string NodeKindName(const YAML::Node& node){
	switch(node.Type()){
	case YAML::NodeType::Null:      return "null";
	case YAML::NodeType::Scalar:    return "scalar '" + node.Scalar() + "'";
	case YAML::NodeType::Sequence:  return "sequence";
	case YAML::NodeType::Map:       return "map";
	case YAML::NodeType::Undefined: return "undefined";
	}
	return "unknown";
}

// YAML 1.2 core schema の浮動小数点表記 (.inf / .nan を含む)。
bool ParseFloat(const std::string& text, double& value){
	if(text.empty()) return false;
	if(text == ".inf" || text == ".Inf" || text == ".INF" || text == "+.inf"){ value = INFINITY; return true; }
	if(text == "-.inf" || text == "-.Inf" || text == "-.INF"){ value = -INFINITY; return true; }
	if(text == ".nan" || text == ".NaN" || text == ".NAN"){ value = NAN; return true; }
	char* end = nullptr;
	errno = 0;
	value = std::strtod(text.c_str(), &end);
	return end && *end == '\0' && end != text.c_str();
}

bool ParseInteger(const std::string& text, long long& value){
	if(text.empty()) return false;
	char* end = nullptr;
	errno = 0;
	value = std::strtoll(text.c_str(), &end, 10);
	return end && *end == '\0' && end != text.c_str() && errno == 0;
}

bool ParseBool(const YAML::Node& node){
	bool value = false;
	return YAML::convert<bool>::decode(node, value);
}

bool IsHex32(const std::string& text){
	if(text.size() != 32) return false;
	for(char c : text) if(!std::isxdigit(static_cast<unsigned char>(c))) return false;
	return true;
}

void CheckRange(
	const FieldDesc& field,
	double value,
	const std::string& path,
	const YAML::Node& node,
	std::vector<Diagnostic>& out
){
	if(field.minimum && value < *field.minimum){
		Report(out, Severity::Warning, "out-of-range",
			"value " + FormatNumber(value) + " is below the minimum " + FormatNumber(*field.minimum), path, node);
	}
	if(field.maximum && value > *field.maximum){
		Report(out, Severity::Warning, "out-of-range",
			"value " + FormatNumber(value) + " is above the maximum " + FormatNumber(*field.maximum), path, node);
	}
}

void Mismatch(
	const FieldDesc& field,
	const YAML::Node& value,
	const std::string& path,
	std::vector<Diagnostic>& out,
	const std::string& detail = {}
){
	std::string message = "expected " + DescribeType(field) + ", got " + NodeKindName(value);
	if(!detail.empty()) message += " (" + detail + ")";
	Report(out, Severity::Error, "type-mismatch", std::move(message), path, value);
}

// 数値スカラー (float) を検査する。
bool CheckFloatScalar(const YAML::Node& node, double& value){
	return node.IsScalar() && ParseFloat(node.Scalar(), value);
}

// float の組 (Vector / Color / Quaternion)。
void ValidateTuple(
	const FieldDesc& field,
	const YAML::Node& value,
	const std::string& path,
	std::vector<Diagnostic>& out
){
	static const char* const kAxes[] = { "x", "y", "z", "w" };
	const int dimension = field.dimension > 0 ? field.dimension : 3;
	if(field.layout == VectorLayout::Map){
		if(!value.IsMap()){ Mismatch(field, value, path, out); return; }
		std::set<std::string> seen;
		for(auto it = value.begin(); it != value.end(); ++it){
			const std::string key = it->first.as<std::string>();
			bool known = false;
			for(int axis = 0; axis < dimension && axis < 4; ++axis) known = known || key == kAxes[axis];
			if(!known){
				Mismatch(field, value, path, out, "unexpected key '" + key + "'");
				return;
			}
			seen.insert(key);
			double number = 0.0;
			if(!CheckFloatScalar(it->second, number)){
				Mismatch(field, it->second, path + "." + key, out, "component must be a number");
				return;
			}
		}
		if(static_cast<int>(seen.size()) != dimension){
			Mismatch(field, value, path, out, "needs " + std::to_string(dimension) + " components");
		}
		return;
	}
	if(!value.IsSequence()){ Mismatch(field, value, path, out); return; }
	if(static_cast<int>(value.size()) != dimension){
		Mismatch(field, value, path, out, "needs " + std::to_string(dimension) + " numbers, got " + std::to_string(value.size()));
		return;
	}
	for(std::size_t index = 0; index < value.size(); ++index){
		double number = 0.0;
		if(!CheckFloatScalar(value[index], number)){
			Mismatch(field, value[index], path + "[" + std::to_string(index) + "]", out, "component must be a number");
			return;
		}
	}
}

const FieldDesc* FindMember(const std::vector<FieldDesc>& fields, const std::string& key){
	for(const FieldDesc& member : fields){
		if(member.key == key) return &member;
		for(const std::string& alias : member.aliases) if(alias == key) return &member;
	}
	return nullptr;
}

void ValidateMembers(
	const std::vector<FieldDesc>& fields,
	bool additionalFields,
	const FieldDesc* dynamicField,
	const YAML::Node& node,
	const std::string& path,
	const char* skipKey,
	std::vector<Diagnostic>& out
){
	for(auto it = node.begin(); it != node.end(); ++it){
		std::string key;
		try {
			key = it->first.as<std::string>();
		} catch(const YAML::Exception&){
			Report(out, Severity::Error, "type-mismatch", "map key must be a scalar", path, it->first);
			continue;
		}
		if(skipKey && key == skipKey) continue;
		const std::string childPath = path.empty() ? key : path + "." + key;
		if(const FieldDesc* member = FindMember(fields, key)){
			ValidateValue(*member, it->second, childPath, out);
			continue;
		}
		if(dynamicField){
			ValidateValue(*dynamicField, it->second, childPath, out);
			continue;
		}
		if(!additionalFields){
			Report(out, Severity::Warning, "unknown-field",
				"unknown field '" + key + "' (ignored by the loader)", childPath, it->first);
		}
	}
}

} // namespace

int SceneValidationResult::ErrorCount() const {
	int count = 0;
	for(const Diagnostic& diagnostic : diagnostics) if(diagnostic.severity == Severity::Error) ++count;
	return count;
}

int SceneValidationResult::WarningCount() const {
	int count = 0;
	for(const Diagnostic& diagnostic : diagnostics) if(diagnostic.severity == Severity::Warning) ++count;
	return count;
}

const char* FieldTypeName(FieldType type){
	switch(type){
	case FieldType::Float:      return "float";
	case FieldType::Int:        return "int";
	case FieldType::UInt:       return "uint";
	case FieldType::Bool:       return "bool";
	case FieldType::String:     return "string";
	case FieldType::Vector:     return "vector";
	case FieldType::Quaternion: return "quaternion";
	case FieldType::Color:      return "color";
	case FieldType::Matrix4x4:  return "matrix4x4";
	case FieldType::Enum:       return "enum";
	case FieldType::EntityRef:  return "entityRef";
	case FieldType::AssetRef:   return "assetRef";
	case FieldType::Array:      return "array";
	case FieldType::Object:     return "object";
	case FieldType::Map:        return "map";
	case FieldType::Any:        return "any";
	}
	return "unknown";
}

const char* SeverityName(Severity severity){
	return severity == Severity::Error ? "error" : "warning";
}

std::string DescribeType(const FieldDesc& field){
	switch(field.type){
	case FieldType::Vector:
	case FieldType::Color:
	case FieldType::Quaternion: {
		std::string text = std::string(FieldTypeName(field.type)) + std::to_string(field.dimension);
		if(field.type == FieldType::Color) text = field.dimension == 4 ? "color (rgba)" : "color (rgb)";
		if(field.type == FieldType::Quaternion) text = "quaternion";
		if(field.layout == VectorLayout::Map){
			static const char* const kLists[] = { "", "{x}", "{x, y}", "{x, y, z}", "{x, y, z, w}" };
			text += " ";
			text += kLists[field.dimension >= 1 && field.dimension <= 4 ? field.dimension : 3];
		} else {
			text += " [" + std::to_string(field.dimension) + " numbers]";
		}
		return text;
	}
	case FieldType::Enum:
		return field.enumIsInteger ? "enum (int code)" : "enum (name)";
	case FieldType::Array: {
		std::string text = "array<" + (field.items ? DescribeType(*field.items) : std::string("any")) + ">";
		if(field.dimension > 0) text += "[" + std::to_string(field.dimension) + "]";
		return text;
	}
	case FieldType::Map:
		return "map<string, " + (field.items ? DescribeType(*field.items) : std::string("any")) + ">";
	case FieldType::AssetRef:
		return field.assetKind.empty() ? "assetRef" : "assetRef(" + field.assetKind + ")";
	case FieldType::Matrix4x4:
		return "matrix4x4 [[4] x 4]";
	default:
		return FieldTypeName(field.type);
	}
}

bool IsGuidReference(const YAML::Node& node){
	if(!node.IsMap() || !node["guid"] || !node["guid"].IsScalar()) return false;
	for(auto it = node.begin(); it != node.end(); ++it){
		const std::string key = it->first.as<std::string>();
		if(key != "guid" && key != "path") return false;
	}
	return IsHex32(node["guid"].Scalar());
}

void ValidateValue(
	const FieldDesc& field,
	const YAML::Node& value,
	const std::string& path,
	std::vector<Diagnostic>& out
){
	switch(field.type){
	case FieldType::Any:
		return;
	case FieldType::Float: {
		double number = 0.0;
		if(!CheckFloatScalar(value, number)){ Mismatch(field, value, path, out); return; }
		CheckRange(field, number, path, value, out);
		return;
	}
	case FieldType::Int:
	case FieldType::UInt:
	case FieldType::EntityRef: {
		long long number = 0;
		if(!value.IsScalar() || !ParseInteger(value.Scalar(), number)){ Mismatch(field, value, path, out); return; }
		if(field.type != FieldType::Int && number < 0){ Mismatch(field, value, path, out, "must not be negative"); return; }
		CheckRange(field, static_cast<double>(number), path, value, out);
		return;
	}
	case FieldType::Bool:
		if(!value.IsScalar() || !ParseBool(value)) Mismatch(field, value, path, out);
		return;
	case FieldType::String:
		if(value.IsScalar()) return;
		if(IsGuidReference(value)){
			// 保存時の資産参照変換は資産パスに一致する文字列なら何でも GUID 化する。
			// 読める形だが、記述上は AssetRef にすべきフィールド。
			Report(out, Severity::Warning, "asset-ref-in-string-field",
				"GUID asset reference in a field described as string (describe it as assetRef)", path, value);
			return;
		}
		Mismatch(field, value, path, out);
		return;
	case FieldType::AssetRef:
		if(value.IsScalar() || IsGuidReference(value)) return;
		Mismatch(field, value, path, out, "expected a path string or {guid, path}");
		return;
	case FieldType::Vector:
	case FieldType::Color:
	case FieldType::Quaternion:
		ValidateTuple(field, value, path, out);
		return;
	case FieldType::Matrix4x4: {
		if(!value.IsSequence() || value.size() != 4){ Mismatch(field, value, path, out); return; }
		for(std::size_t row = 0; row < 4; ++row){
			const YAML::Node rowNode = value[row];
			if(!rowNode.IsSequence() || rowNode.size() != 4){ Mismatch(field, rowNode, path + "[" + std::to_string(row) + "]", out); return; }
			for(std::size_t column = 0; column < 4; ++column){
				double number = 0.0;
				if(!CheckFloatScalar(rowNode[column], number)){
					Mismatch(field, rowNode[column], path + "[" + std::to_string(row) + "][" + std::to_string(column) + "]", out);
					return;
				}
			}
		}
		return;
	}
	case FieldType::Enum: {
		if(!value.IsScalar()){ Mismatch(field, value, path, out); return; }
		const std::string text = value.Scalar();
		if(field.enumIsInteger){
			long long number = 0;
			if(!ParseInteger(text, number)){ Mismatch(field, value, path, out); return; }
			for(const EnumValue& option : field.enumValues){
				long long optionValue = 0;
				if(ParseInteger(option.value, optionValue) && optionValue == number) return;
			}
		} else {
			for(const EnumValue& option : field.enumValues) if(option.value == text) return;
		}
		std::string allowed;
		for(const EnumValue& option : field.enumValues){
			if(!allowed.empty()) allowed += ", ";
			allowed += option.value;
			if(!option.label.empty() && option.label != option.value) allowed += " (" + option.label + ")";
		}
		Report(out, Severity::Error, "invalid-enum", "'" + text + "' is not one of: " + allowed, path, value);
		return;
	}
	case FieldType::Array: {
		if(!value.IsSequence()){ Mismatch(field, value, path, out); return; }
		if(field.dimension > 0 && static_cast<int>(value.size()) != field.dimension){
			Mismatch(field, value, path, out, "needs " + std::to_string(field.dimension) + " items, got " + std::to_string(value.size()));
			return;
		}
		if(!field.items) return;
		for(std::size_t index = 0; index < value.size(); ++index){
			ValidateValue(*field.items, value[index], path + "[" + std::to_string(index) + "]", out);
		}
		return;
	}
	case FieldType::Object:
		if(!value.IsMap()){ Mismatch(field, value, path, out); return; }
		ValidateMembers(field.fields, field.additionalFields, nullptr, value, path, nullptr, out);
		return;
	case FieldType::Map:
		if(!value.IsMap()){ Mismatch(field, value, path, out); return; }
		if(!field.items) return;
		for(auto it = value.begin(); it != value.end(); ++it){
			ValidateValue(*field.items, it->second, path + "." + it->first.as<std::string>(), out);
		}
		return;
	}
}

void ValidateComponentFields(
	const ComponentDesc& component,
	const YAML::Node& node,
	const std::string& path,
	std::vector<Diagnostic>& out
){
	if(!node.IsMap()){
		Report(out, Severity::Error, "type-mismatch", "component entry must be a map", path, node);
		return;
	}
	const std::size_t first = out.size();
	ValidateMembers(
		component.fields,
		false,
		component.dynamicField ? &*component.dynamicField : nullptr,
		node,
		path,
		"Component",
		out);
	for(std::size_t index = first; index < out.size(); ++index){
		Diagnostic& diagnostic = out[index];
		diagnostic.component = component.name;
		// path は "<prefix>.<field>..." 形式。Component直下のキーを取り出す。
		std::string rest = diagnostic.path.substr((std::min)(diagnostic.path.size(), path.size() + (path.empty() ? 0 : 1)));
		const std::size_t cut = rest.find_first_of(".[");
		diagnostic.field = cut == std::string::npos ? rest : rest.substr(0, cut);
	}
}

SceneValidationResult ValidateSceneDocument(
	const ComponentSchemaSet& schemas,
	const YAML::Node& root,
	const std::string& file
){
	SceneValidationResult result;
	result.file = file;
	result.kind = "unknown";
	std::vector<Diagnostic>& out = result.diagnostics;

	if(!root.IsMap()){
		Report(out, Severity::Error, "not-a-scene", "document root must be a map", "", root);
		return result;
	}
	const YAML::Node entities = root["Entities"];
	if(!entities || !entities.IsSequence()){
		Report(out, Severity::Error, "not-a-scene", "'Entities' sequence is missing", "", root);
		return result;
	}

	// ---- ルートのキー ----
	for(auto it = root.begin(); it != root.end(); ++it){
		const std::string key = it->first.as<std::string>();
		if(key == "Entities") continue;
		if(key == "FormatVersion"){
			long long version = 0;
			if(!it->second.IsScalar() || !ParseInteger(it->second.Scalar(), version) || version < 1 || version > 2){
				Report(out, Severity::Error, "type-mismatch", "FormatVersion must be 1 or 2", key, it->second);
			}
			continue;
		}
		if(key == "SceneSettings"){
			if(!it->second.IsMap()) Report(out, Severity::Error, "type-mismatch", "SceneSettings must be a map", key, it->second);
			continue;
		}
		Report(out, Severity::Warning, "unknown-root-key", "unknown top-level key '" + key + "' (ignored by the loader)", key, it->first);
	}

	// ---- Entity ID の収集 (Scene: Entity / Prefab: LocalID) ----
	bool sawEntityKey = false;
	bool sawLocalId = false;
	for(const YAML::Node& entity : entities){
		if(entity.IsMap() && entity["Entity"]) sawEntityKey = true;
		if(entity.IsMap() && entity["LocalID"]) sawLocalId = true;
	}
	const bool isPrefab = sawLocalId && !sawEntityKey;
	result.kind = isPrefab ? "prefab" : "scene";
	const char* idKey = isPrefab ? "LocalID" : "Entity";

	std::unordered_set<long long> ids;
	for(std::size_t index = 0; index < entities.size(); ++index){
		const YAML::Node entity = entities[index];
		const std::string path = "Entities[" + std::to_string(index) + "]";
		if(!entity.IsMap()) continue;
		const YAML::Node idNode = entity[idKey];
		long long id = 0;
		if(!idNode){
			Report(out, Severity::Error, "missing-entity-id", std::string("entity has no '") + idKey + "' (skipped by the loader)", path, entity);
			continue;
		}
		if(!idNode.IsScalar() || !ParseInteger(idNode.Scalar(), id) || id < 0){
			Report(out, Severity::Error, "type-mismatch", std::string(idKey) + " must be a non-negative integer", path + "." + idKey, idNode);
			continue;
		}
		if(!isPrefab && id == 0){
			Report(out, Severity::Error, "missing-entity-id", "Entity 0 is invalid (skipped by the loader)", path + "." + idKey, idNode);
			continue;
		}
		if(!ids.insert(id).second){
			Report(out, Severity::Error, "duplicate-entity-id", std::string("duplicate ") + idKey + " " + std::to_string(id), path + "." + idKey, idNode);
		}
	}

	// ---- Entity / Component ----
	for(std::size_t index = 0; index < entities.size(); ++index){
		const YAML::Node entity = entities[index];
		const std::string path = "Entities[" + std::to_string(index) + "]";
		if(!entity.IsMap()){
			Report(out, Severity::Error, "type-mismatch", "entity must be a map", path, entity);
			continue;
		}
		++result.entityCount;
		for(auto it = entity.begin(); it != entity.end(); ++it){
			const std::string key = it->first.as<std::string>();
			if(key == "Entity" || key == "LocalID" || key == "Components") continue;
			if(key == "PrefabParent"){
				long long parent = 0;
				if(!it->second.IsScalar() || !ParseInteger(it->second.Scalar(), parent)){
					Report(out, Severity::Error, "type-mismatch", "PrefabParent must be an integer LocalID", path + ".PrefabParent", it->second);
				} else if(!ids.contains(parent)){
					Report(out, Severity::Warning, "unresolved-entity-ref", "PrefabParent " + std::to_string(parent) + " does not match any LocalID", path + ".PrefabParent", it->second);
				}
				continue;
			}
			Report(out, Severity::Warning, "unknown-field", "unknown entity key '" + key + "' (ignored by the loader)", path + "." + key, it->first);
		}

		const YAML::Node components = entity["Components"];
		if(!components) continue;
		if(!components.IsSequence()){
			Report(out, Severity::Error, "type-mismatch", "Components must be a sequence", path + ".Components", components);
			continue;
		}
		std::set<std::string> seen;
		for(std::size_t componentIndex = 0; componentIndex < components.size(); ++componentIndex){
			const YAML::Node componentNode = components[componentIndex];
			const std::string componentPath = path + ".Components[" + std::to_string(componentIndex) + "]";
			if(!componentNode.IsMap() || !componentNode["Component"] || !componentNode["Component"].IsScalar()){
				Report(out, Severity::Error, "missing-component-type", "component entry has no 'Component' name (skipped by the loader)", componentPath, componentNode);
				continue;
			}
			++result.componentCount;
			const std::string name = componentNode["Component"].Scalar();
			const ComponentDesc* component = schemas.Find(name);
			if(!component){
				Diagnostic diagnostic;
				diagnostic.severity = Severity::Error;
				diagnostic.code = "unknown-component";
				diagnostic.message = "unknown component '" + name + "' (skipped by the loader)";
				diagnostic.path = componentPath;
				diagnostic.component = name;
				const YAML::Mark mark = componentNode["Component"].Mark();
				if(mark.line >= 0){ diagnostic.line = mark.line + 1; diagnostic.column = mark.column + 1; }
				out.push_back(std::move(diagnostic));
				continue;
			}
			if(!seen.insert(name).second){
				Diagnostic diagnostic;
				diagnostic.severity = Severity::Warning;
				diagnostic.code = "duplicate-component";
				diagnostic.message = "component '" + name + "' appears twice on one entity (the second one overwrites the first)";
				diagnostic.path = componentPath;
				diagnostic.component = name;
				const YAML::Mark mark = componentNode.Mark();
				if(mark.line >= 0){ diagnostic.line = mark.line + 1; diagnostic.column = mark.column + 1; }
				out.push_back(std::move(diagnostic));
			}
			ValidateComponentFields(*component, componentNode, componentPath, out);

			// Entity参照 (Component直下の EntityRef) が文書内のIDを指しているか。
			for(const FieldDesc& field : component->fields){
				if(field.type != FieldType::EntityRef) continue;
				const YAML::Node reference = componentNode[field.key];
				long long target = 0;
				if(!reference || !reference.IsScalar() || !ParseInteger(reference.Scalar(), target) || target <= 0) continue;
				if(!ids.contains(target)){
					Diagnostic diagnostic;
					diagnostic.severity = Severity::Warning;
					diagnostic.code = "unresolved-entity-ref";
					diagnostic.message = field.key + " refers to " + idKey + " " + std::to_string(target) + ", which is not in this file";
					diagnostic.path = componentPath + "." + field.key;
					diagnostic.component = name;
					diagnostic.field = field.key;
					const YAML::Mark mark = reference.Mark();
					if(mark.line >= 0){ diagnostic.line = mark.line + 1; diagnostic.column = mark.column + 1; }
					out.push_back(std::move(diagnostic));
				}
			}
		}
	}
	return result;
}

SceneValidationResult ValidateSceneFile(
	const ComponentSchemaSet& schemas,
	const std::string& utf8Path
){
	const std::filesystem::path path(std::u8string(utf8Path.begin(), utf8Path.end()));
	std::ifstream stream(path, std::ios::binary);
	if(!stream){
		SceneValidationResult result;
		result.file = utf8Path;
		result.kind = "unknown";
		Diagnostic diagnostic;
		diagnostic.code = "io-error";
		diagnostic.message = "cannot open file";
		result.diagnostics.push_back(std::move(diagnostic));
		return result;
	}
	std::stringstream buffer;
	buffer << stream.rdbuf();
	try {
		return ValidateSceneDocument(schemas, YAML::Load(buffer.str()), utf8Path);
	} catch(const YAML::Exception& exception){
		SceneValidationResult result;
		result.file = utf8Path;
		result.kind = "unknown";
		Diagnostic diagnostic;
		diagnostic.code = "parse-error";
		diagnostic.message = exception.msg;
		if(exception.mark.line >= 0){
			diagnostic.line = exception.mark.line + 1;
			diagnostic.column = exception.mark.column + 1;
		}
		result.diagnostics.push_back(std::move(diagnostic));
		return result;
	}
}

} // namespace schema
