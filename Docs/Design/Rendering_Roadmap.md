# Rendering Roadmap — UE級レンダリングへのギャップ分析とPass登録契約

作成日: 2026-11-26
状態: **Active design proposal**（§4 Pass登録契約はFrame Graph移行と同時に実装する）
所有: rendering lead（frame orchestration / `RHIRenderGraph` / `mainRenderer` / RenderSystemのPass実行）

## 0. 方針

- Graphics APIは当面 **Direct3D 11** を維持する。D3D12は「D3D11では実現できない機能」が優先度上位に来た時点で検討する。
- D3D11固有コードは `Source/GameApplication/Service/Graphics/RHI/`（`RHIRenderGraph.h`、`RHIResourcePool.h`、`D3D11/`）の内側へ寄せる。Feature側のPass本体がD3D11 APIを呼ぶことは許すが、**資源の生成・寿命・Hazard解除・計測はFrame Graphが持つ**。
- 新機能は「Frame Codeを複数箇所編集する」のではなく、**1つのFeatureクラスを登録する**ことで追加する（§4）。

現在のFrame（View単位、Player / Editorで同一構成）:

```
GBuffer → Shadow(CSM / point / spot atlas) → Deferred Lighting(PBR / Toon, IBL)
  → Forward(透明・Sprite等) → Camera PostEffect Node Chain(SSAO, SSR, Bloom, DOF, Fog…)
  → OverlayUI → [Player] Runtime 2D合成 / [Editor] PhysX Debug → ImGui
```

既存資産: RenderWorld / RenderPacket抽出、View Culling、StaticBatch Instancing、`GpuPassTimingProfiler`（D3D11 Timestamp、非同期回収）、低水準 `RHI::RenderGraph`（依存解析・Pass Culling・Lifetime・Barrier・Queue同期）。

## 1. ギャップ分析

凡例: **D3D11** = D3D11で実現可能 / **D3D11△** = 実現可能だが制約あり / **D3D12** = D3D12（または同等API）が必要。

### 1.1 Frame基盤

| 項目 | 現状 | UE相当 | 可否 | 備考 |
|---|---|---|---|---|
| Frame Graph | 固定順の手書き呼出。`RHI::RenderGraph`は未接続 | RDG | **D3D11** | Phase 1で接続。Pass宣言→Compile→Hazard解除→実行 |
| Transient資源 | Pass所有の固定RT。Player/Editorで重複（16384² D32 Shadow Atlas = 1 GiB ×2） | RDG Transient Allocator + Placed Resource Aliasing | **D3D11△** | D3D11はメモリAliasing不可。**同一Descの物理Textureを寿命非重複のPass間で再利用**する方式でAliasing相当を得る。真のHeap Aliasing（異Format間）はD3D12 |
| Async Compute | なし | Async Compute Queue | **D3D12** | D3D11はImmediate Context単一Queue。`RHI::RenderGraph`はQueue同期を既に表現できるので、Pass宣言に`Compute`を書いておけばD3D12移行時に有効化できる |
| Pass Culling | なし | RDG Culling | **D3D11** | `RenderGraphPassFlags::Cullable`。出力が誰にも読まれないPassを除去 |

### 1.2 Temporal Pipeline

| 項目 | 現状 | 可否 | 備考 |
|---|---|---|---|
| Motion Vectors | なし | **D3D11** | Camera Motion（Depth再投影）は全画面1Pass。Object Motion（Skinning / 移動物）は前Frame Transformが必要 → RenderPacketに `prevWorld` を追加 |
| Projection Jitter | なし | **D3D11** | §4 `OnBeginView` でView行列を変更 |
| TAA | なし | **D3D11** | History（View単位Persistent資源）、Neighborhood Clamp、Velocity Dilation |
| Temporal Upscaling（TSR相当） | なし | **D3D11** | Render解像度とOutput解像度の分離が前提。ViewRect / ScreenPercentageを導入。FSR2はD3D11版なし（FSR1/自前TSRは可） |

### 1.3 Lighting / Shadow

| 項目 | 現状 | 可否 | 備考 |
|---|---|---|---|
| Clustered / Tiled Lighting | `LIGHT_MAX_COUNT 64` の全Light Loop | **D3D11** | CS 5.0でLight Grid構築、StructuredBuffer。Deferred / Forward共通化 |
| Area Lights（LTC） | なし | **D3D11** | LTC LUT 2枚 + Shader |
| Contact Shadows | なし | **D3D11** | Depth Screen-space Ray March 1Pass |
| Virtual Shadow Maps | なし | **D3D12** | Sparse/Tiled Resource + 大量Indirect + Page管理。D3D11.2 Tiled Resourcesは実用性・対応GPUが乏しい |
| CSM改善 | CSM + Atlas | **D3D11** | Cascade安定化（Texel Snap）、Cascade Cache（静的物の再利用）、Scrolling、PCSS、Shadow Atlas共有（Pool） |

### 1.4 Global Illumination

| 項目 | 可否 | 備考 |
|---|---|---|
| DDGI Probes（Ray Traced） | **D3D12**（DXR） | Ray TracingはD3D12必須 |
| Probe GI（Raster / SDF Trace） | **D3D11** | Probe毎のCubemap Raster or SDF Trace。DDGI相当のIrradiance/Visibility更新はCSで可 |
| SSGI | **D3D11** | HZB + Screen Trace + Temporal Denoise（TAA基盤後） |
| Lumen級 / RTGI / RT Reflections | **D3D12** | DXR、Bindless前提 |

### 1.5 その他の描画機能

| 項目 | 現状 | 可否 | 備考 |
|---|---|---|---|
| Reflections | SSR Node, IBL | **D3D11** | Reflection Capture（Box Projection）、SSR→Capture Fallback、HZB Trace |
| Volumetric Fog | Fog Node（Screen） | **D3D11** | Froxel 3D Texture + CS（UE Volumetric Fog相当） |
| Volumetric Clouds | なし | **D3D11** | Ray March + Temporal Reprojection（TAA後） |
| Decals | Deferred Decal（`DecalFeature`、`DecalComponent`） | **D3D11** | GBuffer後、Depth再構成でGBuffer RTへBlend。動く物を除く指定と、半透明への投影は未対応 |
| Material Graph | 実装済み（`.matgraph`、`Rendering.md` の「材質グラフ」） | **D3D11** | 残り: 頂点の移動（World Position Offset）、球での見本表示、関数の共有 |

### 1.6 GPU-Driven

| 項目 | 可否 | 備考 |
|---|---|---|
| HZB Occlusion Culling | **D3D11** | 前Frame Depth→HZB、CSでInstance可視判定 |
| Indirect Draw | **D3D11△** | `DrawIndexedInstancedIndirect` は1 Call 1 Draw。StaticBatch Group単位なら有効。Multi-Draw Indirect / ExecuteIndirectは **D3D12** |
| Meshlets / Mesh Shader | **D3D12** | Mesh ShaderはD3D12 Ultimate。D3D11ではCS Cluster Culling + Index Compaction で近似可（**D3D11△**） |
| Nanite級 | **D3D12** | Visibility Buffer + Bindless + 64bit Atomics |
| LOD / Impostors | **D3D11** | LOD選択はCPU/CS、Octahedral Impostor Bake |

### 1.7 Post Process / Camera

| 項目 | 現状 | 可否 | 備考 |
|---|---|---|---|
| Auto Exposure | なし（固定） | **D3D11** | Luminance Histogram CS + 適応 |
| Physical Camera | FOV/Near/Far | **D3D11** | Aperture / Shutter / ISO → EV100。Exposure・DOF・Motion Blurが共有 |
| Bloom | Node | **D3D11** | Dual Kawase / Downsample Chain（Pool資源） |
| DOF | Node | **D3D11** | CoC from Physical Camera、Gather DOF |
| Motion Blur | なし | **D3D11** | Velocity依存（Temporal基盤後） |
| Tonemapping | Node依存 | **D3D11** | ACES / AgX、HDR出力（scRGB）はSwapChain対応次第 |

### 1.8 Anti-Aliasing / 観測性

| 項目 | 現状 | 可否 | 備考 |
|---|---|---|---|
| AA | なし（Deferredのため MSAA 不可） | **D3D11** | FXAA/SMAA（即効）→ TAA（本命）→ TSR |
| GPU Profiling | `GpuPassTimingProfiler`（固定14区間） | **D3D11** | **Graph Pass単位の動的Timing**へ拡張（Phase 1） |
| Graph Debug View | なし | **D3D11** | ImGui「Render Graph」Panel（Pass / Resource / Lifetime / Alias / Barrier / GPU ms） |
| Frame Capture / Perf Report | verifier `--capture-frame` / `--perf-report` 準備中 | **D3D11** | Graph Pass Timingをperf reportへ出力 |
| PIX / RenderDoc Marker | なし | **D3D11** | `ID3DUserDefinedAnnotation` をPass名で自動Begin/End |

## 2. Phase計画

順序は依存関係のみで表す（日付なし）。

### Phase 1 — Frame Graph基盤（rendering lead）

**状態（2026-11-26）: 1–4 実装済み**（`claude/render-graph-5cbba9`）。検証（Debug x64, `pointlightscene`）:
Player / Editor の Capture は Legacy 経路と byte 一致。perf A/B 3往復の Editor Pass p50 中央値（Legacy → Graph, ms）:
GBuffer 0.053 → 0.032、Shadow 0.435 → 0.257、Lighting 0.611 → 0.471、ImGui 0.066 → 0.035（共有GPUのノイズ幅内、退行なし）。
Peak VRAM 291.8 → 286.0 MB（Debugは `LOW_RESOLUTION` で Atlas 2048²。16384² 構成では Atlas 共有で約 1 GiB 削減）。
1. `RHI::RenderGraph` 上に **Frame Graph**（Pass宣言・Transient Pool・Hazard自動解除・Pass単位GPU Timing・Debug View）を実装。
2. 既存Player / Editor Frameを **Pass Group単位**（Shadow → GBuffer → Lighting → Forward → Post → Overlay/UI）でGraphへ移行。出力同一を保つ。
3. Shadow AtlasをTransient Poolへ移し、Player / Editor間で物理Textureを共有（約1 GiB削減）。
4. §4 Feature登録契約を公開。旧経路はFallback Switchで残し、検証後に削除。

### Phase 2 — 並行Feature（各sibling sessionが §4 で1 Featureずつ追加）
- **taa**: Jitter（`OnBeginView`）、Velocity（`AfterGBuffer`）、TAA Resolve（`AfterForward`、`SceneColor`を差し替え）、History（Persistent資源）。
- **clustered-lighting**: Light Grid CS（`BeforeLighting`）、Lighting/Forward ShaderがGridを読む（`LightingInputs`経由のBind）。
- **gpu-culling**: HZB Build（`AfterGBuffer` → 次FrameへPersistent）、Instance Cull CS（`BeforeGBuffer`）、StaticBatch Indirect Draw（GBuffer内部、Blackboard経由で引数Bufferを受け取る）。

### Phase 3 — Temporal依存の品質機能
Auto Exposure / Physical Camera → Motion Blur → SSGI + Denoise → Volumetric Fog（Froxel）→ Contact Shadows → Decals → Area Lights（LTC）→ Temporal Upscaling（ViewRect分離）。

### Phase 4 — GPU-Driven拡張
CS Cluster Culling / LOD / Impostor、Shadow Cascade Cache、Reflection Captures。

### Phase 5 — D3D12判断点
次のいずれかが優先度最上位になったらD3D12 Backendを起票する: Ray Tracing（RTGI / RT Reflections / DDGI）、Virtual Shadow Maps、Mesh Shader / Nanite級、Async Compute、Bindless Material。`RHI::RenderGraph`のQueue / Barrier表現はD3D12でそのまま使える。

## 3. Frame Graph設計要点

- **2層構成**: 低水準 `RHI::RenderGraph`（依存解析・Culling・Lifetime・Queue同期、既存）を変更せずCompilerとして使い、その上に `RenderFrameGraph`（Pass宣言API・Transient Pool割当・D3D11 Hazard解除・Timing・Debug）を置く。依存解析・寿命計算は二重実装しない。
- **資源**: `CreateTexture(desc)`（Transient: Pool割当、Frame内のみ有効）、`ImportTexture(...)`（外部所有: SwapChain、Editor Picking用GBuffer等）、`Persistent(name, desc)`（View単位でFrameを跨ぐ: TAA History、HZB）。
- **Aliasing**: Compile後のLifetime（`firstExecutionIndex..lastExecutionIndex`）が重ならず、Descが一致するTransient同士に同じ物理Textureを割り当てる。Pool内のTextureはGraph実行間でも再利用され、一定Frame未使用で解放。
- **Hazard（D3D11）**: 宣言から自動導出する。Write（RTV/DSV/UAV）するPassの直前に、そのResourceを以前SRVとして読んだならSRV Slotを解除。SRVとして読むPassの直前に、以前RTV/DSVとしてBindしたならOMを解除。`RHI::RenderGraph`の論理状態遷移（ShaderResource / RenderTarget / DepthWrite / UnorderedAccess）をそのまま根拠にする。
- **Timing**: 全Passを自動で `GpuPassTimingProfiler` の動的Scope（Pass名）で囲む。固定Enum Scope（Player GBuffer等）はPass Group集計として維持し、既存UI・LightingDiagnosticCaptureを壊さない。
- **Fallback**: `RenderSystem` 設定 `useFrameGraph`（既定 on）と起動引数 `--legacy-frame`。Legacy経路ではFeatureは実行されない。

## 4. Pass登録契約（Render Feature Contract）

### 4.1 目的
sibling sessionが **自分のFeatureファイル1組（.h/.cpp）と `GameEngine.vcxproj` への追記だけ**でPassを追加できること。`PlayerPass.cpp` / `EditorPass.cpp` / `renderSystem.cpp` / 既存Passの `Execute` を編集しない。

### 4.2 配置
```
Source/GameApplication/Engine/Scene/System/Render/RenderSystem/FrameGraph/
  RenderFrameGraph.h        … Pass宣言API（Builder / Context / Handle）
  RenderFeature.h           … IRenderFeature, RenderStage, 登録マクロ
  RenderFrameView.h         … View Blackboard（既知資源Handle + 任意Slot）
Source/GameApplication/Engine/Scene/System/Render/Features/<FeatureName>/
  <FeatureName>Feature.h/.cpp   … sibling所有
```

### 4.3 Stage（挿入点）
View毎のGraph構築時、Builtin Passの間で該当StageのFeatureを `order` 昇順で呼ぶ。

| Stage | 位置 | 利用可能なBlackboard資源 | 想定利用者 |
|---|---|---|---|
| `BeginView` | Graph構築前（CPUのみ） | View行列（変更可） | TAA Jitter |
| `BeforeGBuffer` | GBufferの前 | 前FrameのPersistent | GPU Instance Cull |
| `AfterGBuffer` | GBuffer直後 | GBufferA..F, SceneDepth | HZB Build, Velocity, Decals |
| `AfterShadow` | Shadowの後 | ShadowAtlas | Contact Shadows |
| `BeforeLighting` | Deferred Lightingの直前 | 上記全て | Clustered Light Grid |
| `AfterLighting` | Lightingの後、Forwardの前 | SceneColor(HDR) | SSGI合成 |
| `AfterForward` | Forwardの後、Camera PostEffectの前 | SceneColor, SceneDepth, Velocity | TAA Resolve |
| `AfterPostProcess` | Camera PostEffect Chainの後、Overlayの前 | PostOutput | Tonemap / Upscale / Debug可視化 |
| `EndView` | View全Passの後 | 最終出力 | Debug Overlay |

### 4.4 インタフェース（確定: `RenderSystem/FrameGraph/RenderFeature.h` / `RenderFrameGraph.h` / `RenderFrameView.h`）
```cpp
class IRenderFeature {
public:
    virtual ~IRenderFeature() = default;
    virtual const char* Name() const = 0;                 // "TAA" 等。Pass名接頭辞・Debug表示
    virtual RenderStageMask Stages() const = 0;           // 参加するStage（複数可）
    virtual int Order(RenderStage) const { return 0; }    // 同Stage内の順序（小さい方が先）
    virtual bool IsEnabled(const RenderFrameView&) const { return true; }
    virtual void Initialize(const RenderFeatureInitContext&) {}   // Shader / State生成（Device）
    virtual void Finalize() {}
    virtual void OnBeginView(RenderFrameView&) {}                 // BeginView Stage: 行列変更
    virtual void AddPasses(RenderStage, RenderFrameGraphBuilder&, RenderFrameView&) {}
};

// Feature .cpp の末尾に1行。静的登録（GameEngineはApplication単体なので剥がれない）
RENDER_FEATURE_REGISTER(TaaFeature);
```

Pass追加例:
```cpp
void TaaFeature::AddPasses(RenderStage stage, RenderFrameGraphBuilder& graph, RenderFrameView& view){
    if(stage != RenderStage::AfterForward) return;
    bool historyCreated = false;   // 初回 / Resize時はtrue（内容未定義なのでClearする）
    const auto history = graph.Persistent("TAA.History",
        RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RGBA16_Float), &historyCreated);
    const auto output  = graph.CreateTexture("TAA.Output",
        RHI::FrameResourceDesc::Texture(view.width, view.height, RHI::Format::RGBA16_Float));
    const auto color   = view.Get(FrameResource::SceneColor);
    const auto velocity= view.Get(FrameResource::Velocity);
    graph.AddPass("TAA.Resolve",
        [&](RenderFramePassBuilder& b){
            b.ReadTexture(color); b.ReadTexture(velocity); b.ReadTexture(history);
            b.WriteRenderTarget(output);
        },
        [=](RenderFramePassContext& ctx){
            ID3D11ShaderResourceView* srvs[] = {ctx.SRV(color), ctx.SRV(velocity), ctx.SRV(history)};
            ctx.SetRenderTarget(output);          // Viewport込み
            ctx.Context()->PSSetShaderResources(0, 3, srvs);
            ... // ctx.Graphics()->DrawQuad(...) 等
        });
    graph.AddCopyPass("TAA.HistoryUpdate", output, history);
    view.Set(FrameResource::SceneColor, output);  // 以降のPost ChainはTAA結果を読む
}
```

### 4.5 規則
1. **宣言したものだけ触る。** Execute内でBindしてよいのは、Setupで `Read*/Write*` 宣言したHandleのViewだけ。Hazard解除・Barrier・Timing・PIX MarkerはGraphが行うので、Feature側で `PSSetShaderResources(nullptr)` 等の後始末は不要（してもよい）。
2. **資源の所有。** Frame内で完結するものは `CreateTexture/CreateBuffer`（Transient）。Frameを跨ぐものは `Persistent`。自前で `ID3D11Texture2D` を作ってFrameを跨いで保持しない（Device再生成・Resize・View別管理をGraphに任せる）。Shader / Sampler / Blend State等のImmutable状態は自前生成でよい。
3. **Builtin資源の差し替えはBlackboard経由。** `view.Set(FrameResource::SceneColor, h)` のように差し替え、後段Builtin Passは必ずBlackboardから読む。Builtin Passの内部へ直接手を入れない。
4. **Builtin Passへの追加入力**（Clustered Light Grid等）は `view.AddLightingInput(slot, handle)`（Deferred Lighting / ForwardがそのSlotへSRV Bindし、Readを宣言）で渡す。Slot番号は `Source/Shader/commonDefine.h` に `#define` で予約し、Shader側の変更はFeature所有者が行う。
5. **GPU Timing名** はPass名（`"<Feature>.<Pass>"`）。perf reportとDebug Viewに自動で出る。
6. **既定で無効化可能。** `IsEnabled` がfalseのとき、Featureが差し替えたBlackboard資源を前提にするPassを残さない（Graph Cullingで落ちる構造が望ましい）。
7. **Legacy経路**（`--legacy-frame` / `useFrameGraph=false`）ではFeatureは呼ばれない。Featureはこれを前提に、Builtinの出力を壊さないこと。
8. **編集禁止ファイル**（rendering lead所有）: `mainRenderer.*`、`RenderSystem` のPass実行部、`PlayerPass.*` / `EditorPass.*`、`RHI/RHIRenderGraph.h`、`FrameGraph/*`。Contractの拡張が必要なら rendering lead へ依頼する。

### 4.6 Feature固有の事前合意
- **TAA**: Jitterは `OnBeginView` で `view.passContext->projectionMatrix` を変更する（Graph構築前に `view.unjitteredProjection` へ非Jitter行列が保存済み。Velocity / Cullingは非Jitterを使う。View Cullingは BeginView より前に実行済み）。
  Velocityは **Builtin GBuffer Passが作成**する `FrameResource::Velocity`（RG16F Transient、毎Frame 0クリア、`SV_Target6` = `kGBufferVelocitySlot`）。TAAはGBuffer Shaderに `SV_Target6` 出力を追加するだけでよい。StaticBatch Instancing描画はVelocityをBindしない（StaticBatch*のBind変更はTAA側で行ってよい）ので、未書込Pixel（0）のCamera MotionはDepthから再構成すること。HLSL側Slot定義の追加はShader変更と同時に（`commonDefine.h` はRuntime Shader Cacheのキー）。
- **Clustered Lighting**: Grid / Light Index BufferはTransient Buffer。`BeforeLighting` で生成し `AddLightingInput` で渡す。Forward透明物も同じSlotを読む。
- **GPU Culling**: HZBは `Persistent("GpuCulling.HZB")`（次FrameのBeforeGBufferで使用）。Indirect引数Bufferは `view.SetBlackboard<StaticBatchIndirectArgs>(...)`、StaticBatch側の消費コードはFeature所有者が変更してよい（StaticBatch*ファイル）。
  - **GBuffer Hook（確定）**: `RenderPass/GBuffer/GBufferExtension.h` の `IGBufferStaticBatchSubmitter` を `view.SetBlackboard<IGBufferStaticBatchSubmitter>(ptr)`（BeforeGBuffer以前）で置く。Builtin GBufferはExecute中にCPU StaticBatch Submissionの代わりに `SubmitStaticBatches(ctx)` を呼ぶ（false = CPU経路にFallback）。ctxはPacket / ReplacementSet / Bind済みMRT（Velocity含む）/ Depth / 材質Stencil State。GBuffer外のFeature Pass（Phase 2等）はGraph Handle（GBuffer* / Velocity / SceneDepth）でTargetをBindし、`GBufferPass::MaterialStencilWriteState()` と `GBufferMaterialStencilRef(key)` を使う。GBufferPass.cpp / .h へのFeature固有コード追加は不要。
- **Timing Group**: `SetTimingGroup` は同一Frameで複数Passに付けてよい。固定区間（例 `Player GBuffer`）へ合算される。

## 5. 未決事項
- Editor ViewとPlayer Viewで同一解像度のときGBufferもPool共有するか（Editor PickingがEditor GBuffer Paramを後で読むため、Editor側はImport/Extract扱いが必要）。
- D3D12移行時、Feature Execute内のD3D11直接呼出しをどう抽象化するか（現契約ではFeature PassはD3D11 Context前提。D3D12化はFeature単位の書換えになる）。
