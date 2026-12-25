// =======================================================================
//
// MaterialGraphPanel.h
//
// 材質グラフ (.matgraph) の Node Editor (imnodes)。
// - 左: ファイル (保存 / 名前を付けて保存)、エラー、材質ごとに変えられる値の一覧、選んだノードの設定
// - 右: グラフ。右クリックで追加 (検索つき)、線を空いた所で離しても追加、Delete で削除、Ctrl+D で複製
// 変更は保存前でもすぐ Scene の絵に出る。元に戻す (Ctrl+Z) は Editor 全体の履歴に入る。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>

#include "Editor/InterFace/IEditorUI.h"

class MaterialGraphPanel final : public IEditorUI {
public:
	void Initialize(EditorService* editor) override;
	void Draw(const EditorDrawContext ctx) override;
	void Finalize() override;

	// path が空なら、今のグラフのまま開く。
	static void Open(const std::string& path);
	static void Close();
	static bool IsOpen();
	static bool IsGraphFile(const std::filesystem::path& path);
	// 新しいグラフのファイルを作る。成功したらパスを返す。
	static std::string CreateFileIn(const std::filesystem::path& folder, const std::string& name = "NewMaterial");

private:
	EditorService* m_editor = nullptr;
};
