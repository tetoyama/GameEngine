// Automation schema smoke test (ISSUE-098): the JSON Schema subset that validates automation params
// (type / required / additionalProperties / enum / const / ranges / items / anyOf / oneOf) and
// "$ref": "#/$defs/<name>" expansion with sibling overrides and properties / required merging.
// Header + one .cpp, no engine services.
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test AutomationSchemaSmokeTest

#include "Automation/AutomationSchema.cpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using automation::schema::Json;
namespace schema = automation::schema;

namespace {

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

bool Ok(const Json& s, const Json& value){
	const std::string error = schema::Validate(s, value);
	if(!error.empty()) std::fprintf(stderr, "  unexpected: %s\n", error.c_str());
	return error.empty();
}

// 違反になり、エラー文に fragment を含む。
bool Fails(const Json& s, const Json& value, const std::string& fragment){
	const std::string error = schema::Validate(s, value);
	if(error.empty()){ std::fprintf(stderr, "  accepted: %s\n", value.dump().c_str()); return false; }
	if(error.find(fragment) == std::string::npos){ std::fprintf(stderr, "  error '%s' lacks '%s'\n", error.c_str(), fragment.c_str()); return false; }
	return true;
}

void TestTypes(){
	CHECK(Ok(Json{ { "type", "integer" } }, 3));
	CHECK(Ok(Json{ { "type", "integer" } }, 18446744073709551615ull));
	CHECK(Fails(Json{ { "type", "integer" } }, 1.5, "expected integer, got number"));
	CHECK(Fails(Json{ { "type", "integer" } }, 1.0, "expected integer"));  // ids must be real integers
	CHECK(Ok(Json{ { "type", "number" } }, 3));
	CHECK(Ok(Json{ { "type", "number" } }, 3.25));
	CHECK(Fails(Json{ { "type", "number" } }, "3", "got string"));
	CHECK(Ok(Json{ { "type", Json::array({ "integer", "null" }) } }, nullptr));
	CHECK(Fails(Json{ { "type", Json::array({ "integer", "null" }) } }, true, "expected integer | null, got boolean"));
	CHECK(Ok(Json{ { "type", "boolean" } }, false));
	CHECK(Ok(Json::object(), Json::array({ 1, "x" })));  // {} accepts anything
	CHECK(Ok(true, 5));
	CHECK(Fails(false, 5, "not allowed"));
}

void TestObjects(){
	const Json s = Json::parse(R"json({
		"type": "object",
		"properties": {
			"id": {"type": "integer", "minimum": 0},
			"mode": {"type": "string", "enum": ["replace", "add"]},
			"position": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
			"name": {"type": "string", "minLength": 1}
		},
		"required": ["id"],
		"additionalProperties": false
	})json");
	CHECK(Ok(s, Json::parse(R"({"id": 4, "mode": "add", "position": [1, 2.5, 3], "name": "Player"})")));
	CHECK(Fails(s, Json::object(), "params: missing required property 'id'"));
	CHECK(Fails(s, Json::parse(R"({"id": -1})"), "params.id: must be >= 0"));
	CHECK(Fails(s, Json::parse(R"({"id": "4"})"), "params.id: expected integer, got string"));
	CHECK(Fails(s, Json::parse(R"({"id": 1, "mode": "toggle"})"), "params.mode: must be one of replace | add"));
	CHECK(Fails(s, Json::parse(R"({"id": 1, "position": [1, 2]})"), "params.position: needs at least 3 items"));
	CHECK(Fails(s, Json::parse(R"({"id": 1, "position": [1, 2, 3, 4]})"), "at most 3 items"));
	CHECK(Fails(s, Json::parse(R"({"id": 1, "position": [1, "y", 3]})"), "params.position[1]: expected number"));
	CHECK(Fails(s, Json::parse(R"({"id": 1, "name": ""})"), "params.name: must not be empty"));
	CHECK(Fails(s, Json::parse(R"({"id": 1, "rotation": [0, 0, 0]})"), "unknown property 'rotation' (allowed: id, mode, name, position)"));
	CHECK(Fails(Json::parse(R"({"type": "object", "properties": {}, "additionalProperties": false})"), Json::parse(R"({"x": 1})"),
		"this method takes no parameters"));
	// additionalProperties の Schema
	const Json map = Json::parse(R"({"type": "object", "additionalProperties": {"type": "string"}})");
	CHECK(Ok(map, Json::parse(R"({"Up": "<Keyboard>/w"})")));
	CHECK(Fails(map, Json::parse(R"({"Up": 3})"), "params.Up: expected string"));
	// 既定では追加のプロパティを許す (result 用)
	CHECK(Ok(Json::parse(R"({"type": "object", "properties": {"a": {"type": "integer"}}})"), Json::parse(R"({"b": true})")));
}

void TestRangesAndCombinators(){
	CHECK(Fails(Json::parse(R"({"type": "number", "exclusiveMinimum": 0})"), 0, "must be > 0"));
	CHECK(Ok(Json::parse(R"({"type": "number", "exclusiveMinimum": 0})"), 0.25));
	CHECK(Fails(Json::parse(R"({"type": "integer", "maximum": 5})"), 6, "must be <= 5"));
	CHECK(Fails(Json::parse(R"({"type": "number", "exclusiveMaximum": 1})"), 1, "must be < 1"));
	CHECK(Fails(Json::parse(R"({"const": "all"})"), "some", "must be \"all\""));

	const Json value = Json::parse(R"({"anyOf": [{"type": "number"}, {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}]})");
	CHECK(Ok(value, 0.5));
	CHECK(Ok(value, Json::array({ 0.5, -1 })));
	CHECK(Fails(value, Json::array({ 0.5 }), "does not match any allowed form"));
	CHECK(Fails(value, "x", "does not match any allowed form"));

	const Json one = Json::parse(R"({"oneOf": [{"type": "integer"}, {"type": "number"}]})");
	CHECK(Ok(one, 0.5));
	CHECK(Fails(one, 2, "matches more than one form"));
	// type の配列と範囲の組み合わせ (input.binding.set の part)
	const Json part = Json::parse(R"({"type": ["string", "integer"], "minimum": -2, "maximum": 3})");
	CHECK(Ok(part, "Up"));
	CHECK(Ok(part, -2));
	CHECK(Fails(part, 4, "must be <= 3"));
}

void TestRefs(){
	const Json defs = Json::parse(R"json({
		"vec3": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "[x, y, z]"},
		"summary": {"type": "object", "properties": {"id": {"type": "integer"}, "pos": {"$ref": "#/$defs/vec3"}}, "required": ["id"]},
		"loopA": {"$ref": "#/$defs/loopB"},
		"loopB": {"$ref": "#/$defs/loopA"}
	})json");
	std::vector<std::string> problems;
	const Json expanded = schema::ExpandRefs(Json::parse(R"json({
		"type": "object",
		"properties": {
			"position": {"$ref": "#/$defs/vec3", "description": "radians"},
			"item": {"$ref": "#/$defs/summary", "properties": {"extra": {"type": "boolean"}}, "required": ["extra", "id"]}
		}
	})json"), defs, &problems);
	CHECK(problems.empty());
	CHECK(expanded["properties"]["position"]["minItems"] == 3);
	CHECK(expanded["properties"]["position"]["description"] == "radians");   // sibling overrides
	CHECK(expanded.dump().find("$ref") == std::string::npos);
	const Json& item = expanded["properties"]["item"];
	CHECK(item["properties"].contains("id") && item["properties"].contains("pos") && item["properties"].contains("extra"));
	CHECK(item["required"] == Json::array({ "id", "extra" }));               // merged, no duplicates
	CHECK(item["properties"]["pos"]["maxItems"] == 3);                        // nested refs expand too
	CHECK(defs["summary"]["required"].size() == 1);                           // defs are not modified

	CHECK(Ok(expanded, Json::parse(R"({"position": [0, 1, 2], "item": {"id": 3, "extra": true}})")));
	CHECK(Fails(expanded, Json::parse(R"({"item": {"id": 3}})"), "params.item: missing required property 'extra'"));

	problems.clear();
	schema::ExpandRefs(Json::parse(R"({"$ref": "#/$defs/missing"})"), defs, &problems);
	CHECK(problems.size() == 1 && problems[0].find("unresolved") != std::string::npos);
	problems.clear();
	schema::ExpandRefs(Json::parse(R"({"$ref": "#/$defs/loopA"})"), defs, &problems);
	CHECK(problems.size() == 1 && problems[0].find("recursive") != std::string::npos);
}

void TestNormalize(){
	const Json none = schema::NormalizeParamsSchema(Json::object());
	CHECK(none["type"] == "object" && none["additionalProperties"] == false && none["properties"].empty());
	CHECK(Ok(none, Json::object()));
	CHECK(Fails(none, Json::parse(R"({"x": 1})"), "takes no parameters"));
	CHECK(Fails(none, Json::array(), "expected object, got array"));
	const Json open = schema::NormalizeParamsSchema(Json::parse(R"({"properties": {"a": {}}, "additionalProperties": true})"));
	CHECK(open["additionalProperties"] == true);
	CHECK(schema::NormalizeParamsSchema(Json(nullptr))["type"] == "object");
}

} // namespace

int main(){
	TestTypes();
	TestObjects();
	TestRangesAndCombinators();
	TestRefs();
	TestNormalize();
	std::printf("AutomationSchemaSmokeTest passed\n");
	return 0;
}
