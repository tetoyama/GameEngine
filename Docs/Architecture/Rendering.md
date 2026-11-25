# Rendering

Status: **Canonical current architecture — 2026-11-26**

## Frame path

現在の主要描画フローは概ね次の順。

```
GBuffer (+Velocity MRT)
  -> Shadow (CSM / point / spot atlas)
  -> Deferred Lighting
  -> Forward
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
- **Stress Scene**: `Asset/Scene/clustered_lights_stress.scene`（pointlightscene + 影なしPoint Light 512個。Cluster対象は512灯、
  元の影付きPoint 1灯はCbPerFrame）。
  `Tools/RenderTest/New-ClusteredLightStressScene.ps1` で再生成できる。
- **自動Test**: `Tests/ClusteredLightGridSmokeTest.cpp`（分類規則、Near/Far復元、Froxel参照とAABBの一致、Spot境界球、
  Shading減衰に対するCullingの保守性、Overflow計上）。

計測（2026-11-26、Debug x64、RTX 4070、Frame Graph経路、verifier `--perf-report` + `--player-view-realtime 1280x720`、
Player Lighting GPU p50、各2回）。「Off」は `--clustered-lighting Off`（Featureが入らず従来のCbPerFrameループ＝変更前と同じ挙動）:

| Scene | Off（従来） | BruteForce | Clustered (GPU) |
|---|---|---|---|
| clustered_lights_stress | 7.77 / 8.93 ms（CbPerFrame上限で約54灯しか描かれない） | 8.86 / 10.00 ms（512灯） | **1.02 / 1.50 ms（512灯すべて）** |
| pointlightscene（CSM + 影付きPoint 1灯、Cluster対象0灯） | 10.03 / 10.42 ms | – | 10.05 / 10.02 ms（自動でOff経路） |

Player View Capture（1260x626、Frame 300）: pointlightscene / scene.scene は変更前とPixel単位で一致（最大差0）。
`--legacy-frame` のpointlightscene / Stress Sceneも変更前と一致。Stress SceneのGPUとBruteForceも一致し、GPU Gridは
CPU参照実装と全3456 Clusterで一致（不一致0、最大107 Light / Cluster、Overflowなし）。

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
