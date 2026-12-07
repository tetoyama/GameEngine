// =======================================================================
//
// AutomationRegistry.cpp
//
// メソッド Group の登録先と MethodCatalog (rpc.discover の記述子・params 検証、ISSUE-098)。
// 各メソッドの説明と Schema は Handler の隣の MethodSpec 表にある (AutomationInternal.h)。
//
// =======================================================================
#include <winsock2.h>

#include "Automation/AutomationInternal.h"
#include "Automation/AutomationSchema.h"

#include <algorithm>

namespace automation {
namespace {

// どの Group からも "$ref": "#/$defs/<name>" で使える共有定義。Group 固有のものは MethodGroup::defs へ。
constexpr const char* kCommonDefs = R"json({
	"vec3": {
		"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
		"description": "[x, y, z]"
	},
	"entityId": {
		"type": "integer", "minimum": 0,
		"description": "Entity id from entity.query: (generation << 32) | index. Valid only in its scene and until the scene is reloaded."
	},
	"sceneFilter": {
		"type": "string",
		"description": "Active scene name (scene.list). Omit to search every active scene."
	},
	"playState": {
		"type": "string", "enum": ["playing", "paused", "stopped", "step", "unknown"]
	},
	"transform": {
		"type": ["object", "null"],
		"description": "Local transform (rotationEuler in radians) plus world position; null if the entity has no Transform.",
		"properties": {
			"position": {"$ref": "#/$defs/vec3"},
			"rotationEuler": {"$ref": "#/$defs/vec3"},
			"scale": {"$ref": "#/$defs/vec3"},
			"worldPosition": {"$ref": "#/$defs/vec3"}
		},
		"required": ["position", "rotationEuler", "scale", "worldPosition"]
	},
	"entitySummary": {
		"type": "object",
		"properties": {
			"id": {"$ref": "#/$defs/entityId"},
			"index": {"type": "integer", "description": "Index part of the id (the number used by TransformComponent.Parent and scene files)"},
			"scene": {"type": "string"},
			"name": {"type": "string"},
			"transform": {"$ref": "#/$defs/transform"}
		},
		"required": ["id", "index", "scene", "name", "transform"]
	}
})json";

std::vector<MethodGroup>& Groups(){
	static std::vector<MethodGroup> groups;
	return groups;
}

Json ParseSchemaText(const char* text, const std::string& where, std::vector<std::string>& problems, Json fallback){
	if(!text || !*text) return fallback;
	Json value = Json::parse(text, nullptr, false, true);
	if(value.is_discarded()){
		problems.push_back(where + ": invalid JSON");
		return fallback;
	}
	return value;
}

} // namespace

MethodGroupRegistration::MethodGroupRegistration(const MethodGroup& group){
	Groups().push_back(group);
}

MethodCatalog::MethodCatalog(){
	std::vector<MethodGroup> groups = Groups();
	std::stable_sort(groups.begin(), groups.end(), [](const MethodGroup& a, const MethodGroup& b){
		if(a.order != b.order) return a.order < b.order;
		return std::string_view(a.name ? a.name : "") < std::string_view(b.name ? b.name : "");
	});

	Json defs = ParseSchemaText(kCommonDefs, "common $defs", m_problems, Json::object());
	for(const MethodGroup& group : groups){
		const std::string groupName = group.name ? group.name : "";
		const Json groupDefs = ParseSchemaText(group.defs, groupName + " $defs", m_problems, Json::object());
		for(auto item = groupDefs.begin(); item != groupDefs.end(); ++item){
			if(defs.contains(item.key())) m_problems.push_back(groupName + ": $defs '" + item.key() + "' is already defined");
			else defs[item.key()] = item.value();
		}
	}

	for(const MethodGroup& group : groups){
		const std::string groupName = group.name ? group.name : "";
		for(const MethodSpec& spec : group.methods){
			if(!spec.name || !*spec.name){
				m_problems.push_back(groupName + ": a method has no name");
				continue;
			}
			const std::string name = spec.name;
			if(Find(name)){
				m_problems.push_back(name + ": registered twice");
				continue;
			}
			MethodDescriptor descriptor;
			descriptor.name = name;
			descriptor.group = groupName;
			descriptor.description = spec.description ? spec.description : "";
			descriptor.dispatch = group.dispatch;
			std::vector<std::string> refProblems;
			descriptor.params = schema::NormalizeParamsSchema(schema::ExpandRefs(
				ParseSchemaText(spec.params, name + " params", m_problems, Json::object()), defs, &refProblems));
			descriptor.result = schema::ExpandRefs(
				ParseSchemaText(spec.result, name + " result", m_problems, Json{ { "type", "object" } }), defs, &refProblems);
			descriptor.errors = ParseSchemaText(spec.errors, name + " errors", m_problems, Json::array());
			if(!descriptor.errors.is_array()) descriptor.errors = Json::array();
			for(const std::string& problem : refProblems) m_problems.push_back(name + ": " + problem);
			if(descriptor.description.empty()) m_problems.push_back(name + ": no description");
			m_methods.push_back(std::move(descriptor));
			m_names.push_back(name);
		}
	}
}

const MethodCatalog& MethodCatalog::Get(){
	static const MethodCatalog catalog;
	return catalog;
}

const MethodDescriptor* MethodCatalog::Find(const std::string& name) const {
	for(const MethodDescriptor& descriptor : m_methods){
		if(descriptor.name == name) return &descriptor;
	}
	return nullptr;
}

Json MethodCatalog::Discover(const std::string& filter) const {
	Json names = Json::array();
	Json descriptors = Json::array();
	for(const MethodDescriptor& descriptor : m_methods){
		if(!filter.empty() && descriptor.name != filter) continue;
		names.push_back(descriptor.name);
		descriptors.push_back(Json{
			{ "name", descriptor.name },
			{ "group", descriptor.group },
			{ "description", descriptor.description },
			{ "params", descriptor.params },
			{ "result", descriptor.result },
			{ "errors", descriptor.errors },
		});
	}
	return Json{
		{ "formatVersion", kDescriptorFormatVersion },
		{ "methods", names },
		{ "descriptors", descriptors },
		{ "errorCodes", Json{
			{ "-32700", "parse error (the line is not JSON)" },
			{ "-32600", "invalid request (not a JSON-RPC 2.0 object with a method)" },
			{ "-32601", "method not found" },
			{ "-32602", "invalid params (params do not match the method's params schema, or a value is out of range)" },
			{ "-32603", "internal error (an exception in the engine)" },
			{ "-32000", "the engine refused the request in its current state (see the method's errors)" },
		} },
		{ "problems", m_problems },
	};
}

std::optional<MethodResult> MethodCatalog::ValidateParams(const std::string& method, Json& params) const {
	const MethodDescriptor* descriptor = Find(method);
	if(!descriptor) return std::nullopt;
	if(params.is_null()) params = Json::object();
	if(!params.is_object()){
		return MethodResult::InvalidParams("invalid params for " + method + ": params must be an object of named parameters");
	}
	const std::string error = schema::Validate(descriptor->params, params, "params");
	if(error.empty()) return std::nullopt;
	return MethodResult::InvalidParams("invalid params for " + method + ": " + error);
}

} // namespace automation
