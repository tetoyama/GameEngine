// =======================================================================
//
// ComponentSchemaCatalog.cpp
//
// =======================================================================
#include "Scene/Schema/ComponentSchemaCatalog.h"

#include <concepts>
#include <cstdlib>
#include <memory>
#include <string>
#include <typeinfo>
#include <utility>

#include "Scene/Component/componentList.h"
#include "Scene/Schema/ComponentSchema.h"

namespace schema {

namespace {

// ---- REFLECT_FIELD の型 -> FieldDesc ----
FieldDesc ReflectedField(const FieldInfo& info){
	const std::type_info* type = info.valueType;
	if(type && *type == typeid(float)) return Float(info.name);
	if(type && *type == typeid(int)) return Int(info.name);
	if(type && *type == typeid(bool)) return Bool(info.name);
	if(type && *type == typeid(std::string)) return String(info.name);
	if(type && *type == typeid(Vector3)) return Vec3(info.name);
	return Any(info.name);
}

template<typename T>
concept HasReflectMeta = requires {
	{ T::GetMetaStatic() } -> std::same_as<std::vector<FieldInfo>&>;
};

template<typename T>
concept HasSchemaDescriptor = requires(ComponentDesc& desc) {
	DescribeComponentSchema(Tag<T>{}, desc);
};

// 宣言が無いキーの型をencode結果から推定する (記述漏れの表示用)。
FieldDesc InferField(const std::string& key, const YAML::Node& value){
	if(value.IsScalar()){
		const std::string text = value.Scalar();
		if(text == "true" || text == "false") return Bool(key);
		char* end = nullptr;
		std::strtoll(text.c_str(), &end, 10);
		if(!text.empty() && end && *end == '\0') return Int(key);
		std::strtod(text.c_str(), &end);
		if(!text.empty() && end && *end == '\0') return Float(key);
		return String(key);
	}
	if(value.IsMap()){
		if(value.size() >= 2 && value.size() <= 4 && value["x"] && value["y"]) return Vector(key, static_cast<int>(value.size()));
		FieldDesc field = Object(key, {});
		field.additionalFields = true;
		return field;
	}
	if(value.IsSequence()) return Array(key, Item(FieldType::Any));
	return Any(key);
}

std::string CategoryFromName(const std::string& name, bool reflected){
	auto startsWith = [&](const char* prefix){ return name.rfind(prefix, 0) == 0; };
	if(startsWith("UI")) return "UI";
	if(startsWith("Platformer")) return "Game: Platformer";
	if(startsWith("MiniGameCollection::")) return "Game: MiniGameCollection";
	if(startsWith("ElemenTactics::")) return "Game: ElemenTactics";
	if(startsWith("AssemblyArena")) return "Game: AssemblyArena";
	if(startsWith("NightApex") || startsWith("Shardfall") || startsWith("Prism") || startsWith("Topple")) return "Game: Demo Games";
	if(reflected) return "Script: Samples";
	return "Core";
}

void AddProblem(
	ComponentSchemaCatalog& catalog,
	const std::string& component,
	const std::string& field,
	const char* code,
	std::string message
){
	Diagnostic diagnostic;
	diagnostic.severity = Severity::Error;
	diagnostic.code = code;
	diagnostic.message = std::move(message);
	diagnostic.component = component;
	diagnostic.field = field;
	diagnostic.path = component + (field.empty() ? std::string() : "." + field);
	catalog.problems.push_back(std::move(diagnostic));
}

FieldDesc* FindByKeyOrAlias(ComponentDesc& desc, const std::string& key){
	for(FieldDesc& field : desc.fields){
		if(field.key == key) return &field;
		for(const std::string& alias : field.aliases) if(alias == key) return &field;
	}
	return nullptr;
}

// 既定値のComponentをencodeし、記述と突き合わせる。
void CheckDefaultEncode(ComponentSchemaCatalog& catalog, ComponentDesc& desc, const YAML::Node& encoded){
	std::vector<std::string> emitted;
	if(encoded.IsMap()){
		for(auto it = encoded.begin(); it != encoded.end(); ++it){
			const std::string key = it->first.as<std::string>();
			emitted.push_back(key);
			const YAML::Node value = it->second;
			if(FieldDesc* field = FindByKeyOrAlias(desc, key)){
				std::vector<Diagnostic> found;
				ValidateValue(*field, value, key, found);
				for(const Diagnostic& diagnostic : found){
					if(diagnostic.severity != Severity::Error) continue;
					AddProblem(catalog, desc.name, key, "default-type-mismatch",
						"default encode of '" + key + "' does not match the description: " + diagnostic.message);
				}
				field->defaultValue = YAML::Clone(value);
				continue;
			}
			if(desc.dynamicField){
				std::vector<Diagnostic> found;
				ValidateValue(*desc.dynamicField, value, key, found);
				for(const Diagnostic& diagnostic : found){
					if(diagnostic.severity != Severity::Error) continue;
					AddProblem(catalog, desc.name, key, "default-type-mismatch", diagnostic.message);
				}
				continue;
			}
			FieldDesc inferred = InferField(key, value);
			inferred.defaultValue = YAML::Clone(value);
			inferred.description = "(not described; type inferred from the default encode)";
			desc.Add(std::move(inferred), FieldSource::Inferred);
			AddProblem(catalog, desc.name, key, "undescribed-field",
				"default encode emits '" + key + "', which has no field description");
		}
	} else if(encoded.IsDefined() && !encoded.IsNull()){
		AddProblem(catalog, desc.name, {}, "default-type-mismatch", "default encode is not a map");
	}

	for(std::size_t index = 0; index < desc.fields.size(); ++index){
		const FieldDesc& field = desc.fields[index];
		if(field.conditional || desc.fieldSources[index] == FieldSource::Inferred) continue;
		bool found = false;
		for(const std::string& key : emitted) found = found || key == field.key;
		if(!found){
			AddProblem(catalog, desc.name, field.key, "missing-default-field",
				"described field '" + field.key + "' is not emitted by the default encode (mark it Conditional() or Legacy())");
		}
	}
	for(const std::string& key : desc.unknownAnnotations){
		AddProblem(catalog, desc.name, key, "unknown-annotation",
			"DescribeComponentSchema annotates '" + key + "', which is not a reflected field");
	}
}

template<typename T>
void AddComponent(ComponentSchemaCatalog& catalog, const char* name){
	ComponentDesc desc;
	desc.name = name;

	// 既定値のインスタンス。REFLECT_FIELD の登録 (メンバー構築時) もここで済む。
	auto instance = std::make_unique<T>();

	if constexpr(HasReflectMeta<T>){
		desc.reflected = true;
		for(const FieldInfo& info : T::GetMetaStatic()){
			if(!(info.flags & REFLECT_ENCODE)) continue;
			desc.Add(ReflectedField(info), FieldSource::Reflected);
		}
	}
	desc.category = CategoryFromName(desc.name, desc.reflected);

	if constexpr(HasSchemaDescriptor<T>){
		desc.hasDescriptor = true;
		DescribeComponentSchema(Tag<T>{}, desc);
	}
	// CustomScriptComponent 派生は基底の encode が ScriptName を書くことがある。
	if constexpr(std::derived_from<T, CustomScriptComponent>){
		if(!desc.Find("ScriptName")){
			desc.Add(String("ScriptName").Describe("Script type name written by the CustomScriptComponent base encode.").Conditional());
		}
	}

	YAML::Node encoded;
	try {
		encoded = instance->encode();
	} catch(const std::exception& exception){
		AddProblem(catalog, desc.name, {}, "encode-failed", std::string("default encode threw: ") + exception.what());
	}
	CheckDefaultEncode(catalog, desc, encoded);
	catalog.set.components.push_back(std::move(desc));
}

ComponentSchemaCatalog BuildCatalog(){
	ComponentSchemaCatalog catalog;
#define SCHEMA_ADD_COMPONENT(T, STORAGE) AddComponent<T>(catalog, #T);
	COMPONENT_LIST(SCHEMA_ADD_COMPONENT)
#undef SCHEMA_ADD_COMPONENT
	return catalog;
}

} // namespace

const ComponentSchemaCatalog& GetComponentSchemaCatalog(){
	static const ComponentSchemaCatalog catalog = BuildCatalog();
	return catalog;
}

} // namespace schema
