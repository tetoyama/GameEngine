# Effekseer — ソースビルドとエンジンRHI上の描画

## 構成

| 層 | 場所 | 役割 |
|---|---|---|
| Effekseer runtime（vendored） | `Source/GameApplication/Backends/Effekseer/` | 1.80（tag `1808`）。`Effekseer.vcxproj`（静的lib、Debugでも `/O2`+`/Zi`）、`CMakeLists.txt`（portable用 `Effekseer::Runtime`）。詳細は同フォルダの `VERSION.md` |
| RHI Renderer Backend | `Source/GameApplication/Service/Graphics/Effekseer/` | `Effekseer::Backend::GraphicsDevice` と Renderer を `RHI::IRHIDevice` / `IRHICommandList` だけで実装。D3D11の呼び出しを含まない |
| Runtime | `Service/Graphics/renderEffectSystem.*` | Manager、Renderer選択（RHI / DX11 Fallback）、可視性、View単位の記録と発行。OS / D3D11 に依存しない（Editor と Portable Player で共有） |
| Editor Glue | `Service/Graphics/Effekseer/EffekseerEditorBackend.*` | Windows Editor 専用: 起動引数、`.cso` の読み込み、DX11 Fallback Renderer（`EffekseerRendererDX11`） |
| Player Glue | `Source/Player/PlayerEffects.*` | Portable Player: `.gepak` からの読み込み、Portable Shader、Main Thread 更新、`SceneOverlay` で描画 |
| 更新 | `Engine/Scene/System/Render/Effect/effectSystem.h` | Job System（AnyWorker）で1 Frame分の更新 |
| 描画 | `Engine/Scene/System/Render/Features/Effekseer/` | Render Feature（Rendering_Roadmap.md §4） |
| Shader | `GameEngine.vcxproj` の FxCompile → `Asset/Shader/Effekseer/*.cso` | upstream `compile_effect.bat` と同じ設定（`main`、`/Zpc`、model系 `__INST__=40`）の18本 |
| Portable Shader | `CMakeLists.txt` + `Tools/Portable/EffekseerShaderPort.cmake` + `Asset/Shader/Portable/EffekseerPortable.hlsli` | 同じ18本の `.fx` を Build 時に書き換え、DXIL / SPIR-V / MSL / WGSL にする（下記） |

## 描画位置と TAA

`AfterForward` Stage、`Order 100`（TemporalAA は Order 0）。つまり Forward → TAA Resolve → **Effekseer** → Camera PostEffect。

- 投影は `view.unjitteredProjection`。エフェクトは TAA 履歴に入らず、Velocity も書かない。
  速い粒子・リボンでもゴースト / 尾引きが出ない。代わりにエフェクト自体は Temporal AA されない（柔らかいスプライトが主体なので許容）。
  Reactive mask 方式（TAA前に描いて履歴の寄与を下げる）は TAA Feature 側の変更が要るので採らなかった。
- Bloom / Tonemap 等の PostEffect はエフェクトにも掛かる。
- Pass: `Effekseer.CopyDepth`（SceneDepth → Transient。Soft particle が SRV として読み、本体は DSV として深度テストに使う）、
  `Effekseer.CopyBackground`（SceneColor → Transient、Distortion 背景）、`Effekseer.Draw`。
  GPU時間は Frame Graph の自動計測で perf report の `gpuNamedMs` に `Player/Effekseer.Draw` などとして出る。
- 描画するエフェクトが無い Frame は Pass を追加しない。`--legacy-frame` ではエフェクトは描かれない（Feature は Legacy 経路で動かない契約）。

## Renderer の切替（Parity まで DX11 を Fallback として残す）

- 既定: エンジンRHI Renderer。`--effekseer-renderer dx11` で EffekseerRendererDX11（同じ Feature / Pass から呼ぶ）。
- RHI版で未対応: Custom Material（`.efkmat`。Runtime の HLSL 生成・Compile が必要）、GPU Particle、Wireframe 描画、BC / sRGB / DDS テクスチャ。
  Material を使う Node は RHI 版では正しい色にならない（EffectsShowcase の `Turbulence Material`）。
- RHI への追加（このために入れた最小の拡張）:
  - `UpdateBuffer(..., BufferUpdateMode)`: Dynamic Buffer の `Discard`（既定、従来どおり）/ `NoOverwrite`（Ring Buffer 追記）。
  - `CreateTexture` の初期データに Mip 全段を詰めて渡せる（RHI に GenerateMips コマンドが無いので Mip は CPU の box filter で作る）。
  - `D3D11RHIDevice::ImportNativeShaderResourceView`: Frame Graph の D3D11 SRV を TextureView として参照
    （`RenderFrameGraphRuntime` の RHI Bridge が使う。Feature は D3D11 を直接触らない）。
- Constant Buffer は Draw ごとに Pool から別 Buffer を取る（同一 Frame で同じ Buffer を書き換えない。WebGPU の writeBuffer 順序でも正しい）。
- Pipeline State は (Shader, Blend, Cull, DepthTest, DepthWrite) を Key に Cache。

## 記録と発行（Render Pass の外で Upload）

SDL_GPU / WebGPU は Render Pass の中で Buffer を更新できない（Uniform は CPU Shadow なので可）。そこで RHI Renderer は
`BeginRendering`〜`EndRendering` の間、Vertex / Index の更新と Draw を **記録** するだけにし、呼び出し側が
`SubmitUploads`（Render Pass の外）→ `SubmitDraws`（描画先を Bind した中）の順に発行する。D3D11 Editor も同じ経路。

- Draw ごとに Pipeline、Vertex / Index Buffer、Texture / Sampler（最大8）、Constant（`m_constantData` に複製）を持つ。
- 連続する Ring 追記は 1 回の `UpdateBuffer` にまとめる（WebGPU は更新ごとに Staging を作るため）。
- Ring の一周（`Discard`）が View の途中で起きると、まとめて先に発行する都合で先に記録した内容まで捨てられる
  （D3D11 / SDL_GPU は Discard で Buffer の版が変わる）。そのため Discard はその View で最初の更新に移し、以降は
  `NoOverwrite` にする。1 View で Ring を超えて重なった場合だけ警告を出す（`squareMaxCount` を増やす）。
- Editor（D3D11 Frame Graph）: `RenderFramePassContext::BeginRHI / EndRHI / RHIShaderView` が D3D11 状態の退避・復元、
  Command List の Submit、Frame Graph の SRV の Import（8 Frame 使われなければ解放）を受け持つ。
- Backend ごとの設定（`RendererSettings`）:

| | D3D11（`.cso`） | SDL_GPU / WebGPU（Portable Shader） |
|---|---|---|
| Pixel Constant slot | b1 | Fragment Uniform 0（SDL: space3、WebGPU: group 3） |
| Vertex Stage への Texture Bind | する（EffekseerRendererDX11 互換） | しない |
| 宣言する Resource 数 | なし | VS: Uniform 1、PS: Uniform 1 + Texture を Shader ごとに（2 / 3 / 3 / 7 / 8 / 8）。空き Slot は 1x1 白 |
| Scene Depth の Sampler | Effekseer の指定（Linear） | Nearest（WebGPU は R32F を Filter できない） |
| Pipeline の Vertex Stride | 不要 | `vertexBuffers` に記述（SDL は Pipeline の Stride で検証） |

## Portable Shader（SDL_GPU / WebGPU）

`Tools/Portable/EffekseerShaderPort.cmake` が `EffekseerRendererDX11/Shader/*.fx`（`gpu_particles*` 以外の18本）を
Build Directory にコピーしながら書き換える（`cmake -P`、内容が変わった時だけ書き出す）:

- 先頭に `#include "EffekseerPortable.hlsli"`。`Texture2D ... : register(tN)` / `SamplerState ... : register(sN)` /
  `cbuffer ... : register(b0|b1)` を Macro に置き換える。残った `register(` は Error。
  - SPIR-V（SDL_GPU）: Fragment の Texture と Sampler は set 2 の Combined Image Sampler、VS Uniform は set 1、PS Uniform は set 3。
  - DXIL（SDL_GPU D3D12）: `register(tN, space2)` / `b0, space1` / `b0, space3`。
  - WGSL（`-D GE_WEBGPU=1`）: group 2 の binding 2n が Texture、2n+1 が Sampler（エンジンの WebGPU 規約）。
- `VS_Input` の i 番目の Member に `[[vk::location(i)]]` と Semantic `TEXCOORDi`（D3D12 は Vertex Input を `TEXCOORD<location>` で引く）。
  `VS_Output` / `PS_Input` は Semantic から Location を決める（`TEXCOORDn` → n、`COLOR` → 8）。
- DXC（`-Zpc -E main`、model 系は `-D __INST__=40`）→ DXIL / SPIR-V → spirv-cross で MSL（Entry `main0`）。
  WGSL は SPIR-V → Tint。`ad_model_distortion_ps` が `discard` の後で Sample するので Tint に
  `--allow-non-uniform-derivatives true` を渡す。出力は `shaders/Effekseer_<name>.<dxil|spv|msl|wgsl>`（Web は `.gepak` の
  `Engine/Shader/Portable/`）。WGSL 18本で約 120 KB。D3D11 の `.cso`（FxCompile）は今までどおり。

## Portable Player（ISSUE-041）

- `PlayerEffects`（`SceneOverlay`）: Scene の `EffectComponent`（FilePath / Loop / PlayOnStart / TimeScale / MaxPlayTime /
  CullRadius / PauseWhenOffscreen）を読み、`RenderEffectSystem` を Editor と同じく使う。
- 読み込み: `Effekseer::FileInterface` を Asset Access Layer（Directory / `.gepak`）に載せる（UTF-16 → UTF-8、`\` と `..` を正規化）。
  Packer（`AssetDependencies::CollectEffekseerReferences`）は `.efkefc` の `INFO` Chunk から Texture / Model / Curve を集める
  （Effect と同じディレクトリ基準）。Sound と `.efkmat` は入れない。
- 更新: Main Thread で 1 Frame に 1 回、Editor の `EffectSystem::Simulate` + `EffectComponent::Tick` と同じ順序
  （`SetMatrix` → 可視判定 → `UpdateHandle(dt * 60)`）。dt は 1/60 固定（Editor の `--play` の固定ステップと同じ。Capture を Frame 番号で揃える）。
  Web も同じ（Single Thread、Effekseer の Worker Thread は起動しない）。
- 描画: `PlayerRenderer` が Lighting の後に `Effekseer.CopyDepth`（R32F）/ `Effekseer.CopyBackground`（RGBA16F）/
  `Effekseer.Draw`（Scene Color + Depth を Load / Store）を追加する。記録が空なら Pass を足さない。
- 未対応: Custom Material（`.efkmat`。Runtime の Shader 生成が要る。ISSUE-040）を使う Effect は警告を出して再生しない
  （EffectsShowcase の `Turbulence Material`）。DX11 Fallback（`--effekseer-renderer dx11`）は Windows Editor 専用。

### 検証（2026-12-06、ISSUE-041）

- Editor（D3D11）: `Invoke-RenderRegression.ps1 -Template EffectsShowcase,StarterScene`。StarterScene は 0 px。
  `EffectsShowcase/showcase` は 0.3〜1.4 % の差で REGRESSION 判定になるが、変更前の HEAD（d509a1dd）の Debug Build でも
  同じ範囲で実行ごとに揺れる（同じ Build を3回: 0.65 / 1.41 / 0.32 %）。DX11 Fallback / `--effekseer-update main` でも揺れる。
  Effect の再生時刻か描画順に既存の非決定性がある（別 Issue）。`EffectsShowcase/perf` は画像 0 px、GPU の Pass 別 p50 の悪化
  （GBuffer / Lighting / ImGui など Effekseer 以外）は HEAD でも同じ値で再現する（計測環境の差）。
- 記録/発行化の途中で、View の途中の Ring 一周（Discard）が先の Vertex を捨てて Sprite が四角く描かれる不具合が出た（7.95 %）。
  Discard をその View の最初の更新に移して解消（上記）。
- Portable / Web の Capture は `Docs/Design/Portable_And_Web_Plan.md` §2.3 / §4.0。

## 更新・カリング・バッチ

- 更新: `EffectSystem.Runtime.Simulate` を `ThreadAffinity::AnyWorker` で登録。Job System が動いていなければ（Single Thread 構成 / Web）
  Main Thread で同じ処理が走る。`--effekseer-update main` で強制的に Main Thread。
  Manager へのアクセス（更新 / 描画 / Component の Play・Stop）は `RenderEffectSystem::Mutex()` で直列化する。
- 位置は更新の前に `SetMatrix` で発生元に入れる（出た粒はその場に残る）。時間の進まない編集画面だけ `SetBaseMatrix` で全体を動かす。1 Frame に1回だけ `UpdateHandle` する（以前は Render.Commit が dt=0 でもう一度全 Instance を更新していた）。
- 画面外: `EffectComponent.CullRadius`（既定 10 m × Scale）の球が直近に描いたどの View にも入らなければ、更新を止め（`PauseWhenOffscreen`、既定 true）、
  その View では描かない。`--effekseer-cull off` で無効。
- バッチ: View ごとに `BeginRendering` / `EndRendering` を1回にし、見えている Handle を Effect ごとに並べて `DrawHandle` する。
  StandardRenderer が連続する同一 State の描画を1 Draw Call にまとめる。`--effekseer-batch off` で並べ替えなし。
  Effekseer は元々 Effect 間の奥行き順を保証しないので、並べ替えで見た目の規約は変わらない。
- Frame ごとの確保: 一覧・描画順・Constant Buffer は再利用する。perf report の `counters` に `effekseer.updateAllocs` / `drawAllocs`
  （Debug CRT の Alloc Hook で数えた Heap 確保回数）が出る。

## 計測

perf report の `counters`: `effekseer.cpuUpdateMs`, `cpuDrawMs`, `drawCalls`, `instances`, `simulatedHandles`, `pausedHandles`,
`drawnHandles`, `culledHandles`, `updateAllocs`, `drawAllocs`。テンプレート `Templates/EffectsShowcase`（`showcase` / `perf`）。

### 結果（2026-11-30、Debug x64、RTX 4070、`EffectsShowcase/perf`、300 Frame の p50、2回の範囲）

96 Effect（画面内48 + カメラ背後48）、約5000〜6000 Instance。Player + Editor の2 View。CPU はエフェクト以外も含む Frame 全体。

| 段階 | 起動引数 | Effekseer 更新 CPU | Effekseer 描画 CPU | Draw Call | Frame CPU | GPU（Effekseer） |
|---|---|---|---|---|---|---|
| 変更前: prebuilt lib、Forward内で1 Effectずつ描画 | | 7.2〜7.7 ms | 3.4〜3.5 ms | 95 | 37.0〜39.0 ms | Forward 全体 0.06〜0.08 ms |
| ソースビルド（/O2）、描画経路は変更前のまま | | 7.1〜7.2 | 3.3 | 95 | 36.5〜36.8 | 同上 |
| Feature + RHI Renderer、最適化なし | `--effekseer-cull off --effekseer-batch off --effekseer-update main` | 6.9〜7.2 | 13.2 | 96 | 39.7〜40.9 | Draw 0.21 + Copy 0.04 |
| + バッチ | `--effekseer-cull off --effekseer-update main` | 7.0 | 12.4 | 9 | 39.1 | Draw 0.21 |
| + 画面外の更新停止・描画除外 | `--effekseer-update main` | 3.7 | 7.2〜7.6 | 4 | 30.8〜30.9 | Draw 0.14〜0.16 |
| + Job System 更新 | （既定） | 3.7 | 7.3〜7.5 | 4 | 30.4〜31.1 | Draw 0.13〜0.14 |
| + RHI Backend を Debug でも /O2、Frame毎確保の削除 | （既定、最終） | 3.5 | 1.4〜1.5 | 4〜5 | 23.7〜23.9 | Draw 0.11 + Copy 0.03 |
| 参考: 最終構成で DX11 Fallback Renderer | `--effekseer-renderer dx11` | 3.6 | 4.0〜4.1 | 4〜5 | 26.5〜27.3 | Draw 0.10〜0.11 |

- 「更新 CPU」は Effekseer の更新処理そのもの。Job System 化しても Frame CPU は変わらなかった: この Scene では同じ Phase に
  重ねられる他の Task が無く、更新が Frame の Critical Path に残る。Main Thread を空ける効果は他の Task がある Scene で出る。
- Heap確保（Debug CRT Hook）: 更新 99回 / 45 KB → 3回 / 0.8 KB（残りは ECS のエンティティ一覧の一時 vector）、描画 1回 / View。
- GPU: 変更前はエフェクトが Forward Pass の中で計られていたので直接は比べられない。新しい経路は Draw に加えて
  Depth / Background のコピー（約0.03 ms）が増える。

### 回帰スイート（全 Template、`-Accept` なし）

全 23 ケースで画像は 0 px 差（EffectsShowcase の2ケースは新規）。`ClusteredLightsStress/gpu` だけ Pass 別 GPU p50 が
ベースラインより +14〜21% と判定されたが、同じ時刻に変更前のビルド（cb26cb9a）でも同じ判定・同じ値になる（ベースライン取得時との環境差）。
なお、コミット済みの `Asset/Shader/*.cso` はビルドで再生成したものと一致せず、そのまま使うと GBuffer / Editor Lighting が
さらに +0.08 / +0.18 ms 遅く見える（再生成すると変更前と同値）。Effekseer とは無関係の既存の問題。
