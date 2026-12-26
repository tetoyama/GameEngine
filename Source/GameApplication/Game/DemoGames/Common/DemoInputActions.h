#pragma once

// Default Input Action assets of the demo games (ISSUE-058).
//
// Each template ships the same text as Templates/<Game>/Asset/Input/<Game>.inputactions; the engine
// loads that file at start (InputService::LoadProjectInputActions) and the user may edit or rebind it.
// The game registers these defaults only when its map is missing (an old project, or the legacy
// repository mode), so the game always has its actions. Tests/InputActionsSmokeTest.cpp checks that
// the template files and these strings describe the same maps.
//
// The keyboard bindings reproduce the keys the games read before the migration; gamepad bindings
// are new. Composites keep Normalize: false where the game normalizes (or sums) itself.
// Standard library only, so the smoke test can include it.

namespace DemoGames::InputAssets {

inline constexpr const char* kShardfall = R"(FormatVersion: 1
Name: Shardfall
Maps:
  - Name: Shardfall
    Actions:
      - Name: MoveLeft
        Type: Button
        Bindings:
          - Path: <Keyboard>/leftArrow
          - Path: <Keyboard>/a
          - Path: <Gamepad>/dpad/left
          - Path: <Gamepad>/leftStick/left
      - Name: MoveRight
        Type: Button
        Bindings:
          - Path: <Keyboard>/rightArrow
          - Path: <Keyboard>/d
          - Path: <Gamepad>/dpad/right
          - Path: <Gamepad>/leftStick/right
      - Name: SoftDrop
        Type: Button
        Bindings:
          - Path: <Keyboard>/downArrow
          - Path: <Keyboard>/s
          - Path: <Gamepad>/dpad/down
          - Path: <Gamepad>/leftStick/down
      - Name: HardDrop
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Gamepad>/dpad/up
      - Name: RotateCw
        Type: Button
        Bindings:
          - Path: <Keyboard>/upArrow
          - Path: <Keyboard>/x
          - Path: <Keyboard>/w
          - Path: <Gamepad>/buttonEast
      - Name: RotateCcw
        Type: Button
        Bindings:
          - Path: <Keyboard>/z
          - Path: <Keyboard>/ctrl
          - Path: <Gamepad>/buttonSouth
      - Name: Hold
        Type: Button
        Bindings:
          - Path: <Keyboard>/c
          - Path: <Keyboard>/shift
          - Path: <Gamepad>/leftShoulder
          - Path: <Gamepad>/rightShoulder
      - Name: Start
        Type: Button
        Bindings:
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
      - Name: Retry
        Type: Button
        Bindings:
          - Path: <Keyboard>/r
          - Path: <Gamepad>/select
)";

inline constexpr const char* kNightApex = R"(FormatVersion: 1
Name: NightApex
Maps:
  - Name: NightApex
    Actions:
      - Name: Throttle
        Type: Value
        Bindings:
          - Path: <Keyboard>/w
          - Path: <Keyboard>/upArrow
          - Path: <Gamepad>/rightTrigger
      - Name: Brake
        Type: Value
        Bindings:
          - Path: <Keyboard>/s
          - Path: <Keyboard>/downArrow
          - Path: <Gamepad>/leftTrigger
      - Name: Steer
        Type: Value
        Bindings:
          - Composite: 1DAxis
            Negative: [<Keyboard>/a, <Keyboard>/leftArrow]
            Positive: [<Keyboard>/d, <Keyboard>/rightArrow]
          - Path: <Gamepad>/leftStick/x
      - Name: Handbrake
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Keyboard>/shift
          - Path: <Gamepad>/buttonEast
      - Name: Start
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
      - Name: Retry
        Type: Button
        Bindings:
          - Path: <Keyboard>/r
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
      - Name: Respawn
        Type: Button
        Bindings:
          - Path: <Keyboard>/r
          - Path: <Gamepad>/select
      - Name: Room
        Type: Button
        Bindings:
          - Path: <Keyboard>/n
          - Path: <Gamepad>/buttonNorth
      - Name: Join
        Type: Button
        Bindings:
          - Path: <Keyboard>/j
  - Name: Type
    Actions:
      - Name: Digit0
        Type: Button
        Bindings:
          - Path: <Keyboard>/0
      - Name: Digit1
        Type: Button
        Bindings:
          - Path: <Keyboard>/1
      - Name: Digit2
        Type: Button
        Bindings:
          - Path: <Keyboard>/2
      - Name: Digit3
        Type: Button
        Bindings:
          - Path: <Keyboard>/3
      - Name: Digit4
        Type: Button
        Bindings:
          - Path: <Keyboard>/4
      - Name: Digit5
        Type: Button
        Bindings:
          - Path: <Keyboard>/5
      - Name: Digit6
        Type: Button
        Bindings:
          - Path: <Keyboard>/6
      - Name: Digit7
        Type: Button
        Bindings:
          - Path: <Keyboard>/7
      - Name: Digit8
        Type: Button
        Bindings:
          - Path: <Keyboard>/8
      - Name: Digit9
        Type: Button
        Bindings:
          - Path: <Keyboard>/9
      - Name: Period
        Type: Button
        Bindings:
          - Path: <Keyboard>/period
      - Name: Colon
        Type: Button
        Bindings:
          - Path: <Keyboard>/semicolon
      - Name: Backspace
        Type: Button
        Bindings:
          - Path: <Keyboard>/backspace
  - Name: NightApexMenu
    Actions:
      - Name: Up
        Type: Button
        Bindings:
          - Path: <Keyboard>/upArrow
          - Path: <Keyboard>/w
          - Path: <Gamepad>/dpad/up
          - Path: <Gamepad>/leftStick/up
      - Name: Down
        Type: Button
        Bindings:
          - Path: <Keyboard>/downArrow
          - Path: <Keyboard>/s
          - Path: <Gamepad>/dpad/down
          - Path: <Gamepad>/leftStick/down
      - Name: Left
        Type: Button
        Bindings:
          - Path: <Keyboard>/leftArrow
          - Path: <Keyboard>/a
          - Path: <Gamepad>/dpad/left
          - Path: <Gamepad>/leftStick/left
      - Name: Right
        Type: Button
        Bindings:
          - Path: <Keyboard>/rightArrow
          - Path: <Keyboard>/d
          - Path: <Gamepad>/dpad/right
          - Path: <Gamepad>/leftStick/right
      - Name: Confirm
        Type: Button
        Bindings:
          - Path: <Keyboard>/enter
          - Path: <Keyboard>/space
          - Path: <Gamepad>/buttonSouth
      - Name: Back
        Type: Button
        Bindings:
          - Path: <Keyboard>/backspace
          - Path: <Gamepad>/buttonEast
      - Name: Click
        Type: Button
        Bindings:
          - Path: <Mouse>/leftButton
)";

inline constexpr const char* kPrismRun = R"(FormatVersion: 1
Name: PrismRun
Maps:
  - Name: PrismRun
    Actions:
      - Name: Move
        Type: Vector2
        Bindings:
          - Composite: 2DVector
            Up: [<Keyboard>/w, <Keyboard>/upArrow]
            Down: [<Keyboard>/s, <Keyboard>/downArrow]
            Left: [<Keyboard>/a, <Keyboard>/leftArrow]
            Right: [<Keyboard>/d, <Keyboard>/rightArrow]
            Normalize: false
          - Path: <Gamepad>/leftStick
      - Name: Dash
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Keyboard>/shift
          - Path: <Gamepad>/buttonSouth
      - Name: Start
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
      - Name: Retry
        Type: Button
        Bindings:
          - Path: <Keyboard>/r
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
)";

inline constexpr const char* kToppleYard = R"(FormatVersion: 1
Name: ToppleYard
Maps:
  - Name: ToppleYard
    Actions:
      - Name: Aim
        Type: Vector2
        Bindings:
          - Composite: 2DVector
            Up: [<Keyboard>/w, <Keyboard>/upArrow]
            Down: [<Keyboard>/s, <Keyboard>/downArrow]
            Left: [<Keyboard>/a, <Keyboard>/leftArrow]
            Right: [<Keyboard>/d, <Keyboard>/rightArrow]
            Normalize: false
          - Path: <Gamepad>/leftStick
      - Name: Fire
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Gamepad>/buttonSouth
          - Path: <Gamepad>/rightTrigger
      - Name: Start
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
      - Name: Retry
        Type: Button
        Bindings:
          - Path: <Keyboard>/r
          - Path: <Keyboard>/enter
          - Path: <Gamepad>/buttonSouth
)";

// Assembly Arena switches maps with the mode: ArenaBuild in the garage, ArenaDrive on a test drive.
// Arena (mode toggle, camera) stays on in both.
inline constexpr const char* kAssemblyArena = R"(FormatVersion: 1
Name: AssemblyArena
Maps:
  - Name: Arena
    Actions:
      - Name: ToggleMode
        Type: Button
        Bindings:
          - Path: <Keyboard>/tab
          - Path: <Gamepad>/select
      - Name: CinematicCamera
        Type: Button
        Bindings:
          - Path: <Keyboard>/c
          - Path: <Gamepad>/rightStickPress
  - Name: ArenaBuild
    Actions:
      - Name: Modifier
        Type: Button
        Bindings:
          - Path: <Keyboard>/ctrl
      - Name: Undo
        Type: Button
        Bindings:
          - Path: <Keyboard>/z
            Modifier: <Keyboard>/ctrl
      - Name: Redo
        Type: Button
        Bindings:
          - Path: <Keyboard>/y
            Modifier: <Keyboard>/ctrl
      - Name: CursorForward
        Type: Button
        Bindings:
          - Path: <Keyboard>/w
          - Path: <Keyboard>/upArrow
          - Path: <Gamepad>/dpad/up
      - Name: CursorBack
        Type: Button
        Bindings:
          - Path: <Keyboard>/s
          - Path: <Keyboard>/downArrow
          - Path: <Gamepad>/dpad/down
      - Name: CursorLeft
        Type: Button
        Bindings:
          - Path: <Keyboard>/a
          - Path: <Keyboard>/leftArrow
          - Path: <Gamepad>/dpad/left
      - Name: CursorRight
        Type: Button
        Bindings:
          - Path: <Keyboard>/d
          - Path: <Keyboard>/rightArrow
          - Path: <Gamepad>/dpad/right
      - Name: CursorUp
        Type: Button
        Bindings:
          - Path: <Keyboard>/r
          - Path: <Gamepad>/rightShoulder
      - Name: CursorDown
        Type: Button
        Bindings:
          - Path: <Keyboard>/f
          - Path: <Gamepad>/leftShoulder
      - Name: RotateLeft
        Type: Button
        Bindings:
          - Path: <Keyboard>/q
      - Name: RotateRight
        Type: Button
        Bindings:
          - Path: <Keyboard>/e
          - Path: <Gamepad>/buttonNorth
      - Name: SelectPart1
        Type: Button
        Bindings:
          - Path: <Keyboard>/1
      - Name: SelectPart2
        Type: Button
        Bindings:
          - Path: <Keyboard>/2
      - Name: SelectPart3
        Type: Button
        Bindings:
          - Path: <Keyboard>/3
      - Name: SelectPart4
        Type: Button
        Bindings:
          - Path: <Keyboard>/4
      - Name: SelectPart5
        Type: Button
        Bindings:
          - Path: <Keyboard>/5
      - Name: SelectPart6
        Type: Button
        Bindings:
          - Path: <Keyboard>/6
      - Name: SelectPart7
        Type: Button
        Bindings:
          - Path: <Keyboard>/7
      - Name: Symmetry
        Type: Button
        Bindings:
          - Path: <Keyboard>/m
      - Name: Place
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Gamepad>/buttonSouth
      - Name: Remove
        Type: Button
        Bindings:
          - Path: <Keyboard>/x
          - Path: <Gamepad>/buttonWest
      - Name: Save
        Type: Button
        Bindings:
          - Path: <Keyboard>/f5
      - Name: Load
        Type: Button
        Bindings:
          - Path: <Keyboard>/f9
      - Name: OrbitLeft
        Type: Button
        Bindings:
          - Path: <Keyboard>/comma
      - Name: OrbitRight
        Type: Button
        Bindings:
          - Path: <Keyboard>/period
  - Name: ArenaDrive
    Enabled: false
    Actions:
      - Name: Throttle
        Type: Value
        Bindings:
          - Composite: 1DAxis
            Negative: [<Keyboard>/s, <Keyboard>/downArrow]
            Positive: [<Keyboard>/w, <Keyboard>/upArrow]
          - Path: <Gamepad>/leftStick/y
      - Name: Steer
        Type: Value
        Bindings:
          - Composite: 1DAxis
            Negative: [<Keyboard>/a, <Keyboard>/leftArrow]
            Positive: [<Keyboard>/d, <Keyboard>/rightArrow]
          - Path: <Gamepad>/leftStick/x
      - Name: Boost
        Type: Button
        Bindings:
          - Path: <Keyboard>/shift
          - Path: <Gamepad>/leftShoulder
      - Name: Brake
        Type: Button
        Bindings:
          - Path: <Keyboard>/b
          - Path: <Gamepad>/buttonEast
      - Name: Fire
        Type: Button
        Bindings:
          - Path: <Keyboard>/space
          - Path: <Gamepad>/rightTrigger
)";

} // namespace DemoGames::InputAssets
