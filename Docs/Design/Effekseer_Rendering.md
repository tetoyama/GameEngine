# Effekseer — ソースビルドとエンジンRHI上の描画

## 構成

| 層 | 場所 | 役割 |
|---|---|---|
| Effekseer runtime（vendored） | `Source/GameApplication/Backends/Effekseer/` | 1.80（tag `1808`）。`Effekseer.vcxproj`（静的lib、Debugでも `/O2`+`/Zi`）、`CMakeLists.txt`（portable用 `Effekseer::Runtime`）。詳細は同フォルダの `VERSION.md` |
| RHI Renderer Backend | `Source/GameApplication/Service/Graphics/Effekseer/` | `Effekseer::Backend::GraphicsDevice` と Renderer を `RHI::IRHIDevice` / `IRHICommandList` だけで実装。D3D11の呼び出しを含まない |
| Runtime | `Service/Graphics/renderEffectSystem.*` | Manager、Renderer選択（RHI / DX11 Fallback）、可視性、View単位描画 |
| 更新 | `Engine/Scene/System/Render/Effect/effectSystem.h` | Job System（AnyWorker）で1 Frame分の更新 |
| 描画 | `Engine/Scene/System/Render/Features/Effekseer/` | Render Feature（Rendering_Roadmap.md §4） |
| Shader | `GameEngine.vcxproj` の FxCompile → `Asset/Shader/Effekseer/*.cso` | upstream `compile_effect.bat` と同じ設定（`main`、`/Zpc`、model系 `__INST__=40`）の18本 |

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
  - `D3D11RHIDevice::ImportNativeShaderResourceView`: Frame Graph の D3D11 SRV を TextureView として参照（Feature の Glue 専用）。
- Constant Buffer は Draw ごとに Pool から別 Buffer を取る（同一 Frame で同じ Buffer を書き換えない。WebGPU の writeBuffer 順序でも正しい）。
- Pipeline State は (Shader, Blend, Cull, DepthTest, DepthWrite) を Key に Cache。

## 更新・カリング・バッチ

- 更新: `EffectSystem.Runtime.Simulate` を `ThreadAffinity::AnyWorker` で登録。Job System が動いていなければ（Single Thread 構成 / Web）
  Main Thread で同じ処理が走る。`--effekseer-update main` で強制的に Main Thread。
  Manager へのアクセス（更新 / 描画 / Component の Play・Stop）は `RenderEffectSystem::Mutex()` で直列化する。
- Base Matrix は更新の前に置き、1 Frame に1回だけ `UpdateHandle` する（以前は Render.Commit が dt=0 でもう一度全 Instance を更新していた）。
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
