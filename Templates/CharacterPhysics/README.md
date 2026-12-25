# CharacterPhysics (Test)

A side-view course: flat start → 20° slope → plateau → three 0.3 m steps down → run-out with a trigger volume (yellow
marker), plus a platform moving up and down behind the lane. The character (`Characters/Explorer.glb`) uses `PlatformerCharacterController` with an
`Autopilot` timeline (`[time, inputX, inputZ, jump]` on FixedUpdate time): idle, run right, climb, step down, jump, stop.

Run it with `--play`. In a hidden launch that locksteps time (1 frame = 1 fixed step), so the run is the same every time.
- The controller logs `[autopilot] t=… grounded|airborne|tick|done grounded=0/1 pos=(…) n=(…)`.
- `Asset/EngineConfig.yaml` sets `PhysicSystem: LogContactEvents: true`, so contact and trigger Begin/End are logged as
  `[Physics] step N …`.
- Both go to stderr as `[log] info …`. The case's `ExpectLog` regexes check landing, take-off, `Trigger Begin`, and that
  the timeline ends grounded.

- The `done` line reports `airborneChanges=N`, the number of grounded → airborne changes over the timeline.

ISSUE-006 (fixed 2026-11-29): grounded used to flicker at the slope crest (airborne → grounded → airborne within 4
frames, then 0.22 s airborne) and on each 0.3 m step edge, `airborneChanges=8`. With ground snap in
`PlatformerCharacterController` the only support loss is the 0.9 m drop off Step 3, `airborneChanges=1`, and the
`ExpectLog` patterns assert exactly that.

## ISSUE-062 variants

`Asset/Scene/` holds `Main`, `Cct`, `Joints`, `Sequence` and `ScriptApi` (every `PhysicsAPI` function, checked by `PhysicsApiCheck`), written by `Tools/TemplateScenes` (`build_template_scenes.ps1 -Name CharacterPhysics`).

- `joints` (`Joints.scene`): a joint gallery driven only by gravity. `PhysicsProbe` scripts log
  `[probe] <label> t=… pos=(…) dist=… joint=active|broken` once a second and `OnJointBreak` when a joint breaks.
  - Pendulum: a hinge about world z, released 2 m to the side of its pivot; `dist` stays 2.0.
  - Rope: a distance joint with MaxDistance 1.5; `dist` never exceeds 1.5.
  - Chain: five spherical links hanging from a static block (the tip is at most 2.65 m from it).
  - Wheel: a hinge motor at 90 deg/s turning a paddle.
  - Slider: a D6 joint with only linear X free (limit 1 m) and a linear drive to x + 0.8.
  - Breakable: a 1 kg box fixed to a bracket with BreakForce / BreakTorque 60; a 20 kg ball falls on it and breaks the
    joint (`[Physics] step N Joint Break Fixed …` and the probe's `OnJointBreak`).
- `cct` (`Cct.scene`): the course with five 0.3 m steps (no 0.9 m drop) and a `CharacterControllerComponent` (PhysX
  `PxController`, step offset 0.35, slope limit 50°). `PlatformerCharacterController` moves it with
  `CharacterControllerComponent::Move` instead of a dynamic capsule. The autopilot runs right (slope up, steps down,
  pushes a 2 kg crate), then back left up the steps and down the slope. The crate's probe shows that it moved.
- `sequence` (`Sequence.scene`): `SequenceComponent` timelines without scripts. Kinematic platforms carry a crate 4 m
  sideways and the character diagonally up (it then jumps on the platform), the door opens when the crate comes near,
  the arriving platforms start the lamp's sequence, and the camera and the title are animated too.
