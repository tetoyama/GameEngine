# Portable Player と Web (WebAssembly / WebGPU) 計画

作成日: 2026-11-30
状態: **Phase P1 と Web の W1〜W3 を実装済み** (§4.0)。動くのは静止した Scene の描画まで。Script、物理、アニメーションは未対応。
関連: `Docs/Design/Rendering_Roadmap.md` (Frame Graph / Render Feature 契約)、
`Docs/Design/Hub_Project_Module_Platform.md` (Project / Module)、`Tools/Verify/README.md`。

## 0. 方針

- **Windows D3D11 Editor が上位の描画経路**。Portable は別 Backend の追加であり、D3D11 経路は変えない。
- **Editor は Windows 専用のまま**。移植するのは Game runtime (Player) だけ。
- 最終目標は **WebAssembly + WebGPU で GitHub Pages から動く Player**。今回はその土台 (Platform 抽象・RHI Backend・Asset Pack・
  Shader Cross-compile・検証経路) を Windows 上で通した。

## 1. 今あるもの (P1)

```
GameEnginePlayer (CMake, GAMEENGINE_PORTABLE)            GameEngine.exe (VS2022, 従来どおり)
 ├─ Source/Player/                     Player 本体          ├─ Editor / D3D11 / ImGui / AgentOS / llama
 │   PlayerApplication  起動・Main Loop・Capture         └─ (今回追加) Asset 層・Platform 抽象・Win32 Adapter をリンク
 │   PlayerModules      Portable 用 Engine Module 定義
 │   PlayerScene        .scene YAML → 描画スナップショット
 │   PlayerRenderer     RHI + RHI::RenderGraph で Shadow/GBuffer/Lighting/Output
 │   PlayerAssetDecoders Assimp / stb_image (メモリから)
 ├─ Service/Platform/Abstraction  IPlatform (Window/Input/Audio/File/Time)
 ├─ Service/Platform/SDL3         SDL3 実装
 ├─ Service/Graphics/RHI/SDL      SDL_GPU Backend (D3D12 / Vulkan / Metal)
 ├─ Engine/Assets                 AssetFileSystem (Directory / .gepak)
 └─ Engine/{Module,Project}       ModuleRegistry / EngineContext / ProjectManifest (Editor と共有)
```

### 1.1 Platform 抽象 (`Service/Platform/Abstraction/PlatformInterfaces.h`)

| Interface | Windows 実装 (`Platform/Windows/Win32Platform`) | Portable 実装 (`Platform/SDL3/SDLPlatform`) |
|---|---|---|
| `IWindow` | 既存 `MainWindow` (Win32) | `SDL_Window` (High DPI, `--hidden` は `SDL_WINDOW_HIDDEN`) |
| `IInput` | 既存 `InputService` (Win32 Message + XInput)。Key は VK へ変換 | SDL Keyboard / Mouse / `SDL_Gamepad` (4 台) |
| `IAudioDevice` | 既存 `AudioContext` (XAudio2 Source Voice) | SDL Audio Stream (float32 stereo 48 kHz) + CPU Mixer |
| `IFileSystem` | `std::filesystem` + `%APPDATA%\GameEngine` | `std::filesystem` + `SDL_GetPrefPath` |
| `IClock` | `QueryPerformanceCounter` | `SDL_GetPerformanceCounter` |

- Win32 Adapter は Editor に**リンクされるだけ**で、`Engine::Run` はまだ使っていない (D3D11 経路の挙動不変を優先)。
  IPlatform で書いた Game runtime を Windows ネイティブ実装で動かす入口。
- WAV は `WaveFile.h` の共有パーサ。Asset 層からのバイト列を渡す (Audio 実装は File I/O をしない)。
- 共有コード (`EngineContext`, `ModuleRegistry`, `ProjectPaths`) の Win32 依存 (`OutputDebugStringA`, `MessageBoxA`,
  `CommandLineToArgvW`, `GetModuleFileNameW`, Automation) は `GAMEENGINE_PORTABLE` で外れる。Editor ビルドは従来と同一。
- Windows の Portable Player は Application Manifest の `activeCodePage=UTF-8` で `argv` を UTF-8 にする
  (`wWinMain` / `CommandLineToArgvW` を使わない)。

### 1.2 Module

Portable Player は `BuiltinModules.cpp` の代わりに `Source/Player/PlayerModules.cpp` をリンクする。ID は Editor と共有するので、
同じ `Project.geproject` を両方で開ける。

| Module id | Editor (Windows) | Portable Player |
|---|---|---|
| `engine.core.platform` | Win32 Window / Input / Time | SDL3 (Window / Input / Time / File) |
| `engine.core.graphics` | D3D11 + RHI(D3D11) + MainRenderer | RHI + SDL_GPU + PlayerRenderer |
| `engine.core.resource` | ResourceService | Asset Access Layer (Directory / .gepak) |
| `engine.core.scene` | SceneManager (ECS) | Scene 描画スナップショット |
| `engine.audio.xaudio2` | ✔ | ✘ (未登録 → manifest にあれば警告のみ) |
| `engine.audio.sdl3` | ✘ | ✔ (`--hidden` では開かない) |
| `engine.core.imgui`, `engine.editor`, `engine.llm.llama`, `engine.agentos`, `engine.automation` | ✔ | ✘ (Windows 専用) |

検証起動 (`Invoke-EngineCheck.ps1 -Profile Minimal`) が付ける `--disable-module engine.llm.llama ...` は Portable では
「unknown module (ignored)」の警告になり、起動は続く。

### 1.3 RHI / Frame Graph

- `RHI/SDL/SDLGPUBackend` は `codex/portable-rendering` から移植 (SDL 3.4.18)。既存の `BackendRegistry` に D3D12 / Vulkan / Metal として登録。
- `PlayerRenderer` は **`RHI::RenderGraph` (D3D11 版 Frame Graph と同じ低水準 Compiler: 依存解析・Pass Culling・Barrier) 上で**
  Pass を宣言して実行する。codex 版の独立 `FrameRenderer` は持ち込んでいない。
  Pass 名と Blackboard 資源名は D3D11 版に揃えた: `Shadow → GBuffer → Lighting → Output (→ Present)`、
  `ShadowAtlas / GBufferA..E / SceneDepth / SceneColor / PostOutput`。
- Material は D3D11 版 `Source/Shader/Material/*Shader.hlsli` の Directional Light 1 灯分を移植
  (PBR + 環境マップ 8 tap、Toon / RimToon の網点・リム、PBRToon、Unlit)。Shading は Gamma 空間 (D3D11 版と同じ)。
- テクスチャの sRGB 扱いは DirectXTex (WIC) と同じ判定: PNG の `sRGB` chunk / JPEG EXIF ColorSpace=1 なら `RGBA8_UNorm_sRGB`。
- Model の Diffuse 色 (`AI_MATKEY_COLOR_DIFFUSE`: Assimp 既定で OBJ 0.6, Blender FBX 0.8) を `MaterialComponent.BaseColor` に掛ける (D3D11 版と同じ)。

**まだできないこと (Portable では動かない)**

| 項目 | 理由 / 次の手 |
|---|---|
| `RenderFrameGraph` + `IRenderFeature` (TAA, Clustered Lighting, GPU Culling) | Feature の Execute が `ID3D11DeviceContext` を直接使う契約 (Rendering_Roadmap §5 未決事項)。→ `RenderFramePassContext` に RHI 版 (`IRHICommandList` + Handle→View 解決) を足し、Feature を 1 実装で両方に載せる |
| CSM (3 Cascade + Atlas) | 1 枚の Directional Shadow (2048², 視錐台 60m を包む球) + PCF 5x5 + 傾斜 Bias |
| Point / Spot / Clustered Light | Lighting Shader は Directional 1 灯のみ |
| Camera PostEffect Chain, Forward (透明), Sprite / 2D, Skinning, Terrain, Particle | 未移植 |
| Effekseer の Custom Material (`.efkmat`) | Runtime の Shader 生成が要る (ISSUE-040)。使う Effect は警告を出して再生しない。Effekseer 本体は ISSUE-041 で移植済み (§2.3) |
| ECS / Script (DLL) / PhysX / Animation | Scene は静的スナップショット (Transform 階層は解決)。Script DLL と PhysX は Windows 専用 |
| Mip map, Cube map, Compute | SDL_GPU Backend の Upload は mip 1 枚・2D のみ、Compute 未実装 |

### 1.4 Asset Access Layer と .gepak

- `AssetFileSystem` は Source を Mount 順に探す。Project mode は `[Project Root, Engine Root]` (Editor の `ResolveAssetFsPath` と同じ順)。
- `.gepak` v1: 32 byte Header (`GEPAK\r\n\x1a`, version, count, TOC offset/size) + 16 byte 境界の本体 + TOC (UTF-8 path, offset, size, CRC-32, flags)。
  検索は大文字小文字・`\` を無視。圧縮なし (flags 予約)。
- `GameEngineAssetPacker --project <root> --engine-root <dir> --out x.gepak` は StartScene から辿れる資産だけを入れる
  (Scene YAML の資産拡張子スカラー、OBJ の `mtllib`、MTL の `map_*`)。

| Template | 収集数 | Pack サイズ | 内訳 |
|---|---|---|---|
| StarterScene | 8 | 33.5 MB | `sky.fbx` 22.2 MB, `grass.jpg` 7.6 MB, `Daylight.png` 3.6 MB, ... |
| MaterialGallery | 7 | 25.9 MB | 同上 (grass なし) |

どちらも `Asset/Model/cube.mtl` が参照されるが存在しない (Editor でも同じ。警告のみ)。

## 2. Windows での検証結果 (2026-11-30, Debug x64, RTX 4070)

### 2.1 D3D11 Editor 経路

`Tools/Verify/Invoke-RenderRegression.ps1` 全件 (9 Template / 21 Case) を `-Accept` なしで実行 (commit 83fd71ea, Debug x64)。

- **画像: 21 / 21 一致** (20 件 0 画素差、PostEffects/ssao と /all は max 1/255)。
- **20 PASS / 1 REGRESSION**: `ClusteredLightsStress/gpu` の **perf のみ** (画像は 0 画素差)。全 Pass の GPU p50 が Baseline 比 +13〜16%。
  - 同じケースを **Base commit (feature/hub-platform cb26cb9a, hub-integration worktree のビルド)** でも交互に測ると、3 回とも同じ +13〜16% → Baseline 取得時 (2026-11-29) からの環境差 (GPU 共有・クロック)。
  - ただしこの Branch のビルドは 5 回中 3 回で `Player GBuffer` / `Editor Lighting` が +40〜55% に跳ねた (Base では 0 / 3)。
    この Branch は描画コードを変えていない (Editor に入ったのは Asset 層・Platform 抽象・Win32 Adapter のリンクと Debug 出力の置換のみ) が、
    因果は未確定。静かな GPU での再測定を verifier に依頼したい (未解決事項)。

### 2.2 Portable Player (SDL_GPU) を .gepak から

`Tools/Portable/Build-PortablePlayer.ps1` → `Tools/Portable/Invoke-PortableCapture.ps1`
(`Invoke-EngineCheck.ps1 -Executable GameEnginePlayer.exe`: hidden / 直列キュー / Job Object / 窓検出は Editor と同じ)。
`--hidden` では Swapchain を作らず Offscreen で描画し、`--capture-frame 60` の `PostOutput` (RGBA8) を PNG にする。

| Template | Backend | D3D11 Baseline との差 (>2/255 の画素) | Max | PSNR | 起動〜終了 | Peak private |
|---|---|---|---|---|---|---|
| StarterScene | Vulkan | 0.69 % | 87 | 44.4 dB | 2.5 s | 360 MB |
| StarterScene | D3D12 | 0.69 % | 87 | 44.4 dB | 2.3 s | 290 MB |
| MaterialGallery | Vulkan | 3.86 % | 108 | 40.8 dB | 2.3 s | 354 MB |
| MaterialGallery | D3D12 | 3.86 % | 108 | 40.8 dB | 2.1 s | 281 MB |

Vulkan と D3D12 の Capture 同士は最大 1/255 (StarterScene 1 画素, MaterialGallery 26 画素)。

### 2.3 Effekseer (ISSUE-041, 2026-12-06)

Editor と同じ `RenderEffectSystem` + Engine RHI 版 Renderer を Player で使う (設計は `Docs/Design/Effekseer_Rendering.md`)。
Shader は Build 時に `.fx` を書き換えて DXIL / SPIR-V / MSL / WGSL にする。Packer は `.efkefc` の Texture / Model / Curve を集める。

| Template | Backend | D3D11 Baseline (`showcase`, Frame 90) との差 | Max | PSNR | Gate |
|---|---|---|---|---|---|
| EffectsShowcase | Vulkan | 5.11 % | 255 | 20.9 dB | 7.0 % |
| EffectsShowcase | D3D12 | 5.88〜6.15 % | 255 | 20.6〜20.7 dB | 7.0 % |

差の内訳 (Capture を目視): Custom Material を使う `Turbulence Material` (画面右) を描かない、粒子の乱数系列
(花火の位置・散る粒の配置)、中央の Distortion の見え方。Laser / Sprite / Ribbon / Ring / Track / Model / Distortion の
形・色・Blend・Soft particle は一致。D3D11 Editor 自体もこの Case は実行ごとに 0.3〜1.4 % 揺れる (変更前の HEAD でも同じ。
Effect の再生時刻 / 描画順が実行ごとに変わる既存の非決定性)。

残っている差 (一致させていない。§1.3 の未移植部分が原因):
- **影の輪郭**: CSM + Atlas PCF と単一 Shadow Map + PCF 5x5 の違い。接地影の縁と半影幅が異なる。
- **球の上端の三日月状の差**: 自己影 / Shadow Bias の違い (D3D11 は CSM の Texel 比例 Bias + Receiver Bias)。
- **粗い金属球の点状ノイズ**: 環境反射 8 tap の回転ノイズ (`GetNoiseFromWorldPos`) が World 座標の float 誤差で画素ごとに変わる。
- 色そのもの (Material / Light / sRGB / Model Diffuse) は一致している (照明面・Unlit・空とも差 ≤ 2/255 の画素が大半)。

## 3. 開発機の既知の落とし穴

- **CMake が 0xC0000409 で落ちる**: ソース / ビルドのパス、または PATH 上のディレクトリに非 ASCII 文字 (`ドキュメント`) があると、
  `find_program` や C コンパイラ検出の途中で CMake 4.0.3 が落ちる。`Build-PortablePlayer.ps1` は
  ASCII パスの Directory Junction (`%LOCALAPPDATA%\GameEngineVerify\portable\<worktree>-<hash>\src`, SDL3 も同様) で configure し、
  PATH から非 ASCII エントリを外す。`CMakeLists.txt` は `LANGUAGES CXX` のみ (C は FetchContent 時だけ有効化) で、
  DXC / spirv-cross は `VULKAN_SDK` を直接見る。
- **Junction 経由だと MSBuild のヘッダ依存追跡が効かない**: ヘッダ変更で再コンパイルされず、古い構造体 Layout が残って Stack 破壊になった。
  スクリプトは常に `--clean-first` (約 1 分)。
- **DXIL の署名**: Vulkan SDK の dxc には `dxil.dll` が無い。Windows SDK の dxc (`dxil.dll` 付き) を DXIL に使い、SPIR-V は Vulkan SDK の dxc。

- **CMake は作業ディレクトリが非 ASCII でも落ちる** (Web Build で確認): `Build-WebPlayer.ps1` は Junction の親 (ASCII) へ
  `Push-Location` してから `emcmake cmake` を呼ぶ。
- **MSIX 版アプリからの `%LOCALAPPDATA%` は仮想化される**: Claude Desktop (MSIX) 配下のプロセスが書いた
  `%LOCALAPPDATA%\GameEngineVerify\toolchains\` は実体が `...\Packages\Claude_*\LocalCache\Local\...` にあり、
  Store 版 Python (WindowsApps) からは見えない (`emcc.exe` が `can't open file ...em++.py` で落ちる)。
  `EMSDK_PYTHON` を emsdk 同梱の Python (`python\3.13.3_64bit\python.exe`) に固定して回避する (スクリプトが設定する)。
- **Windows の `tar.exe` は `C:\...` の `:` をホスト指定と解釈する**: 展開は相対パスで行う。

## 4. Web (Emscripten + WebGPU)

### 4.0 現状 (ISSUE-038, 2026-12-06): W1〜W3 実装済み、Browser で描画・Capture 一致

**動くもの**
- `GameEnginePlayer` の Emscripten Build (Single-threaded, `-fwasm-exceptions`)。SDL3 は Emscripten の `sdl3` port
  (Window / Input / Audio、`<canvas id="canvas">`)、描画は **RHI の WebGPU Backend**
  (`Service/Graphics/RHI/WebGPU/WebGPUBackend.{h,cpp}`, `webgpu.h` / `--use-port=emdawnwebgpu`)。
  SDL_GPU は Emscripten に Backend が無いので使わない。Windows 専用 Module (llama / AgentOS / Editor / XAudio2) は
  Player の Module 登録に元から無い (ModuleRegistry が未登録として読み飛ばす)。Job System は Player では未使用。
- WebGPU Backend: Device (非同期取得 `PollInitialization`)、Surface (canvas)、Buffer (Immutable / Default / Dynamic / Staging、
  Uniform は CPU Shadow を Draw 時に 256 KiB Ring へ複製して Dynamic Offset で Bind)、Texture (Mip データ, `wgpuQueueWriteTexture`)、
  Sampler、Graphics / Compute Pipeline (Bind Group Layout は Bind された資源から作り、組み合わせごとに Pipeline を Cache)、
  Render Pass、Compute Dispatch、Fence (`wgpuQueueOnSubmittedWorkDone`)、非同期 Readback (`RequestReadTexture`)。
  Browser は GPU を待てないので `DeviceCapabilities::supportsBlockingHostWait = false` (Fence Wait / `ReadTexture` はブロックしない)。
  Compute は API 実装のみで、Player の Frame Graph はまだ使っていない (動作未検証)。
- Player: `Start / Step / Finish` の Session に分割。Desktop は `while(Step())`、Web は `emscripten_set_main_loop_arg`
  (requestAnimationFrame)。Capture は `BeginCapture / PollCapture` (SDL_GPU では同期完了)。Web では Capture 後も描画を続ける。
- Shader: HLSL → (DXC `-spirv -D GE_WEBGPU=1`) → SPIR-V → (Tint `--format wgsl`) → WGSL。
  `GE_WEBGPU` では Texture (binding 2n) と Sampler (2n+1) を分ける。Binding 規約は `WebGPUBackend.h` の先頭。
  `row_major` は DXC が SPIR-V の ColMajor に変換するのでそのまま WGSL に通る (CPU 側の転置不要)。WGSL は `.gepak` の
  `Engine/Shader/Portable/<name>.wgsl` に入る。
- `.gepak` は `index.html` が `fetch` (進捗表示付き) して MEMFS に置き、`callMain(['--pack', ...])`。Player は Open 後に
  MEMFS の複製を消す (メモリ二重持ち回避)。WebGPU 非対応 (`navigator.gpu` 無し / Adapter 無し) なら wasm を読まずに案内を出す。

**ツールチェーン (固定版、リポジトリ外 `%LOCALAPPDATA%\GameEngineVerify\toolchains\`、`Build-WebPlayer.ps1` が無ければ取得)**

| 物 | 版 | 出所 / 検証 |
|---|---|---|
| emsdk | 7.0.3 (git tag, commit `6f5f24bb9f054458008a460357f4c012f5808513`) | github.com/emscripten-core/emsdk。同梱 node 24.19.0 / python 3.13.3 |
| emdawnwebgpu | v20261105.214757 | Emscripten 7.0.3 内蔵 port (`--use-port=emdawnwebgpu`) |
| SDL3 (Web) | 3.4.2 | Emscripten 内蔵 port (`--use-port=sdl3`)。Native は 3.4.18 |
| Tint | Dawn v20261105.214757 | `Dawn-dfc836b2dea35488fd0488302b27cd47f0ffcec1-windows-latest-Release.tar.gz` (github.com/google/dawn releases), SHA-256 `de26b4ec845662e1e2d2d6053e570f2442eb8b1cbcb0ac4ac35c6a44f366dec5` |
| Ninja | 1.13.2 | `ninja-win.zip`, SHA-256 `07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65` |
| DXC (SPIR-V) | Vulkan SDK 1.4.350.0 | 既存 (`VULKAN_SDK`) |

Debug wasm は `-O1 -g2` (`-O0` は CPU 側が数倍遅いため。関数名は残る) + `-sASSERTIONS=1`。Release は作っていない。

**サイズ (Debug, 2026-12-06)**

| Template | .wasm | .js | .gepak | 合計 |
|---|---|---|---|---|
| StarterScene | 4.39 MB | 0.46 MB | 32.8 MB | 36.7 MB |
| MaterialGallery | 4.39 MB | 0.46 MB | 25.3 MB | 29.5 MB |
| EffectsShowcase (ISSUE-041 後) | 6.04 MB | 0.46 MB | 0.47 MB | 6.8 MB |

ISSUE-041 で wasm は Effekseer Runtime の分 +1.65 MB (Debug `-O1 -g2`)。StarterScene のサイトは 38.4 MB。

Pack の大半は `sky.fbx` (22 MB) と `grass.jpg` (7.6 MB) → W4 で縮む。

**検証 (headless Chrome 158 `--headless=new`, WebGPU = NVIDIA Lovelace, 1280x720, Frame 60 の Output Readback)**

| Template | vs Portable Player (SDL_GPU Vulkan) | vs D3D11 Baseline | 起動〜Capture |
|---|---|---|---|
| StarterScene | **0% (最大 1/255, PSNR 112.6 dB)** | 0.69% (Portable と同じ既知差) | 2.8 s |
| MaterialGallery | **0% (最大 1/255, PSNR 97.8 dB)** | 3.86% (同上) | 2.7 s |
| EffectsShowcase (Frame 90) | 6.38% (PSNR 21.5 dB) | 6.78% | 3.7 s |

EffectsShowcase の Web と Portable の差は粒子の乱数系列と、Helix / Wave Ribbon の位相 (Readback が非同期のため数 Frame の
ずれと見られる)。全 Effect が Texture / Blend 込みで描かれることは Capture で確認 (`Turbulence Material` は Portable と同じく非表示)。

Present された Canvas の Screenshot (`<Template>_canvas.png`) も目視で同じ絵。
`powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Web/Invoke-WebCheck.ps1 -Template StarterScene,MaterialGallery,EffectsShowcase`
(Capture Frame と D3D11 Baseline の Case は Template.yaml の最初の Verification Case から取る)
(出力 `%LOCALAPPDATA%\GameEngineVerify\web\captures\<ts>\`)。

**残り**
- ISSUE-039 (GitHub Pages): W6 の Actions、Release Build (`-O3`/`-Oz`, `-sASSERTIONS=0`, wasm-opt) とサイズ計測、
  W4 (Mesh / Texture の Packer 変換、Pack 圧縮)、IDBFS (`UserDataDirectory`)。Linux Runner では Tint / dxc の入手方法を決める。
- ISSUE-040: Effekseer の Custom Material (`.efkmat`) を Portable / Web で描く (Runtime Shader 生成)。
- その他: W5 (pthreads + coi-serviceworker)、Browser の Resize (今は起動時サイズ固定)、Audio は SDL の ScriptProcessorNode
  (Chrome が非推奨警告を出す)、Compute 経路の実地検証、Desktop Dawn で WebGPU Backend を動かす経路 (W2-4) は未着手。
- 既存の問題 (Web 固有ではない): 非 Windows 分岐でも `#include <Assimp/...>` が大文字小文字無視で `Backends/Assimp` の
  Windows 用ヘッダを拾う (clang の `-Wnonportable-include-path`)。Linux / macOS ではここで止まる。

以下は着手前に立てた計画 (順序は依存関係順)。

### W1. Toolchain と最小起動
1. CMake に `EMSCRIPTEN` 分岐を足す。`emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Debug`。
   - SDL3 は `FetchContent` (SDL3 は Emscripten を公式サポート、`SDL_WINDOW` は `<canvas>`)。
   - Assimp: FetchContent で `ASSIMP_BUILD_*_IMPORTER` を OBJ / FBX / glTF だけに絞る (wasm サイズ)。将来は **Packer 側で Mesh を独自バイナリへ変換**し、
     Runtime から Assimp を外すのが本命 (下記 W4)。
   - yaml-cpp はそのまま (ソース同梱)。
2. Main Loop を `emscripten_set_main_loop_arg` 化。`PlayerApplication` の while ループを「1 Frame 関数」へ分割し、
   Desktop は while、Web はブラウザ駆動にする (`IClock::SleepSeconds` に依存しない作りは既にそうしてある)。
3. `IFileSystem::UserDataDirectory` は IDBFS (`/persistent`)、`BaseDirectory` は `/`。

### W2. Graphics: WebGPU Backend
1. **Dawn の `emdawnwebgpu` port** (`--use-port=emdawnwebgpu`) を使う。Emscripten 内蔵の `-sUSE_WEBGPU` は非推奨で更新が止まっている。
2. `RHI/WebGPU/WebGPUBackend` を `IRHIBackend` として追加 (`BackendType::WebGPU` を `RHIDescriptors.h` の末尾に追加)。
   この Branch が使う SDL 3.4.18 の SDL_GPU には WebGPU Backend が入っていないので、SDL は Window / Input / Audio だけに使い、
   描画は RHI → WebGPU を直接呼ぶ (着手時に upstream の状況を再確認し、SDL_GPU が WebGPU を持っていれば `RHI/SDL` をそのまま使う方が安い)。`IRHICommandList` の意味論は SDL_GPU 版とほぼ同じ (Render Pass 単位、Barrier は自動、
   Uniform は Bind Group の Dynamic Offset で代替)。
3. Swapchain は `wgpu::Surface` (canvas)。Capture は `CopyTextureToBuffer` + `MapAsync` (非同期なので Capture API を Future 化する)。
4. Desktop でも Dawn (D3D12 / Vulkan) で同じ WebGPU Backend を動かせるので、**Windows 上で WebGPU 経路を先に検証**できる。
5. WebGPU 非対応ブラウザ: Loader (HTML/JS) で `navigator.gpu` と `requestAdapter()` を確認し、失敗時は wasm を読み込まずに
   対応ブラウザ (Chrome / Edge 113+, Safari 26+, Firefox 141+ の Windows 版など) の案内を表示する。

### W3. Shader: HLSL → WGSL
- 現在: `Asset/Shader/Portable/*.hlsl` → DXC → DXIL / SPIR-V → spirv-cross → MSL (`CMakeLists.txt`)。
- 追加: **SPIR-V → WGSL を Tint** (`tint --format wgsl`) で生成する。Naga も候補だが、Dawn と同じ Tint の方が受理範囲が一致する。
- 制約に合わせて HLSL を書く:
  - Combined Image Sampler は WGSL に無い → Tint が分離するが、`[[vk::combinedImageSampler]]` は使わず
    Texture と Sampler を別 binding にした WebGPU 用の Binding 表 (`PortableCommon.hlsli` のマクロで切替) を用意する。
  - Bind Group は最大 4。SDL_GPU の set 0..3 規約をそのまま Bind Group 0..3 に写す。
  - `row_major` は Tint が扱えるが、念のため CPU 側で転置して `column_major` 既定に揃える選択肢を残す。
  - Storage Texture / Compute は WebGPU では使えるので、W2 以降に Compute 対応を足すと Clustered / GPU Culling の移植余地が出る。
- Shader は `.gepak` に `Engine/Shader/Portable/<name>.wgsl` として入れる (`GameEngineAssetPacker --shaders <dir>`、Player は Pack を優先して読む実装済み)。

### W4. Asset の Web 向け最適化 (GitHub Pages: 1 ファイル 100 MB / サイト 1 GB、帯域 100 GB/月の Soft limit)
1. **Mesh を Packer で変換**: Assimp を Packer 側だけで使い、`.gemesh` (頂点 / Index の生バイナリ) を Pack に入れる。
   `sky.fbx` 22 MB → 頂点 1984 個なので数十 KB になる。Runtime の Assimp と wasm サイズも消える。
2. **Texture を Packer で変換**: KTX2 + Basis Universal (UASTC/ETC1S) か、最低限 2048 へ縮小 + WebP。`grass.jpg` 7.6 MB が支配的。
3. `.gepak` に圧縮 flags (zstd / deflate) を追加 (v2)。GitHub Pages は `application/octet-stream` を gzip しない場合があるため Pack 側で圧縮する。
4. 大きな Project は Pack を分割 (Scene 単位) し、`fetch` で Streaming。

### W5. Threads (任意)
- 既定は **Single-threaded build** (`-sUSE_PTHREADS=0`)。GitHub Pages は COOP/COEP ヘッダを付けられないため SharedArrayBuffer が使えない。
- Thread が必要になったら **coi-serviceworker** (Service Worker で COOP/COEP を付与) を同梱した別 Build (`-pthread -sPTHREAD_POOL_SIZE=...`)
  を用意し、`crossOriginIsolated` が true のときだけ Thread 版を読み込む Loader にする。Single-thread 版を常に Fallback として残す。

### W6. GitHub Pages への配布 (Actions)
```yaml
# .github/workflows/web-player.yml (案)
on: { push: { branches: [master] }, workflow_dispatch: {} }
jobs:
  build:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - uses: mymindstorm/setup-emsdk@v14        # emsdk (固定バージョン)
      - run: sudo apt-get install -y glslang-tools  # or Vulkan SDK (dxc, spirv-cross, tint)
      - run: cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release && cmake --build build-host --target GameEngineAssetPacker
      - run: ./build-host/GameEngineAssetPacker --project Templates/StarterScene --engine-root . --out web/StarterScene.gepak --shaders build-web/shaders
      - run: emcmake cmake -S . -B build-web -DCMAKE_BUILD_TYPE=Release && cmake --build build-web --target GameEnginePlayer
      - uses: actions/upload-pages-artifact@v3
        with: { path: web }
  deploy:
    needs: build
    permissions: { pages: write, id-token: write }
    environment: github-pages
    runs-on: ubuntu-latest
    steps: [ { uses: actions/deploy-pages@v4 } ]
```
- Web Build の検証は Playwright (Chromium, `--enable-unsafe-webgpu` 不要な安定版 WebGPU) で Canvas を読んで
  `Compare-Capture` 相当を CI で回す。

## 5. Portable 側の次の作業 (Web 以外)

1. `RenderFramePassContext` の RHI 版 → TAA / Clustered / GPU Culling を Portable でも動かす (rendering lead と合意が必要: Rendering_Roadmap §5)。
2. Directional CSM と Point / Spot (Lighting Shader を Light 配列へ)。
3. ECS / Scene System の Windows 依存 (D3D11 Component, Script DLL, PhysX) を切り分け、Snapshot ではなく本物の `SceneManager` を Portable で動かす。
   最初は Transform / Camera / Renderable / Light の System だけ。
4. Editor の `Engine::Run` を `IPlatform` (Win32 Adapter) 経由に寄せ、Player と同じ Main Loop へ統合。
5. ~~Effekseer~~ (ISSUE-041 で完了, §2.3)。残りは Custom Material (ISSUE-040)。
6. macOS (Metal) / Linux (Vulkan) の CI Build (codex 版で Metal は動作確認済みだったが、この Branch の Player は Windows でしか動かしていない)。

## 6. 実行ログ

- Portable Build: `powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Portable/Build-PortablePlayer.ps1` (Debug, 警告 0)
- Portable Capture: `powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Portable/Invoke-PortableCapture.ps1 -Template StarterScene,MaterialGallery,EffectsShowcase -Backend vulkan,d3d12`
  (`Invoke-PortableCheck.ps1` も 3 Template を -Gate で撮る。Build は `/MP2` + `/m:2`)
- Smoke: `Invoke-SmokeTest.ps1 -Test AssetPackSmokeTest` → PASS
- D3D11 Render Regression: `Invoke-RenderRegression.ps1` → 20 PASS / 1 perf REGRESSION (§2.1)。
  A/B: `Invoke-RenderRegression.ps1 -RepositoryRoot <hub-integration> -Template ClusteredLightsStress -Case gpu -PerfRetries 0`
- 未検証: 窓あり起動 (Swapchain Present 経路)。検証規則で窓を出せないため hidden (Offscreen) のみ確認。codex 版では Metal の窓表示を確認済み。
- 未検証: macOS / Linux。CMake の非 Windows 分岐 (Assimp FetchContent) は codex 版から移したがこの Branch では未実行。
- Web Build: `powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Web/Build-WebPlayer.ps1 -Template StarterScene`
  (初回は Assimp を含めて数分、以後 Ninja の差分 Build)。出力 `%LOCALAPPDATA%\GameEngineVerify\web\<worktree>-<hash>\site\<Template>\`。
- Web Check: `Tools/Web/Invoke-WebCheck.ps1` (§4.0)。
