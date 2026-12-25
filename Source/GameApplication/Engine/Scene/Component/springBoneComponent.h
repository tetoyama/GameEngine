// =======================================================================
//
// springBoneComponent.h
//
// 髪・服・尻尾・紐などの骨を、体の動きに遅れて揺らす。ModelRenderer と同じ Entity に付ける。
//
//   Chains    : 揺らす骨。付け根の骨の名前を書くと、その先も全部揺れる。
//               「Hair_*」のように * で終えると、その名前で始まる骨の列をまとめて選ぶ。
//   Colliders : 揺れた骨を入れない所 (頭、胴、脚など)。骨に付く球か、2 つの骨を結ぶ太い線。
//   Wind      : 風。Drag のある Chain がなびく。Script から変えてよい。
//
// 見た目だけを変える。アニメーション、PoseAdjust、FootIK の後に効く。再生中だけ動く。
//
// =======================================================================
#pragma once

#include <string>
#include <vector>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/myVector3.h"
#include "Backends/YAMLConverters.h"
#include "scene.h"
#include "Scene/System/Animation/SpringBoneMath.h"

struct SpringBoneComponent {
	struct Chain {
		std::string bone;
		float frequency = 3.0f;           // 元の姿勢へ戻る速さ (Hz)。小さいほど柔らかい
		float damping = 0.35f;            // 1 で揺れ戻さない
		float gravity = 0.0f;             // m/s²
		float drag = 0.5f;                // 1/s
		float maxAngle = 60.0f;           // 骨 1 本ごとの、元の向きからの最大 (度)
		float radius = 0.02f;             // m
	};
	struct Collider {
		std::string from, to;             // to が空なら球
		Vector3 offset;                   // 骨からのずれ (m、基本姿勢の向き)。両端とも動かす
		float radius = 0.1f;
		int fromIndex = -1, toIndex = -1; // 実行時
	};
	bool enabled = true;
	float weight = 1.0f;
	Vector3 wind;                         // World、m/s
	std::vector<Chain> chains;
	std::vector<Collider> colliders;

	// ---- 実行時 (保存しない) ----
	struct Joint {
		int bone = -1, next = -1;         // next: 先の骨。末端なら -1
		int parent = -1;
		int chain = 0;

		std::vector<int> below;           // bone とその先 (一緒に回す)
		springbone::Joint state;
	};
	std::vector<Joint> joints;            // 親から順
	const void* model = nullptr;
	std::string resolvedNames;

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["Weight"] = weight;
		node["Wind"] = wind;
		node["Chains"] = YAML::Node(YAML::NodeType::Sequence);
		for(const Chain& chain : chains){
			YAML::Node item;
			item["Bone"] = chain.bone;
			item["Frequency"] = chain.frequency;
			item["Damping"] = chain.damping;
			item["Gravity"] = chain.gravity;
			item["Drag"] = chain.drag;
			item["MaxAngle"] = chain.maxAngle;
			item["Radius"] = chain.radius;
			node["Chains"].push_back(item);
		}
		node["Colliders"] = YAML::Node(YAML::NodeType::Sequence);
		for(const Collider& collider : colliders){
			YAML::Node item;
			item["From"] = collider.from;
			item["To"] = collider.to;
			item["Offset"] = collider.offset;
			item["Radius"] = collider.radius;
			node["Colliders"].push_back(item);
		}
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["Weight"]) weight = node["Weight"].as<float>();
		if(node["Wind"]) wind = node["Wind"].as<Vector3>();
		if(node["Chains"]){
			chains.clear();
			for(const YAML::Node& item : node["Chains"]){
				Chain chain;
				if(item["Bone"]) chain.bone = item["Bone"].as<std::string>();
				if(item["Frequency"]) chain.frequency = item["Frequency"].as<float>();
				if(item["Damping"]) chain.damping = item["Damping"].as<float>();
				if(item["Gravity"]) chain.gravity = item["Gravity"].as<float>();
				if(item["Drag"]) chain.drag = item["Drag"].as<float>();
				if(item["MaxAngle"]) chain.maxAngle = item["MaxAngle"].as<float>();
				if(item["Radius"]) chain.radius = item["Radius"].as<float>();
				chains.push_back(std::move(chain));
			}
		}
		if(node["Colliders"]){
			colliders.clear();
			for(const YAML::Node& item : node["Colliders"]){
				Collider collider;
				if(item["From"]) collider.from = item["From"].as<std::string>();
				if(item["To"]) collider.to = item["To"].as<std::string>();
				if(item["Offset"]) collider.offset = item["Offset"].as<Vector3>();
				if(item["Radius"]) collider.radius = item["Radius"].as<float>();
				colliders.push_back(std::move(collider));
			}
		}
		return true;
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoSliderFloat("Weight", &weight, 0.0f, 1.0f);
		ImGui::UndoDragFloat3("Wind (m/s)", &wind.x, 0.1f);
		const auto list = [](const char* title, const char* add, auto& items, auto&& fields){
			ImGui::SeparatorText(title);
			int remove = -1;
			for(size_t i = 0; i < items.size(); ++i){
				ImGui::PushID(&items[i]);
				fields(items[i]);
				if(ImGui::SmallButton("Remove")) remove = static_cast<int>(i);
				ImGui::Separator();
				ImGui::PopID();
			}
			if(remove >= 0) items.erase(items.begin() + remove);
			if(ImGui::Button(add)) items.emplace_back();
		};
		list("Chains", "Add Chain", chains, [](Chain& chain){
			ImGui::UndoInputText("First Bone", &chain.bone);
			ImGui::SetItemTooltip("The bones below it swing too. Hair_* picks every chain whose name starts with Hair_");
			ImGui::UndoSliderFloat("Frequency (Hz)", &chain.frequency, 0.0f, 10.0f);
			ImGui::UndoSliderFloat("Damping", &chain.damping, 0.0f, 1.5f);
			ImGui::UndoSliderFloat("Gravity (m/s2)", &chain.gravity, 0.0f, 30.0f);
			ImGui::UndoSliderFloat("Air Drag", &chain.drag, 0.0f, 5.0f);
			ImGui::UndoSliderFloat("Max Angle", &chain.maxAngle, 0.0f, 180.0f, "%.0f");
			ImGui::UndoDragFloat("Radius (m)", &chain.radius, 0.001f, 0.0f, 1.0f);
		});
		list("Colliders", "Add Collider", colliders, [](Collider& collider){
			ImGui::UndoInputText("From Bone", &collider.from);
			ImGui::UndoInputText("To Bone", &collider.to);
			ImGui::SetItemTooltip("Empty = a ball at From");
			ImGui::UndoDragFloat3("Offset (m)", &collider.offset.x, 0.005f);
			ImGui::UndoDragFloat("Radius (m)", &collider.radius, 0.001f, 0.0f, 5.0f);
		});
		if(model) ImGui::Text("%d swinging bones", static_cast<int>(joints.size()));
		else ImGui::TextDisabled("Runs in Play mode");
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<SpringBoneComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Animation";
	desc.description = "Lets hair, clothes, tails and straps swing behind the body's movement (visual only; needs a ModelRenderer with bones for "
		"them on the same entity). Applied after PoseAdjustComponent and FootIKComponent, in Play mode.";
	desc.Add({
		sc::Bool("Enabled"),
		sc::Float("Weight", "0 = the animated pose, 1 = full swing.").Range(0, 1),
		sc::Vec3("Wind", "World wind velocity. Moves the chains that have Drag.").Units("m/s"),
		sc::Array("Chains", sc::ItemObject({
			sc::String("Bone", "First bone of the chain; everything below it swings too. A name ending in * picks every chain whose bones start with it, such as Hair_*."),
			sc::Float("Frequency", "How fast it returns to the animated pose. Lower is softer.").Range(0, 15).Units("Hz"),
			sc::Float("Damping", "How quickly the swing dies out. 1 = no swinging back.").Min(0),
			sc::Float("Gravity", "Extra downward pull.").Min(0).Units("m/s2"),
			sc::Float("Drag", "How strongly the air holds it back: fast movement and wind make it stream.").Min(0).Units("1/s"),
			sc::Float("MaxAngle", "Most each bone turns away from the animated pose.").Range(0, 180).Units("deg"),
			sc::Float("Radius", "Thickness used against the colliders.").Min(0).Units("m"),
		}), "Bones that swing."),
		sc::Array("Colliders", sc::ItemObject({
			sc::String("From", "Bone the collider is attached to."),
			sc::String("To", "Second bone for a capsule. Empty = a ball."),
			sc::Vec3("Offset", "Moves the collider from the bones, along the axes of the rest pose.").Units("m"),
			sc::Float("Radius").Min(0).Units("m"),
		}), "Parts of the body that the chains stay out of."),
	});
}
