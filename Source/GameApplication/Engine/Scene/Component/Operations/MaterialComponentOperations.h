// =======================================================================
//
// MaterialComponentOperations.h
//
// MaterialComponent定義後にincludeする実装ヘッダー。
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include <algorithm>
#include <cfloat>
#include <span>
#include <string>
#include <vector>

#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "MaterialDescriptorInspector.h"
#include "Resources/Data/modelMaterialYamlSerialization.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Render/RenderSystem/ShaderMaterialProvider.h"
#include "Scene/scene.h"

namespace MaterialComponentOperations {

// 材質グラフの欄。エディタ (MaterialGraphPanel) が起動時に入れる。
inline void (*DrawGraphSettings)(MaterialGraphSettings& settings, SceneContext* context) = nullptr;

inline YAML::Node OptionalChild(
	const YAML::Node& node,
	const char* key
) noexcept {
	try{
		if(!node.IsMap()) return YAML::Node{};
		const YAML::Node child = node[key];
		if(child.IsDefined()) return child;
	}catch(const YAML::Exception&){
	}
	return YAML::Node{};
}

template<class T>
inline bool TryDecodeValue(
	const YAML::Node& node,
	const char* key,
	T& output
) noexcept {
	try{
		if(!node.IsMap()) return false;
		const YAML::Node child = node[key];
		if(!child.IsDefined() || child.IsNull()) return false;
		output = child.as<T>();
		return true;
	}catch(const YAML::Exception&){
		return false;
	}
}

inline YAML::Node Encode(const MaterialComponent& component){
	YAML::Node node;
	// Legacy single-material fields remain for backward compatibility.
	node["ShaderID"] = component.ShaderID;
	node["Material"] = component.Material;
	node["MaterialSchemaVersion"] =
		ModelMaterialYamlSerialization::SchemaVersion;

	const YAML::Node materials =
		ModelMaterialYamlSerialization::EncodeCustomMaterials(
			component.materials
		);
	if(materials.size() != 0){
		node["Materials"] = materials;
	}
	if(component.graph.Used()){
		node["Graph"] = component.graph.path;
		for(const auto& [name, value] : component.graph.values){
			YAML::Node item;
			for(const float part : value) item.push_back(part);
			item.SetStyle(YAML::EmitterStyle::Flow);
			node["GraphValues"][name] = item;
		}
		for(const auto& [name, image] : component.graph.images) node["GraphImages"][name] = image;
	}
	return node;
}

inline bool Decode(MaterialComponent& component, const YAML::Node& node){
	try{
		if(!node.IsMap()){
			return false;
		}
	}catch(const YAML::Exception&){
		return false;
	}

	TryDecodeValue(node, "ShaderID", component.ShaderID);
	TryDecodeValue(node, "Material", component.Material);

	// 旧Scene / Play開始前のTemp SceneにはMaterials Nodeが存在しない。
	// yaml-cppのconst operator[]は欠落KeyにInvalidNodeを返すため、
	// 安全なNull Nodeへ変換して空Collectionとして復元する。
	ModelMaterialYamlSerialization::DecodeCustomMaterials(
		OptionalChild(node, "Materials"),
		component.materials
	);
	component.SanitizeMaterials();
	component.ShaderID = (std::max)(component.ShaderID, 0);

	component.graph = {};
	TryDecodeValue(node, "Graph", component.graph.path);
	try{
		if(const YAML::Node values = OptionalChild(node, "GraphValues"); values.IsMap()){
			for(const auto& entry : values){
				std::array<float, 4>& value = component.graph.values[entry.first.as<std::string>()];
				for(std::size_t part = 0; part < entry.second.size() && part < value.size(); ++part) value[part] = entry.second[part].as<float>();
			}
		}
		if(const YAML::Node images = OptionalChild(node, "GraphImages"); images.IsMap()){
			for(const auto& entry : images) component.graph.images[entry.first.as<std::string>()] = entry.second.as<std::string>();
		}
	}catch(const YAML::Exception&){
	}
	return true;
}

inline void BeginPropertyRow(const char* label){
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted(label);
	ImGui::TableSetColumnIndex(1);
	ImGui::SetNextItemWidth(-FLT_MIN);
}

inline void Inspect(MaterialComponent& component, SceneContext* context){
	ImGui::PushID(&component);
	ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f, 4.0f));

	IShaderMaterialProvider* shaderProvider =
		context && context->system
			? context->system->GetSystem<IShaderMaterialProvider>()
			: nullptr;
	std::span<const ShaderMaterial> shaderMaterials;
	if(shaderProvider){
		shaderMaterials = shaderProvider->GetShaderMaterials();
	}

	std::vector<std::string> shaderNames;
	std::vector<const char*> shaderNamePointers;
	shaderNames.reserve(shaderMaterials.size());
	for(const ShaderMaterial& material : shaderMaterials){
		shaderNames.push_back(material.entryPoint);
	}
	shaderNamePointers.reserve(shaderNames.size());
	for(const std::string& name : shaderNames){
		shaderNamePointers.push_back(name.c_str());
	}

	if(ImGui::BeginTable(
		"MaterialProperties",
		2,
		ImGuiTableFlags_SizingStretchProp |
		ImGuiTableFlags_NoSavedSettings |
		ImGuiTableFlags_BordersInnerV
	)){
		ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed, 96.0f);
		ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

		BeginPropertyRow("Shader");
		if(!shaderNamePointers.empty()){
			component.ShaderID = (std::clamp)(
				component.ShaderID,
				0,
				static_cast<int>(shaderNamePointers.size()) - 1
			);
			ImGui::Combo(
				"##Shader",
				&component.ShaderID,
				shaderNamePointers.data(),
				static_cast<int>(shaderNamePointers.size())
			);
		} else {
			component.ShaderID = 0;
			ImGui::TextDisabled("No shaders registered");
		}

		BeginPropertyRow("Base Color");
		ImGui::UndoColorEdit4(
			"##BaseColor",
			&component.Material.BaseColor.x,
			ImGuiColorEditFlags_Float |
			ImGuiColorEditFlags_AlphaBar |
			ImGuiColorEditFlags_AlphaPreviewHalf
		);

		BeginPropertyRow("Metallic");
		ImGui::UndoDragFloat(
			"##Metallic",
			&component.Material.Metallic,
			0.01f,
			0.0f,
			1.0f
		);

		BeginPropertyRow("Roughness");
		ImGui::UndoDragFloat(
			"##Roughness",
			&component.Material.Roughness,
			0.01f,
			0.0f,
			1.0f
		);

		BeginPropertyRow("Ambient Occlusion");
		ImGui::UndoDragFloat(
			"##AmbientOcclusion",
			&component.Material.AO,
			0.01f,
			0.0f,
			1.0f
		);

		BeginPropertyRow("Emissive");
		ImGui::UndoColorEdit4(
			"##Emissive",
			&component.Material.EmissiveColor.x,
			ImGuiColorEditFlags_Float |
			ImGuiColorEditFlags_HDR |
			ImGuiColorEditFlags_AlphaBar
		);

		BeginPropertyRow("Environment Map");
		bool useEnvironmentMap =
			(component.Material.MaterialFlags & MATERIAL_FLAG_USE_ENVIRONMENT_MAP) != 0;
		if(ImGui::UndoCheckbox("##UseEnvironmentMap", &useEnvironmentMap)){
			if(useEnvironmentMap){
				component.Material.MaterialFlags |= MATERIAL_FLAG_USE_ENVIRONMENT_MAP;
			} else {
				component.Material.MaterialFlags &= ~MATERIAL_FLAG_USE_ENVIRONMENT_MAP;
			}
		}

		ImGui::EndTable();
	}

	if(DrawGraphSettings) DrawGraphSettings(component.graph, context);

	ImGui::Separator();
	MaterialDescriptorInspector::DrawCustomMaterials(
		component.materials,
		shaderMaterials
	);

	ImGui::PopStyleVar();
	ImGui::PopID();
}

} // namespace MaterialComponentOperations

inline YAML::Node MaterialComponent::encode(){
	return MaterialComponentOperations::Encode(*this);
}

inline bool MaterialComponent::decode(SceneContext*, const YAML::Node& node){
	return MaterialComponentOperations::Decode(*this, node);
}

inline void MaterialComponent::inspector(SceneContext* context){
	MaterialComponentOperations::Inspect(*this, context);
}

// MaterialDescriptor (ModelMaterialYamlSerialization::EncodeDescriptor) の形。ModelRenderer と共有する。
inline schema::FieldDesc MaterialDescriptorSchema(const std::string& key){
	namespace sc = schema;
	return sc::Object(key, {
		sc::UInt("Version", "Descriptor schema version."),
		sc::Int("ShaderID", "Shader material index.").Min(0),
		sc::Object("Parameters", {
			sc::Color("BaseColor", 4).Seq(),
			sc::Color("EmissiveColor", 3).Seq(),
			sc::Float("Metallic").Range(0, 1),
			sc::Float("Roughness").Range(0, 1),
			sc::Float("AmbientOcclusion").Range(0, 1),
			sc::Float("EmissiveIntensity").Min(0),
			sc::Float("Opacity").Range(0, 1),
			sc::Float("NormalScale"),
			sc::Float("HeightScale"),
		}),
		sc::Array("Textures", sc::ItemObject({
			sc::NameEnum("Semantic", { "BaseColor", "Normal", "Bump", "Height", "Metallic", "Roughness", "AmbientOcclusion", "Emissive", "Opacity" }),
			sc::NameEnum("ColorSpace", { "Linear", "SRGB" }),
			sc::AssetRef("SourcePath", "texture", "Texture path as referenced by the model.").Conditional(),
			sc::AssetRef("AssetPath", "texture", "Texture asset overriding the source.").Conditional(),
			sc::UInt("SourceTextureIndex", "Embedded texture index in the model.").Conditional(),
			sc::UInt("UVChannel").Max(255),
			sc::FloatArray("UVScale", 2),
			sc::FloatArray("UVOffset", 2),
			sc::Float("UVRotation"),
			sc::Float("Strength"),
			sc::Bool("Embedded"),
		})).Conditional(),
		sc::Object("RenderState", {
			sc::NameEnum("AlphaMode", { "Opaque", "Masked", "Blend" }),
			sc::NameEnum("CullMode", { "None", "Front", "Back" }),
			sc::Float("AlphaCutoff").Range(0, 1),
			sc::Bool("DepthWrite"),
			sc::Bool("ReceiveShadow"),
		}),
		sc::UInt("LegacyMaterialFlags", "MATERIAL_FLAG_* bits of the legacy material."),
	}, "Inline material descriptor.");
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<MaterialComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "Legacy single material (ShaderID + Material) plus the custom materials used by ModelRenderer sub-meshes.";
	desc.Add({
		sc::Int("ShaderID", "Shader material index (legacy single material).").Min(0),
		sc::Object("Material", {
			sc::Color("BaseColor", 4),
			sc::Float("Metallic").Range(0, 1),
			sc::Float("Roughness").Range(0, 1),
			sc::Float("AO", "Ambient occlusion.").Range(0, 1),
			sc::Color("EmissiveColor", 3),
			sc::Float("EmissiveIntensity").Min(0),
			sc::Bool("UseDiffuseTexture", "Note: decode sets the flag when the key exists, whatever its value."),
			sc::Bool("UseNormalTexture", "Note: decode sets the flag when the key exists, whatever its value."),
			sc::Bool("UseEnvironmentMap", "Note: decode sets the flag when the key exists, whatever its value."),
		}, "Legacy single material."),
		sc::UInt("MaterialSchemaVersion", "Version of the Materials descriptor format (informational)."),
		sc::Array("Materials", sc::ItemObject({
			sc::UInt("ID", "Custom material ID (referenced by SubMeshes[].CustomMaterialID).").Min(1),
			sc::String("Name").Conditional(),
			MaterialDescriptorSchema("Descriptor"),
		}), "Custom materials. Omitted when there are none.").Conditional(),
		sc::AssetRef("Graph", "materialGraph", "Material graph (.matgraph) that reshapes the surface after the values and textures above.").Conditional(),
		sc::Map("GraphValues", sc::Item(sc::FieldType::Any), "Values of the graph's named nodes for this material: name -> [x, y, z, w].").Conditional(),
		sc::Map("GraphImages", sc::Item(sc::FieldType::Any), "Pictures of the graph's named nodes for this material: name -> texture path.").Conditional(),
	});
}
