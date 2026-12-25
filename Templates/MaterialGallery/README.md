# MaterialGallery (Test)

Shading reference: one sphere per material setting, under the Daylight sky (environment map) and one CSM sun.

| Row (bottom → top) | Content |
|---|---|
| 1–4 | PBR, metallic 0 / 0.33 / 0.67 / 1, roughness 0 → 1 left to right (8 columns), copper albedo |
| 5 | Toon (left 4) and RimToon (right 4) |
| 6 | PBRToon (left 4) and Unlit (right 4) |

`Asset/Scene/SurfaceMaps.scene` shows the `TextureComponent` maps and layers: emissive map, normal strength 0 and 2.5, roughness map, snow on
up-facing sides, three layers through a mask, overlay + multiply. The far row is static (batched), the near row moves; both must look the same.

`Asset/Scene/MaterialGraphs.scene` shows the material graphs in `Asset/MaterialGraph`: lava, moss that follows the slope, tiles (one graph, two
colours), dissolve, energy cells, HLSL code, wet ground. In front, a half transparent graph and plain glass. The pillars are batched.

`Asset/Scene/GlassAndPanels.scene` adds glass that reads the picture behind it (`Glass.matgraph`: a ball that bends it, a frosted block) and UI
panels: rounded corners, blur, pictures, a tint and a nine-slice frame.

`Asset/Scene/Main.scene` is edited in the editor. Camera: (0, 4.1, -10) looking at the grid centre.

What to look for: IBL reflections only on metallic > 0 (the PBR shader skips the environment term at metallic 0), the
specular highlight widening with roughness, NPR bands and rims. Faces turned away from the sun are black because the
lighting loop skips ambient when N·L ≤ 0 (see the template suite notes in `Templates/README.md`).
