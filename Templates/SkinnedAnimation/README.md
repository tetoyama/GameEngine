# SkinnedAnimation (Test)

Skinned characters with fixed clips, through `PlatformerCharacterController` + `PlatformerAnimationController` (a
character standing still plays its `idleAnimation`):
- Akai + Akai_Idle
- `Akai (1).fbx` + Akai_Run, in place
- Y Bot + Akai_Idle (cross-rig clip, as in PlatformerTechDemo)
- Y Bot (back right) on an autopilot square, so it keeps blending idle ↔ run

Cases: `play` (`--play`, lockstep, frame 150) and `bind-pose` (Edit mode, no skinning applied).

Notes:
- Clips are cached on the shared model under fixed names (`PlatformerIdle`, …), so every instance of one FBX plays the
  first instance's clips. Each clip under test therefore uses its own model file (`Akai (1).fbx` is a byte copy of
  `Akai.fbx`).
- `Walking.fbx` and `Jumping Up.fbx` on Y Bot tear the mesh apart, so they are not part of the baseline.
