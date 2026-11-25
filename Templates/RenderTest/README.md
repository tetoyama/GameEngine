# RenderTest (dense StaticBatch culling scene)

`Asset/Scene/Main.scene` is **generated** and not committed. Generate it first:

```powershell
python Templates/RenderTest/generate_dense_scene.py
```

Options (stable CLI; the verifier calls it with `python -I ... --out <path>` when the scene is missing): `--grid N` (default 64 → 4096 grid cubes + 3 occluder walls + ground), `--out <path>`.

Layout: the scene camera and the default editor camera both sit at (0, 5, -20) looking +z. Most of the grid
is hidden behind the occluder walls (HZB occlusion), and the sides are outside the view (frustum culling).

Use a **copy** of this folder for engine checks (the engine writes `imgui.ini` / `Logs/` into the project):

```powershell
Copy-Item -Recurse Templates/RenderTest $env:TEMP/RenderTest
python Templates/RenderTest/generate_dense_scene.py --out $env:TEMP/RenderTest/Asset/Scene/Main.scene
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 `
  -Project $env:TEMP/RenderTest -Capture $env:TEMP/rt.png -CaptureView player -PerfReport $env:TEMP/rt.json
```

Path selection for A/B: `-ExtraArguments '--static-batch-culling','cpu'` (or `gpu`, `gpu-frustum`).
