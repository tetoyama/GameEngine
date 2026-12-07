// =======================================================================
//
// SceneSchemaValidationSmokeTest.cpp
//
// ISSUE-100: SchemaValidation (scene / prefab validator) on hand-written descriptors.
// The engine-wide catalog (every registered component) is checked by
// `GameEngine.exe --export-schema` / Tools/Schema/Update-SchemaReference.ps1.
//
// smoke: sources Source/GameApplication/Engine/Scene/Schema/SchemaValidation.cpp
//
// =======================================================================
#include <cstdio>
#include <cstdlib>
#include <string>

#include "Engine/Scene/Schema/SchemaValidation.h"

namespace {

int g_failures = 0;

void Expect(bool condition, const char* what){
	if(!condition){
		std::fprintf(stderr, "FAILED: %s\n", what);
		++g_failures;
	}
}

bool HasCode(const schema::SceneValidationResult& result, const std::string& code, const std::string& field = {}){
	for(const schema::Diagnostic& diagnostic : result.diagnostics){
		if(diagnostic.code == code && (field.empty() || diagnostic.field == field)) return true;
	}
	return false;
}

schema::ComponentSchemaSet MakeSchemas(){
	using namespace schema;
	ComponentSchemaSet set;

	ComponentDesc transform;
	transform.name = "TransformComponent";
	transform.Add(Vec3("Position"));
	transform.Add(Quaternion("Rotation"));
	transform.Add(Vec3("Scale"));
	transform.Add(EntityRef("Parent"));
	set.components.push_back(transform);

	ComponentDesc light;
	light.name = "LightComponent";
	light.Add(IntEnum("Type", { { "0", "Directional" }, { "1", "Point" }, { "2", "Spot" } }));
	light.Add(Float("Intensity").Min(0.0));
	light.Add(Color("Color", 3).Seq());
	light.Add(AssetRef("Cookie", "texture").Conditional());
	set.components.push_back(light);

	ComponentDesc script;
	script.name = "scriptComponent";
	script.dynamicField = Any("*");
	set.components.push_back(script);
	return set;
}

} // namespace

int main(){
	const schema::ComponentSchemaSet schemas = MakeSchemas();

	// A valid scene: no diagnostics.
	{
		const YAML::Node root = YAML::Load(R"yaml(
FormatVersion: 2
Entities:
  - Entity: 1
    Components:
      - Component: TransformComponent
        Position: {x: 0, y: 1, z: 2}
        Rotation: [0, 0, 0, 1]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 0
  - Entity: 2
    Components:
      - Component: TransformComponent
        Position: {x: 0, y: 0, z: 0}
        Rotation: [0, 0, 0, 1]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 1
      - Component: LightComponent
        Type: 1
        Intensity: 2.5
        Color: [1, 0.5, 0.25]
        Cookie: {guid: 0123456789abcdef0123456789abcdef, path: Asset/Texture/cookie.png}
      - Component: scriptComponent
        anything: [1, 2, 3]
)yaml");
		const schema::SceneValidationResult result = schema::ValidateSceneDocument(schemas, root, "valid.scene");
		for(const schema::Diagnostic& diagnostic : result.diagnostics){
			std::fprintf(stderr, "  unexpected: %s %s %s\n", diagnostic.code.c_str(), diagnostic.path.c_str(), diagnostic.message.c_str());
		}
		Expect(result.diagnostics.empty(), "valid scene has no diagnostics");
		Expect(result.kind == "scene", "kind is scene");
		Expect(result.entityCount == 2, "entity count");
		Expect(result.componentCount == 4, "component count");
	}

	// Problems: unknown component / field, type mismatch, bad enum, unresolved and duplicate ids.
	{
		const YAML::Node root = YAML::Load(R"yaml(
Entities:
  - Entity: 1
    Components:
      - Component: TransformComponent
        Position: {x: 0, y: one, z: 2}
        Rotation: [0, 0, 1]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 99
        Extra: 3
      - Component: MissingComponent
  - Entity: 1
    Components:
      - Component: LightComponent
        Type: 7
        Intensity: -1
        Color: red
)yaml");
		const schema::SceneValidationResult result = schema::ValidateSceneDocument(schemas, root, "broken.scene");
		Expect(HasCode(result, "type-mismatch", "Position"), "non-numeric vector component");
		Expect(HasCode(result, "type-mismatch", "Rotation"), "quaternion with 3 elements");
		Expect(HasCode(result, "unresolved-entity-ref", "Parent"), "Parent 99 does not exist");
		Expect(HasCode(result, "unknown-field", "Extra"), "unknown field");
		Expect(HasCode(result, "unknown-component"), "unknown component");
		Expect(HasCode(result, "duplicate-entity-id"), "duplicate entity id");
		Expect(HasCode(result, "invalid-enum", "Type"), "light type 7");
		Expect(HasCode(result, "out-of-range", "Intensity"), "negative intensity");
		Expect(HasCode(result, "type-mismatch", "Color"), "color as a string");
		Expect(result.ErrorCount() > 0, "errors are counted");
		Expect(result.WarningCount() > 0, "warnings are counted");
	}

	// Prefab: LocalID instead of Entity.
	{
		const YAML::Node root = YAML::Load(R"yaml(
Entities:
  - LocalID: 0
    Components:
      - Component: TransformComponent
        Position: {x: 0, y: 0, z: 0}
        Rotation: [0, 0, 0, 1]
        Scale: {x: 1, y: 1, z: 1}
        Parent: 0
)yaml");
		const schema::SceneValidationResult result = schema::ValidateSceneDocument(schemas, root, "thing.prefab");
		Expect(result.kind == "prefab", "kind is prefab");
		Expect(result.ErrorCount() == 0, "prefab has no errors");
	}

	// ISSUE-056 prefab instances: PrefabInstance overrides are validated against the component schemas.
	{
		const YAML::Node root = YAML::Load(R"yaml(
FormatVersion: 2
Entities:
  - Entity: 12
    PrefabInstance:
      Source: {guid: 0123456789abcdef0123456789abcdef, path: Asset/Prefab/Enemy.prefab}
      Parent: 0
      Modifications:
        - {Target: "1", Component: LightComponent, Property: Intensity, Value: 3}
        - {Target: "1", Component: LightComponent, Property: Type, Value: 9}
        - {Target: "1", Component: LightComponent, Property: Nope, Value: 1}
      RemovedComponents: [{Target: "1", Component: TransformComponent}]
      AddedComponents: [{Target: "0", Data: {Component: LightComponent, Type: 0, Intensity: 1, Color: [1, 1, 1]}}]
      RemovedEntities: ["2"]
  - Entity: 13
    PrefabMember: {Instance: 12, Id: "1"}
  - Entity: 14
    PrefabMember: {Instance: 99, Id: "2"}
)yaml");
		const schema::SceneValidationResult result = schema::ValidateSceneDocument(schemas, root, "instances.scene");
		Expect(HasCode(result, "invalid-enum", "Type"), "modification value checked against the field");
		Expect(HasCode(result, "unknown-field", "Nope"), "modification of an unknown property");
		Expect(HasCode(result, "unresolved-entity-ref"), "PrefabMember.Instance 99");
		Expect(result.ErrorCount() == 1, "only the bad enum is an error");
		Expect(result.componentCount == 1, "added component counted");
	}

	// Not a scene.
	{
		const YAML::Node root = YAML::Load("Name: not a scene\n");
		const schema::SceneValidationResult result = schema::ValidateSceneDocument(schemas, root, "other.yaml");
		Expect(HasCode(result, "not-a-scene"), "document without Entities");
	}

	if(g_failures != 0){
		std::fprintf(stderr, "SceneSchemaValidationSmokeTest: %d failure(s)\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("SceneSchemaValidationSmokeTest: OK\n");
	return EXIT_SUCCESS;
}
