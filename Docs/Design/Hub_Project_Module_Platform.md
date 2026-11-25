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
| `Source/GameApplication/Engine/Project/ProjectManifest.h/.cpp` | `Project.geproject` の読み書き。Windows / Engine Service非依存。Hubも同じファイルをコンパイルする |
| `Source/GameApplication/Engine/Project/ProjectPaths.h/.cpp` | `--project` 解析、Engine Root / Project Root、`ResolveProjectPath` / `ResolveEnginePath` |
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

## 作業分担 (ファイル所有)

| セッション | 所有範囲 | 触らないもの |
|---|---|---|
| 親 (統合) | 共有契約、`Docs/Design/` の本書、マージ | — |
| hub | `Source/Hub/**`、`Hub/GameEngineHub.vcxproj(.filters)`、`GameEngine.sln` | `GameEngine.vcxproj` 以外のEngineソース |
| project-paths | `gameApplication.cpp`、`buildSetting.h`、`appConfig.h`、ハードコードされた `"Asset/..."` の置換 (Engine/Service/Game/Script)、`Templates/` | `engineContext.cpp`、`editorService.cpp`、`Source/Hub/**` |
| engine-modules | `Source/GameApplication/Engine/Module/**`、`engineContext.h/.cpp`、Module Manager Editor Panel、`--dump-module-catalog` | `gameApplication.cpp` (Initialize呼び出し側)、Game/** のパス |
| physics-query | PhysX Service / Physics System、Physics Query / Contact API | 上記すべての所有範囲 |

`GameEngine.vcxproj(.filters)` は全員が追記するため、マージ時に親が機械的に解決する。追記は既存行の書き換えではなく、新しい行の追加に限ること。
