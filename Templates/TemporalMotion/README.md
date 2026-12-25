# TemporalMotion (Test)

TAA and velocity reference. Thin geometry (5 cm fence slats, 2 cm wires against the sky, a lattice tower), boxes swept
sideways close to the camera by `PlatformerMovingPlatform`, and thin blades spun by `PlatformerCoin`.

Cases (all 1280x720, player view):
- `taa-on-motion` / `taa-off-motion`: `--play` (objects move, lockstep time) plus `--taa-verify-motion` (frame-indexed
  camera strafe and pan), captured at frame 90. Same pose in both, so the pair isolates TAA.
- `taa-on-static`: Edit mode, no motion, TAA converged at frame 120.

The camera aims about 20° right because the verify-motion pan turns left by 0.004 rad per frame. `Asset/Scene/Main.scene`
is written by `Tools/TemplateScenes` (no randomness).
