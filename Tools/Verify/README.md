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
| `-Configuration` | `Debug` | `Debug` / `Release` |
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

A `Templates/RenderTest` project would need its own copies of those assets, because project mode resolves `Asset/` against
the project. That's only worth doing if a scene has to be authored specifically for rendering (fixed camera paths, light grids).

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
| `perfReportPath`, `perf` | Report path, plus a summary (`gpuFrameP50Ms`, `gpuFrameP95Ms`, `cpuFrameP50Ms`, `peakVramMB`, `complete`) |
| `baseline`, `perfRegressions` | Baseline used and the regressions found |
| `diagnostics` | The engine's `[diagnostics]` log lines (capture and perf results or errors) |

Older lines written by the previous script version only have the basic fields.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | Pass |
| 2 | `GameEngine.exe` not found (build first), or `-Scene` not found or ambiguous |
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
