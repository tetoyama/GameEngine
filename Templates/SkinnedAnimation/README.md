# SkinnedAnimation (Test)

Skinned characters with fixed clips, through `PlatformerCharacterController` + `PlatformerAnimationController` (a
character standing still plays its `idleAnimation`):
- Akai + Akai_Idle, Akai + Akai_Run (in place): two instances of one FBX with different clips
- Y Bot + Akai_Idle (cross-rig clip, as in PlatformerTechDemo), Y Bot + Jumping Up
- Y Bot (back right) on an autopilot square, so it keeps blending idle ↔ run

Cases: `play` (`--play`, lockstep, frame 150) and `bind-pose` (Edit mode, no skinning applied).

Case `animator` (`--play`, lockstep, frame 150) uses `Asset/Scene/Animator.scene`, written by
`Tools/TemplateScenes` (the other cases keep `Main.scene`). Four Y Bots, each with an
`AnimatorComponent` (`.animator` asset in `Asset/Animator/`) and an `AnimatorTimelineDriver` that sets parameters at
fixed times and logs snapshots, so transitions are deterministic in lockstep:
- Locomotion: 1D blend tree Idle/Run on `Speed` with `Footstep` events, `Jump` trigger at t=1.5 → `Jump` (event
  `JumpApex`, Float 1.5, received by the driver through `OnAnimationEvent`), exit time 0.9 back to `Locomotion`
- Directional: 2D Freeform Directional blend tree on `MoveX` / `MoveY`
- Layers: base Idle, "Upper Body" override layer masked to `mixamorig:Spine` (weight raised at t=0.5, `Wave` bool),
  "Additive Sway" additive layer (weight 0.5)
- RootMotion: `ApplyRootMotion: true`, the hips' horizontal motion moves the entity (logged as `rootmotion distance=`)

The case checks the log (`ExpectLog` / `RejectLog` in `Template.yaml`) as well as the image.

Case `foot-ik` (`--play`, lockstep, frame 305) uses `Asset/Scene/FootIK.scene`: the same idle pose on a 25 degree ramp and with one foot
on a 0.2 m block, without (red) and with (blue) a `FootIKComponent`, and a character that climbs and descends stairs, then
jumps. The offsets are checked in the log (`[foot-ik]` lines).

Case `attach` (`--play`, lockstep, frame 185) uses `Asset/Scene/Attach.scene`: swords held by the right hand of an idle and a
running character (`FollowComponent` with `BoneName`), and a crate resting on a collider that is attached to a head bone
(`ColliderComponent` `boneName`).

Case `characters` (`--play`, lockstep) uses `Asset/Scene/Characters.scene`: the four bundled characters (`Asset/Model/Characters`, written by
`Tools/Characters`) playing idle, walk, run, fall and wave from one shared set of clips and `Asset/Animator/Character.animator`.

Notes:
- Clips are bound per instance: `ModelData::AcquireAnimationClip(path)` imports a clip file once per model under a
  path-derived key, and each controller puts that key in its own blends.
- The bind pose (Edit mode) and the animated pose face the same way (the static vertices of skinned meshes get the
  same 180° yaw as the animation root).
- `Walking.fbx` comes from a different Mixamo skeleton ("Beta" rig, other bone frames) and tears Y Bot apart; the engine
  has no retargeting, so it is not part of this scene.
