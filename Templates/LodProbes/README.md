# LodProbes (Test)

Regression scenes for ISSUE-064: LOD groups and baked light / reflection probes.

The scenes are written by `Tools/TemplateScenes` (`build_template_scenes.ps1 -Name LodProbes`, no randomness).

| Scene | Content |
|---|---|
| `Lod.scene` | 8 x 16 `LODGroupComponent` parents on a floor (z = 4 .. 64 m). Each has three child renderers: `lod_sphere_48x24.obj` (2208 tris, white), `lod_sphere_16x8.obj` (224 tris, green), `lod_sphere_8x4.obj` (48 tris, blue). Thresholds 0.12 / 0.05 / 0.015 of the screen height, 10 % dithered cross-fade, culled below LOD2. |
| `LodStatic.scene` | The same field with every renderer marked `StaticEntityComponent` + `CullingComponent` (static-batch CPU / GPU culling chooses the level). |
| `Probes.scene` | Closed 8 x 4 x 8 m room (red left wall, green right wall) lit by one shadowless point light. A `LightProbeGroupComponent` (4 x 3 x 4 grid) and a box-projected `ReflectionProbeComponent` (64 px) read the committed bake in `Asset/Baked/Probes/`. |

| Case | What it checks |
|---|---|
| lod (+perf) | LOD selection and cross-fade. Compare its `perf.json` with lod-off for draw / triangle / frame-time savings (`render.gbuffer.regularDraws`, `render.lod.*` counters). |
| lod-off (+perf) | `--lod off`: every level-0 renderer, nothing else (the reference for the saving). |
| lod-force2 | `--lod force=2`: every group shows its last level (blue). |
| lod-static-gpu (+perf), lod-static-cpu | Static renderers. Outside the fade bands both paths pick the same level. Inside a band the GPU static-batch path hard-switches at the band centre (instances cannot dither), while the CPU path dithers both levels like `lod`, so about 1 % of pixels (the spheres currently fading) differ between the two images. |
| probes | Baked indirect light: red / green bounce on the matte sphere and pillar, the room reflected (box projected) in the chrome sphere. |
| probes-off | `--probes off`: the same scene with only the light's flat ambient and the sky environment map. |
| probes-bake | `--bake-lighting` re-bakes at frame 5 and overwrites `Asset/Baked/Probes/*` in the working copy; the log must report 48 probes and 1 reflection probe. The image should match `probes`. |

The tints make the chosen level visible in the capture; real content would use the same material on every level.
To refresh the committed bake after a lighting change: open `Probes.scene` in the editor and press *Bake Lighting* in the
Lighting diagnostics window (or run the engine with `--bake-lighting`), then commit `Asset/Baked/Probes/*` and their `.meta`.
