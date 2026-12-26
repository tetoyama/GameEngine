#pragma once

// ブロックの世界 (VoxelWorldComponent) を掘ったり積んだりする。雛形「Voxel World」のプレイヤーに付けてある。
// 画面の真ん中に見えているブロックが相手。選んだブロックの名前・形・今のバイオームを "Block" "Shape" "Biome" という名前の UI に出す。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>
#include <vector>

class VoxelAPI;

class VoxelBuilder : public IScriptComponent {

	const char* GetScriptName() const override { return "VoxelBuilder"; }

	BEGIN_SCRIPT_REFLECT(VoxelBuilder)
		SCRIPT_REFLECT_FIELD(std::string, cameraName, "Camera")
		SCRIPT_REFLECT_FIELD(float, reach, 6.0f, ScriptRange(1.0f, 50.0f), ScriptTooltip("How far from the character blocks can be reached (m)"))
		SCRIPT_REFLECT_FIELD(float, repeat, 0.18f, ScriptRange(0.05f, 1.0f), ScriptTooltip("Seconds between blocks while the button is held"))
		SCRIPT_REFLECT_FIELD(std::vector<std::string>, blocks, {}, ScriptTooltip("Names in Blocks.yaml. The first one is selected at the start"))
		SCRIPT_REFLECT_FIELD(std::string, saveSlot, "", ScriptTooltip("Save slot that keeps the changed blocks between plays. Empty = not saved here (VoxelMenu saves whole worlds)"))
		SCRIPT_REFLECT_FIELD(float, checkAt, 0.0f, ScriptHeader("Check"), ScriptTooltip("Digs a pit and builds a lit tower with stairs by itself after this many seconds. 0 = off"))
		SCRIPT_REFLECT_FIELD(Vector3, checkPit, Vector3(0.0f, 0.0f, 0.0f), ScriptTooltip("x, z"))
		SCRIPT_REFLECT_FIELD(Vector3, checkTower, Vector3(0.0f, 0.0f, 0.0f), ScriptTooltip("x, z"))

public:
	VoxelBuilder(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	// 選んでいる物と、これまでに変えた回数 (VoxelMenu が保存に使う)。知らない名前なら、今のまま。
	std::string Block() const { return blocks.empty() ? "" : blocks[static_cast<size_t>(m_selected)]; }
	int Shape() const { return m_shape; }
	uint32_t Edits() const { return m_edits; }
	void Choose(const std::string& block, int shape);
	void Hold(bool held){ m_held = held; }      // 操作を受けない
	bool Held() const { return m_held; }
	void Plan(bool planning);                   // 設計図の道具 (VoxelBlueprint) を使う間は、掘らず、置かず、選んだ物も出さない
	void Edited(){ m_unsaved = 0.0f; ++m_edits; }
	bool Checked() const { return m_checked; }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;

private:
	void Select(int step);
	void NextShape(int step);
	void Check(const VoxelAPI& voxel);
	bool Loaded(const VoxelAPI& voxel, const Vector3& at) const;
	void CheckShapes(const VoxelAPI& voxel);
	float Ground(const VoxelAPI& voxel, float x, float z) const;
	void Save(const VoxelAPI& voxel, float dt);
	void Say(const std::string& message) const;

	uint32_t m_edits = 0;
	int m_selected = 0, m_shape = 0;             // m_shape は VoxelBuild の番号
	float m_wait = 0.0f, m_time = 0.0f, m_unsaved = -1.0f;
	bool m_checked = false, m_loaded = false, m_held = false, m_planning = false;
	std::string m_biome;
};
REGISTER_SCRIPT("VoxelBuilder", VoxelBuilder)
