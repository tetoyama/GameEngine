# ClusteredLightsStress (clustered lighting stress scene)

`Asset/Scene/Main.scene` is **generated** and not committed. Generate it first:

```powershell
python Templates/ClusteredLightsStress/generate_clustered_lights_scene.py
```

Options (stable CLI; the verifier calls it with `python -I ... --out <path>` when the scene is missing):
`--columns N` / `--rows N` (default 32 x 16 = 512 stress lights), `--range R` (default 4), `--intensity I` (default 0.3),
`--spot-every N` (every Nth stress light becomes a downward spot light; default 0 = all point lights), `--out <path>`.

Layout: the pointlightscene room (floor, walls, ceiling, sky sphere, a CSM directional light with ambient, one
shadow-casting point light near the ceiling, a small shadow-caster cube) without the character, plus a grid of
unshadowed, zero-ambient colored point lights just above the floor. Only the grid lights are clustered; the CSM light and
the shadowed point light stay in the legacy `CbPerFrame` loop. The scene camera sits at (0, 5, -15) looking +z.
Models and textures resolve from the engine root (project asset fallback).

Use a **copy** of this folder for engine checks (the engine may write `imgui.ini` / `Logs/` into the project):

```powershell
Copy-Item -Recurse Templates/ClusteredLightsStress $env:TEMP/ClusteredLightsStress
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 `
  -Project $env:TEMP/ClusteredLightsStress -Capture $env:TEMP/cls.png -CaptureView player -PerfReport $env:TEMP/cls.json
```

A/B through the launch overrides (not written back to EngineConfig):
`-ExtraArguments '--clustered-lighting','Off'` (legacy loop, at most 64 packed light entries), `'BruteForce'`, `'GPU'`, `'CPU'`;
`'--clustered-heatmap'`, `'--clustered-validate'`, `'--clustered-log-stats'`. Add `'--player-view-realtime','1280x720'` to
time the Player passes every frame.
