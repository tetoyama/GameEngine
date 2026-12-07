# Tools/Verify — engine checks

`Invoke-EngineCheck.ps1` is the only supported way to launch `GameEngine.exe` for automated verification.
It runs the engine **hidden, without focus, at BelowNormal priority, inside a memory-limited Job Object**,
one engine at a time across the whole machine.

Never start `GameEngine.exe` directly from a session, and never pass `-AllowVisible` unless the user asked
for a visual check.

## Requesting a check

### Option A: ask the verifier session (preferred for integrated checks)

Send the verifier session a message with:

- the worktree path or branch (`claude/...`), and whether it needs a build
- the project (`-Project <dir>`), or none for the legacy repo-root mode
- what to look for (expected exit code, a log line, run length if not 10 s)

The verifier builds Debug x64, runs the check through the queue, and replies with pass/fail plus evidence:
exit code, peak memory, run time, active modules, and relevant log lines.

### Option B: run it yourself (quick self-checks in your own worktree)

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "<session>: <what>" [-Project <dir>] [-Seconds 10]
```

Build Debug x64 first. The call blocks while another check holds the queue; that is expected (see `queueWait`).
The last line of output is `[verify] result: {json}`, the same object that is appended to the history file.

## Parameters

| Parameter | Default | Meaning |
|---|---|---|
| `-RepositoryRoot` | repo containing the script | Worktree whose `GameEngine\x64\<Config>\GameEngine.exe` is run (cwd = this root) |
| `-Configuration` | `Debug` | **Debug only.** Any other value (for example `Release`) is refused with exit 2. Verification never runs Release; dialogs are suppressed by the engine's non-interactive mode |
| `-Project` | (none) | Passed as `--project` |
| `-Seconds` | `10` | Engine quits normally after this many seconds of main loop (`--quit-after-seconds`) |
| `-TimeoutSeconds` | `180` | Hard kill of the whole process tree after this |
| `-Profile` | `Minimal` | `Minimal`: disables `engine.llm.llama`, `engine.agentos`, `engine.audio.xaudio2`. `Default`: the project's own module set (audio still off). `Full`: no overrides |
| `-WithAudio` | off | Keep `engine.audio.xaudio2` in Minimal / Default |
| `-DisableModule <id>` | | Extra modules to disable (repeatable). Required modules are refused by the engine (exit -1) |
| `-MemoryLimitMB` | 2048 / 4096 / 8192 by profile | Job Object commit limit for the whole process tree. Hitting it kills the tree (exit 122) |
| `-MemoryBudgetMB` | `0` (off) | Fail (exit 121) if peak private bytes exceed this |
| `-KillStray` | off | Kill leftover check engines (`--hidden` / `--quit-after-*`) instead of refusing. Never touches a normally opened editor |
| `-Mode` | `Hidden` | `Background` shows a window, so it is refused unless `-AllowVisible` |
| `-Scene <name or path>` | | Start scene override (`--scene`). A bare name or a name without extension resolves against `<AssetDirectory>/Scene/` with `.scene` / `.yaml` (for example `-Scene pointlightscene`). Paths are relative to the project root, or to the repo root in legacy mode. A missing or ambiguous scene fails before launch with exit 2 |
| `-Capture <png>` | | Write a PNG of frame `-CaptureFrame` (default 120) from `-CaptureView` (`final` / `editor` / `player`) |
| `-PerfReport <json>` | | Write a perf report over `-PerfFrames` (300) frames after `-PerfWarmup` (120) frames |
| `-Baseline <json>` | | Compare the new perf report against an older one (exit 126 on regression, `-RegressionThresholdPercent` default 10) |
| `-ExtraArguments` | | Passed to the engine verbatim |
| `-Label` | | Shown in history; put your session name and what you are testing |

## Rendering evidence: captures and perf reports

The engine exits on its own once the requested capture or report has been written, so these checks finish in about
4–20 s. `-Seconds` becomes an upper bound and is raised automatically to fit the requested frames.

```powershell
# Visual: player view (scene camera, post effects, no editor UI) at frame 120
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "taa: capture" `
  -Scene Asset/Scene/pointlightscene.scene -Capture C:\tmp\taa\after.png -CaptureView player

# Compare two captures (exit 1 if more than 0.1% of pixels differ by more than 2/255; writes a red-on-gray diff)
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Compare-Capture.ps1 -Reference C:\tmp\taa\before.png -Current C:\tmp\taa\after.png -DiffImage C:\tmp\taa\diff.png

# Perf: baseline on the base branch, then the candidate against it
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "cull: base" -Scene Asset/Scene/terrain_scene.yaml -PerfReport C:\tmp\cull\base.json
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 -Label "cull: new"  -Scene Asset/Scene/terrain_scene.yaml -PerfReport C:\tmp\cull\new.json -Baseline C:\tmp\cull\base.json
```

Engine options behind these (usable with `-ExtraArguments` too):
`--scene <path>`, `--capture-frame <n> --capture-path <png> [--capture-view final|editor|player]`,
`--perf-report <json> [--perf-frames <n>] [--perf-warmup <n>]`. The engine side is one isolated helper,
`Source/GameApplication/Engine/Diagnostics/LaunchDiagnostics.*`, called once per frame just before Present from
`Engine::Run`. Nothing in the renderer was changed.

`--profile-record <json> [--profile-frames <n>] [--profile-start <n>]` (ISSUE-073) saves a Profiler recording (the
same file the editor's Window > Profiler saves and loads). With `--perf-report` it starts 8 frames before the perf
window and ends with it, so the two can be compared exactly:

```powershell
# Run from a PowerShell prompt (not `powershell -File`, which turns the -ExtraArguments array into one string).
& .\Tools\Verify\Invoke-EngineCheck.ps1 -Label "profiler parity" -Project Templates/RenderTest -PerfReport C:\tmp\prof\perf.json -ExtraArguments @('--profile-record', 'C:\tmp\prof\recording.json')
python -I Tools/Verify/Compare-ProfilerRecording.py C:\tmp\prof\recording.json C:\tmp\prof\perf.json
```

The recording stores each frame's CPU breakdown with the perf report's definitions (`cpuMs.frame` = update + draw
total - frame pacing wait, `render` = the draw sections before Present), the GPU result and the frame it arrived at,
the hierarchical markers per thread, and memory by category. The profiler itself does nothing while not recording
(one atomic load per `PROFILE_SCOPE`), so it does not change what `--perf-report` measures.

### Fixed editor layout (`imgui.ini`)

In non-interactive launches (`--hidden` / `--background`), the engine **never loads or saves `Asset/imgui.ini`**. It loads
only the read-only layout given by `--imgui-ini <file>`. The script always passes `Tools/Verify/CheckLayout.ini`, a copy
of the committed `Asset/imgui.ini`, so every check starts from the same layout and the same view sizes: player
1260x626, regardless of what an earlier run or the user's editor left in `Asset/imgui.ini`.
- Verified: emptying the working-tree `Asset/imgui.ini` left the player capture pixel-identical, and the file was not rewritten.
- `-ImGuiLayout <file>` uses another layout. `-ImGuiLayout none` uses ImGui's built-in default, in which the Play View
  window is not laid out, so `player` captures fail. Use it only for layout experiments.
- The script hashes `Asset/imgui.ini` (and the project's, with `-Project`) around the run. If either changed, it prints a
  warning and records `imguiIniChanged`. That happens with engine builds made before `--imgui-ini` support, which still save it.
- If you change the editor layout on purpose and want checks to follow it, update `CheckLayout.ini` in the same commit,
  and expect capture and perf baselines to change.

### Checks never modify the tree

- Non-interactive launches don't save `Asset/EngineConfig.yaml` or `Asset/ApplicationConfig.yaml` (`ConfigService::Shutdown`
  is skipped via `persistOnShutdown`, set in `BuiltinModules.cpp`). Reading is unchanged. Before this, a check appended new
  default keys such as `StaticBatchGpuCulling` on exit. Verified: with that key removed from the working tree, a check
  left the file byte-identical.
- The script compares the tree before and after every check, and reports any changed file as `trackedFilesChanged` with a
  WARNING. `Asset/Temp/` and `Logs/` are excluded.
  - Under git (the repo's `Asset/`, or a project inside a git work tree), it compares `git status` output. Files already
    dirty before the check are also compared by content hash.
  - For a project outside git, such as a `%TEMP%` copy, it compares every file's size and modification time.
  - Verified: a tracked file changed during the run was reported in both modes. An untouched project copy reports
    nothing, even though AgentOS writes `Logs/` there.

### Capture views

| View | Source | Use |
|---|---|---|
| `player` | `RenderSystem::m_PlayerPass->result` (after post effects), 1260x626 with the committed `Asset/imgui.ini` | **Use this for rendering work.** Pixel-identical run to run for the same scene and frame (verified: 0 differing pixels) |
| `editor` | `m_EditorPass->result` | Editor camera. Only 227x143 in the default hidden layout, so of little use |
| `final` | Swap chain back buffer before Present | The whole editor window. Contains log timestamps, so it is not pixel-stable |

The player view needs a camera in the scene, otherwise the capture fails with a message. HDR targets
(`R16G16B16A16_FLOAT`, `R11G11B10_FLOAT`) are clamped to 0..1 without tone mapping, and alpha is written as opaque.
In Edit mode the player view refreshes about once per second; the capture reads its latest output.

### Perf report (`formatVersion` 1)

- `gpuMs.frame` and one entry per `GpuPassTimingScope` that resolved (`Editor GBuffer`, `Editor Shadow`, ..., `ImGui`),
  each with `avg`, `p10`, `p50`, `p95`, `max`, `samples`. Player passes only appear when the player view rendered during the
  window (about once per second in Edit mode), so compare **Editor** passes.
- `cpuMs.frame` / `update` / `render` / `present`: from `TimeService`, excluding frame-latency waits.
- `pipelineStatsPerFrame`: D3D11 pipeline statistics (IA primitives, VS/PS invocations, clipped primitives) per frame.
  `drawCalls` is `null` because there is no draw-call counter in the renderer yet.
- `memoryMB`: peak working set, peak private bytes, and peak local VRAM (`IDXGIAdapter3::QueryVideoMemoryInfo`).
- `complete`, `measuredFrames`, `backBuffer`, `adapter`, `scene`, `project`.
- **Incomplete reports** (`complete: false`, exit 127) almost always mean `-Seconds` (`--quit-after-seconds`) ran out
  before warm-up plus the measured frames finished. Seen as 0/300 with `-Seconds 19` and 812/1500 with a slow scene.
  When `-Seconds` is omitted, the bound is just under `-TimeoutSeconds`, and the engine quits by itself as soon as the
  report is written, so **omit `-Seconds` for perf and capture runs**. When the bound was the cause, the failure text says so.
- The perf window (warm-up + measured frames) runs **uncapped** even under `--hidden`, so GPU clocks don't idle between
  frames. That is about 2 s of full load at BelowNormal priority.

### Baseline comparison (`Compare-PerfReport.ps1`, also usable on its own)

- **Judged:** per-pass GPU time, flagged only when both p10 and p50 are worse than `+threshold%` and by at least 0.02 ms;
  and peak VRAM and private memory (worse by at least 32 MB and over the threshold).
- **Shown, not judged:** `gpu frame` and `cpu frame` totals. In Debug they are dominated by CPU submission and by other
  processes; on this machine the Unity editor alone holds 20–35% of the GPU 3D engine. Identical code varied by 20–40%,
  while per-pass p50 varied by under 0.01 ms. Use `-JudgeFrameTotals` on a quiet machine.
- It warns when the scene, back-buffer size, or adapter differ, or when a report is incomplete.
- Verified: three identical runs showed no regression; the heavier `terrain_scene.yaml` against the `pointlightscene` baseline
  flagged `Editor GBuffer p50 +330%`, `vram +61%`, and `private +38%`.

### Test scenes

Use legacy mode (no `-Project`) with a repository scene, so the scene's models and textures resolve from the repo:

| Scene | Content | Suggested for |
|---|---|---|
| `Asset/Scene/pointlightscene.scene` | Room, character, 2 lights, 12 objects | Default smoke scene, TAA (static, deterministic) |
| `Asset/Scene/scene.scene` / `default_scene.yaml` | 6 lights | Clustered lighting |
| `Asset/Scene/terrain_scene.yaml` | Terrain, about 670k primitives per frame, 470 MB VRAM | GPU culling, heavy pass timings |

**Generated project scenes.** When `-Project` points at a project (a copy of a template, or the template itself) whose
scene is missing, and its root holds exactly one `generate*.py`, the check generates the scene before launching. The
missing scene is either the `-Scene` file or the manifest's `StartScene`.
- The generator runs as `python -I <generate*.py> --out <file>`. That is the contract of
  `Templates/RenderTest/generate_dense_scene.py`, which lands with the gpu-culling branch.
- It writes to `%TEMP%` first, and PowerShell then moves the file into place, because the Microsoft Store Python
  virtualizes some `AppData` writes.
- The result records `sceneGenerated: true`, `sceneGenerator`, and `sceneGenerateSeconds`.
- With no generator, a missing scene fails before launch with exit 2.

Example: a RenderTest copy with no `Main.scene` generated 4100 entities in 0.2 s, and a player capture at frame 60 passed.
That took 128 s on Debug without the gpu-culling code, so for that scene use a small `-CaptureFrame` or a larger
`-TimeoutSeconds`.

When `-Capture` or `-PerfReport` is given and `-Seconds` is not, the engine's own quit bound is set just under
`-TimeoutSeconds`. The engine exits by itself once the artifact is written, so slow scenes still reach the requested frame.

Use Debug for these checks, as everywhere in `Tools/Verify`.

### Play mode and engine log lines (`--play`, `[log]`)

- **`--play`** (engine option, pass it with `-ExtraArguments`): the start scene enters Playing on the first update, through
  the normal Play path (TempSave, then `StartAll`). Scripts, physics, and animation run. Without the flag, a Debug editor
  build stays in Edit mode, as before.
- In a non-interactive launch (`--hidden` / `--background`), `--play` also **locksteps time**: each frame runs exactly one
  fixed step, and `Update` gets the fixed delta instead of wall-clock time. A capture at frame N is the same simulated
  time on every run, however slow the machine or the queue is.
- **Engine log on stderr:** in non-interactive launches, `DebugLogService` messages at Info and above are also written to
  stderr as `[log] <level> <function>: <message>`. `Invoke-EngineCheck.ps1` already keeps stderr in `logPath`, so a check
  can grep for them.
- **Physics contact logging:** `PhysicSystem: LogContactEvents: true` in a project's `EngineConfig.yaml` turns on the
  Begin/End contact and trigger log (the same switch as the checkbox in the PhysicSystem settings UI). With `--play` it
  appears as `[log] info PhysicSystem::LogLastStepContactEvents: [Physics] step N Contact|Trigger Begin|End ...`.
- Example: `Templates/CharacterPhysics` runs a scripted character (`PlatformerCharacterController` `Autopilot`) with
  `--play`, and its Verification case lists regexes under `ExpectLog` that must match lines in that log.
  `Invoke-RenderRegression.ps1` does not check `ExpectLog` yet (unknown keys are ignored).

## Render regression suite (`Invoke-RenderRegression.ps1`)

A Graphics Test Framework–style runner over the template contract in `Templates/README.md`. Every
`Templates/<Name>/Template.yaml` with a `Verification:` list is a set of test cases.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1                      # all templates
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template ClusteredLightsStress -Case heatmap
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-RenderRegression.ps1 -Template RenderTest -Accept   # take as baseline
```

**Per case:**
1. The template is copied into the run's work folder, so the repo's template is never touched.
2. `Invoke-EngineCheck.ps1` runs it: Debug only, hidden, through the shared queue, low memory. `Scene`, `CaptureView`,
   `CaptureFrame`, `Arguments`, and `PerfFrames` come from the case. A missing generated scene is produced by the
   template's `generate_*.py`.
3. The results are compared with `%LOCALAPPDATA%\GameEngineVerify\baselines\<Template>\<Case>\`:
   - `capture.png`: `Compare-Capture.ps1` with the case's `PixelTolerance`. A regression if more than
     `-MaxDifferentPercent` (0.1) of the pixels differ, or if the size changed.
   - `perf.json` (only when `PerfFrames > 0`): `Compare-PerfReport.ps1 -Judge PassP50`. A regression if any GPU pass's
     p50 is worse by more than `-PerfThresholdPercent` (10) and by at least 0.02 ms. Frame totals and memory are shown, not judged.
     **A perf regression must reproduce:** the case's perf is re-measured `-PerfRetries` (1) more time(s), and only a
     regression that shows up again counts. The GPU is shared (the user's Unity editor, other sessions). In testing,
     unchanged code once gave `Player Lighting p50 2.56 → 10.3 ms`, which did not reproduce on retry. A real change
     (`--clustered-lighting BruteForce` against a GPU baseline) gave +133%, then +311% on the re-measure, and was reported.

**Statuses:**

| Status | Meaning |
|---|---|
| `pass` | Everything matched the baseline |
| `new` | No baseline yet. Not a failure; run with `-Accept` once the image looks right |
| `regression` | The image or a pass's p50 is worse than the baseline |
| `fail` | A log assertion failed (`ExpectLog` pattern missing, or a `RejectLog` pattern matched). Never accepted as a baseline |
| `error` | The engine check failed: no capture, an incomplete perf report, a crash, or a timeout. See `check.log` |
| `accepted` | `-Accept` stored this run as the baseline (only when the engine check succeeded) |

Exit 0 when every case is `pass`, `new`, or `accepted`; 1 when any case is `regression`, `fail`, or `error`; 2 on a usage error
(unknown template or case, a template without `Verification`, an unparsable `Template.yaml`, or a bad `CaptureView`).

**Verified:**
- First run → all `new` (exit 0); `-Accept` → `accepted`.
- Unchanged re-run → `pass`, pixel-identical.
- Adding `--clustered-heatmap` → image `regression` (100% of pixels differ, PSNR 12 dB, exit 1).
- BruteForce → perf `regression` with an identical image.
- An unknown template or case, or a template without `Verification` → exit 2.
- RenderTest (dense, Debug) takes about 65–110 s for a capture at frame 30. Capture plus 120 perf frames exceeded the
  300 s default timeout, so keep its `PerfFrames` small.

**Output:** `%LOCALAPPDATA%\GameEngineVerify\regression\<yyyyMMdd-HHmmss>\`, never in the repo. It holds:
- `report.html`: a summary table, plus per case the baseline, current, and diff images side by side, the per-pass p50
  table, and notes;
- `summary.json`;
- `<Template>\<Case>\current.png`, `baseline.png`, `diff.png`, `perf.json`, and `check.log`.

The console prints a table and the report path; the last line is `[regression] result: {json}`. Baselines carry
`baseline.json` (time, commit, arguments). Baselines are per machine (GPU and driver), so accept on the machine that compares.

**Extra case keys:**
- `ExpectLog: ['<regex>', ...]`: each regex must match at least one `[log] ...` line in the engine's stderr log, which
  is copied to `<Case>\engine.log`. A failure lists the missing patterns and how many `[log]` lines were searched.
- `RejectLog: ['<regex>', ...]`: none may match. A failure shows the first matching line. Example:
  `RejectLog: ['.autopilot. t=[0-9.]+ airborne']` for "never airborne".
- Regexes are .NET syntax and validated up front (exit 2 on a bad one). Keep them free of commas and brackets, or quote
  them, so they stay a plain flow list.
- `GeneratorArguments: [...]`: passed to the template's `generate_*.py`, before `--out`. `Scene` is required with it,
  and the generated file is written to that path, so each case gets its own variant. For example,
  `Scene: Asset/Scene/SSAO.scene` + `GeneratorArguments: [--variant, SSAO]`. The case's scene is deleted from the fresh
  copy first, so the variant is always regenerated. `Invoke-EngineCheck.ps1 -GeneratorArguments` does the same for a single check.
- Verified: CharacterPhysics `autopilot` (4 ExpectLog patterns) → accepted. A case with a missing pattern plus
  `RejectLog` on `airborne` → `fail`, listing both and not accepted. PostEffects `nopost` / `ssao` variants each
  generated their own scene, and their captures differ by 57.7% of pixels.

**`--play` in checks:**
- Non-interactive launches redirect the Play-start temp save, and the matching restore on Stop, from the tracked
  `Asset/Temp/` to a per-process `%TEMP%\GameEngine\play-<pid>\`, which is deleted when the process exits
  (`SceneManager::TempSaveDirectory()`).
- Save and restore behave exactly as in the editor: Stop restores the pre-Play scene, which the automation bridge's
  `play_stop` relies on. The tracked `Asset/Temp/TempSave.yaml` and `Temp_*.yaml` stay untouched.
- The engine logs `非対話起動のため一時保存先を Asset/Temp ではなく ... にします`.
- An earlier version (86fec379) skipped the save and restore entirely, which broke Stop; fixed.
- Verified: `automation_selftest.py` passes, `git status Asset/Temp` is clean after a `--play` check, and the temp folder
  is gone after exit. Long `--play` cases (for example 450 frames of CharacterPhysics in Debug, about 300 s
including load) set a longer timeout in the case itself: `TimeoutSeconds: 600` (CharacterPhysics/autopilot does).

**`Template.yaml` parsing** is a tolerant YAML subset:
- maps, block lists, lists of maps, flow lists (`[a, b]`), quoted or unquoted strings, and `#` comments;
- unknown keys are ignored;
- `Arguments` can be a flow list or a block list.

Case defaults: `Scene` = the project's StartScene, `CaptureView` = `player`, `CaptureFrame` = 120, `PerfFrames` = 0
(no perf), `PixelTolerance` = 2, `TimeoutSeconds` = the runner's `-TimeoutSeconds` (300). That is the engine-run
timeout per case, and queue waiting doesn't count toward it. `-TemplatesRoot` and `-BaselineRoot` point the runner elsewhere (used for its self-test).

## Portable Player check (`Tools/Portable/Invoke-PortableCheck.ps1`) — run after every merge

The SDL_GPU backend and the portable player are built only by CMake, not by `GameEngine.sln`. An RHI interface change
can pass the editor build and the render regression but still break the portable build. Example: an extra parameter on
`IRHICommandList::UpdateBuffer` caused `error C3668` in `SDLGPUBackend.cpp`. **After merging into the integration
branch, run this check in addition to the editor checks:**

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Portable/Invoke-PortableCheck.ps1
```

1. `Build-PortablePlayer.ps1`: Debug CMake build of `GameEnginePlayer` and `GameEngineAssetPacker`, always `--clean-first`.
   - It configures through an ASCII junction under `%LOCALAPPDATA%\GameEngineVerify\portable\`, because CMake crashes on
     the OneDrive `ドキュメント` path.
   - It needs the Vulkan SDK (dxc, spirv-cross) and SDL3. SDL3 comes from `<main checkout>\build-portable-dependencies\SDL3-*`,
     or CMake fetches it.
2. `Invoke-PortableCapture.ps1 -Gate`:
   - Packs `StarterScene` and `MaterialGallery` into `.gepak` files.
   - Runs the player through `Invoke-EngineCheck.ps1 -Executable GameEnginePlayer.exe`, so the queue, job object and
     window detector are the same as for the editor.
   - Captures with Vulkan and D3D12, and compares with the D3D11 render-regression baselines.
   - The portable renderer is a different implementation (single shadow map instead of CSM, and so on), so exact matches
     are not expected. `-Gate` fails only when the differing-pixel share exceeds the known gap. As measured on 2026-11-30,
     StarterScene differs by 0.69% (limit 1.0%) and MaterialGallery by 3.86% (limit 4.5%). Vulkan and D3D12 agree within 1/255.
   - The limits live in `-GateLimits`. Revisit them when the D3D11 baselines are re-accepted.

Exit 0 means pass. Exit 1 means a build failure, a player failure, a limit exceeded, or a missing baseline. The last line
is `[portable-check] result: {json}`. It takes about 2–3 minutes.

## Startup time (`Measure-Startup.ps1`) — optional

Measures startup per stage and checks it against `Tools/Verify/startup-budgets.json` (ISSUE-095). Run it when you
touch module registration, `Engine::Initialize`, system initialization, scene loading, shaders, or the asset database.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Measure-Startup.ps1                       # 4 scenarios x 5 runs (about 3 min when the queue is free)
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Measure-Startup.ps1 -Scenario editor-empty -Runs 3
```

- **Engine side:** `Source/GameApplication/Engine/Diagnostics/StartupTimeline.*`.
  - Times are ms since **process creation** (`GetProcessTimes`), so they include DLL loading and static initialization before `WinMain`.
  - Milestones: `main`, `modulesRegistered`, `engineInitialized`, `sceneLoaded`, `firstFrame`, `interactive`. The player
    also has `deviceCreated`. "Interactive" is the first Present after the start scene is loaded and no scene load is
    pending; with `--play`, it is also after play has started (`StartAll`).
  - Nested stages: `modules.register` with one `module.<id>` per module; `engine.initialize` with `init.<stage>`;
    `system.initialize.<System>` and `system.decode.<System>`; `render.materialShaders`; `scene.load`; and
    `frameN.update/draw/present` until interactive.
  - Cold/warm values:
    - `shader.material.compiled`: 0 means the material shader cache was hit.
    - `assetDatabase.assets` / `metasCreated` / `refreshMs`.
    - `resource.<Type>.loads` / `.ms`.
  - Recording stops at interactive. Later scene loads and hot reloads don't change the report.
- **Outputs:**
  - `--startup-report <json>` writes `{"formatVersion": 1, "startup": {...}}` and quits right after the interactive frame.
  - `--perf-report` reports gain the same `startup` object.
  - Every launch logs one line: `startup: interactive N ms (pre-main, modules, init, scene, first frame); top self: ...`.
  - The portable player supports the same `--startup-report`. Under `--hidden` it has no swap chain, so its
    interactive milestone is the first offscreen frame.
- **Scenarios:**
  - `editor-empty`: a copy of `Templates/BlankProject`.
  - `editor-big`: the repo in legacy mode with `Asset/Scene/pointlightscene.scene`.
  - `editor-play`: a copy of `Templates/CharacterPhysics` with `--play`.
  - `player`: `GameEnginePlayer.exe` with D3D12 and a StarterScene `.gepak`. It is skipped if the player isn't built.
  - `editor-dense`: opt-in, `Templates/RenderTest`.
  - Each launch goes through `Invoke-EngineCheck.ps1`: hidden, queued, Debug only. The default `-Profile` is `Default`,
    the project's own module set with audio off.
- **Budgets:** `target` is the Godot-level goal; a miss is shown, and fails only with `-EnforceTargets`. `guard` is
  about 2x the baseline median; exceeding it is exit 1. Metric names are milestones or `stage:<name>`, judged on the median.
- **Output:** per-run JSON and `summary.json` under `%LOCALAPPDATA%\GameEngineVerify\startup\<stamp>\`. The last line is
  `[startup] result: {json}`.

Baseline (Debug x64, 2026-12-07, 5 runs, warm caches; ms since process start):

| Scenario | main | modules | engine init | scene loaded | interactive median / p90 |
|---|---|---|---|---|---|
| editor-empty | 129 | 352 | 1010 | 1110 | **1206 / 1291** |
| editor-big | 21 | 292 | 913 | 1795 | **1879 / 1930** |
| editor-play | 145 | 386 | 1094 | 2001 | **2204 / 3854** |
| player (D3D12) | 41 | 82 (device 779) | — | 1186 | **1189 / 1505** |

Largest stages (median self time):
- **Editor:**
  - `scene.load`: 860–910 ms with real models. `resource.ModelData` is about 510–570 ms of that, all Assimp in Debug.
  - `module.engine.core.resource`: about 240 ms. This is the asset database scan of 219 assets, project plus engine
    root. With a cold OS file cache it measured **1.8 s**.
  - `init.graphics`: about 225 ms (D3D11 device and swap chain).
  - `render.materialShaders` (`system.decode.RenderSystem`): about 175 ms on a cache hit. It reads and hashes the
    shader sources and creates 12 pixel shaders.
  - `frame1.update` with `--play`: about 170 ms (`StartAll`).
- **Player:** `scene.resources` about 390 ms, `player.device` about 350 ms, and `player.platform` (SDL init and window)
  about 340 ms.
- **Noise:** the shared machine makes p90 noisy, up to 1.7x the median in `editor-play`. Compare medians, and re-run
  before acting on a single guard failure.

After ISSUE-096 (Debug x64, 2026-12-08). Interactive medians in ms, with before and after measured back to back on
the same machine. Before is the ISSUE-095 build, which doesn't include the ISSUE-064 LOD/probe changes. The guards in
`startup-budgets.json` are about 2x the after column.

| Scenario | before | after |
|---|---|---|
| editor-empty | 839 | 533 |
| editor-big | 1342 | 1148 |
| editor-play | 1527 | 1424 |
| player (D3D12) | 907 | 651 |

- **Model import cache:**
  - Post-processed Assimp scenes are cached as `<project>/Library/ImportCache/Models/*.assbin`. `Library/` is ignored by
    git; delete it to rebuild the cache.
  - Each cache file has a trailer with mesh names and embedded texture file names, because this Assimp version's assbin
    doesn't store them.
  - A model whose round trip doesn't match gets a `.nocache` marker and is always imported from source.
  - Set `GE_DISABLE_IMPORT_CACHE=1` to turn the cache off.
  - Values: `importCache.model.hits` / `cooked` / `uncacheable`.
- **Asset database:**
  - `.meta` files in the canonical `SerializeMeta` form skip yaml-cpp.
  - Reads run in parallel, and the startup refresh runs in the background as stage `assetDatabase.refresh`. Queries wait
    for it to finish.
- **Material shaders:** existing `.cso` pixel shaders are created in parallel. An unchanged `ShaderCompileCache.yaml`
  isn't rewritten.
- **Player:**
  - `scene.prefetch` parses the scene and decodes meshes and textures on worker threads, while `player.platform` and
    `player.device` run.
  - Gamepad subsystem init is deferred to the second frame.
- **Still large:**
  - `resource.ModelData` is about 370–380 ms even with cache hits. Most of it is the engine-side model setup and texture
    decode after Assimp, for example the 22 MB embedded sky texture.
  - `init.graphics` is about 180 ms (D3D11 device).
  - `play.tempSave` is about 100 ms of `frame1.update` with `--play`.

## Layering check (`Test-ServiceLayering.ps1`)

`Source/GameApplication/Service` is the lowest layer (Service → Engine → Editor / AgentOS / Game). This script fails if
any file under `Service/` includes a header from a higher layer: `Engine/` (including `Engine/Editor`), `AgentOS/`,
`Game/`, the app files directly in `Source/GameApplication/`, or `Source/Player/`. No build and no engine run; it takes
a few seconds, so run it whenever you touch `Service/`.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Test-ServiceLayering.ps1
```

- Includes are resolved like MSVC does for `GameEngine.vcxproj` (next to the file for `"..."`, then the include
  directories in project order). `Engine` and `Engine/Scene` come before `Service` in that list, so a short spelling
  such as `"Project/ProjectPaths.h"` can land in Engine without looking like it; the report shows the resolved file.
- Exit 0 = clean, 1 = violations (one line each: `file:line: #include ... -> resolved path`), 2 = no `Service` folder.
- Fix a violation by inverting the dependency, not by changing the spelling: pass a callback or interface from the
  upper layer (examples: `ImGuiServiceHooks`, `LLAMAServiceContext::loadModel`), or move a self-contained type down
  into `Service` (example: `Service/Project`).
- CI: `.github/workflows/service-layering.yml` runs it on changes under `Service/`.

## Smoke tests (`Invoke-SmokeTest.ps1`)

Use this instead of building and running `Tests/*.exe` by hand. A Debug CRT `abort()` / `assert` dialog from a test is a
real window on the user's desktop and takes focus.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test CullingVisibilitySetSmokeTest
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test "Culling*,RHISmokeTest" -Label "gpu-culling: cpu path"
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Suite ci
```

- `-Test` accepts names (`Tests/<Name>.cpp`), wildcards, paths relative to `Tests/`, or absolute `.cpp` paths.
  Separate several with commas; with `powershell -File`, an array arrives as one comma-joined string anyway.
  `-Suite ci` runs the list in `.github/workflows/core-smoke-tests.yml`.
- **Debug only.** There is no Release option. Dialog suppression comes from the `NoCrtDialogs.h` forced include, not from
  the build configuration, so asserts stay on. Both Debug CRTs are allowed (`/MTd`, `/MDd`). `-ExtraCompileArgs` that would
  leave Debug (`/MT`, `/MD`, `/LD`, `/O1`, `/O2`, `/Ox`, `/GL`, `/DNDEBUG`, `/U_DEBUG`, ...) are refused with exit 2. `/Od` is allowed.
- **Build:** the same `cl` flags as CI (`/nologo /utf-8 /std:c++20 /EHsc /W4`, the same `/I` list,
  `d3d11.lib dxgi.lib user32.lib`), plus `/FI Tools/Verify/NoCrtDialogs.h`.
  - **Dependencies are detected per test**, by scanning the test's `#include`s recursively (its own directory plus the `/I` list):
    - yaml-cpp reached directly or through engine headers: build with **`/MDd`** and link `Backends/yaml-cpp/yaml-cppd.lib`.
      That lib is built `/MDd` (`RuntimeLibrary=MDd_DynamicDebug`), so `/MTd` cannot link it.
    - `<d3dcompiler.h>`: link `d3dcompiler.lib`.
    - Otherwise `/MTd`, as in CI.
    The chosen CRT and the added libraries are printed on each test line (`PASS Foo ... /MDd yaml-cppd.lib`) and recorded
    as `crt` / `autoLibraries` in history. An explicit `/MTd` or `/MDd` in `-ExtraCompileArgs` overrides the choice.
    The scan ignores `#ifdef`, so it errs toward linking more, which is harmless.
  - **Per-test sources and libraries:** declare them in the test file itself, so the runner (not the test) compiles them:
    ```cpp
    // smoke: sources Source/GameApplication/Backends/ImGui/imgui.cpp Source/GameApplication/Backends/ImGui/imgui_draw.cpp
    // smoke: sources Source/GameApplication/Backends/ImGui/imgui_tables.cpp Source/GameApplication/Backends/ImGui/imgui_widgets.cpp
    // smoke: libs ole32.lib
    ```
    - Paths are relative to the repo root; wildcards are allowed (`Source/.../imgui*.cpp`). Several lines are fine.
    - The sources are compiled as extra translation units, with the same flags and the forced `NoCrtDialogs.h`, and
      their includes count toward the yaml / d3dcompiler detection.
    - A path that matches nothing fails the test with `smoke: sources not found`. The test line shows `+N TU`, and
      history records `extraSources`.
    - Verified: a copy of `CullingBoundsSourcePrioritySmokeTest` with its four `#include "Backends/ImGui/imgui*.cpp"`
      lines replaced by this directive builds and passes.
    - `// smoke: memory <MB>` and `// smoke: timeout <seconds>` raise the Job memory limit / timeout for that test
      (lower bounds; a larger `-MemoryLimitMB` / `-TimeoutSeconds` wins). Used by `OptInModuleSmokeTest`, which
      launches `GameEngine.exe --hidden` itself (serialized on `Global\GameEngineVerifyQueue`; skipped when the engine
      is not built, as in CI).
  - `-ExtraCompileArgs` adds sources, `/D`, or libraries. Tests that need engine TUs (`ComponentType::s_nextID`,
    `project::ResolveAssetFsPath`, ImGui, ...) still fail to link standalone; that is tracked separately.
  - MSVC is found with vswhere, and the `vcvars64` environment is cached in `%LOCALAPPDATA%\GameEngineVerify\bin`. Output goes to
    `%LOCALAPPDATA%\GameEngineVerify\smoke\<worktree>-<hash>\`, never into the repo.
  - Compiles run at BelowNormal priority with English cl diagnostics (`VSLANG=1033`). Linker output is decoded with the OEM
    code page, so Japanese `link.exe` messages are readable. `-NoBuild` reruns the existing exe.
- **`NoCrtDialogs.h`** (force-included, never `#include` it yourself) runs from the CRT initializer table `.CRT$XCT`, before
  the test's own static initializers. It sets `SetErrorMode` (no WER, no critical-error boxes),
  `_set_abort_behavior(0, ...)`, and `_set_error_mode(_OUT_TO_STDERR)`. In Debug it also installs a `_CrtSetReportHook2`
  that prints `[CRT assert] ...` / `[CRT error] ...` to stderr and `_exit(3)`s, so a failed `_ASSERTE` cannot continue.
- **Run:** through the same native runner as engine checks: hidden (`SW_HIDE`, `CREATE_NO_WINDOW`), BelowNormal, a Job
  Object with `-MemoryLimitMB` (default 1024), `-TimeoutSeconds` (default 120), kill-on-close, and no WER on unhandled
  exceptions. The working directory is the repo root.
- **Window guard:** a visible window or a foreground change owned by the test is a failure, **and the process tree is killed
  immediately** (exit `0xE0EC0002`), so nothing stays on screen. Without the header, a CRT dialog was killed within 0.03 s
  in testing. With it, no dialog is created at all. The same immediate kill now applies to engine checks.
- Tests run one at a time under the `Global\GameEngineSmokeQueue` mutex, which is separate from the engine queue, so
  smoke runs don't wait behind engine checks.

Behaviour verified with synthetic tests:

| Case | Result |
|---|---|
| pass | exit 0 |
| `abort()`, `assert`, `_ASSERTE`, uncaught exception | exit 3; the message is in the tail (`Assertion failed: ...` / `[CRT assert] ...`), no dialog |
| null dereference | `0xC0000005`, no WER dialog |
| infinite loop | killed at the timeout (exit 124) |
| runaway allocation | killed at the job memory limit |

Output: one line per test (`PASS` / `FAIL name exit=... compile=...s run=...s`), the last `-TailLines` (20) lines of the
test's stdout and stderr, or the compiler errors on a compile failure, then the log path. The last line is
`[smoke] result: {"kind":"smoke-summary",...}`. Exit 0 = all passed, 1 = any failed (compile included),
2 = MSVC or a test not found, 125 = smoke queue timeout.

History (`history.jsonl`): one line per test with `kind: "smoke"`, `test`, `source`, `status`, `exitCode`, `failures`,
`compileSeconds`, `runSeconds`, `timedOut`, `memoryLimitHit`, `peakWorkingSetMB`, `peakPrivateMB`, `priorityClass`,
`visibleWindow`, `focusViolation`, `violations`, `tail`, `logPath`, and `compileLogPath`. Engine checks now write
`kind: "engine"`.

## What "hidden and unfocused" means here

- The engine gets `--hidden`, and is created with `SW_HIDE`, `CREATE_NO_WINDOW`, and `STARTF_FORCEOFFFEEDBACK` (no busy cursor).
- In non-interactive mode the engine suppresses SetForegroundWindow, fullscreen, ImGui multi-viewport windows,
  modal dialogs (MessageBox, file dialogs, exit confirmation), CRT assert dialogs, and WER crash dialogs (`Source/main.cpp`).
- While it runs, the script watches with a WinEvent hook (`EVENT_OBJECT_SHOW`, `EVENT_SYSTEM_FOREGROUND`, so even a
  one-frame flash is caught) plus EnumWindows / GetForegroundWindow polling every 100 ms, over every process in the job.
  Any visible window is `visibleWindow`, any foreground change is `focusViolation`. Both fail the check (exit 120).
- `Test-WindowDetector.ps1` self-tests the detector without the engine: a child creates an off-screen, non-activating
  1x1 window, which must be reported as `visibleWindow` with no `focusViolation`.

## Result fields (`%LOCALAPPDATA%\GameEngineVerify\history.jsonl`, one JSON object per line)

| Field | Meaning |
|---|---|
| `status`, `exitCode` | `pass` / `fail`, and the script's exit code (table below) |
| `engineExitCode` | Raw engine exit code (hex). `0xE0EC0001` = killed for the memory limit, `0x0000007C` = killed for the timeout |
| `failures` | Human-readable reasons, for example `memoryLimit: ...` or `visibleWindow: ...` |
| `label`, `repository`, `configuration`, `project`, `mode`, `seconds` | What ran |
| `profile`, `disabledModules`, `activeModules` | Requested overrides, and the module order the engine actually resolved (from its stderr) |
| `queueWait` | Seconds spent waiting for other checks |
| `runSeconds` | Process start to exit. Startup cost = `runSeconds - seconds` |
| `firstWindowSeconds` | When the engine's (hidden) window was created |
| `shaderCacheMiss` | `Source/Shader/AutoGen/ShaderCompileCache.yaml` changed during the check, meaning runtime shader permutations were recompiled (slow startup). A warning is printed, but the check does not fail |
| `cpuSeconds`, `processes`, `priorityClass` | Job CPU time, number of processes in the job, observed priority (expect `BelowNormal`) |
| `peakWorkingSetMB`, `peakPrivateMB` | Peaks sampled every 100 ms over the job (private also includes the Job's own peak commit) |
| `memoryLimitMB`, `memoryLimitHit`, `memoryLimitSource`, `memoryLimitAt` | Job limit, whether it fired, how it was detected, and when |
| `memoryBudgetMB`, `budgetExceeded` | Optional budget check |
| `timedOut` | Hard timeout fired |
| `focusViolation`, `visibleWindow`, `violations` | Window and focus monitor results, with window class and title and time |
| `pid`, `logPath` | Engine pid and its captured stdout/stderr (`%LOCALAPPDATA%\GameEngineVerify\logs\`, last 200 kept) |
| `scene`, `capturePath`, `captureView`, `captureFrame`, `captureOk` | Capture request and whether the PNG was written |
| `sceneGenerated`, `sceneGenerator`, `sceneGenerateSeconds` | Whether the project's scene was generated by its `generate*.py` before launch |
| `trackedFilesChanged` | Files under `Asset/` or the project that the check changed (should be empty) |
| `imguiLayout`, `imguiIniChanged` | Layout file passed with `--imgui-ini`, and any `imgui.ini` the run modified (should be empty) |
| `perfReportPath`, `perf` | Report path, plus a summary (`gpuFrameP50Ms`, `gpuFrameP95Ms`, `cpuFrameP50Ms`, `peakVramMB`, `complete`) |
| `baseline`, `perfRegressions` | Baseline used and the regressions found |
| `diagnostics` | The engine's `[diagnostics]` log lines (capture and perf results or errors) |

Older lines written by the previous script version only have the basic fields.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | Pass |
| 2 | `GameEngine.exe` not found (build first), `-Scene` not found or ambiguous, or `-Configuration` other than Debug |
| 3 | Refused: `-Mode Background` without `-AllowVisible` |
| 4 | Refused: a leftover check engine is still running (rerun with `-KillStray`) |
| 120 | A window became visible or took the foreground |
| 121 | Peak private bytes over `-MemoryBudgetMB` |
| 122 | Job memory limit reached; the process tree was killed |
| 124 | Timeout; the process tree was killed |
| 125 | Gave up waiting for the queue (`-QueueTimeoutSeconds`) |
| 126 | Perf regression against `-Baseline` |
| 127 | A requested capture or perf report was not written, the report is incomplete, or the engine logged a `[diagnostics] ... FAILED` line (for example a `--scene` file passed through `-ExtraArguments` that doesn't exist) |
| other | The engine's own exit code (for example `-1` for a fatal init error, such as a refused `--disable-module`) |

Precedence when several apply: 122 > 124 > 120 > 121 > engine exit code > 127 > 126.

## Notes

- Startup is about 1 s on top of `-Seconds` (Debug, merged `feature/hub-platform`). The runtime shader permutation cache
  (`Source/Shader/AutoGen/ShaderCompileCache.yaml`) is keyed on content hashes and engine-relative paths, and the
  regenerated `.cso` files are committed. A cache miss (for example after editing shader sources) recompiles 12 uber-shader
  permutations serially, which takes about 100 s. The script reports it as `shaderCacheMiss` and prints a warning.
- The LLM model is loaded lazily (AgentOS `EnsureLlmReady` on the first agent request), so a startup check never loads
  a `.gguf`, even with `-Profile Full`. AgentOS does start a background code-index rebuild over `Source/`
  (`buildCodeIndexOnStart`), and it writes `Logs/AgentOS/*.db` (inside the project when `--project` is used).
  Minimal skips both, which roughly halves CPU in legacy mode. The memory difference at startup is within noise.
- Running the engine writes `Asset/imgui.ini` and `Source/Shader/AutoGen/*` in the worktree. Do not commit them.
