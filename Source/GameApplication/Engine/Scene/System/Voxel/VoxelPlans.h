// =======================================================================
//
// VoxelPlans.h
//
// 構造物を書き出し、並べ、世界に置く。世界をまとめて変えた分の履歴も持つ。
// エディタの Voxel Structures と、Script の VoxelAPI (KeepPlan 〜) が同じ物を使う。
//
//   ・書く所: Project を開いている間は Asset/Voxel/Structures/<名前>.yaml、書き出したゲームではプレイヤーのデータの Structures/<名前>.yaml
//   ・書いた物は、その場で置ける。世界の生成に出るのは、規則を読み直した後 (VoxelSystem::Reload)
//
// =======================================================================
#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include "Voxel/VoxelBrush.h"
#include "Voxel/VoxelStructure.h"

struct VoxelWorldInstance;

class VoxelPlans {
public:
	using Place = std::array<int, 3>;             // 世界の座標 (ブロック)

	explicit VoxelPlans(VoxelWorldInstance& world) : m_world(world) {}

	static std::filesystem::path Folder();        // 書く所
	// 書いて、読み直せることを確かめる。同じ名前の構造物が規則にあれば、それに替わる。失敗したら error に訳が入る。
	bool Keep(const voxel::Pattern& pattern, std::string& error);
	bool Drop(const std::string& name);           // 書いた物だけを消す。規則に読んである分は、読み直すまで残る
	voxel::Captured Capture(const Place& a, const Place& b, const voxel::CaptureOptions& options) const;

	// 置ける物の全部: 規則の構造物と、書いたばかりの物。category が tree の物なども入る。次に書くか読み直すまで有効。
	std::vector<const voxel::Pattern*> All();
	const voxel::Pattern* Find(const std::string& name);
	std::string FreeName(const std::string& head);                     // まだ無い名前 (head_1, head_2 ...)

	// at は、地面のすぐ上のマス。置いたマスの数を返す。まだ読み込んでいない所にかかる時は、置かずに 0。
	int Put(const voxel::Pattern& pattern, const Place& at, int turn, const voxel::PasteOptions& options = {.air = true});
	std::vector<voxel::CellEdit> PutEdits(const voxel::Pattern& pattern, const Place& at, int turn, const voxel::PasteOptions& options) const;

	// まとめて変える。what は履歴に出る名前。join = 前の Apply と合わせて 1 度の Undo で戻す (筆を引いている間)。変えたマスの数を返す。
	int Apply(const std::vector<voxel::CellEdit>& edits, const std::string& what, bool join = false);
	bool Undo();
	bool Redo();
	struct Step { std::string what; int count; };
	std::vector<Step> History() const;                                 // 古い順。Undo で戻る分だけ
	std::size_t Undone() const { return m_redo.size(); }
	bool CanUndo() const { return !m_undo.empty(); }
	void Forget();                                                     // 世界の変更が丸ごと入れ替わった
	std::uint64_t Revision() const { return m_revision; }              // 変えるたびに増える

private:
	struct Old { Place at; voxel::Cell cell; bool natural; };
	struct Change { std::string what; std::vector<Old> cells; };
	void ReadKept();
	bool Write(const Place& at, const voxel::Cell& cell, bool natural, std::vector<Old>& old);
	bool Swap(std::vector<Change>& from, std::vector<Change>& to);

	VoxelWorldInstance& m_world;
	std::vector<voxel::Pattern> m_kept;           // 規則より新しい物
	std::vector<Change> m_undo, m_redo;           // 新しい物が後ろ
	std::uint64_t m_revision = 0;
	bool m_read = false;
};
