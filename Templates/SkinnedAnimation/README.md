# SkinnedAnimation (Test)

Skinned characters with fixed clips, through `PlatformerCharacterController` + `PlatformerAnimationController` (a
character standing still plays its `idleAnimation`):
- Akai + Akai_Idle, Akai + Akai_Run (in place): two instances of one FBX with different clips
- Y Bot + Akai_Idle (cross-rig clip, as in PlatformerTechDemo), Y Bot + Jumping Up
- Y Bot (back right) on an autopilot square, so it keeps blending idle ↔ run

Cases: `play` (`--play`, lockstep, frame 150) and `bind-pose` (Edit mode, no skinning applied).

Notes:
- Clips are bound per instance: `ModelData::AcquireAnimationClip(path)` imports a clip file once per model under a
  path-derived key, and each controller puts that key in its own blends.
- The bind pose (Edit mode) and the animated pose face the same way (the static vertices of skinned meshes get the
  same 180° yaw as the animation root).
- `Walking.fbx` comes from a different Mixamo skeleton ("Beta" rig, other bone frames) and tears Y Bot apart; the engine
  has no retargeting, so it is not part of this scene.
