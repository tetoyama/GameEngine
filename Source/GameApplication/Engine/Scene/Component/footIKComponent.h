// =======================================================================
//
// footIKComponent.h
//
// アニメーションする人型の足を、坂・階段・段差の面に合わせる。ModelRenderer と同じ Entity に付ける。
//
//   ・足元の当たり判定を調べ、足首の高さと足の裏の傾きを変える。低い側の足が届くように腰も下げる。
//   ・Entity の原点は足元、足の裏は原点の高さにあるモデルを前提にする (Mixamo など)。
//   ・見た目だけを変える。当たり判定や移動、アニメーションの Asset には触れない。
//   ・足の裏 (靴底の頂点) は、どの向きでも床より下へ出さない。体を傾けた時や、つま先で蹴る時。
//   ・空中では自動で弱まる。自分で切り替えるなら weight を変える (泳ぐ、はしごを登る、など)。
//   ・lockFeet: 着いた足を、離れるまでその場に留める。進む速さとクリップの速さがずれても、足が滑って見えない。
//   ・drop: 足を残したまま腰を下げる (着地で沈む、踏ん張る)。weight や地面とは関係なく効く。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "scene.h"

struct FootIKComponent {
	bool enabled = true;
	float weight = 1.0f;
	std::string leftFoot, rightFoot;      // 足首の Bone。空なら名前から探す (膝と股は、その親とそのまた親)
	float maxStep = 0.4f;                 // 足を上下に動かす最大 (m)
	float maxFootAngle = 40.0f;           // 足の裏を傾ける最大 (度)。0 なら傾けない
	float followSpeed = 14.0f;            // 面の変化に追いつく速さ。小さいほど滑らかで遅い
	bool lockFeet = false;
	float lockSlip = 0.14f;               // 留めた所からこれだけ離れたら諦める (m)
	float drop = 0.0f;                    // 腰を下げる量 (m)。膝が曲がる
	bool logActivity = false;

	// ---- 実行時 (保存しない) ----
	struct Foot {
		int ankle = -1, knee = -1, hip = -1, toe = -1;   // Bone の番号
		float offset = 0.0f;                             // 今の上下 (m)
		float normal[3] = {0.0f, 1.0f, 0.0f};
		float shift[3] = {0.0f, 0.0f, 0.0f};             // 留めるためのずれ (World、m)
		float lock[3] = {0.0f, 0.0f, 0.0f};
		bool locked = false, released = true;            // released: 離れるまで留め直さない
		float position[3] = {0.0f, 0.0f, 0.0f};          // Script が読む: 足首の位置 (Entity 空間)
		float lift = 0.0f;                               // Script が読む: 足の裏の、下の面からの高さ (m)
		bool supported = false;                          // Script が読む: 下に立てる面がある
		struct Sole { int bone = -1; float at[3] = {}; };
		std::vector<Sole> sole;                          // 靴底の外側の頂点 (基本姿勢)
	};
	Foot feet[2];
	std::vector<uint8_t> regions;         // Bone ごと: 0 = 腰と一緒に動く、1〜3 = 左の腿・すね・足、4〜6 = 右
	const void* model = nullptr;          // regions を作ったモデル
	std::string resolvedNames;
	float pelvis = 0.0f;
	float grounded = 0.0f;
	bool started = false;
	double time = 0.0;
	double nextLog = 0.0;

	YAML::Node encode(){
		YAML::Node node;
		node["Enabled"] = enabled;
		node["Weight"] = weight;
		node["LeftFoot"] = leftFoot;
		node["RightFoot"] = rightFoot;
		node["MaxStep"] = maxStep;
		node["MaxFootAngle"] = maxFootAngle;
		node["FollowSpeed"] = followSpeed;
		node["LockFeet"] = lockFeet;
		node["LockSlip"] = lockSlip;
		node["Drop"] = drop;
		node["LogActivity"] = logActivity;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Enabled"]) enabled = node["Enabled"].as<bool>();
		if(node["Weight"]) weight = node["Weight"].as<float>();
		if(node["LeftFoot"]) leftFoot = node["LeftFoot"].as<std::string>();
		if(node["RightFoot"]) rightFoot = node["RightFoot"].as<std::string>();
		if(node["MaxStep"]) maxStep = node["MaxStep"].as<float>();
		if(node["MaxFootAngle"]) maxFootAngle = node["MaxFootAngle"].as<float>();
		if(node["FollowSpeed"]) followSpeed = node["FollowSpeed"].as<float>();
		if(node["LockFeet"]) lockFeet = node["LockFeet"].as<bool>();
		if(node["LockSlip"]) lockSlip = node["LockSlip"].as<float>();
		if(node["Drop"]) drop = node["Drop"].as<float>();
		if(node["LogActivity"]) logActivity = node["LogActivity"].as<bool>();
		return true;
	}

	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Enabled", &enabled);
		ImGui::UndoSliderFloat("Weight", &weight, 0.0f, 1.0f);
		ImGui::UndoInputText("Left Foot Bone", &leftFoot);
		ImGui::UndoInputText("Right Foot Bone", &rightFoot);
		ImGui::TextDisabled("Empty = find the ankle bones by name.");
		ImGui::UndoSliderFloat("Max Step (m)", &maxStep, 0.0f, 1.0f);
		ImGui::UndoSliderFloat("Max Foot Angle", &maxFootAngle, 0.0f, 80.0f, "%.0f");
		ImGui::UndoSliderFloat("Follow Speed", &followSpeed, 1.0f, 60.0f, "%.0f");
		ImGui::UndoCheckbox("Lock Feet", &lockFeet);
		if(lockFeet) ImGui::UndoSliderFloat("Lock Slip (m)", &lockSlip, 0.0f, 0.5f);
		ImGui::UndoSliderFloat("Drop (m)", &drop, 0.0f, 0.5f);
		ImGui::UndoCheckbox("Log Activity", &logActivity);
		if(!model) ImGui::TextDisabled("Runs in Play mode");
		else if(feet[0].ankle < 0 || feet[1].ankle < 0) ImGui::TextUnformatted("The foot bones were not found. Type their names above.");
		else ImGui::Text("Left %+.2f m  Right %+.2f m  Pelvis %+.2f m", feet[0].offset, feet[1].offset, pelvis);
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<FootIKComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Animation";
	desc.description = "Bends the legs of an animated humanoid so that its feet rest on slopes, stairs and ledges (visual only; needs a "
		"ModelRenderer on the same entity, with the entity origin at the soles). Fades out in the air.";
	desc.Add({
		sc::Bool("Enabled"),
		sc::Float("Weight", "Strength of the correction.").Range(0, 1),
		sc::String("LeftFoot", "Left ankle bone. Empty = found by name. The knee and hip are its parent and grandparent."),
		sc::String("RightFoot", "Right ankle bone. Empty = found by name."),
		sc::Float("MaxStep", "Furthest a foot moves up or down.").Min(0).Units("m"),
		sc::Float("MaxFootAngle", "Furthest the sole tilts with the surface. 0 = keep the animated angle.").Range(0, 90).Units("deg"),
		sc::Float("FollowSpeed", "How fast the feet follow a change of the surface; lower is smoother.").Min(0),
		sc::Bool("LockFeet", "Hold a planted foot where it touched down until it lifts, so that it does not slide when the clip and the movement differ in speed."),
		sc::Float("LockSlip", "Distance from the held point at which the lock gives up.").Min(0).Units("m"),
		sc::Float("Drop", "Lowers the hips while the feet stay, bending the knees. Works at any Weight.").Min(0).Units("m"),
		sc::Bool("LogActivity", "Log the foot offsets as [foot-ik] lines."),
	});
}
