#pragma once

// 自由に作る遊びの、設計図の道具。雛形「Voxel World」のプレイヤーに、VoxelBuilder と並べて付けてある。
// Player/Plan で出し入れし、Player/NextShape で道具を替える。
//
//   範囲を写す : 左と右で箱の 2 つの角を決め、ホイールで上の面を動かし、Player/Keep で構造物のファイルに書く
//   置く       : ホイールで選び、左で向きを変え、右で置く
//   面を伸ばす : 右で、ねらった面をつながっている分だけ 1 マス伸ばす。左で引っ込める
//
// どれも Player/Undo で戻る。書いた物は、エディタの Voxel Structures でも開ける (Docs/Voxel_World.md)。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include "Scene/System/Voxel/VoxelScriptAPI.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

class VoxelBuilder;

class VoxelBlueprint : public IScriptComponent {

	const char* GetScriptName() const override { return "VoxelBlueprint"; }

	BEGIN_SCRIPT_REFLECT(VoxelBlueprint)
		SCRIPT_REFLECT_FIELD(std::string, cameraName, "Camera")
		SCRIPT_REFLECT_FIELD(float, reach, 48.0f, ScriptRange(4.0f, 200.0f), ScriptTooltip("How far from the character plans can be aimed (m)"))
		SCRIPT_REFLECT_FIELD(std::string, check, "", ScriptHeader("Check"), ScriptTooltip("all: writes, places, turns and removes a plan by itself. range, place, extend: only shows that tool"))

public:
	VoxelBlueprint(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	bool Active() const { return m_active; }

protected:
	void OnUpdate(float dt) override;

private:
	enum class Tool { Range, Place, Extend };

	VoxelBuilder* Builder() const;
	void Show(bool active);
	void Range(const ScriptVoxelHit& hit);
	void Place(const ScriptVoxelHit& hit);
	void Extend(const ScriptVoxelHit& hit, const Vector3& forward);
	void ListPlans();
	void Box(const Vector3& low, const Vector3& high, const std::array<float, 3>& color, float width);      // low と high は角のマスの中心
	void Say(const std::string& text);           // 少しの間だけ見せる
	std::string Text(const char* key, const std::vector<std::string>& arguments = {}) const;
	void Check(float dt);

	bool m_active = false, m_checked = false;
	Tool m_tool = Tool::Range;
	std::optional<Vector3> m_from, m_to;
	int m_raise = 0;                              // 箱の上の面を、角より高くする分
	std::vector<ScriptVoxelPlan> m_plans;
	int m_plan = 0, m_turn = 0;
	std::vector<ScriptVoxelProp> m_props;
	std::vector<ScriptVoxelCell> m_ghost;         // 置いた時に見えるマス
	Vector3 m_ghostAt;
	std::string m_ghostOf, m_shown, m_said;
	float m_say = 0.0f, m_wait = 0.0f, m_time = 0.0f;
	int m_white = -1;
};
REGISTER_SCRIPT("VoxelBlueprint", VoxelBlueprint)
