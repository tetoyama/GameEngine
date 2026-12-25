# Asset Hot Reload (ファイル監視による資産の読み直し)

ISSUE-054。エディタの起動中に資産や Shader のファイルを書き換えると、再起動せずに読み直して画面へ反映する。

| コード | 役割 |
|---|---|
| `Source/GameApplication/Engine/Assets/FileWatchDebounce.h` | 生イベントを 1 つの変更一覧にまとめる (OS 非依存、header-only) |
| `Source/GameApplication/Engine/Assets/FileWatchService.*` | 汎用のフォルダ監視 Service (ReadDirectoryChangesW、Worker Thread 1 本) |
| `Source/GameApplication/Engine/Assets/HotReloadRules.h` | ファイルの分類、`#include` / `mtllib` の解析 (OS 非依存、header-only) |
| `Source/GameApplication/Engine/Assets/AssetHotReloadService.*` | 変更を資産の読み直しにつなぐ Service |
| `Source/GameApplication/Engine/Resources/Loader/resourceLoader.h` | `Entries` / `ReloadEntry` / `Reload` / `Evict` (Cache の読み直し) |
| `Source/GameApplication/Engine/Automation/AutomationAssetMethods.cpp` | `assets.hotReload.status` / `assets.hotReload.set` |
| `Tests/FileWatchDebounceSmokeTest.cpp` | まとめ方 (一時ファイル + rename など) と分類規則 (CI の ci スイート) |
| `Tests/AssetHotReloadE2ETest.cpp` | エディタを動かしたまま Texture / .mtl を書き換えて、使っている物の色が変わることを確かめる |

`FileWatchService` と `AssetHotReloadService` は `engine.editor` Module が登録する (Editor ビルドのみ)。

## 流れ

1. **監視**: `FileWatchService` が Root ごとに `ReadDirectoryChangesW` (サブフォルダを含む) を発行し、Worker Thread で待つ。
   Thread は最初の `AddRoot` で作る。誰も監視しなければ Thread も無い。
2. **まとめる**: `Engine::Run` がフレーム先頭 (Automation の後、`Update` の前) に `FileWatchService::Pump()` を呼ぶ。
   最後のイベントから 200 ms 何も来なければ (書き込みが続いても最初のイベントから 2 s で)、変更一覧を購読者へ渡す。
   - 同じファイルへの連続イベントは 1 つ。最初のイベントで「前から有ったか」、最後のイベントで「今有るか」を決める。
   - 一時ファイル + rename で保存するエディタは、元のファイルの `Modified` 1 つになる。作って消えた一時ファイルは出ない。
   - 監視バッファがあふれた Root は `overflowRoots` (Database を走査し直す)。
3. **反映** (`AssetHotReloadService`、Main Thread・フレーム先頭):
   1. 追加 / 削除 / 移動 / `.meta` / フォルダの変更があれば `AssetDatabaseService::Refresh()`。
      `.meta` は保たれ、新しい資産には `.meta` ができる (ISSUE-053 と同じ規則)。
   2. 読み込み済み (Resource Cache にある) の資産を読み直す。Cache に無い資産は何もしない (次に読むとき新しい内容になる)。

      | 変わったもの | 読み直し |
      |---|---|
      | Texture (png jpg tga dds bmp hdr exr) | 同じ `TextureData` の SRV を入れ替える (`HotReloadSwap`)。参照している Component / Material / Editor のアイコンはそのまま新しい絵を見る。`.meta` の Import 設定 (sRGB / GenerateMips) も読み直す |
      | `.meta` の変更 (Import 設定の Apply を含む) | その資産が読み込み済みなら、新しい設定で読み直す |
      | Model (fbx obj gltf …) | Cache を新しい `ModelData` に差し替え、古い `ModelData` を使っていた `ModelRendererComponent` を `CreateModel` で作り直す (Animation Clip も読み直す) |
      | `.mtl` | それを `mtllib` で参照している OBJ を読み直す (上と同じ)。Model のフォルダにある Texture (`ModelData::m_Texture`) の変更も同じ |
      | `.cso` (Asset/Shader) | `PixelShaderData` / `VertexShaderData` の中身を入れ替える (MSBuild で Shader を作り直したとき) |
      | `.mat` | 予約。Loader が無い (MaterialDescriptor は Scene の中にある) ので Database の更新だけ |
   3. Engine の `Source/Shader` の `.hlsl` / `.hlsli` / `.h` / `.fx` が変わったら、裏でコンパイルして終わってから差し替える (下の「Shader の裏コンパイル」):
      - `RenderSystem::ReCompilePixelShaders(Background)`。Material ごとの Pixel Shader を、内容ハッシュ (`ShaderCompileCache.yaml`) が変わったものだけ作り直す。
      - 読み込み済みの FxCompile Shader (`Asset/Shader/<名前>.cso`) のうち、変わったファイルを `#include` で辿るものを
        `D3DCompileFromFile` (`main`、`ps_5_0` / `vs_5_0`) で作り直して中身を入れ替える。`.cso` は書かない (次のビルドで更新される)。
      - コンパイルエラーは Console に Error で出し、直前の Shader を使い続ける。
      - Engine が書く生成物 (`AutoGen*` フォルダ) の変更は無視する (書き込み → 再コンパイルの繰り返しを防ぐ)。
   4. 何か差し替えたら `RenderSystem::InvalidateRenderStateForAssetReload()` (= `Stop()`)。
      ISSUE-052 の差分抽出は前フレームの描画 Packet を使い回すので、Packet と GPU Runtime (Model Geometry / Skinning) を次のフレームで作り直させる。
   5. 読み直しに失敗した資産 (保存の途中でまだ読めない等) は今のものを残し、300 ms 後に 3 回までやり直す。
      それでも駄目なら Error を 1 行出す。
4. **ログ**: 読み直し 1 件ごとに `Hot reload: <kind> <論理パス> {GUID} - <内容> (<ms>)` を Info で 1 行。

描画との競合: Engine の描画は Main Thread (D3D11 Immediate Context) だけで行う。
読み直しはフレーム先頭 (前フレームの Present の後、次の Update の前) なので、描画中の資源を差し替えることは無い。
古い SRV / Buffer は参照が無くなった時点で解放される (D3D11 が GPU の使用終了まで実体を保つ)。

## Shader の裏コンパイル

`graphics::ShaderCompileBatch` (`Service/Graphics`) が Worker Thread で並列にコンパイルする。Thread は CPU の半分まで、優先度は低い。
終わるまでは前の Shader で描き続けるので、エディタは止まらない。メニューバーに `Compiling shaders 3 / 11` と出る。
Shader Object の作成と差し替えだけを、フレーム先頭の `AssetHotReloadService::Update` で行う。

| 場面 | 動き |
|---|---|
| Shader のソースを保存した / Render 設定の Recompile | 裏でコンパイル |
| 対話起動の Editor で、起動時に Material Shader が古い | 前回の `.cso` で開き、裏でコンパイル。`.cso` が無い材質は出来るまで描かれない |
| 非対話起動 (`--hidden` 等) と書き出したゲーム | 並列にコンパイルして終わるまで待つ (描画結果を変えないため) |

- コンパイル中にまたソースが変わったら、変わった分をもう一度コンパイルする (結果は依存ファイルの内容ハッシュで見分ける)。
- `D3DCompile` は途中で止められないので、コンパイル中に終了すると実行中の 1 本ずつを待つ。
- Material Shader の `.cso` は Debug と Release と書き出したゲームで共有する。Debug でも最適化して作る。

## 有効 / 無効

- 対話起動の Editor は既定で有効。非対話起動 (`--hidden` / `--background`、Tools/Verify の検証) は既定で無効
  (監視 Thread も作らない。描画回帰の結果を変えないため)。
- `--hot-reload on|off` で上書きする。
- Asset Browser のツールバーの **Auto Reload** で切り替える。無効の間の変更は溜めておき、**Apply N** か有効化で反映する。
- Automation: `assets.hotReload.set {enabled}`、状態と記録は `assets.hotReload.status {since}`。

## 監視する Root

| Root ID | フォルダ |
|---|---|
| `project.asset` | `<Project Root>/Asset` (Legacy mode ではリポジトリの `Asset`) |
| `engine.asset` | `<Engine Root>/Asset` (Project mode で Engine Root が別のとき) |
| `engine.shader` | `<Engine Root>/Source/Shader` (あれば) |

## ほかの機能から購読する

`FileWatchService` は資産に依存しない。Script の自動ビルド (ISSUE-068、`ScriptHotReloadService`、[Scripting_and_Physics.md](Scripting_and_Physics.md)) は、
同じ Service に Root `engine.script` (`<Engine Root>/Script`) と、あれば `project.script` (`<Project>/Script`) と `script.module` (Project 専用の DLL の出力先) を足して購読する。

```cpp
#include "Assets/FileWatchService.h"

FileWatchService* watch = context->Get<FileWatchService>().get();   // engine.editor Module が登録
watch->AddRoot("engine.script", project::EngineRoot() / "Script");
int id = watch->Subscribe([](const assets::filewatch::FileChangeBatch& batch){
	// Main Thread・フレーム先頭で呼ばれる。batch.changes: {root, path, kind (Added/Removed/Modified), renamedFrom}
	// 一時ファイル (.tmp, ~ など) は assets::filewatch::IsTemporaryFileName で除く。
}, { "engine.script" });
// 終了時: watch->Unsubscribe(id);
```

- 変更は 200 ms 静かになってからまとめて届く (`SetTiming` で変えられる。全購読者で共通)。
- ビルドが出力する DLL (`Script/*.dll`) を監視して読み直す場合も同じ。ビルド中の書き込みは maxDelay (2 s) ごとに分かれて届くことがあるので、
  DLL が読めない間は `AssetHotReloadService` と同じように少し待ってやり直す。
- `AssetHotReloadService` は自分の Root (`*.asset`, `engine.shader`) だけを購読するので、Script の Root の変更は受け取らない。

## 制限 / 今後

- `.mat` (Material 資産) の形式と Loader はまだ無い。MaterialDescriptor は Scene / Prefab の中に保存されている。
  Material を独立した資産にするかは別途決める。いまの「Material の変更」は `.mtl` (OBJ) と Material Shader と Material の Texture。
- Compute Shader (`*CS.hlsl`。各 Pass が `CreateComputeShader` で直接作る) と、Resource Cache を通らない Shader は読み直さない。
- FxCompile Shader の読み直しはメモリ上だけ。`.cso` はビルドで更新する。Shader 種別は名前の末尾 (`PS` / `VS`) で決め、Entry Point は `main`。
- Scene / Prefab / Audio / Font / Effekseer の内容の変更は Database の更新だけ (開いている Scene は読み直さない)。
- 物理の Mesh Collider など、Model から作った派生データは作り直さない。
- 監視バッファ (64 KB) があふれたときは Database を走査し直すだけで、読み込み済み資産は読み直さない。
- Portable / Web Player には入らない (Editor ビルドのみ)。
