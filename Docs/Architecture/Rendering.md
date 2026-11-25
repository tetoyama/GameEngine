# Rendering

Status: **Canonical current architecture — 2026-09-27**

## Frame path

現在の主要描画フローは概ね次の順。

```
Shadow
  -> GBuffer
  -> Deferred Lighting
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

### GPU-driven StaticBatch（D3D11, 既定on）

StaticBatchの可視判定と描画引数生成をComputeへ移した経路。CPU経路（`StaticBatchVisibleInstanceBuffer` によるView毎のCompaction + Upload）はFallbackとして残る。

- 切替: `EngineConfig.yaml` の `Graphics.StaticBatchGpuCulling` / `Graphics.StaticBatchOcclusionCulling`、起動引数 `--static-batch-culling cpu|gpu|gpu-frustum`、ImGui（StaticBatch Telemetry → GPU-driven Culling）。
- 共有資源（`StaticBatchGpuCullingResources`、`StaticBatchUploadSystem` 所有）: Source Instance（Raw SRV）、Instance毎のWorld AABB（`CullingComponent.worldBounds`、Source Revision変化時のみUpload）、Compacted Instance Buffer（Raw UAV兼Instance VB, 2 Region）、Group毎の `DrawIndexedInstancedIndirect` 引数（2 Region）。
- Main View（GBuffer）は2-phase:
  1. Phase 1 CS: Frustum + 「前Frameで可視」履歴を通過したInstanceをCompaction → Indirect描画
  2. 通常Packetを描画（Occluderとしても働く）
  3. Depth（`GBufferPass::pDepthTarget`）からHZB（最大深度Mip, 半解像度・2の冪に拡張）を構築
  4. Phase 2 CS: 未描画InstanceをHZB判定し、新たに可視なものだけ描画。可視履歴を更新
  - 前Frame HZB + Reprojectionの1-phaseと違い、カメラ移動時も描画漏れ（Popping）が出ない。代償はHZB構築とPhase 2 DispatchがGBuffer中に入ること。
- Shadow View: Light View毎にFrustumのみ（HZBなし）。`RenderPacketViewCulling::BuildFrustum` と同じ平面（Near/Far無効化も同一）を使うため、CPU経路と同じ集合になる。
- Frustum判定は `CullingMath::IsOutsidePlane` と同一のPositive Vertex判定。`CullingComponent` が無い/Bounds未生成のInstanceは常に可視（`CullingVisibilityBuilder::ShouldRender` と同じ契約）。
- GPU経路が扱うGroupの全Instanceは `StaticBatchPacketReplacementSet` に入り、通常Packetからは除外される。単一InstanceのGroupやMaterial不適格Groupは従来通り通常Packet経路。
- Picking: Compactionは80 byteの `StaticBatchInstanceData` をそのまま複製するため、`INSTANCEOBJECT`（Entity / Scene ID）とGBuffer Param出力は不変。
- Debug: Counters（tested / frustum-culled / occlusion-culled / drawn）を3段Staging Ringで数Frame遅れで回収。HZB Mip可視化。`--static-batch-stats` で30Frame毎にstderrへ出力。
- 挿入点: `GBufferPass::Execute` 内の1箇所（`[GPU-driven StaticBatch]` コメント）。Shadowは `StaticBatchShadowSubmission::Submit` 内部で分岐（`ShadowMapPass` は無変更）。Render Feature契約（`Docs/Design/Rendering_Roadmap.md` §4）のHeaderが入り次第 `Features/GpuCulling` へ移す。

計測（Release x64, `Templates/RenderTest` 4100 Instance + 遮蔽壁, Player View, p50, 2回ずつ）:

| | CPU render | GPU GBuffer | GPU Shadow | IA primitives |
|---|---|---|---|---|
| CPU経路 | 8.7–11.0 ms | 0.63–0.76 ms | 2.34–2.97 ms | 114,859 |
| GPU（Frustumのみ） | 7.0 ms | 0.35 ms | 1.44 ms | 114,859 |
| GPU（2-phase HZB） | 7.0–8.3 ms | 0.36–0.44 ms | 1.43–1.75 ms | 74,515 |

Player View Capture（Frame 200）は3経路ともCPU経路とPixel一致。

既知の制限:
- Instance Bounds（AABB）はSource Revision変化時に再取得する（Static前提。Bounds未生成のInstanceは毎Frame再試行）。
- Material / Geometry解決とGroup単位のIndirect DrawはCPU側で全Group分発行する（Draw数 = 適格Group数 × Phase数）。
- HZBはMain Viewのみ。Shadow Cascadeの遮蔽判定・Cascade Cacheは未対応。
- 遮蔽判定はAABB 8頂点の投影矩形を使うため保守的（細い隙間越しの物体は描画される）。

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
