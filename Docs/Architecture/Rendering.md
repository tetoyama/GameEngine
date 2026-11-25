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
- **Light分類**（`ShadowMapPass` が `ClusteredLightGrid::IsClusterEligible` で判定、Shaderも同規則）:
  - Directional / CSM、および **Ambientが非0のPoint / Spot** は従来どおり `CbPerFrame.Lights`（`LIGHT_MAX_COUNT` = 64 Entry）の全Pixelループ。
    旧ループは範囲外でもN·L > 0ならAmbientを加算するため、この挙動を保つためにCullingしない。
  - それ以外のPoint / Spotは `StructuredBuffer<CLUSTER_LIGHT>`（`CLUSTER_LIGHT_MAX_COUNT` = 1024）へ送る。
  - 影付きPoint / SpotはShadow Entry（6面 / 1面）を従来どおり `CbPerFrame` に残し、照明計算だけClusterで行う（`CLUSTER_LIGHT.ShadowEntry`）。
    Packed Light形式・Shadow Atlas Tile割当・Point face layoutの契約は変更していない。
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
- **挿入点**: 現状は `LightingPass::Execute` 内の1箇所（`[ClusteredLighting]` コメント）。Render Feature契約
  （[Rendering Roadmap](../Design/Rendering_Roadmap.md) §4）のFrame Graph実装が入ったら `BeforeLighting` StageのFeatureへ移す。
- **Stress Scene**: `Asset/Scene/clustered_lights_stress.scene`（pointlightscene + 影なしPoint Light 512個）。
  `Tools/RenderTest/New-ClusteredLightStressScene.ps1` で再生成できる。
- **自動Test**: `Tests/ClusteredLightGridSmokeTest.cpp`（分類規則、Near/Far復元、Froxel参照とAABBの一致、Spot境界球、
  Shading減衰に対するCullingの保守性、Overflow計上）。

計測（2026-11-26、Debug x64、RTX 4070、verifier `--perf-report`、Editor Lighting GPU p50）:

| Scene | 変更前 | Clustered (GPU) |
|---|---|---|
| clustered_lights_stress（513 local lights） | 5.06 ms（CbPerFrame上限で約54灯しか描かれない） | 2.07–2.12 ms（513灯すべて）。BruteForce 3.39 ms |
| pointlightscene（CSM + 影付きPoint 1灯） | 0.50–0.55 ms | 0.52–0.65 ms（BruteForce経路） |

pointlightscene / scene.scene のPlayer View Captureは変更前とPixel単位で一致（最大差0）。Stress SceneのGPUとBruteForceも一致。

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
