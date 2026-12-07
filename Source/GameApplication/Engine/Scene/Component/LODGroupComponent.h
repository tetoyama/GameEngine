// =======================================================================
//
// LODGroupComponent.h
//
// ISSUE-064: 画面上の大きさで描画する Renderer の組を切り替える LOD Group。
//
//   親 Entity に付け、Level ごとに「画面相対高さの下限」と「その Level で描く Renderer Entity」を持つ。
//   Renderer は MeshRenderer / ModelRenderer を持つ任意の Entity (通常は子)。
//   選択は View ごとの描画判定 (LodRuntime) で行い、RenderPacket は変更しない
//   (= Level が切り替わっても ISSUE-052 の差分更新で Packet の作り直しは起きない)。
//
//   画面相対高さ = Group の World サイズ / 視点距離での画面の縦の大きさ (Unity の LODGroup と同じ定義)。
//   Size が 0 以下なら Member の CullingComponent World Bounds から自動で求める。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Backends/myVector3.h"
#include "Entity/Entity.h"
#include "Scene/System/Render/Lod/LodSelection.h"

struct LODGroupLevel {
	// この Level を使う画面相対高さの下限 (0..1、Level 0 から降順)。
	float screenRelativeHeight = 0.5f;
	std::vector<Entity> renderers;
};

struct LODGroupComponent {
	std::vector<LODGroupLevel> levels;
	// Group の基準点 (Entity の World 位置からのオフセット)。Size 自動時は Bounds 中心を使う。
	Vector3 localCenter = Vector3(0.0f, 0.0f, 0.0f);
	// World サイズ (m)。0 以下なら自動。
	float size = 0.0f;
	// Cross-fade 帯の幅 (閾値に対する割合)。
	float fadeWidth = 0.1f;
	bool crossFade = true;
	// 最後の Level の閾値を下回ったら何も描かない。
	bool cullBelowLastLevel = true;
	// Editor の LOD Preview。0 以上なら常にこの Level。保存しない。
	int previewLevel = -1;

	// --- 実行時の表示用 (LodRuntime が書く、保存しない) ---
	int debugLevel = -1;
	float debugScreenHeight = 0.0f;
	float debugCoverage = 1.0f;
	float debugResolvedSize = 0.0f;

	YAML::Node encode();
	bool decode(SceneContext* context, const YAML::Node& node);
	void inspector(SceneContext* context);
};

#include "Scene/scene.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Component/transformComponent.h"

namespace LODGroupOperations {

inline YAML::Node Encode(const LODGroupComponent& group){
	YAML::Node node;
	YAML::Node levels(YAML::NodeType::Sequence);
	for(const LODGroupLevel& level : group.levels){
		YAML::Node levelNode;
		levelNode["ScreenRelativeHeight"] = level.screenRelativeHeight;
		YAML::Node renderers(YAML::NodeType::Sequence);
		for(const Entity renderer : level.renderers){
			renderers.push_back(renderer.GetIndex());
		}
		levelNode["Renderers"] = renderers;
		levels.push_back(levelNode);
	}
	node["Levels"] = levels;
	node["LocalCenter"] = group.localCenter;
	node["Size"] = group.size;
	node["FadeWidth"] = group.fadeWidth;
	node["CrossFade"] = group.crossFade;
	node["CullBelowLastLevel"] = group.cullBelowLastLevel;
	return node;
}

inline bool Decode(LODGroupComponent& group, SceneContext*, const YAML::Node& node){
	if(!node.IsMap()) return false;
	group.levels.clear();
	if(node["Levels"] && node["Levels"].IsSequence()){
		for(const YAML::Node& levelNode : node["Levels"]){
			if(group.levels.size() >= LodMaxLevels) break;
			LODGroupLevel level;
			if(levelNode["ScreenRelativeHeight"]){
				level.screenRelativeHeight = levelNode["ScreenRelativeHeight"].as<float>();
			}
			if(levelNode["Renderers"] && levelNode["Renderers"].IsSequence()){
				for(const YAML::Node& renderer : levelNode["Renderers"]){
					// Scene ロード後の参照再マップで現在の generation へ解決する。
					level.renderers.push_back(Entity(renderer.as<std::uint32_t>()));
				}
			}
			group.levels.push_back(std::move(level));
		}
	}
	if(node["LocalCenter"]) group.localCenter = node["LocalCenter"].as<Vector3>();
	if(node["Size"]) group.size = node["Size"].as<float>();
	if(node["FadeWidth"]) group.fadeWidth = (std::clamp)(node["FadeWidth"].as<float>(), 0.0f, 1.0f);
	if(node["CrossFade"]) group.crossFade = node["CrossFade"].as<bool>();
	if(node["CullBelowLastLevel"]) group.cullBelowLastLevel = node["CullBelowLastLevel"].as<bool>();
	return true;
}

// Entity 参照の再マップ (Scene ロード / Undo 復元)。
template<typename Remap>
inline void RemapReferences(LODGroupComponent& group, Remap&& remap){
	for(LODGroupLevel& level : group.levels){
		for(Entity& renderer : level.renderers){
			renderer = remap(renderer);
		}
		level.renderers.erase(
			std::remove_if(level.renderers.begin(), level.renderers.end(),
				[](Entity entity){ return entity.GetIndex() == 0; }),
			level.renderers.end());
	}
}

// 子 Entity の名前末尾 "_LOD<n>" から Level を組み立てる (Editor の Auto-fill)。
inline bool AutoFillFromChildren(LODGroupComponent& group, SceneContext* context, Entity owner){
	if(!context || !context->component) return false;
	const TransformComponent* transform = context->component->GetComponent<TransformComponent>(owner);
	if(!transform) return false;
	std::vector<std::vector<Entity>> found;
	for(const Entity child : transform->children){
		const NameComponent* name = context->component->GetComponent<NameComponent>(child);
		if(!name) continue;
		const std::size_t position = name->name.rfind("_LOD");
		if(position == std::string::npos || position + 4 >= name->name.size()) continue;
		const char digit = name->name[position + 4];
		if(digit < '0' || digit > '7') continue;
		const std::size_t level = static_cast<std::size_t>(digit - '0');
		if(found.size() <= level) found.resize(level + 1);
		found[level].push_back(child);
	}
	if(found.empty()) return false;
	const std::size_t previousCount = group.levels.size();
	group.levels.resize(found.size());
	for(std::size_t index = 0; index < found.size(); ++index){
		group.levels[index].renderers = found[index];
		if(index >= previousCount){
			// 既定の閾値: 0.6, 0.3, 0.15, ...
			group.levels[index].screenRelativeHeight = 0.6f / static_cast<float>(1u << index);
		}
	}
	return true;
}

inline void Inspect(LODGroupComponent& group, SceneContext* context, Entity owner){
	if(group.debugLevel >= 0){
		ImGui::Text("Current: LOD%d  (screen %.3f, coverage %.2f, size %.2fm)",
			group.debugLevel, group.debugScreenHeight, group.debugCoverage, group.debugResolvedSize);
	}else if(!group.levels.empty()){
		ImGui::Text("Current: Culled  (screen %.3f)", group.debugScreenHeight);
	}

	int preview = group.previewLevel;
	const int maxPreview = static_cast<int>(group.levels.size()) - 1;
	ImGui::SetNextItemWidth(160.0f);
	if(ImGui::SliderInt("Preview Level", &preview, -1, (std::max)(maxPreview, -1), preview < 0 ? "Auto" : "LOD%d")){
		group.previewLevel = preview;
	}

	ImGui::UndoDragFloat("Size (0=auto)", &group.size, 0.05f, 0.0f, 10000.0f);
	ImGui::UndoDragVec3("Local Center", group.localCenter);
	ImGui::UndoCheckbox("Cross Fade", &group.crossFade);
	ImGui::SameLine();
	ImGui::UndoCheckbox("Cull Below Last", &group.cullBelowLastLevel);
	ImGui::UndoSliderFloat("Fade Width", &group.fadeWidth, 0.0f, 1.0f);

	if(ImGui::Button("Auto-fill from children (_LOD<n>)")){
		AutoFillFromChildren(group, context, owner);
	}

	int removeLevel = -1;
	for(std::size_t levelIndex = 0; levelIndex < group.levels.size(); ++levelIndex){
		LODGroupLevel& level = group.levels[levelIndex];
		ImGui::PushID(static_cast<int>(levelIndex));
		const std::string header = "LOD" + std::to_string(levelIndex);
		if(ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)){
			ImGui::UndoSliderFloat("Screen Height", &level.screenRelativeHeight, 0.0f, 1.0f);
			int removeRenderer = -1;
			for(std::size_t rendererIndex = 0; rendererIndex < level.renderers.size(); ++rendererIndex){
				ImGui::PushID(static_cast<int>(rendererIndex));
				int entityIndex = static_cast<int>(level.renderers[rendererIndex].GetIndex());
				ImGui::SetNextItemWidth(100.0f);
				if(ImGui::InputInt("##Renderer", &entityIndex)){
					if(entityIndex <= 0){
						level.renderers[rendererIndex] = {};
					}else if(context && context->entity){
						level.renderers[rendererIndex] = context->entity->Resolve(static_cast<std::uint32_t>(entityIndex));
					}
				}
				ImGui::SameLine();
				const Entity renderer = level.renderers[rendererIndex];
				if(renderer && context && context->entity && context->entity->IsAlive(renderer)){
					const NameComponent* name = context->component->GetComponent<NameComponent>(renderer);
					ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "[%s]", name ? name->name.c_str() : "?");
				}else{
					ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "[Invalid]");
				}
				ImGui::SameLine();
				if(ImGui::SmallButton("x")) removeRenderer = static_cast<int>(rendererIndex);
				ImGui::PopID();
			}
			if(removeRenderer >= 0){
				level.renderers.erase(level.renderers.begin() + removeRenderer);
			}
			if(ImGui::SmallButton("+ Renderer")) level.renderers.push_back({});
			ImGui::SameLine();
			if(ImGui::SmallButton("Remove Level")) removeLevel = static_cast<int>(levelIndex);
			ImGui::TreePop();
		}
		ImGui::PopID();
	}
	if(removeLevel >= 0){
		group.levels.erase(group.levels.begin() + removeLevel);
	}
	if(group.levels.size() < LodMaxLevels && ImGui::Button("+ Level")){
		LODGroupLevel level;
		level.screenRelativeHeight = group.levels.empty()
			? 0.6f
			: group.levels.back().screenRelativeHeight * 0.5f;
		group.levels.push_back(level);
	}
}

} // namespace LODGroupOperations

inline YAML::Node LODGroupComponent::encode(){
	return LODGroupOperations::Encode(*this);
}

inline bool LODGroupComponent::decode(SceneContext* context, const YAML::Node& node){
	return LODGroupOperations::Decode(*this, context, node);
}

inline void LODGroupComponent::inspector(SceneContext* context){
	// Inspector は所有 Entity を受け取らないため、Component のアドレスから逆引きする。
	Entity owner{};
	if(context && context->component){
		for(const Entity entity : context->component->FindEntitiesWithComponent<LODGroupComponent>()){
			if(context->component->GetComponent<LODGroupComponent>(entity) == this){
				owner = entity;
				break;
			}
		}
	}
	LODGroupOperations::Inspect(*this, context, owner);
}

// ---- Schema (ISSUE-100) ----
#include "Scene/Schema/ComponentSchema.h"
inline void DescribeComponentSchema(schema::Tag<LODGroupComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Rendering";
	desc.description = "LOD group: switches which renderer entities draw by screen-relative height.";
	desc.Add({
		sc::Array("Levels", sc::ItemObject({
			sc::Float("ScreenRelativeHeight", "Lowest screen-relative height (0..1) that uses this level; descending from level 0.").Range(0, 1),
			sc::Array("Renderers", sc::Item(sc::FieldType::EntityRef), "Entity numbers of the MeshRenderer / ModelRenderer entities drawn at this level."),
		}), "Up to LodMaxLevels levels, highest detail first."),
		sc::Vec3("LocalCenter", "Group center offset from the entity's world position (bounds center when Size is automatic).").Units("m"),
		sc::Float("Size", "World size of the group; 0 or less = from the members' culling bounds.").Units("m"),
		sc::Float("FadeWidth", "Cross-fade band as a fraction of the threshold.").Range(0, 1),
		sc::Bool("CrossFade"),
		sc::Bool("CullBelowLastLevel", "Draw nothing below the last level's threshold."),
	});
}