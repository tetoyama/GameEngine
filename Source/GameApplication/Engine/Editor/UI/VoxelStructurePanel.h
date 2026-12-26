// =======================================================================
//
// VoxelStructurePanel.h
//
// ブロックの世界の構造物 (Asset/Voxel/Structures/*.yaml) を作る窓。書き方は Docs/Voxel_World.md。
//
//   Edit World : Editor View で世界を変える。1 つずつ置く・壊す、筆で盛る・塗る・地面をならす、面を押し出す、
//                箱を選んで埋める・塗り替える・並べる・動かす、写して貼る。変えた所は Ctrl + Z で戻り、Scene と一緒に保存される
//   Structures : 選んだ箱を構造物にする。立体の見本を見ながら段ごとに塗って直し、地面への合わせ方と出るバイオームを決めて書く
//
// 変え方の計算は Voxel/VoxelBrush.h、世界への書き込みと履歴は Scene/System/Voxel/VoxelPlans.h。
//
// =======================================================================
#pragma once

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Backends/myVector3.h"
#include "Editor/InterFace/IEditorUI.h"
#include "Voxel/VoxelBrush.h"
#include "Voxel/VoxelStructure.h"

struct SceneContext;
struct VoxelWorldInstance;

class VoxelStructurePanel final : public IEditorUI {
public:
	// Editor View の絵の上での、この Frame の様子。
	struct SceneViewState {
		ImDrawList* draw = nullptr;
		ImVec2 position, size;                   // 絵の左上と大きさ
		Vector3 eye;
		std::array<float, 16> viewProjection{};  // 行ベクトル × 行列
		bool hovered = false;
	};

	void Initialize(EditorService* editor) override { m_editor = editor; }
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override;

	// ViewWindow が毎 Frame 呼ぶ。true = クリックはこちらで使うので、Entity を選ばない。
	bool SceneView(const SceneViewState& view);

	static void Open(){ s_open = true; }
	static void Close(){ s_open = false; }
	static bool IsOpen(){ return s_open; }

private:
	using Place = std::array<int, 3>;            // 世界の座標 (ブロック)
	enum class Tool { Off, Select, Build, Break, Brush, Extrude, Stamp };
	struct Face { std::array<std::array<float, 3>, 4> corners; ImU32 color; int normal; };

	VoxelWorldInstance* World(SceneContext** scene = nullptr) const;
	void DrawList(VoxelWorldInstance& world);
	void DrawTools(VoxelWorldInstance& world, SceneContext* scene);
	void DrawToolOptions(const voxel::Rules& rules);
	void DrawPalette(const voxel::Rules& rules);
	void DrawMask(const voxel::Rules& rules);
	void DrawSymmetry();
	void DrawBox();                              // 箱の角と大きさ
	void DrawBoxTools(VoxelWorldInstance& world);
	void DrawCapture(VoxelWorldInstance& world);
	void DrawSettings(VoxelWorldInstance& world);
	void DrawSpawn(const voxel::Rules& rules);
	void DrawSave(VoxelWorldInstance& world, SceneContext* scene);
	void DrawPreview(const voxel::Rules& rules, const ImVec2& size);
	void DrawLayer(const voxel::Rules& rules, const ImVec2& size);
	static void FormCombo(const voxel::Rules& rules, voxel::Cell& cell, float width);
	bool BlockCombo(const char* label, const voxel::Rules& rules, voxel::BlockId& block, bool special, bool cubesOnly = false);
	void Select(const voxel::Pattern& pattern);
	// 世界を変える。対称を足し、Ctrl + Z で戻せるようにする。変えたマスの数を返す。
	int Change(VoxelWorldInstance& world, std::vector<voxel::CellEdit> edits, const std::string& what, bool join = false);
	voxel::Mask ActiveMask() const;
	void Stroke(VoxelWorldInstance& world, const std::array<float, 3>& eye, const std::array<float, 3>& ray, bool pressed);
	const voxel::Pattern& StampShape() const { return m_stampCopy ? m_copy : m_pattern; }
	void Remember();                             // 直す前の形を取っておく
	void Resize(int width, int height, int depth);
	void Say(const std::string& message, bool error = false){ m_message = message; m_error = error; }
	void LoadState();
	void SaveState() const;

	// 見える面を全部。turn は 90 度ごと。座標は構造物の角から。
	static std::vector<Face> Faces(const voxel::Rules& rules, const voxel::Pattern& pattern);

	EditorService* m_editor = nullptr;
	Tool m_tool = Tool::Off;
	bool m_hasBox = false, m_boxing = false;     // m_boxing: 角から角へ引いている間
	int m_handle = -1;                           // つかんでいる面 (0..5)
	Place m_a{}, m_b{};
	// 世界を変える道具
	voxel::Brush m_paint;
	voxel::Palette m_palette;
	voxel::Mask m_mask;
	voxel::Symmetry m_symmetry;
	bool m_useMask = false, m_insideOnly = false, m_heightLimit = false, m_extrudeSame = true;
	int m_extrude = 1, m_stackCount = 1;
	Place m_step{};
	voxel::PasteOptions m_paste{.air = true};
	voxel::Pattern m_copy;                       // 写した物
	bool m_stampCopy = false;
	bool m_stroke = false, m_strokeChanged = false;
	std::map<Place, voxel::Cell> m_strokeOld;    // 引き始めてから変えたマスの、前の中身
	Place m_strokeLast{};
	float m_strokeWait = 0.0f, m_raiseSpeed = 5.0f;
	std::vector<Place> m_face;                   // 押し出す面
	Place m_faceCell{}, m_faceNormal{};
	std::uint64_t m_faceRevision = 0;

	voxel::CaptureOptions m_options;
	bool m_autoSink = true;
	int m_sink = 1;

	voxel::Pattern m_pattern;                    // 直している物。cells が空なら、まだ無い
	std::string m_original;                      // 開いた時の名前
	std::vector<voxel::Pattern> m_history;
	bool m_dirty = false, m_reload = true;
	std::vector<Face> m_faces, m_copyFaces;      // 直している物と、写した物の見える面
	bool m_facesOld = true;
	float m_yaw = 0.7f, m_pitch = 0.5f, m_zoom = 1.0f;
	int m_layer = 0, m_turn = 0, m_section = 0;
	bool m_painting = false;
	voxel::Cell m_brush{voxel::kAir};
	std::string m_find, m_findBlock;

	std::string m_message;
	bool m_error = false, m_loaded = false;
	static inline bool s_open = false;
};
