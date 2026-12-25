// =======================================================================
//
// AnimatorEditorPanel.h
//
// `.animator` Asset (ISSUE-060) の Node Editor (imnodes)。
// - 左: ファイル (読込 / 保存)、Root Motion、Parameter、Layer (重み・Override/Additive・Bone Mask・既定 State)
// - 中央: State を Node、Transition を Link で表示。Pin を繋ぐと Transition、右クリックで State 追加、Delete で削除
// - 右: 選択した State (Clip / Blend Tree / 速度 / ループ / Event) か Transition (条件・Exit Time・Crossfade・割り込み)
// Play 中に Hierarchy で選んだ Entity の AnimatorComponent が同じ Asset を再生していれば、
// 現在の State (緑)、遷移中の Link と進捗、Parameter の現在値を表示し、Parameter はその場で変更できる。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>

#include "Editor/InterFace/IEditorUI.h"
#include "Scene/Entity/Entity.h"

struct SceneContext;

class AnimatorEditorPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override;
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override;

	// Panel を開き、path (空なら現在の Asset のまま) を読み込む。context / entity は Live 表示の候補。
	static void Open(const std::string& path, SceneContext* context = nullptr, Entity entity = {});
	static void Close();
	static bool IsOpen();
	static bool IsAnimatorFile(const std::filesystem::path& path);

private:
	EditorService* m_editor = nullptr;
};
