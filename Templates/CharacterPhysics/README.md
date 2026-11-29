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

Observed (Debug, 2026-11-29): grounded flickers at the slope crest (airborne → grounded → airborne within 4 frames, then
0.22 s airborne before landing on the plateau) and on each step edge. That is the ISSUE-006 grounding behaviour this
template is meant to track.
