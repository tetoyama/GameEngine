// =======================================================================
//
// ClipEditorPanel.h
//
// 骨のアニメーションを編集する画面。`.clip` (Scene/System/Animation/ClipEdit.h) を作る・直す。
//
//   選んでいる Entity のモデルに、その時刻の姿勢を見せる (停止中だけ。Scene は変えない)。
//   Editor View  : 骨を線で出す。クリックで選び、ギズモで回す (W で動かす)。動かすと、その時刻に Key が付く。
//                  IK を入れて動かすと、上の 2 本の骨が曲がって付いて行く (手足向き)。
//   この画面     : 骨の一覧、時間軸と Key、切り取り・速さ・輪のつなぎ、値の曲線。
//
// =======================================================================
#pragma once

#include <string>

#include <DirectXMath.h>

#include "Backends/ImGui/imgui.h"
#include "Editor/InterFace/IEditorUI.h"

class ClipEditorPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override { m_editor = editor; }
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override {}

	// `.clip` ならそれを、`.glb` などの動きなら、それを元にした新しい編集を開く。空なら開くだけ。
	static void Open(const std::string& path);
	static void Close();
	static bool IsOpen();

	// Editor View が毎 Frame 呼ぶ。骨を描き、選択とギズモを受け持つ。
	struct View {
		ImDrawList* draw = nullptr;
		ImVec2 position, size;
		DirectX::XMMATRIX view, projection;
		bool pressed = false;              // 画面の上で左ボタンを押した
		bool move = false, local = true;   // ギズモの種類と向き
		float snap = 0.0f;                 // 刻み (0 なら無し)
	};
	struct Used { bool gizmo = false, press = false; };
	static Used UpdateView(const View& view);

private:
	EditorService* m_editor = nullptr;
};
