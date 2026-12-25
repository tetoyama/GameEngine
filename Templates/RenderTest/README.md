# RenderTest (dense StaticBatch culling scene)

The scenes are committed. They are written by the C++ tool in `Tools/TemplateScenes`; to write them again:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/TemplateScenes/build_template_scenes.ps1 -Name RenderTest
```

Layout: the scene camera and the default editor camera both sit at (0, 5, -20) looking +z. Most of the grid
is hidden behind the occluder walls (HZB occlusion), and the sides are outside the view (frustum culling).

Use a **copy** of this folder for engine checks (the engine writes `imgui.ini` / `Logs/` into the project):

```powershell
Copy-Item -Recurse Templates/RenderTest $env:TEMP/RenderTest
powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-EngineCheck.ps1 `
  -Project $env:TEMP/RenderTest -Capture $env:TEMP/rt.png -CaptureView player -PerfReport $env:TEMP/rt.json
```

Path selection for A/B: `-ExtraArguments '--static-batch-culling','cpu'` (or `gpu`, `gpu-frustum`).
