// =======================================================================
//
// poseAdjustComponent.h
//
// アニメーションの姿勢に、後から骨の動きを足す。ModelRenderer と同じ Entity に付ける。
//
//   Turns   : 骨 (と、その先) を、その場で回す。体をひねる、腕を広げる、頭を向ける、背中を丸める、など。
//   Shift   : 体ごとずらす。
//   Wall    : 頭や胴を、壁の面より手前に保つ (KeepOut の骨と半径)。足りない分だけ体を離す。
//   Pull    : Pulls の付いた手足が届くまで、体を引き寄せる。ぶら下がりなど。
//   Sway    : 骨 (胸など) とその先はそのまま、残りの体 (腰と脚) をその骨の周りに振る。ぶら下がった体の揺れなど。
//   Reaches : 手や足の先を、World の点へ伸ばす。先・その親・そのまた親の 3 本を曲げる。先の向きも決められる。
//
// 値は Script から毎フレーム書き換えてよい。上から順に効き、FootIKComponent はこの後に解く。
// 見た目だけを変える。アニメーションの Asset には触れない。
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

struct PoseAdjustComponent {
	struct Turn {
		std::string bone;
		Vector3 degrees;                  // X, Y, Z 軸の周り (度)。Z、X、Y の順に回す
		bool local = false;               // true: 骨自身の軸。false: Entity の軸 (X = 右、Y = 上、Z = 前)
		float weight = 1.0f;
		int index = -1;                   // 実行時
	};
	struct Reach {
		std::string bone;                 // 先の骨 (手首など)
		Vector3 target;                   // World の点
		float weight = 0.0f;
		Vector3 bend;                     // 肘や膝を出す向き (World)。0 なら今の向きのまま
		// 先の骨の向き (World)。基本姿勢 (T ポーズ) で前を向いている面と、上を向いている面の行き先。0 ならそのまま
		Vector3 forward, up;
		float turnWeight = 1.0f;
		float bendLimit = 180.0f, twistLimit = 180.0f;    // 手首の曲げとひねりの限り (度)
		bool pulls = false;               // 届かない時、体を Pull の向きへ引き寄せる
		int index = -1;                   // 実行時
		Vector3 tip;                      // 実行時: 解いた後の先の位置 (Entity 空間)
		Vector3 start, root;              // 実行時: 解く前の先と付け根の位置 (Entity 空間)
	};
	struct KeepOut {
		std::string bone;
		float radius = 0.1f;
		int index = -1;                   // 実行時
	};
	struct Sway {
		std::string bone;                 // 動かさない骨。空なら使わない
		std::string body;                 // 位置を調べる骨 (腰など)
		Vector3 turn;                     // World の軸の向き × 角度 (度)
		int index = -1, bodyIndex = -1;   // 実行時
		Vector3 pivot, at;                // 実行時: 振る前の bone と body の位置 (Entity 空間)
	};
	bool enabled = true;
	float weight = 1.0f;
	Sway sway;
	std::vector<Turn> turns;
	std::vector<Reach> reaches;
	float restYaw = 0.0f;                 // 基本姿勢が Entity の前から何度横を向いて作られているか。後ろ向きなら 180
	Vector3 shift;                        // World
	Vector3 wallPoint, wallNormal;        // World。面の上の点と、体のある側への向き
	float wallWeight = 0.0f, wallMost = 0.45f;
	std::vector<KeepOut> keepOut;
	Vector3 pull;                         // World の向き
	float pullWeight = 0.0f;
	Vector2 pullRange{0.0f, 0.6f};        // 動かしてよい量 (m)。負なら逆向きにも

	// ---- 実行時 (保存しない) ----
	Vector3 shifted, pushedWay, pulledWay;
	float pushed = 0.0f, pulled = 0.0f;
	const void* model = nullptr;
	std::string resolvedNames;
	std::vector<int> order, parents;      // 骨の番号を親から順に。parents は骨ごとの親 (-1 = なし)

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["Weight"] = weight;
		node["Turns"] = YAML::Node(YAML::NodeType::Sequence);
		for(const Turn& turn : turns){
			YAML::Node item;
			item["Bone"] = turn.bone;
			item["Degrees"] = turn.degrees;
			item["Local"] = turn.local;
			item["Weight"] = turn.weight;
			node["Turns"].push_back(item);
		}
		node["Reaches"] = YAML::Node(YAML::NodeType::Sequence);
		for(const Reach& reach : reaches){
			YAML::Node item;
			item["Bone"] = reach.bone;
			item["Target"] = reach.target;
			item["Weight"] = reach.weight;
			item["Bend"] = reach.bend;
			item["Forward"] = reach.forward;
			item["Up"] = reach.up;
			item["TurnWeight"] = reach.turnWeight;
			item["BendLimit"] = reach.bendLimit;
			item["TwistLimit"] = reach.twistLimit;
			item["Pulls"] = reach.pulls;
			node["Reaches"].push_back(item);
		}
		node["SwayBone"] = sway.bone;
		node["SwayBody"] = sway.body;
		node["SwayTurn"] = sway.turn;
		node["RestYaw"] = restYaw;
		node["Shift"] = shift;
		node["WallPoint"] = wallPoint;
		node["WallNormal"] = wallNormal;
		node["WallWeight"] = wallWeight;
		node["WallMost"] = wallMost;
		node["KeepOut"] = YAML::Node(YAML::NodeType::Sequence);
		for(const KeepOut& part : keepOut){
			YAML::Node item;
			item["Bone"] = part.bone;
			item["Radius"] = part.radius;
			node["KeepOut"].push_back(item);
		}
		node["Pull"] = pull;
		node["PullWeight"] = pullWeight;
		node["PullRange"] = pullRange;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["Weight"]) weight = node["Weight"].as<float>();
		if(node["Turns"]){
			turns.clear();
			for(const YAML::Node& item : node["Turns"]){
				Turn turn;
				if(item["Bone"]) turn.bone = item["Bone"].as<std::string>();
				if(item["Degrees"]) turn.degrees = item["Degrees"].as<Vector3>();
				if(item["Local"]) turn.local = item["Local"].as<bool>();
				if(item["Weight"]) turn.weight = item["Weight"].as<float>();
				turns.push_back(std::move(turn));
			}
		}
		if(node["Reaches"]){
			reaches.clear();
			for(const YAML::Node& item : node["Reaches"]){
				Reach reach;
				if(item["Bone"]) reach.bone = item["Bone"].as<std::string>();
				if(item["Target"]) reach.target = item["Target"].as<Vector3>();
				if(item["Weight"]) reach.weight = item["Weight"].as<float>();
				if(item["Bend"]) reach.bend = item["Bend"].as<Vector3>();
				if(item["Forward"]) reach.forward = item["Forward"].as<Vector3>();
				if(item["Up"]) reach.up = item["Up"].as<Vector3>();
				if(item["TurnWeight"]) reach.turnWeight = item["TurnWeight"].as<float>();
				if(item["BendLimit"]) reach.bendLimit = item["BendLimit"].as<float>();
				if(item["TwistLimit"]) reach.twistLimit = item["TwistLimit"].as<float>();
				if(item["Pulls"]) reach.pulls = item["Pulls"].as<bool>();
				reaches.push_back(std::move(reach));
			}
		}
		if(node["SwayBone"]) sway.bone = node["SwayBone"].as<std::string>();
		if(node["SwayBody"]) sway.body = node["SwayBody"].as<std::string>();
		if(node["SwayTurn"]) sway.turn = node["SwayTurn"].as<Vector3>();
		if(node["RestYaw"]) restYaw = node["RestYaw"].as<float>();
		if(node["Shift"]) shift = node["Shift"].as<Vector3>();
		if(node["WallPoint"]) wallPoint = node["WallPoint"].as<Vector3>();
		if(node["WallNormal"]) wallNormal = node["WallNormal"].as<Vector3>();
		if(node["WallWeight"]) wallWeight = node["WallWeight"].as<float>();
		if(node["WallMost"]) wallMost = node["WallMost"].as<float>();
		if(node["KeepOut"]){
			keepOut.clear();
			for(const YAML::Node& item : node["KeepOut"]){
				KeepOut part;
				if(item["Bone"]) part.bone = item["Bone"].as<std::string>();
				if(item["Radius"]) part.radius = item["Radius"].as<float>();
				keepOut.push_back(std::move(part));
			}
		}
		if(node["Pull"]) pull = node["Pull"].as<Vector3>();
		if(node["PullWeight"]) pullWeight = node["PullWeight"].as<float>();
		if(node["PullRange"]) pullRange = node["PullRange"].as<Vector2>();
		return true;
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoSliderFloat("Weight", &weight, 0.0f, 1.0f);
		const auto list = [](const char* title, const char* add, auto& items, auto&& fields){
			ImGui::SeparatorText(title);
			int remove = -1;
			for(size_t i = 0; i < items.size(); ++i){
				ImGui::PushID(&items[i]);
				ImGui::UndoInputText("Bone", &items[i].bone);
				fields(items[i]);
				if(ImGui::SmallButton("Remove")) remove = static_cast<int>(i);
				ImGui::Separator();
				ImGui::PopID();
			}
			if(remove >= 0) items.erase(items.begin() + remove);
			if(ImGui::Button(add)) items.emplace_back();
		};
		list("Turns", "Add Turn", turns, [](Turn& turn){
			ImGui::UndoDragFloat3("Degrees", &turn.degrees.x, 0.5f);
			ImGui::UndoCheckbox("Bone's Own Axes", &turn.local);
			ImGui::UndoSliderFloat("Weight##item", &turn.weight, 0.0f, 1.0f);
		});
		ImGui::SeparatorText("Body");
		ImGui::UndoDragFloat("Rest Pose Yaw (deg)", &restYaw, 1.0f, -180.0f, 180.0f);
		ImGui::UndoDragFloat3("Shift (World)", &shift.x, 0.01f);
		ImGui::UndoInputText("Sway Around Bone", &sway.bone);
		ImGui::UndoInputText("Swayed Body Bone", &sway.body);
		ImGui::UndoDragFloat3("Sway (World Axis x deg)", &sway.turn.x, 0.5f);
		ImGui::UndoSliderFloat("Pull Weight", &pullWeight, 0.0f, 1.0f);
		ImGui::UndoDragFloat3("Pull Direction (World)", &pull.x, 0.01f);
		ImGui::UndoDragFloat2("Pull Range (m)", &pullRange.x, 0.01f);
		ImGui::UndoSliderFloat("Wall Weight", &wallWeight, 0.0f, 1.0f);
		ImGui::UndoDragFloat3("Wall Point (World)", &wallPoint.x, 0.01f);
		ImGui::UndoDragFloat3("Wall Normal (World)", &wallNormal.x, 0.01f);
		ImGui::UndoDragFloat("Wall Most (m)", &wallMost, 0.01f, 0.0f, 2.0f);
		list("Kept Out Of The Wall", "Add Bone", keepOut, [](KeepOut& part){ ImGui::UndoDragFloat("Radius", &part.radius, 0.005f, 0.0f, 2.0f); });
		list("Reaches", "Add Reach", reaches, [](Reach& reach){
			ImGui::UndoDragFloat3("Target (World)", &reach.target.x, 0.01f);
			ImGui::UndoSliderFloat("Weight##item", &reach.weight, 0.0f, 1.0f);
			ImGui::UndoDragFloat3("Bend Towards (World)", &reach.bend.x, 0.01f);
			ImGui::UndoDragFloat3("Front Of The End (World)", &reach.forward.x, 0.01f);
			ImGui::UndoDragFloat3("Top Of The End (World)", &reach.up.x, 0.01f);
			ImGui::UndoSliderFloat("Turn Weight", &reach.turnWeight, 0.0f, 1.0f);
			ImGui::UndoSliderFloat("Most Bend (deg)", &reach.bendLimit, 0.0f, 180.0f);
			ImGui::UndoSliderFloat("Most Twist (deg)", &reach.twistLimit, 0.0f, 180.0f);
			ImGui::UndoCheckbox("Pulls The Body", &reach.pulls);
		});
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<PoseAdjustComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Animation";
	desc.description = "Adds bone movement on top of the animated pose: turns bones in place, or bends an arm or a leg so that its end reaches a point "
		"(visual only; needs a ModelRenderer on the same entity). Meant to be driven by scripts. Applied before FootIKComponent.";
	desc.Add({
		sc::Bool("Enabled"),
		sc::Float("Weight", "Strength of the whole component.").Range(0, 1),
		sc::Array("Turns", sc::ItemObject({
			sc::String("Bone"),
			sc::Vec3("Degrees", "Turn about X, Y and Z, applied in the order Z, X, Y.").Units("deg"),
			sc::Bool("Local", "Turn about the bone's own axes instead of the entity's (X = right, Y = up, Z = forward)."),
			sc::Float("Weight").Range(0, 1),
		}), "Bones turned in place, together with everything below them."),
		sc::Array("Reaches", sc::ItemObject({
			sc::String("Bone", "The end of the limb, such as a wrist. Its parent and grandparent bend."),
			sc::Vec3("Target", "World position to reach.").Units("m"),
			sc::Float("Weight").Range(0, 1),
			sc::Vec3("Bend", "World direction the elbow or knee points to. 0,0,0 keeps the animated one."),
			sc::Vec3("Forward", "World direction for the side of the end bone that faces forward in the rest pose (toes, or the thumb side of a hand). 0,0,0 keeps the animated turn."),
			sc::Vec3("Up", "World direction for the side of the end bone that faces up in the rest pose (top of a foot, back of a hand)."),
			sc::Float("TurnWeight", "Strength of Forward and Up.").Range(0, 1),
			sc::Float("BendLimit", "Most bend of the wrist or ankle from the rest pose.").Range(0, 180).Units("deg"),
			sc::Float("TwistLimit", "Most twist of the wrist or ankle from the rest pose.").Range(0, 180).Units("deg"),
			sc::Bool("Pulls", "The body moves along Pull until this limb reaches."),
		}), "Limbs bent towards a point."),
		sc::String("SwayBone", "Bone, such as the chest, that keeps its pose together with everything below it while the rest of the body swings about it. Empty = no sway."),
		sc::String("SwayBody", "Bone, such as the hips, whose position scripts can read before the sway."),
		sc::Vec3("SwayTurn", "World axis times the angle of the swing.").Units("deg"),
		sc::Float("RestYaw", "Which way the model's rest pose faces, from the entity's forward: 180 for a model built facing backwards. Used by Forward and Up.").Units("deg"),
		sc::Vec3("Shift", "Moves the whole body, in world directions.").Units("m"),
		sc::Vec3("WallPoint", "A point on the wall the body is kept out of (world).").Units("m"),
		sc::Vec3("WallNormal", "World direction out of the wall, towards the body."),
		sc::Float("WallWeight", "0 = the wall is not used.").Range(0, 1),
		sc::Float("WallMost", "Most the body moves away from the wall.").Units("m"),
		sc::Array("KeepOut", sc::ItemObject({
			sc::String("Bone"),
			sc::Float("Radius", "Distance kept between the bone and the wall.").Units("m"),
		}), "Bones that stay in front of the wall."),
		sc::Vec3("Pull", "World direction the body moves along so that the limbs with Pulls reach."),
		sc::Float("PullWeight", "0 = no pull.").Range(0, 1),
		sc::Vec2("PullRange", "Least and most movement along Pull. A negative least also moves the body the other way.").Units("m"),
	});
}
