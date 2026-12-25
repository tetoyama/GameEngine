# ShadowCascades (Test)

A 220 m ground strip with pillar pairs every 8 m and a low sun, so pillar shadows cross the strip in all four CSM cascades
(ShadowDistance 160). Near the camera: a 12° grazing ramp, a 8 cm thin wall and a contact sphere (acne, peter-panning,
leaking). Left: a shadow-casting point light in an open box with a cube and a sphere. Right: a shadow-casting spot light
over a sphere on a pedestal.

`Asset/Scene/Main.scene` is written by `Tools/TemplateScenes` (no randomness). The case also writes
a perf report (300 frames) for the shadow passes. Cascade colouring (`LIGHTING_DEBUG_FLAG_SHOW_CSM_CASCADES`) is only
reachable from the editor UI today; a launch option for it would make cascade seams directly visible in the capture.
