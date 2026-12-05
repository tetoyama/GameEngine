# Hub / Project / Module Platform

Status: **Active design — feature/hub-platform (2026-11-25)**

## 目的

1. Engine本体の上位に **GameEngine Hub** を置き、複数Projectを作成・一覧・起動できるようにする。
2. Engine Root (実行ファイルとEngine同梱資産) と Project Root (`Project.geproject` + `Asset/`) を分離する。
3. Serviceの登録を **Engine Module** 単位にし、Projectごとに有効/無効を切り替えられるようにする (Roadmap R1: Optional Module Lifecycle / Capability / Dependency Validation)。

## 構成

```text
GameEngineHub.exe ──(--project <root>)──> GameEngine.exe (Editor / Player)
      │                                         │
      │  reads/writes                           │ reads at startup
      ▼                                         ▼
<ProjectRoot>/Project.geproject  ◀──────── project::Initialize()
<ProjectRoot>/Asset/...                          │
                                                 ▼
                                    module::ModuleRegistry
                                    (enabled modules → EngineContext services)
```

## 共有契約 (統合ブランチで固定済み)

| ファイル | 内容 |
|---|---|
| `Source/GameApplication/Service/Project/ProjectManifest.h/.cpp` | `Project.geproject` の読み書き。Windows / Engine Service非依存。Hubも同じファイルをコンパイルする |
| `Source/GameApplication/Service/Project/ProjectPaths.h/.cpp` | `--project` 解析、Engine Root / Project Root、`ResolveProjectPath` / `ResolveEnginePath` |
| `Source/GameApplication/Engine/Module/EngineModule.h` | `ModuleDescriptor` と `IEngineModule` |

契約を変更する場合は統合ブランチ側 (親セッション) で行い、各作業ブランチはそれに追従する。

### Project.geproject

```yaml
FormatVersion: 1
Name: MyGame
EngineVersion: 0.1.0
StartScene: Asset/Scene/Main.scene
AssetDirectory: Asset
Modules:
  - Id: engine.audio.xaudio2
    Enabled: true
  - Id: engine.llm.llama
    Enabled: false
```

### Module catalog (Engine → Hub)

HubはEngineのModuleをリンクしない。代わりにEngineが自分のModule一覧を書き出す。

```text
GameEngine.exe --dump-module-catalog <output.yaml>
```

```yaml
FormatVersion: 1
EngineVersion: 0.1.0
Modules:
  - Id: engine.audio.xaudio2
    DisplayName: Audio (XAudio2)
    Version: 1.0.0
    Category: Feature        # Core | Feature | Editor | Game
    Required: false
    EnabledByDefault: true
    Description: ...
    Dependencies: [engine.core.platform]
    Capabilities: [audio]
```

このコマンドはWindowやGraphicsを初期化せずに終了しなければならない。

## 起動オプション

| オプション | 効果 |
|---|---|
| `--project <root>` | Project Rootを指定して起動 |
| `--engine-root <dir>` | Engine Rootを明示 (既定はカレントディレクトリ) |
| `--background` | 非アクティブ・最背面で表示。前面化しない |
| `--hidden` | ウィンドウを表示せず描画ループだけ回す (約60fpsに制限) |
| `--quit-after-frames <n>` | nフレーム後に確認なしで正常終了 |
| `--quit-after-seconds <s>` | s秒後に確認なしで正常終了 |
| `--dump-module-catalog <path>` | Module catalogを書き出して即終了 (engine-modules) |

`--background` / `--hidden` (= 非対話起動, `project::IsInteractiveLaunch() == false`) では次を抑止する。

- `SetForegroundWindow` / 起動時フルスクリーン
- 終了確認ダイアログ (WM_CLOSEで即終了)
- 致命的エラーの `MessageBox` (stderr / OutputDebugStringへ出し、終了コード -1)
- ImGuiマルチビューポート (パネルが独立OSウィンドウとして出ない)

新しくモーダルダイアログや前面化を追加する場合は `project::IsInteractiveLaunch()` を確認すること。

自動検証の標準形:

```powershell
GameEngine.exe --project <root> --hidden --quit-after-seconds 10
```

## 将来: Automation / MCP

非対話起動はEngineを外部から操作する入口の第一段階とする。次段階の候補:

- **Automation Server**: `--automation-port <port>` でローカルのみ (127.0.0.1) のJSON-RPCを開き、Scene読込、Play/Stop、Entity / Component問い合わせ、スクリーンショット取得、ログ購読を公開する。
- **MCP Bridge**: 上記JSON-RPCをMCP Tool (`load_scene`, `play`, `query_entities`, `capture_view`, `read_log` など) として公開する小さな別プロセス。HubからもProject単位で起動できるようにする。
- AgentOS既存のTool境界と重複させず、AgentOS Toolの実行基盤をAutomation Server経由でも呼べる形を検討する。
- Engine Moduleとして `engine.automation` を用意し、不要なProjectでは無効化できるようにする。

## 作業分担 (ファイル所有)

| セッション | 所有範囲 | 触らないもの |
|---|---|---|
| 親 (統合) | 共有契約、`Docs/Design/` の本書、マージ | — |
| hub | `Hub/Source/**`、`Hub/GameEngineHub.vcxproj(.filters)`、`GameEngine.sln` | `GameEngine.vcxproj` 以外のEngineソース |
| project-paths | `gameApplication.cpp`、`buildSetting.h`、`appConfig.h`、ハードコードされた `"Asset/..."` の置換 (Engine/Service/Game/Script)、`Templates/` | `engineContext.cpp`、`editorService.cpp`、`Hub/Source/**` |
| engine-modules | `Source/GameApplication/Engine/Module/**`、`engineContext.h/.cpp`、Module Manager Editor Panel、`--dump-module-catalog` | `gameApplication.cpp` (Initialize呼び出し側)、Game/** のパス |
| physics-query | PhysX Service / Physics System、Physics Query / Contact API | 上記すべての所有範囲 |

`GameEngine.vcxproj(.filters)` は全員が追記するため、マージ時に親が機械的に解決する。追記は既存行の書き換えではなく、新しい行の追加に限ること。
