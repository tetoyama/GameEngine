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
- **決定性**: `--play` の固定ステップ下でRun間ピクセル一致（TemporalMotion回帰で確認）。
  カメラ速度はCPUが倍精度で合成した再投影行列1回の乗算で求め（深度からの逆変換→再投影を GPU で2段に行うと遠景で桁落ちし、
  ドライバのShader再最適化で丸めが揺れる）、TAAのShaderは `/Gis`（IEEE厳密）+ `precise` でコンパイルする。
- **History reset**: 初回・Persistent再生成、TAA無効→有効、解像度変更、カメラEntity変更、カメラカット（25 unit超の移動 / 30度超の回転）、Active Scene集合の変化。
- **設定**: `EngineConfig.yaml` `Graphics.TemporalAA {Enabled, Feedback(0.5..0.98), Sharpness(0..1)}`、
  System Setting の「Anti-Aliasing」(None / TAA)。FXAAは存在しないため無効時はAAなし。
- **起動引数**（自動検証用）: `--taa on|off`、`--taa-verify-motion`（描画回数で決まるカメラ運動。stderrへ `[taa]` ログ）。
  非表示起動ではPlay ViewタブがDockの裏になり1回しか描かれないため、時間方向の検証では `--player-view-realtime 1280x720`（render-graph）を併用する。
  例: `Invoke-EngineCheck.ps1 -Scene Asset/Scene/pointlightscene.scene -Capture <png> -CaptureView player -ExtraArguments @('--taa','on','--taa-verify-motion','--player-view-realtime','1280x720')`
- **GPU Timing**: Pass名（`TemporalAA.*`）と固定区間 `Player Velocity` / `Player Temporal AA`。
  1280x720 / RTX 4070 / Debug で p50 Velocity 0.008 ms、TAA 0.045 ms。

## Clustered lighting (local lights)

Point / Spot LightはView毎のFroxel Gridでカリングし、Deferred LightingとForwardのMaterial Shaderは
そのPixelのClusterに入っているLightだけを評価する。

- **Grid**: 16 x 9 画面Tile x 24 指数Depth Slice（Camera Near〜Far）= 3456 Cluster。TileはViewportの固定比率なので解像度に依存しない。
- **構築**: `ClusteredLightCullingCS.hlsl`（1 Thread = 1 Cluster、Light境界球をgroupsharedでBatch処理）。
  出力は Cluster毎の `uint2(offset, count)` と全体のLight Index List。Cluster内のLight順は常に昇順（CPU参照実装と同じ）。
- **Light分類**（`ShadowMapPass` が `ClusteredLightGrid::IsClusterEligible` で判定）:
  - **影なし・Ambient 0のPoint / Spot** だけを `StructuredBuffer<CLUSTER_LIGHT>`（`CLUSTER_LIGHT_MAX_COUNT` = 1024）へ送り、`CbPerFrame` には入れない。
  - Directional / CSM、**影付き**Point / Spot、**Ambientが非0**のPoint / Spotは従来どおり `CbPerFrame.Lights`（`LIGHT_MAX_COUNT` = 64 Entry）の全Pixelループ。
    旧ループは範囲外でもN·L > 0ならAmbientを加算するため、Ambient付きはCullingしない。影付きはShadow Atlasで数が限られ、
    範囲外Pixelでは距離判定だけで抜けるため従来経路のままにした（Cluster側でShadowを評価する版はDebugで遅かった）。
  - Packed Light形式・Shadow Atlas Tile割当・Point face layoutの契約は変更していない。Cluster LightはCbPerFrameへ入らないので
    Shader側の読み飛ばし規則も不要。
- **Slot**: b4 = `CbClusteredLighting`、t20 / t21 / t22 = Light / Grid / Index（`commonDefine.h` の `LightingInputSlot_*` で予約）。
  契約の詳細は `Source/Shader/clusteredLightingDefine.h`。
- **Mode**（`EngineConfig.yaml` の `Systems.RenderSystem.ClusteredLighting.Mode`、Lighting診断Windowからも変更可）:
  `GPU`（既定）/ `CPU`（同じGridをCPUで構築してUpload、デバッグ用）/ `BruteForce`（Cullingなしで全Clustered Lightをループ）/
  `Off`（旧経路。全LightをCbPerFrameへ詰める）。
  Clustered Lightが8個以下ならGPU/CPU指定でもBruteForce、0個ならOffで動く（Grid参照とDispatchの固定費の方が高いため）。
  非Perspective投影もBruteForceになる。
- **上限**: 1 Viewあたり1024 Clustered Light（超過分は破棄して `droppedLights` に計上）、1 Clusterあたり128 Light（超過は `overflowClusters` /
  `droppedIndices`）、Index List全体で 3456 x 32 = 110592。
- **Debug**: Lighting診断Window「Clustered Lighting」でHeatmap（Cluster毎のLight数。青=少、赤=`HeatmapMaxLights`、マゼンタ=Overflow。GBuffer Pixelのみ）、
  Counter（最大Light数 / Overflow / Index数、GPU値は数Frame遅れで非同期回収）、GPU結果とCPU参照実装の照合（60 Frame毎、Stallする）。
- **検証用起動引数**（EngineConfigへは書き戻さない）: `--clustered-lighting <Off|GPU|CPU|BruteForce>` `--clustered-heatmap`
  `--clustered-validate` `--clustered-log-stats`（stderrへ120 Frame毎にCounterを出力）。
- **Render Feature**: `Source/GameApplication/Engine/Scene/System/Render/Features/ClusteredLighting/`（`ClusteredLightingFeature`、
  [Rendering Roadmap](../Design/Rendering_Roadmap.md) §4）。
  - `BeforeLighting`: `ClusteredLighting.Upload`（Light / 定数 / CPU Grid）→ `ClusteredLighting.Cull`（Compute）。
    Light / Grid / Index / StatsはFrame GraphのTransient Buffer。`view.AddLightingInput` でt20-t22をLighting / Forwardへ渡す。
    b4はUploadでBindし、Clusterを使わないFrameでは `ShadowMapPass` が外す。
  - `AfterLighting`: `ClusteredLighting.Heatmap`（Heatmap表示時のみ）。
  - Light収集は `ShadowMapPass` のまま。FeatureはGraph構築時（Shadow実行前）に `RenderSystem::GetClusteredLightViewFrame(view).requested`
    を立て、ShadowMapPassはそれを消費したFrameだけLightをClusterへ振り分ける。`--legacy-frame` / Feature無効 / Mode Off では
    FeatureがGraphに入らないので、全Lightが従来どおりCbPerFrameへ入る（Capture一致を確認済み）。
- **Stress Scene**: Project Template `Templates/ClusteredLightsStress/`（pointlightsceneの部屋 + 影なし・Ambient 0の
  Point Light 512個。Sceneは `Tools/TemplateScenes` が書き出す。
  `Invoke-EngineCheck.ps1 -Project <コピー>` はSceneが無ければ自動生成する）。使い方はTemplateのREADME。
- **自動Test**: `Tests/ClusteredLightGridSmokeTest.cpp`（分類規則、Near/Far復元、Froxel参照とAABBの一致、Spot境界球、
  Shading減衰に対するCullingの保守性、Overflow計上）。

計測（2026-11-26、Debug x64、RTX 4070、Frame Graph経路、verifier `--perf-report` + `--player-view-realtime 1280x720`、
Player Lighting GPU p50、各2回）。「Off」は `--clustered-lighting Off`（Featureが入らず従来のCbPerFrameループ＝変更前と同じ挙動）:

| Scene | Off（従来） | BruteForce | Clustered (GPU) |
|---|---|---|---|
| 旧Stress Scene（現Template相当 + キャラクター） | 7.77 / 8.93 ms（CbPerFrame上限で約54灯しか描かれない） | 8.86 / 10.00 ms（512灯） | **1.02 / 1.50 ms（512灯すべて）** |
| pointlightscene（CSM + 影付きPoint 1灯、Cluster対象0灯） | 10.03 / 10.42 ms | – | 10.05 / 10.02 ms（自動でOff経路） |

Template経由（`-Project` に `Templates/ClusteredLightsStress` のコピー、Scene自動生成）: Player Lighting p50 Off 6.97 ms → GPU 1.05 ms、
GPU / BruteForce Capture一致、GPU Grid検証の不一致0（最大108 Light / Cluster）。上表のStress行は旧Stress Scene（キャラクター入り）での値。

Player View Capture（1260x626、Frame 300）: pointlightscene / scene.scene は変更前とPixel単位で一致（最大差0）。
`--legacy-frame` のpointlightscene / Stress Sceneも変更前と一致。Stress SceneのGPUとBruteForceも一致し、GPU Gridは
CPU参照実装と全3456 Clusterで一致（不一致0、最大107 Light / Cluster、Overflowなし）。

## LOD (ISSUE-064)

`LODGroupComponent`（親Entity）が Level 毎の Renderer Entity（子）と画面相対高さの閾値（降順）を持つ。

- **選択は View 毎の可視判定で、Packet のデータではない**。Level が切り替わっても RenderPacket は変わらない
  （ISSUE-052 の増分更新はそのまま、全再構築なし）。`RenderPacketCullingView` が `LodViewParams lod` と `lodDither` を持ち、
  `RenderPacketViewCulling::ShouldRender` が Frustum の後に LOD を見る。
- **画面相対高さ** = Size × P11 / (2 × 距離)（正射影は Size × P11 / 2）。Size は `Size × 最大World Scale`、0 なら子の
  `CullingComponent` World Bounds の最大辺（中心も Bounds 中心）。最後に Global Bias（`--lod-bias`、大きいほど高詳細）を掛ける。
- **Cross-fade**: 閾値 × `FadeWidth` の帯では隣の 2 Level を両方描き、`CbPerObject.LodFade`（旧 `_ObjPad`）の
  コードで GBufferPS が 4x4 Bayer ディザの相補パターンを `clip` する（0x100 = 前の Level、0x200 = 次の Level）。
  Shadow / Velocity / StaticBatch は Dominant Level だけ描く（Shadow はメイン View の LOD を使う）。
- **LodRuntime**（`System/Render/Lod/`）: `Synchronize(SceneManager&)` が Frame 毎に LODGroup を走査し、
  `MemberKey(sceneContextID, entity)` → (Group, Level) の表と内容 Hash の Revision を作る。問い合わせは header-only
  （Smoke Test が .cpp なしでリンクできる）。
- **StaticBatch**: CPU 経路は CullingView 経由で同じ判定。GPU 経路は `InstanceCullData` を 64 Byte にして
  （lodCenter / lodSize / min・max 高さ / mask | count<<8）、`StaticBatchCullCS.hlsl` の `IsLodVisible` を `inFrustum` に畳む。
  `CullConstants` は 240 Byte（`lodCamera[4]` = 位置 + 投影 Scale、`lodParams[4]` = bias / ortho / forced / valid、`meshLod[4]`）。
  `LodRuntime::Revision()` が変われば Bounds を再 Upload する。
- **Editor**: Inspector の Level 一覧・`_LOD<n>` 子からの自動設定・Preview Level スライダ。選択中 Group は View に Bounds と
  現在 Level を色付きで描く。Lighting 診断 Window「Baked Lighting / LOD」に Global On/Off・Bias・Forced Level と Counter。
- **起動引数**: `--lod on|off|force=N`、`--lod-bias X`。Counter（`--perf-report`）: `render.gbuffer.regularDraws`、
  `render.lod.groups` / `fadingDraws` / `culledDraws`、`render.staticBatch.gbufferInstances`。
- **三角形の自動削減**（`Lod/MeshLod.h`、`Lod/MeshSimplifier.h`、`Resources/Data/modelLods.cpp`）: モデルを読む時に、200 三角形以上の
  Mesh へ約 50 % / 20 % / 8 % の 3 段を作り、Index Buffer の後ろに続けて置く（頂点は共有）。結果は `Library/ImportCache/MeshLods/` に残る。
  描く時に、元の形とのずれが画面の 0.5 画素（高さ 1080 の時）に収まる最も軽い段を選ぶ。LODGroup が無くても効き、あれば選ばれた Level の中で効く。
  骨で動くモデル・影・World Light・StaticBatch（CPU / GPU）すべてで使う。設定は要らない。
  `--mesh-lod off|<画素>` で切る・変える。`--lod off` でも切れる。
- **塊に分けた Mesh**（`Lod/MeshClusters.h`、`StaticBatch/StaticBatchClusters.{h,cpp}`、`StaticBatchClusterCullCS.hlsl`、`StaticBatchClusterVS.hlsl`）:
  8192 三角形以上の動かない Mesh は、128 三角形の塊の階層も作る。段ごとに 16 個の塊を組にし、組の縁を固定したまま半分に減らして切り直すので、
  隣の塊と細かさが違っても穴は開かない。GPU が塊ごとに「自分のずれは許せるが、1 段粗い塊のずれは許せない」物だけを選び、画面外と
  物の陰（前の Frame の HZB → 今の HZB の 2 段）を除いて `DrawInstancedIndirect` で描く。Pixel Shader はそのまま使う。
  - ずれには法線の外れも数える（`kBend`）。形が平らでも、うろこのような陰影の模様がある所は細かく残る。
  - 影も同じ塊を使い、平行光では影の地図の画素の半分より細かい形を省く。
  - 使えるのは GPU 経路の StaticBatch（`StaticEntityComponent` + `CullingComponent`）。骨で動く物、動く物、跳ね返り光は 3 段（25 % / 5 % / 0.5 %）を使う。
  - 塊は `Library/ImportCache/MeshLods/` に残る。書き出したゲームでは、最初に読む時に作る（87 万三角形で約 1 秒）。
  - `--mesh-clusters off` か、StaticBatch Telemetry の「Fine meshes as clusters」で切る。`--static-batch-stats` が描いた塊と三角形の数を出す。
  - 計測（Release、RTX 3050 Laptop、1920x1080、87 万三角形 × 400 体、p50）: GPU の 1 コマは、減らさない 344 ms、段だけ 54 ms、塊 21.5 ms（GBuffer 121 → 18 → 5.7 ms、影 217 → 29 → 7.9 ms）。
- **Portable Player**（`Source/Player/PlayerScene.cpp`）は LOD 選択を持たず Level 0 だけ描く。

## Decals

- `DecalComponent`: Entity の Transform が箱（Scale = 大きさ）。箱の中の不透明な面へ、局所の -Y の向きに画像を投影する。
  `DecalFeature`（`AfterGBuffer`、b8 `CbDecal`）が深度から位置を求め、GBuffer の色・法線・材質へ混ぜる。ライト・影・AO は後の Pass が普段通り計算する。
- `SurfaceStrength`: 下の面の粗さ・金属・凹凸を置き換える強さ（1 = 水たまりや塗装、0 = ひびや汚れ）。`Order` が大きいほど上。
- 付かない物: 半透明、水面、空。箱の中の動く物には付くので、箱は薄くする。Portable Player は描かない。
- 同梱の画像は `Asset/Texture/Decal`（`Tools/SurfaceTextures/generate_surfaces.cpp --decals` で生成）。

## Grass

- `GrassComponent`: 地面の Entity（ModelRenderer か Terrain）に付けると、その面に草が生える。上に他のモデルがある所には生えないので、道や建物の塗り分けは要らない（Dynamic な Collider、キャラクター、再生中に動いた物は数えない。地面から `Clearance` より高い所にある枝や橋の下には生える）。
- `GrassFeature`（`AfterGBuffer`、b8 `CbGrass`、デカールと TAA の速度より先）が GBuffer へ描き足す。影・AO・ライトは後の Pass が普段通り計算する。草自身は影を落とさない。
- 8 m 四方の区画ごとに `GrassScatter.h` が生える場所を CPU で 1 度だけ決める。地面か上の物が変わった区画だけを作り直す（編集中は 20 Frame、再生中は 120 Frame ごとに調べる）。
- 遠いほど本数を減らして 1 本を太くし、消える手前で地面の画像の平均の色へ移す。画質 Low / Medium では距離と本数を減らす。
- 目安: 1280x720 の芝生の真ん中（既定の設定）で GPU 0.6 ms。Portable Player は描かない。

## Baked light / reflection probes (ISSUE-064)

- **Light Probe**: `LightProbeGroupComponent`（Entity 位置中心の AABB、Dims 2..16 / 軸、Probe は各 Cell の中心）。
  Bake は Probe 毎に 16px の Cube を描き L2 SH（9 係数 RGB）へ射影し `.lprobe`（"GELP"）へ書く。
  Shader（`Material/ProbeLighting.hlsli`）は Pixel 位置の 8 Probe を Trilinear 補間し、法線方向の放射照度で
  `ComputeLightingFromMaterialInput` の Ambient を置き換える（箱の外 BlendDistance で従来の Ambient へ戻る、Group の重なりは重み平均）。
  - **Grid を選んだ理由**（四面体分割ではなく）: Pixel Shader で位置から直接 index が出る（探索・隣接表なし）、
    Bake と配置が単純、Group を並べれば広い World に伸ばせる。欠点は壁越しの漏れ（Grid は可視性を知らない）と、
    疎な場所でも一様に Probe を置くメモリ。四面体（Unity 方式）は漏れが少ないが CPU 側で物体毎に四面体を探す必要があり、
    Deferred の Pixel 単位評価に合わない。漏れは将来 Probe 毎の可視性 / 距離（DDGI 風）で抑えられる。
- **Reflection Probe**: `ReflectionProbeComponent`（箱 Size、Box Projection、解像度 16..256）。Bake は Cube を描き、
  GGX Prefilter の mip を作って `.rprobe`（"GERP"、RGBA16F）へ書く。Runtime は全 Probe を 1 枚の `TextureCubeArray` にまとめ
  （同じ解像度が必要）、PBR Shader が `metallic > 0` の Pixel で環境マップの鏡面項を Probe の色へ寄せる（重みで平均、不足分は従来の環境マップ）。
- **契約**（`Source/Shader/probeLightingDefine.h`）: b5 `CbProbeLighting`、t23 `ProbeSH`（StructuredBuffer<float4>、Probe 毎 9 個）、
  t24 `ReflectionProbeCubes`、s4。Probe 0 個なら Count 0 で Shader は何もしない（既存 Scene の出力は不変）。
- **Bake**（`System/Render/Bake/LightingBaker`）: `PlayerPass::RenderCapture` で GBuffer → Shadow → Lighting → Forward を
  90° の仮 Camera で 6 回描く。Reflection を先に Bake し、Bake 中は Probe 適用を止める。出力は
  `Asset/Baked/<Scene>/<Name>_<Index>.(l|r)probe`（BakedData が既にパスならそのファイルへ上書き）、AssetDatabase を Refresh して
  `.meta`（Importer `BakedLighting`）と GUID を作る。Scene 保存時に BakedData は GUID 参照になる。
  起動引数 `--bake-lighting`（5 Frame 後に全 Bake）、`--probes off`。Editor は各 Inspector と Lighting 診断 Window の Bake ボタン。
- **Frame Graph**: `ProbeLightingFeature`（BeforeLighting で b5 / s4 を Bind し t23 / t24 を `AddLightingInput`、AfterForward で外す）。
  `--legacy-frame` では Probe は適用されない。
- **既知の制約**: 壁越しの漏れ、Geometry の中の Probe は黒く Bake される、Reflection Probe は PBR Shader だけ、
  Reflection Probe の解像度は全 Probe で同じ、Bake 後に Scene の dirty 表示が立たない、Portable / Web Player は Probe を読まない
  （`.lprobe` / `.rprobe` は Asset Pack には入る）。
- **拡張点**: ISSUE-071（Lightmap）は `LightingBaker::CaptureCube`（任意位置の HDR Cube）を Final Gather / Sky Occlusion に、
  `WriteBakedAsset`（パス決定 → 書き込み → Refresh → GUID）と `LightingBakeRequest`（Scope に Lightmap を追加）を共有できる。
  ISSUE-076（Terrain LOD）は `LodSelection.h` の純粋関数（画面高さ・Fade 帯の判定・Fade コード）と
  `RenderPacketCullingView::lod` をそのまま使い、Terrain Patch を LOD Member として登録すれば StaticBatch GPU 経路の
  `IsLodVisible` も流用できる。
- **Test**: `Tests/LodProbeBakeSmokeTest.cpp`（LOD 選択・ディザ・Runtime、SH 射影、half 変換、ファイル往復）、
  Template `Templates/LodProbes/`（lod / lod-off / lod-force2 / lod-static-gpu / lod-static-cpu / probes / probes-off / probes-bake）。

計測（2026-12-08、Debug x64、`Templates/LodProbes` の lod / lod-off / lod-static-gpu、`--perf-report` 300 Frame、1280x720、p50）:

| Case | IA Primitive / Frame | GBuffer 通常 Draw | Player GBuffer GPU | Player Shadow GPU | GPU Frame | CPU Frame |
|---|---|---|---|---|---|---|
| lod-off（全 Group が LOD0） | 2,269,754 | 130 | 0.211 ms | 0.081 ms | 21.98 ms | 25.43 ms |
| lod（LOD on、Fade 中 16 Draw） | **88,824（-96%）** | 118 | 0.192 ms | 0.012 ms | 22.78 ms | 26.61 ms |
| lod-static-gpu（StaticBatch GPU Culling） | 81,152 | 2 | 2.10 ms | 5.43 ms | 36.34 ms | 43.50 ms |

この Scene では Frame 時間は Debug の固定費（Lighting 約 4 ms と CPU 側）が大半で、三角形の削減は Frame 時間の差として現れない
（GPU / CPU Frame の差はノイズの範囲）。Static 版は StaticBatch 構築と Shadow の Instance 描画の固定費が別にかかる。


## Scene Look と空

カメラの `Look` (`Scene/Component/cameraLook.h`) が HDR、AO、接触影、間接光を決める。露出・Bloom・トーンマップなどはポストエフェクトのノードが持つ (後述)。
描画は `Features/SceneLook`、CPU と GPU の契約は `Shader/sceneLookDefine.h`。

- AO と接触影 → 場面全体の間接光 → ライティング → 画面内の間接光 → 空と霧 → ポストエフェクトのグラフ (既定は 露出 → Bloom → 色 → 周辺減光 → トーンマップ → AA)。
- `Enabled: false` で、導入前と同じ描き方 (トーンマップなし) に戻る。

**接触影** (`ContactShadow` 濃さ、`ContactLength` 長さ m) は、深度を太陽の方へ短くたどり、影の画像では粗くて出ない物の根元の影を足す。
AO と同じ画像の G に入り、最初の平行光が影を落とす時だけ掛かる。

**場面全体の間接光** (`WorldGI`) は、画面に映らない面からの光も運び、壁や屋根で空の光を遮る。閉じた部屋は暗くなり、窓の近くだけが明るい。

- 場面をカメラの周りの升目 (0.5 m 刻みで 48 m 角、2 m 刻みで 192 m 角) に塗り、1 m / 4 m おきの点から光線を飛ばす。契約は `Shader/worldLightDefine.h`、処理は `Features/WorldLight`。
- 点が持つのは、跳ね返った光と「空の見える割合」。開けた場所では空の光がそのまま残る。PBR と MToon の材質に掛かる (半透明も)。
- 仕事は Frame に分ける。灯りや扉の変化は 1 秒ほどで行き渡る。何度も跳ねた光まで計算する。
- 升目より薄い所や細かい所は出ない。その分は `GIIntensity` (画面内) と AO が補う。`WorldGI` が動く間、画面内の分は 4 割にして二重に足さない。
- 骨で動くモデル、草、材質グラフで決まる色は、光を跳ね返す側には入らない (受ける側には入る)。
- `VoxelWorldComponent` のある Scene では使わない (ブロックの世界は空の光を自分で計算する)。画質 High 以上で動く。
- 室内は屋外よりずっと暗いので、両方を行き来するゲームではポストエフェクトの Auto Exposure ノードを足す。

**間接光** (`GIIntensity`、`GIRadius` m) は、照らし終えた画面を光源とみなし、日の当たった面の色を周りの面へ移す。

- 半解像度で集め、4×4 の平均を 2 回掛け、面の色を掛けて足す。前のフレームは使わないので、尾を引かず、同じ場面なら同じ絵になる。
- 計算するのは 1 回の跳ね返り。`GIIntensity` は 1 がその分で、既定の 1.5 は残りの跳ね返りも補う。
- 画面に写っていない面からの光は来ない。そこは上の `WorldGI` か、焼いた Light Probe が受け持つ。
- 掛かるのは不透明の PBR だけ (Toon、Unlit、半透明、金属には掛からない)。
- 画質 Low と Medium では計算しない。1280×720 の RTX 3050 Laptop で約 1.4 ms、接触影は約 0.2 ms。
- 見本は `Templates/PostEffects` の `IndirectLight.scene`。

`EnvironmentMapComponent` の `Sky: Procedural` は、最初の平行光の向きから空・雲・環境光・反射を計算する。
`Fog` は距離と高さの霧で、`FogUseSkyColor: false` なら `FogColor` を使う。

### 表面マップ

`TextureComponent` の **Surface Maps** で、法線・高さ・粗さ・金属・AO・ORM (R = AO、G = Roughness、B = Metallic)・発光を 1 枚ずつ選べる。
欄が空なら、色の画像 `X.png` の隣の `X_normal.png` / `X_orm.png` / `X_emissive.png` を自動で使う。粗さ・金属は「材質の値 × 画像」。

- 発光: 欄で選んだ画像は、材質が光っていなくても画像の色で光る (`EmissiveStrength`)。隣の `X_emissive.png` は材質の発光に掛かるだけなので、材質の発光が 0 なら光らない。
- `NormalStrength` は凹凸の強さ、`UV_Offset` は画像のずらし。

**Layers** は重ね貼り (マルチテクスチャ)。最大 3 枚を下から順に重ねる。

| 値 | 意味 |
|---|---|
| `Blend` | `Mix` 覆う / `Multiply` 汚れ / `Add` 光る模様 / `Overlay` 細かい模様 (灰色なら変わらない) |
| `Mask` | `Whole` 全体 / `MaskTexture` (`LayerMask` の R・G・B が 1・2・3 枚目の濃さ) / `UpFacing` 上を向いた面だけ (雪・砂・苔) |
| `Breakup` | 境目を、重ねる画像の明るい所から先に出して崩す |
| `Tiling` / `Offset` | モデルの元の UV に対する繰り返しとずらし (下地の `UV_Slice` の影響を受けない) |

重ねる画像の隣の `_normal` と `_orm` も効く。Model / Terrain / Wave が対象で、StaticBatch でも同じ絵になる (値が違う物は別の Group になる)。
使わない物の描画は今までと同じ (`MATERIAL_FLAG_USE_SURFACE_LAYERS` が無ければ読まない)。見本は `Templates/MaterialGallery` の `SurfaceMaps.scene`。
データは `Component/textureSurface.h`、結び付けは `RenderSystem/SurfaceMapBinding.h`、Shader は `Material/SurfaceMaps.hlsli` (b10、t9 - t18)。

### 材質グラフ

`MaterialComponent` の **Material Graph** に `.matgraph` を入れると、材質とマップで決まった表面をノードで作り変える (Window → Material Graph、またはファイルをクリック)。
つないでいない出力は元の値のまま。`Material Values` ノードで元の値を受け取れる。

- ノードは 70 種類ほど: 値・画素の情報・画像 (法線、3 方向からの貼り付けも)・UV・計算・色・模様・表面 (縁、上向き、溶ける) と、HLSL を直接書く `HLSL Code`。
- **名前を付けた値と画像は、材質ごとに変えられる** (`GraphValues` / `GraphImages`)。グラフと Shader は共有したままで、作り直しは起きない。
- **描くのは、グラフからまとめて作った 1 本の Shader**。つながっていないノードは入らない。描画の種類 (GBuffer / StaticBatch / 影 / 半透明) ごとに同じグラフを差し込む。
  最初の 1 回はその場で作り、編集中の作り直しは裏で行う。間違ったつなぎ方や HLSL のエラーの間は前の絵のまま、理由を画面とログに出す。
- `Opacity` をつないだグラフは影の形も変わる。穴を開けるのは不透明のまま、透けさせる時は材質の `BaseColor` の A を 1 未満にする。
- 静的な物は GPU 駆動の StaticBatch でまとめて描ける (`Opacity` を使うグラフと CPU の経路は 1 つずつ)。
- **後ろの画面を読むには `Scene Color`** (ガラス、陽炎、レンズ)。`Offset` でずらし、`Blur` でぼかす (どちらも画面の高さに対する割合)。`Emissive` につなぎ、`BaseColor` は黒にする。
  これを使う材質は、不透明でも他を描き終えた後 (Forward) に描く。画面の写しは、使う物がある時だけ、見る向きごとに 1 回作る。使う物どうしは互いの後ろに写らず、手前の物の色が縁に混じることがある。
- 上限は値 128 個、画像 12 枚。対象は Model / Mesh など `GBufferPS` か Forward で描く物。頂点は動かせない。
- 保存先は `Library/MaterialGraph`。`Export Game` は使う `.matgraph` の分を先に作って入れる。

見本は `Templates/MaterialGallery` の `MaterialGraphs.scene` と `Asset/MaterialGraph`。ノードの表は `Scene/MaterialGraph/MaterialNodeTypes.h`
(1 行足すと増える)、変換は `MaterialGraph.h`、実行時は `System/Render/MaterialGraph`、差し込み口は `Source/Shader/MaterialGraph` (b11、t32 - t44)。

## Post effect

最後の画作りは、すべてカメラの Post-Process Graph のノードで決まる。グラフの外で掛かる効果はない (AO、接触影、間接光は照明の一部)。

- **1 ノード = 1 Shader**。内蔵ノードは `Source/Shader/PostGraph/Nodes/<名前>.hlsli`、周りの画素を読むものは `PostFilterPS.hlsl` など。
- **実際に描くのは、グラフからまとめて作った Shader**。`PostGraphCompiler.h` が、つながっていないノードと何も変えないノードを捨て、
  自分の画素だけを使うノードを 1 回の描画にまとめる。`PostGraphShaderSource.h` がその並び専用の HLSL を書き、`PostGraphShaderLibrary` が裏でコンパイルする。
- **調整値では作り直さない**。値は定数バッファに入る。作り直すのは、並び・有効無効・方式 (トーンマップや Blend の種類) が変わった時だけ。
- できるまでは `PostStackPS.hlsl` (どんな並びでも動く) と自作ノードの単独描画で同じ絵を出す。
- 保存先は `Library/PostGraph`。`Export Game` は全 Scene / Prefab のカメラの分を先に作って入れる。Script が実行中に並びを変えた分は、遊ぶ人の PC で裏で作る。
- Inspector の **View Shader** で作った HLSL を見られる。**Draw Separately** は 1 ノードずつ描く確認用 (保存しない)。

GBuffer ノードは Albedo / Normal / Position / Material / Emissive / Param / Depth を別々の出力として持ち、どのノードの入力にもつなげる。
Custom Shader ノードの入力 n 番は `tn` に入り、GBuffer は写しを作らず元のテクスチャが渡る。

### 自作ノード

`Source/Shader/PostEffect/` に 1 ファイル作り、Pixel Shader として `GameEngine.vcxproj` に加える (見本は `HeightFog.hlsl`)。

```hlsl
#include "../PostGraph/PostNode.hlsli"

NODE_VARIABLES                     // ノードの欄になる。= の値が既定値。Color で終わる名前は色の欄
{
    float3 EdgeColor = float3(1, 0, 0);
    float  Amount = 0.5f;
};

float3 PixelNode(float3 Scene, float3 Normal, float2 uv)
{
    return lerp(Scene, EdgeColor, Amount * (1.0f - Normal.z));
}
PIXEL_NODE_2(Scene, Normal)        // 入力ピンの名前。上から t0, t1 ...
```

- この形 (`PixelNode` + `PIXEL_NODE_n`、入力は 4 つまで) なら前後のノードと 1 回の描画にまとまる。
- 周りの画素を読むなら `Texture2D ... : register(t0)` と `main` を自分で書く。その場合は 1 回の描画のまま。変数は同じく `register(b10)` の cbuffer。
- 共通の `Parameter` を使う、`Resolution` を 1 未満にする、Mip を作る、のどれかに当たるノードもまとめない。
- 1 回にまとめる自作ノードは 4 つまで。超えた分は次の描画に分かれる。

## Runtime text / 2D

Runtime UI / textはゲーム向け表示とEditor ImGuiを分離する。

MiniGameCollectionではPlayer-facing UIをDirect2D経路で合成する。

ElemenTactics向けに `RuntimeTextComponent` / `RuntimeTextSystem` も存在する。

## Validation

自動CIは「すべてのRenderer内部クラス」ではなく、壊れた時に発見が難しい小さい契約を優先する。

GPU実機・WARP・StaticBatch詳細・RenderGraph詳細は必要時の手動/診断テストとして保持する。

## ライティング Shader の重さに注意すること

`Source/Shader/AutoGen/*RenderingPS_*.cso` は材質の Shader から Engine が起動時に作る。PBR は約 2,100 命令、
1 本のコンパイルは数秒が目安。命令数やコンパイル時間が急に増えたら、次の 2 つを疑う。

- **`Lights[]` は `Lights[LightSlot(i)]` で読む** (`common.hlsl`)。ループ変数でそのまま読むと、fxc が 64 個すべてを読んで
  マスクで選ぶコードを出し、1 か所で 1,000 命令を超える。
- **`continue` / `break` を含むループに `[unroll]` を付けない**。経路ごとに後ろの処理が複製される。

2026-12-23 にこの 2 つを直し、PBR は 32,370 命令から 2,142 命令になった。LanternGarden (Release, 1280x720,
RTX 3050 Laptop) の 1 フレームは 25.5 ms から 6.6 ms、ライティングは 23.7 ms から 1.1 ms。出力画像は変わらない。

コンパイルは裏で並列に行う ([Asset_Hot_Reload.md](Asset_Hot_Reload.md) の「Shader の裏コンパイル」)。
