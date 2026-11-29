# CharacterPhysics (Test)

A side-view course: flat start → 20° slope → plateau → three 0.3 m steps down → run-out with a trigger volume (yellow
marker), plus a platform moving up and down behind the lane. The Y Bot uses `PlatformerCharacterController` with an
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
