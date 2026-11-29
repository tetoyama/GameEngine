# EffectsShowcase (Test)

Effekseer reference scenes (`generate_effects_showcase.py`, stdlib only, no randomness). Effects come from the engine's
`Asset/Effect/` (project paths fall back to the engine root) and play on start with loop, so they animate only under
`--play` (lockstep: frame N is always the same simulation time).

Cases (1280x720 player view):
- `showcase`: one instance of every renderer type: Laser 01-03, Sprite (billboard / fixed / fixed-Y), Ribbon (parent /
  sword), Ring (two shapes), Track, Model (UV scroll), Distortion over colored boxes, spawn methods, turbulence. Frame 90.
  `Turbulence Material` uses a custom material (`Emissive.efkmat`), which only the DX11 fallback renderer supports
  (`--effekseer-renderer dx11`).
- `perf` (`Asset/Scene/Perf.scene`, `--variant Perf`): 48 cheap effects in front of the camera plus 48 behind it
  (off-screen), 300 perf frames. Read `gpuNamedMs` (`Player/Effekseer.Draw`, `Editor/Effekseer.Draw`) and the
  `effekseer.*` entries in `counters` of the perf report.

Switches for A/B runs (append to `Arguments`): `--effekseer-renderer dx11`, `--effekseer-update main`,
`--effekseer-cull off`, `--effekseer-batch off`. See `Docs/Design/Effekseer_Rendering.md`.
