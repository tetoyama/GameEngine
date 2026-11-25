# Rendering

Status: **Canonical current architecture — 2026-11-26**

## Frame path

現在の主要描画フローは概ね次の順。

```
[Player] TAA Jitter (Projection)
GBuffer
  -> Shadow
  -> Deferred Lighting
  -> Forward
  -> [Player] Velocity -> TAA Resolve -> Sharpen (Scene Colorを置換)
  -> Post Effect
  -> Runtime / Editor UI composition
```

Player ViewとEditor Viewは共通Renderer基盤を利用しつつ、最終合成先とEditor overlayを分ける。

## RenderSystem

`RenderSystem` はECSから描画に必要な情報を抽出し、次の処理を管理する。

- animation pose calculation / upload
- model geometry runtime synchronization
- render packet build
- view culling
- render packet submission
- render pass execution

## RenderWorld

`RenderWorld` はRenderer側のFrame-localな中間状態。

主に次を保持する。

- RenderPacket frame buffer
- Culling visibility
- StaticBatch candidate / cache / instance data
- frame generation
- submission state

ECS WorldのComponent storageをRenderPassから任意に読む構造を減らすための境界として扱う。

## RenderPacket

RenderPacketは描画対象をPassへ渡すためのCPU-side representation。

Model / Mesh / Sprite / Terrain / WaveなどのRenderable情報を、View CullingやStaticBatchへ接続する。

## Culling

CullingはBounds更新とView判定を分離する。

Viewごとにvisibilityを構築し、RenderPacket submission時に参照する。

Cullingの現在契約は [ECS and Scheduling](ECS_and_Scheduling.md) と本書を正とする。

## StaticBatch

StaticBatchは次の段階を持つ。

- candidate collection
- resource / geometry key grouping
- instance data
- visible instance selection
- GPU instance buffer
- GBuffer submission
- Shadow submission

細かな実装クラス単位の契約はCanonical仕様にしない。

## RHI

`RenderHardwareInterfaceService` はBackend RegistryとDeviceを所有する。

現在はD3D11 Backendが実用Backend。

ServiceはDevice generation / lifetime tokenを持ち、
GPU resource ownerが古いDeviceを誤って解放しないためのOwnership Epochを提供する。

Backend抽象化は存在するが、Renderer全体からD3D11依存が完全に消えた状態ではない。

## Shadow

主なShadow系:

- Cascaded Shadow Map
- Point light 6-face shadow
- Spot / local light shadow

Atlas samplingではtile境界越えを避けるため、half-texel safe rangeを考慮する。

Point face mapping、local-light projection、shadow participationなどの純粋契約は自動Smoke Testで維持する。

過去のCSM acne / sample cost / bias調査はArchiveに残す。

## Motion vectors / TAA

Player View専用 (`RenderPass/TemporalAA/TemporalAAPass`)。Editor View、Gizmo、UIはジッターしない。

- **Jitter**: Halton(2,3) 8 phaseのサブピクセルジッターを投影行列へ加える (`TemporalJitter.h`)。
  ジッターなし行列は保持し、Resolve後に `viewContext.projectionMatrix` とCbPerCameraをジッターなしへ戻す
  (PostEffect / Overlay UIは非ジッター)。
- **Velocity**: `GBufferPass::pVelocityTarget` (R16G16_FLOAT)。値は `uvCurrent - uvPrevious` (UV, +y下, ジッターなし)。
  - カメラ速度: GBuffer深度から全画面で再投影。背景 (depth=1) は無限遠扱いで回転のみ。StaticBatchを含む静止物はこれで正しい。
  - Object速度: `RenderWorld` が (SceneContextID, Entity) ごとに前Frame World行列を保持し、
    `RenderPacketTransformSnapshot::previousWorldMatrix` で渡す。World行列が変化したModel / Terrain / Waveだけを
    GBuffer深度に対し LESS_EQUAL (深度書き込みなし) で上書きする。Forward (半透明) 物体も同じ規則で上書きする。
  - 制限: Skinning (GPU Skinning出力) の前Frame頂点は保持していないため、骨アニメーションの変形はObject Motionに含まれない
    (World行列の移動分のみ)。Billboard / Sprite / Particle / Effectは速度を書かない。
- **Resolve** (`TemporalAAResolvePS`): 3x3近傍をジッター位置に対するGaussian (Blackman-Harris近似) で再構成、
  3x3で最も手前の画素の速度で履歴を再投影、Catmull-Rom 5 tapで履歴を読み、YCoCg分散AABB (gamma 1.25、min/maxと交差) へClip。
  HDRは `c/(1+luma)` で圧縮した空間で合成し、今Frameと履歴の輝度差が大きいほどFeedbackを下げる (ちらつき/ゴースト抑制)。
- **Sharpen** (`TemporalAASharpenPS`): アンシャープを掛けてLighting RTへ書き戻す。履歴には累積しない。
- **History reset**: 初回、TAA無効→有効、解像度変更、カメラEntity変更、カメラカット (25 unit超の移動 / 30度超の回転)、Active Scene集合の変化。
- **設定**: `EngineConfig.yaml` `Graphics.TemporalAA {Enabled, Feedback(0.5..0.98), Sharpness(0..1)}`、
  System Setting の「Anti-Aliasing」(None / TAA)。FXAAは存在しないため無効時はAAなし。
- **起動引数** (自動検証用): `--taa on|off`、`--taa-verify-motion` (Frame番号で決まるカメラ運動、Edit modeでもPlay Viewを毎Frame 1280x720で描く)。
- **GPU Timing**: `Player Velocity`、`Player Temporal AA`。
- **Frame Graph移行**: [Rendering Roadmap](../Design/Rendering_Roadmap.md) §4 のFeature契約へ移す予定
  (`PrepareView`→`OnBeginView`、`ResolveView`→`AfterForward`、Velocityは `FrameResource::Velocity`、履歴は `Persistent`)。
  現在の挿入点は `PlayerPass.cpp` の `[TemporalAA]` 印付き2箇所。

## Post effect

Post effectはNode化された処理を持ち、現行Renderer上で利用される。

さらに上位のRenderPipeline Graph構想は、現在Rendererを即座に置き換えるものではない。

将来設計は [RenderPipeline Graph Design](RenderPipelineGraph_Design.md)。

## Runtime text / 2D

Runtime UI / textはゲーム向け表示とEditor ImGuiを分離する。

MiniGameCollectionではPlayer-facing UIをDirect2D経路で合成する。

ElemenTactics向けに `RuntimeTextComponent` / `RuntimeTextSystem` も存在する。

## Validation

自動CIは「すべてのRenderer内部クラス」ではなく、壊れた時に発見が難しい小さい契約を優先する。

GPU実機・WARP・StaticBatch詳細・RenderGraph詳細は必要時の手動/診断テストとして保持する。
