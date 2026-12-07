// =======================================================================
//
// SchemaLaunchTools.h
//
// Schema系の起動オプション (ISSUE-100)。指定されると非表示で起動し、処理後に終了する。
//
//   --export-schema <dir>
//       components.schema.json / scene.schema.json / systems.json / Components.md / Systems.md を書く。
//       Componentの往復検査に問題があれば stderr に出して終了コード 1。
//   --validate-scene <file|dir> [--validate-scene ...] [--validate-output <file.json>]
//       Scene / Prefab YAML を検査し、JSON の診断を stdout (と --validate-output) へ書く。
//       ディレクトリは再帰的に *.scene / *.prefab と `Entities:` を持つ *.yaml を対象にする。
//       エラーが1つでもあれば終了コード 1 (警告だけなら 0)。
//
// Engine::Run が Frame 先頭で Update() を呼ぶ。Scene と System の初期化を待つため 2 Frame 目に実行する。
//
// =======================================================================
#pragma once

#include <cstdint>

class SceneManager;
namespace project { struct ProjectLaunchOptions; }

namespace schema {

class SchemaLaunchTools {
public:
	explicit SchemaLaunchTools(const project::ProjectLaunchOptions& options);

	bool Enabled() const noexcept { return m_enabled; }
	bool Completed() const noexcept { return m_completed; }

	void Update(std::uint64_t frameIndex, SceneManager* scenes);

	// プロセスの終了コード (未実行 / 成功なら 0)。GameApplication::Run が返す。
	static int ExitCode() noexcept;

private:
	const project::ProjectLaunchOptions& m_options;
	bool m_enabled = false;
	bool m_completed = false;
};

} // namespace schema
