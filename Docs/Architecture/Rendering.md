# Rendering

Status: **Canonical current architecture — 2026-11-26**

## Frame path

現在の主要描画フローは概ね次の順。

```
[Player] TemporalAA Jitter (BeginView)
GBuffer (+Velocity MRT)
  -> Shadow (CSM / point / spot atlas)
  -> Deferred Lighting
  -> Forward
  -> [Player] TemporalAA (AfterForward: Velocity -> Resolve -> Sharpen、SceneColorを置換)
  -> Camera Post Effect chain
  -> Overlay UI
  -> [Player] Runtime 2D UI composition / [Editor] PhysX debug
```

Player ViewとEditor Viewは共通Renderer基盤を利用しつつ、最終合成先とEditor overlayを分ける。

## Frame Graph

View毎・Frame毎に `RenderFrameGraph`（`RenderSystem/FrameGraph/`）を構築して実行する。
構成は `StandardViewGraph`（Player / Editor共通）＋View固有のTail Pass。

- 各Passは読み書き（SRV / RTV / DSV / DSV読取 / UAV / Copy）を宣言する。
- 依存解析・Pass Culling・資源寿命は低水準 `RHI::RenderGraph` でCompileする（二重実装しない）。
- Transient資源は `RHI::TransientResourceAllocator` のPoolから割り当てる。寿命が重ならず
  Descが同じ論理資源は同じ物理資源を使い、PoolはGraph間（Editor → Player）でも共有される。
  Shadow AtlasはTransient（Player / Editorで1枚を共有）。
- D3D11のBinding Hazard（SRVとRTV/DSV/UAVの同時Bind）は宣言から導出し、該当資源を参照する
  Bindingだけを各Passの直前に外す（`RHI/D3D11/D3D11FrameGraphResources.h`）。
- 全PassにPIX Markerと名前付きGPU Timestamp（`<View>/<Pass>`）が付く。従来の固定区間
  （`Player GBuffer` 等）もPass Groupとして同時に計測し、perf report互換を保つ。
- 新機能は `IRenderFeature` + `RENDER_FEATURE_REGISTER` で、`RenderStage` の挿入点にPassを追加する。
  契約は [Rendering Roadmap §4](../Design/Rendering_Roadmap.md)。
- Debug: RenderSystem設定 → `Render Graph`（Pass順・Access・Hazard・GPU ms・資源寿命・Pool割当・Feature ON/OFF）。
  起動引数 `--render-graph-report <json>`（Pass別GPU時間集計）、`--render-graph-capture <dir>`。
- 検証用 `--player-view-realtime [WxH]`（既定1280x720）: Play Viewを毎Frame・固定サイズで描画する。
  非表示起動ではPlay ViewがDock裏Tabになり描画されないため、ImGuiのTab選択（OSフォーカスではない）と
  Edit/Pause時の間引き解除を行う。TAA History等の時間方向の検証に使う。
- Fallback: `--legacy-frame`、または `Render Graph` パネルのチェックで旧固定経路
  （`PlayerPass` / `EditorPass::ExecuteLegacy`）。Legacy経路ではFeatureは実行されない。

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

### GPU-driven StaticBatch（D3D11, Render Feature `GpuCulling`, 既定on）

StaticBatchの可視判定と描画引数生成をComputeへ移した経路。CPU経路（`StaticBatchVisibleInstanceBuffer` によるView毎のCompaction + Upload）はFallbackとして残る。

- 切替: `EngineConfig.yaml` の `Graphics.StaticBatchGpuCulling` / `Graphics.StaticBatchOcclusionCulling`、起動引数 `--static-batch-culling cpu|gpu|gpu-frustum`、ImGui（StaticBatch Telemetry → GPU-driven Culling）。`--legacy-frame` ではFeatureが動かないため常にCPU経路。
- 実装: `Features/GpuCulling/GpuCullingFeature.*`（Pass登録）、`StaticBatch/StaticBatchGpuDrivenView.*`（View毎のFrame状態・描画、Feature所有）、`StaticBatch/StaticBatchGpuCulling.*`（共有資源・Dispatch・HZB）、`Source/Shader/Compute/{StaticBatchCullCS,HZBBuildCS,HZBVisualizeCS}.hlsl`。`GBufferPass` は変更しない: Phase 1は `view.SetBlackboard<IGBufferStaticBatchSubmitter>`（`RenderPass/GBuffer/GBufferExtension.h`）経由でBuiltin GBuffer Passから呼ばれる。
- 共有資源（`StaticBatchGpuCullingResources`、`StaticBatchUploadSystem` 所有）: Source Instance（Raw SRV）、Instance毎のWorld AABB（`CullingComponent.worldBounds`、Source Revision変化時のみUpload）、Compacted Instance Buffer（Raw UAV兼Instance VB, 2 Region）、Group毎の `DrawIndexedInstancedIndirect` 引数（2 Region）。
- Main View（Player / Editor）は2-phase:
  1. `BeforeGBuffer` `GpuCulling.Cull`: Frustum + 「前Frameで可視」履歴を通過したInstanceをCompaction
  2. Builtin `GBuffer`: Submitter（`StaticBatchGpuDrivenView::SubmitStaticBatches`）がPhase 1をIndirect描画 → 通常Packet（Occluderとしても働く）
  3. `AfterGBuffer` `GpuCulling.HZB`: SceneDepthからHZB（最大深度Mip, 半解像度を2の冪に拡張）を `Persistent("GpuCulling.HZB")` へ構築
  4. `AfterGBuffer` `GpuCulling.Phase2`: 未描画InstanceをHZB判定し、新たに可視なものだけGBufferへ描画。可視履歴を更新
  - 前Frame HZB + Reprojectionの1-phaseと違い、カメラ移動時も描画漏れ（Popping）が出ない。代償はPhase 2がGBuffer後のPassとしてGBuffer Targetへ再度書くこと。
- Shadow View: Light View毎にFrustumのみ（HZBなし）。`RenderPacketViewCulling::BuildFrustum` と同じ平面（Near/Far無効化も同一）を使うためCPU経路と同じ集合になる。Featureが当該FrameをArmした時だけ `StaticBatchShadowSubmission::Submit` 内でGPU経路へ分岐（`ShadowMapPass` は無変更）。
- Frustum判定は `CullingMath::IsOutsidePlane` と同一のPositive Vertex判定。`CullingComponent` が無い/Bounds未生成のInstanceは常に可視（`CullingVisibilityBuilder::ShouldRender` と同じ契約）。
- GPU経路が扱うGroupの全Instanceは `StaticBatchPacketReplacementSet` に入り、通常Packetからは除外される。単一InstanceのGroupやMaterial不適格Groupは従来通り通常Packet経路。
- Picking: Compactionは80 byteの `StaticBatchInstanceData` をそのまま複製するため、`INSTANCEOBJECT`（Entity / Scene ID）とGBuffer Param出力は不変。
- Debug: Counters（tested / frustum-culled / occlusion-culled / drawn）を3段Staging Ringで数Frame遅れで回収。HZB Mip可視化。`--static-batch-stats` で30Frame毎にstderrへ出力。Feature Pass（Cull / HZB / Phase2）はGBufferのTiming Groupへ加算されるため、perf reportの `Player GBuffer` / `Editor GBuffer` はCPU経路と同じ範囲を比較できる。

計測（Release x64、`Templates/RenderTest` 4100 Instance + 遮蔽壁、Player View、p50、各2回、他プロセスとGPU共有のため総計は±20%程度揺れる）:

| | CPU render | GPU frame | GPU GBuffer系 | GPU Shadow | IA primitives |
|---|---|---|---|---|---|
| CPU経路 | 8.70 / 8.80 ms | 8.97 / 9.09 ms | 0.62–0.69 ms | 2.32 / 2.43 ms | 114,859 |
| GPU（Frustumのみ） | 8.00 / 7.47 ms | 7.82 / 7.62 ms | 0.35 ms | 1.65 / 1.57 ms | 114,859 |
| GPU（2-phase HZB） | 7.53 / 7.22 ms | 7.66 / 7.49 ms | ≈0.33–0.41 ms（GBuffer 0.11 + Cull 0.01 + HZB 0.04 + Phase2 0.17–0.25） | 1.54 / 1.48 ms | 74,515 |

StaticBatch部分のCPU時間（`--static-batch-stats`）: CPU経路 0.43–0.53 ms → GPU経路 0.11–0.16 ms。GPU Counter: tested 4100 / frustum-culled 498 / occlusion-culled 3362 / drawn 240。
Player View Capture（Frame 200）は CPU / GPU Frustum / GPU 2-phase / `--legacy-frame` の全てでPixel一致。

Debug x64（検証の標準構成。Edit modeのためEditor Viewが毎Frame描画、60 Frame計測、各2回）: Editor GBuffer 21.2 / 23.6 ms → 12.4 / 11.6 ms（Frustumのみ 12.4 ms）、IA primitives 1,343,066 → 1,297,994。DebugではGPU TimestampがCPU律速のSubmit待ちを含むため、Shadow / Frame総計（約0.9–1.2 s）はCPU側の揺れが支配的で判定に使わない。Player View Capture（Frame 80）は全モードPixel一致。

既知の制限:
- Instance Bounds（AABB）はSource Revision変化時に再取得する（Static前提。Bounds未生成のInstanceは毎Frame再試行）。
- Material / Geometry解決とGroup単位のIndirect DrawはCPU側で全適格Group分発行する（Draw数 = 適格Group数 × Phase数。空のGroupもDrawを1回発行）。
- HZBはMain Viewのみ。Shadow Cascadeの遮蔽判定・Cascade Cacheは未対応。
- 遮蔽判定はAABB 8頂点の投影矩形を使うため保守的（細い隙間越しの物体は描画される）。
- Shared buffer（Compacted Instance / Args）はView・Shadow Viewで順に再利用するため、Feature PassとShadow Passの実行順はGraph上の依存ではなく登録順に依存する（現Graphは登録順に実行）。
- 可視履歴Buffer（Instance数×4 byte）とView毎の状態は `StaticBatchGpuDriven` のView表（Process寿命、View名Key）が保持する（Frame Graph Persistentは構造化Buffer前提のため）。
- `CullingVisibilityBuilder` によるEntity単位のCPU Frustum判定は他Packetのため引き続き全Entityに対して走る。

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

Render Feature `TemporalAA`（`Render/Features/TemporalAA/TemporalAAFeature`、[Rendering Roadmap](../Design/Rendering_Roadmap.md) §4）。
Frame Graph経路のPlayer Viewだけで動く。Editor View / Gizmo / UI はジッターしない。`--legacy-frame` では動かない。

- **Jitter** (`BeginView`): Halton(2,3) 8 phaseのサブピクセルジッターを `view.passContext->projectionMatrix` へ加える (`TemporalJitter.h`)。
  ジッターなし行列は `view.unjitteredProjection`。Cullingはジッター前に済んでいる。
  最後のTAA Passの実行時に投影とCbPerCameraをジッターなしへ戻すので、PostEffect / Overlay UIは非ジッター。
- **Velocity** (`AfterForward`): `FrameResource::Velocity`（RG16F、GBuffer PassがSV_Target6として0クリア）。
  値は `uvCurrent - uvPrevious`（UV, +y下, ジッターなし）。GBuffer Shader自身はVelocityを書かず、TAAが次の2 Passで全画素を埋める。
  - `TemporalAA.CameraVelocity`: GBuffer深度から全画面で再投影。背景 (depth=1) は無限遠扱いで回転のみ。
    StaticBatch（Instancing描画はVelocityをBindしない）を含む静止物はこれで正しい。
  - `TemporalAA.ObjectVelocity`: `RenderWorld` が (SceneContextID, Entity) ごとに前Frame World行列を保持し、
    `RenderPacketTransformSnapshot::previousWorldMatrix` で渡す。World行列が変化したModel / Terrain / Waveだけを
    GBuffer深度に対し LESS_EQUAL（深度書き込みなし）で上書きする。Forward（半透明）物体も同じ規則で上書きする。
  - 制限: GPU Skinningの前Frame頂点は保持していないため、骨アニメーションの変形はObject Motionに含まれない（World行列の移動分のみ）。
    Billboard / Sprite / Particle / Effectは速度を書かない。
- **Resolve** (`TemporalAA.Resolve`, `TemporalAAResolvePS`): 3x3近傍をジッター位置に対するGaussian（Blackman-Harris近似）で再構成し、
  3x3で最も手前の画素の速度で履歴を再投影、Catmull-Rom 5 tapで履歴を読み、YCoCg分散AABB（gamma 1.25、min/maxと交差）へClip。
  HDRは `c/(1+luma)` で圧縮した空間で合成し、今Frameと履歴の輝度差が大きいほどFeedbackを下げる（ちらつき/ゴースト抑制）。
  履歴は `Persistent("TemporalAA.HistoryA/B")` のping-pong。
- **Sharpen** (`TemporalAA.Sharpen`): アンシャープを掛けて `Persistent("TemporalAA.Output")` へ書き、これを新しい `SceneColor` にする。
  履歴には累積しない。Sharpness 0 のときはCopy。OutputはPlayerの最終結果になり得るため、Transientではなく View専用Persistent。
- **History reset**: 初回・Persistent再生成、TAA無効→有効、解像度変更、カメラEntity変更、カメラカット（25 unit超の移動 / 30度超の回転）、Active Scene集合の変化。
- **設定**: `EngineConfig.yaml` `Graphics.TemporalAA {Enabled, Feedback(0.5..0.98), Sharpness(0..1)}`、
  System Setting の「Anti-Aliasing」(None / TAA)。FXAAは存在しないため無効時はAAなし。
- **起動引数**（自動検証用）: `--taa on|off`、`--taa-verify-motion`（描画回数で決まるカメラ運動。stderrへ `[taa]` ログ）。
  非表示起動ではPlay ViewタブがDockの裏になり1回しか描かれないため、時間方向の検証では `--player-view-realtime 1280x720`（render-graph）を併用する。
  例: `Invoke-EngineCheck.ps1 -Scene Asset/Scene/pointlightscene.scene -Capture <png> -CaptureView player -ExtraArguments @('--taa','on','--taa-verify-motion','--player-view-realtime','1280x720')`
- **GPU Timing**: Pass名（`TemporalAA.*`）と固定区間 `Player Velocity` / `Player Temporal AA`。
  1280x720 / RTX 4070 / Debug で p50 Velocity 0.008 ms、TAA 0.045 ms。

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
