// Input Action System smoke test (ISSUE-058): control paths, composites (WASD -> Vector2, 1D axis),
// deadzones, modifiers, press / release edges, action map switching, injection (Automation / Autopilot),
// rebinding (direct and interactive) with save / load of the user settings, the .inputactions YAML
// round trip, and that the demo templates' assets match the defaults compiled into the games.
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test InputActionsSmokeTest
//
// smoke: sources Source/GameApplication/Service/Platform/InputSystem/InputActions.cpp Source/GameApplication/Service/Platform/InputSystem/InputActionsYaml.cpp

#include "Platform/InputSystem/InputActions.h"
#include "Platform/InputSystem/InputActionsYaml.h"
#include "Game/DemoGames/Common/DemoInputActions.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace input;
using platform::Key;

namespace {

bool Near(float a, float b, float epsilon = 1e-4f) { return std::fabs(a - b) <= epsilon; }

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

InputActionAsset Parse(const char* text) {
	InputActionAsset asset;
	std::string error;
	const bool ok = ParseInputActionsYaml(text, asset, &error);
	if(!ok) std::fprintf(stderr, "parse error: %s\n", error.c_str());
	CHECK(ok);
	return asset;
}

DeviceSnapshot Keys(std::initializer_list<Key> keys) {
	DeviceSnapshot snapshot;
	for(Key key : keys) snapshot.SetKey(key, true);
	return snapshot;
}

DeviceSnapshot Pad(float lx, float ly, float rt = 0.0f) {
	DeviceSnapshot snapshot;
	snapshot.gamepads[0].connected = true;
	snapshot.gamepads[0].leftX = lx;
	snapshot.gamepads[0].leftY = ly;
	snapshot.gamepads[0].rightTrigger = rt;
	return snapshot;
}

const char* kTestAsset = R"(FormatVersion: 1
Name: Test
Maps:
  - Name: Gameplay
    Actions:
      - Name: Move
        Type: Vector2
        Bindings:
          - Composite: 2DVector
            Up: [<Keyboard>/w, <Keyboard>/upArrow]
            Down: <Keyboard>/s
            Left: <Keyboard>/a
            Right: <Keyboard>/d
          - Path: <Gamepad>/leftStick
      - Name: MoveRaw
        Type: Vector2
        Bindings:
          - Composite: 2DVector
            Up: <Keyboard>/w
            Down: <Keyboard>/s
            Left: <Keyboard>/a
            Right: <Keyboard>/d
            Normalize: false
      - Name: Steer
        Type: Value
        Bindings:
          - Composite: 1DAxis
            Negative: [<Keyboard>/a, <Keyboard>/leftArrow]
            Positive: [<Keyboard>/d, <Keyboard>/rightArrow]
          - Path: <Gamepad>/leftStick/x
            Deadzone: [0.3, 0.8]
      - Name: Jump
        Type: Button
        Bindings:
          - <Keyboard>/space
          - Path: <Gamepad>/buttonSouth
      - Name: Accelerate
        Type: Value
        Deadzone: [0.1, 0.9]
        Bindings:
          - Path: <Gamepad>/rightTrigger
      - Name: Fire
        Type: Button
        PressPoint: 0.6
        Bindings:
          - Path: <Gamepad>/rightTrigger
      - Name: Undo
        Type: Button
        Bindings:
          - Path: <Keyboard>/z
            Modifier: <Keyboard>/ctrl
  - Name: UI
    Enabled: false
    Actions:
      - Name: Submit
        Type: Button
        Bindings:
          - Path: <Keyboard>/enter
          - Path: <Keyboard>/space
      - Name: Jump
        Type: Button
        Bindings:
          - Path: <Keyboard>/j
)";

void TestControlPaths() {
	Control control;
	DeviceSnapshot moved;
	moved.mouseDeltaX = 12.0f;
	moved.mouseDeltaY = -5.0f;
	CHECK(ParseControlPath("<Mouse>/delta", control) && control.IsVector() && !control.IsAnalog());
	CHECK(Near(ReadControl(moved, control).x, 12.0f) && Near(ReadControl(moved, control).y, -5.0f));
	CHECK(ParseControlPath("<mouse>/Delta/Y", control) && !control.IsVector() && Near(ReadControl(moved, control).x, -5.0f));
	CHECK(CanonicalControlPath("<mouse>/DELTA/x") == "<Mouse>/delta/x");
	moved.mouseX = 640.0f;
	moved.mouseY = 360.0f;
	CHECK(ParseControlPath("<Mouse>/position", control) && control.IsVector() && !control.IsAnalog() && control.Device() == DeviceKind::Mouse);
	CHECK(Near(ReadControl(moved, control).x, 640.0f) && Near(ReadControl(moved, control).y, 360.0f));
	CHECK(ParseControlPath("<mouse>/Position/Y", control) && !control.IsVector() && Near(ReadControl(moved, control).x, 360.0f));
	CHECK(ParseControlPath("<Keyboard>/w", control) && control.kind == ControlKind::Key && control.a == static_cast<uint16_t>(Key::W));
	CHECK(ParseControlPath("<keyboard>/LEFTARROW", control) && control.a == static_cast<uint16_t>(Key::Left));
	CHECK(ParseControlPath("<Keyboard>/digit3", control) && control.a == static_cast<uint16_t>(Key::Num3));
	CHECK(ParseControlPath("<Keyboard>/shift", control) && control.kind == ControlKind::AnyKey);
	CHECK(ParseControlPath("<Gamepad1>/buttonSouth", control) && control.gamepad == 1);
	CHECK(ParseControlPath("<Gamepad>/leftStick/up", control) && control.kind == ControlKind::GamepadStick && control.b == 3);
	CHECK(ParseControlPath("<Mouse>/leftButton", control) && control.kind == ControlKind::MouseButton);
	CHECK(!ParseControlPath("<Keyboard>/nope", control));
	CHECK(!ParseControlPath("w", control));
	CHECK(!ParseControlPath("<Gamepad7>/start", control));
	CHECK(CanonicalControlPath("<keyboard>/LeftArrow") == "<Keyboard>/leftArrow");
	CHECK(CanonicalControlPath("<Keyboard>/digit1") == "<Keyboard>/1");
	CHECK(ControlDisplayName("<Keyboard>/w") == "W");
	for(const std::string& path : KnownControlPaths()) CHECK(CanonicalControlPath(path) == path);

	// Any gamepad: the pad that is pressed wins.
	DeviceSnapshot snapshot;
	snapshot.gamepads[2].connected = true;
	snapshot.gamepads[2].buttons = 1u << static_cast<uint32_t>(platform::GamepadButton::South);
	ParseControlPath("<Gamepad>/buttonSouth", control);
	CHECK(Near(ReadControl(snapshot, control).x, 1.0f));
	ParseControlPath("<Gamepad0>/buttonSouth", control);
	CHECK(Near(ReadControl(snapshot, control).x, 0.0f));
	std::printf("control paths ok\n");
}

void TestComposites() {
	InputActionSystem system;
	system.AddAsset(Parse(kTestAsset));

	system.Update(Keys({ Key::W }));
	Value2 move = system.ReadVector2("Move");
	CHECK(Near(move.x, 0.0f) && Near(move.y, 1.0f));
	CHECK(system.IsHeld("Move"));

	// Diagonal: normalized to length 1, the raw composite keeps (1, 1).
	system.Update(Keys({ Key::W, Key::D }));
	move = system.ReadVector2("Move");
	CHECK(Near(move.x, 0.70710678f) && Near(move.y, 0.70710678f));
	CHECK(Near(system.ReadValue("Move"), 1.0f));
	const Value2 raw = system.ReadVector2("MoveRaw");
	CHECK(Near(raw.x, 1.0f) && Near(raw.y, 1.0f));

	// A part with several paths is pressed when any of them is (W or Up).
	system.Update(Keys({ Key::Up }));
	CHECK(Near(system.ReadVector2("Move").y, 1.0f));
	// Opposite parts cancel.
	system.Update(Keys({ Key::W, Key::S }));
	CHECK(Near(system.ReadVector2("Move").Magnitude(), 0.0f));
	CHECK(!system.IsHeld("Move"));

	// 1D axis.
	system.Update(Keys({ Key::A }));
	CHECK(Near(system.ReadValue("Steer"), -1.0f));
	system.Update(Keys({ Key::Right }));
	CHECK(Near(system.ReadValue("Steer"), 1.0f));
	system.Update(Keys({ Key::A, Key::Right }));
	CHECK(Near(system.ReadValue("Steer"), 0.0f));

	// Keyboard and stick on one action: the larger one wins.
	DeviceSnapshot both = Pad(0.0f, -0.5f);
	both.SetKey(Key::D, true);
	system.Update(both);
	move = system.ReadVector2("Move");
	CHECK(Near(move.x, 1.0f) && Near(move.y, 0.0f));
	std::printf("composites ok\n");
}

void TestDeadzones() {
	CHECK(Near(ApplyAxisDeadzone(0.1f, 0.2f, 0.95f), 0.0f));
	CHECK(Near(ApplyAxisDeadzone(-0.575f, 0.2f, 0.95f), -0.5f));
	CHECK(Near(ApplyAxisDeadzone(0.99f, 0.2f, 0.95f), 1.0f));
	const Value2 radial = ApplyRadialDeadzone({ 0.3f, 0.4f }, 0.2f, 0.8f);   // |v| = 0.5 -> 0.5
	CHECK(Near(radial.x, 0.3f) && Near(radial.y, 0.4f));
	CHECK(Near(ApplyRadialDeadzone({ 0.1f, 0.1f }, 0.2f, 0.8f).Magnitude(), 0.0f));

	InputActionSystem system;
	system.AddAsset(Parse(kTestAsset));

	// Stick inside the default action deadzone (0.2): nothing.
	system.Update(Pad(0.12f, 0.1f));
	CHECK(Near(system.ReadVector2("Move").Magnitude(), 0.0f));
	CHECK(!system.IsHeld("Move"));
	// Radial: direction kept, magnitude remapped (0.2..0.95 -> 0..1).
	system.Update(Pad(0.0f, 0.575f));
	Value2 move = system.ReadVector2("Move");
	CHECK(Near(move.x, 0.0f) && Near(move.y, 0.5f));
	system.Update(Pad(0.6f, 0.8f));   // |v| = 1
	move = system.ReadVector2("Move");
	CHECK(Near(move.x, 0.6f) && Near(move.y, 0.8f));

	// Binding deadzone overrides the action's: [0.3, 0.8] on leftStick/x.
	system.Update(Pad(0.25f, 0.0f));
	CHECK(Near(system.ReadValue("Steer"), 0.0f));
	system.Update(Pad(-0.55f, 0.0f));
	CHECK(Near(system.ReadValue("Steer"), -0.5f));

	// Trigger: action deadzone [0.1, 0.9]; Fire has a press point of 0.6 on the same (default deadzone) trigger.
	system.Update(Pad(0.0f, 0.0f, 0.5f));
	CHECK(Near(system.ReadValue("Accelerate"), 0.5f));
	CHECK(!system.IsHeld("Fire"));   // (0.5 - 0.2) / 0.75 = 0.4 < 0.6
	system.Update(Pad(0.0f, 0.0f, 0.8f));
	CHECK(system.IsHeld("Fire") && system.WasPressed("Fire"));
	std::printf("deadzones ok\n");
}

void TestEdgesModifiersAndMaps() {
	InputActionSystem system;
	system.AddAsset(Parse(kTestAsset));

	system.Update(Keys({}));
	system.Update(Keys({ Key::Space }));
	CHECK(system.WasPressed("Jump") && system.IsHeld("Jump") && !system.WasReleased("Jump"));
	system.Update(Keys({ Key::Space }));
	CHECK(!system.WasPressed("Jump") && system.IsHeld("Jump"));
	system.Update(Keys({}));
	CHECK(system.WasReleased("Jump") && !system.IsHeld("Jump"));

	// Modifier: Z alone does nothing, Ctrl+Z fires (left or right Ctrl).
	system.Update(Keys({ Key::Z }));
	CHECK(!system.IsHeld("Undo"));
	system.Update(Keys({ Key::Z, Key::RightControl }));
	CHECK(system.WasPressed("Undo"));

	// Maps: UI starts disabled; "Jump" resolves to the enabled map. Fully qualified names work too.
	CHECK(system.IsMapEnabled("Gameplay") && !system.IsMapEnabled("UI"));
	system.Update(Keys({ Key::Enter }));
	CHECK(!system.WasPressed("UI/Submit") && !system.IsHeld("Submit"));
	CHECK(system.SwitchToMap("UI"));
	CHECK(!system.IsMapEnabled("Gameplay") && system.IsMapEnabled("UI"));
	// Enter is still held when UI is enabled: no press edge for a key that was already down.
	system.Update(Keys({ Key::Enter }));
	CHECK(system.IsHeld("Submit") && !system.WasPressed("Submit"));
	system.Update(Keys({}));
	CHECK(system.WasReleased("Submit"));
	system.Update(Keys({ Key::Space }));
	CHECK(system.WasPressed("Submit"));
	CHECK(!system.IsHeld("Gameplay/Jump"));         // disabled map reads as idle
	system.Update(Keys({ Key::J }));
	CHECK(system.WasPressed("Jump"));               // UI/Jump now
	CHECK(system.EnableMap("Gameplay"));
	system.Update(Keys({ Key::Space }));
	CHECK(system.WasPressed("Gameplay/Jump"));
	CHECK(!system.EnableMap("Missing"));
	std::printf("edges, modifiers, maps ok\n");
}

void TestInjection() {
	InputActionSystem system;
	system.AddAsset(Parse(kTestAsset));
	system.Update(Keys({}));

	// Immediate drive (Autopilot): visible at once, gone after the next Update.
	CHECK(system.Drive("Steer", Value2{ -0.37f, 0.0f }, false));
	CHECK(system.ReadValue("Steer") == -0.37f);
	CHECK(system.Drive("Jump", true, true));
	CHECK(system.WasPressed("Jump") && system.IsHeld("Jump"));
	CHECK(system.Drive("Move", Value2{ 0.25f, -0.5f }, false));
	CHECK(system.ReadVector2("Move").x == 0.25f && system.ReadVector2("Move").y == -0.5f);
	system.Update(Keys({}));
	CHECK(!system.IsHeld("Jump") && Near(system.ReadValue("Steer"), 0.0f));

	// Tap (Automation input.action.press): pressed on the next Update, released on the one after.
	CHECK(system.TapInjected("Jump"));
	system.Update(Keys({}));
	CHECK(system.WasPressed("Jump") && system.IsHeld("Jump"));
	system.Update(Keys({}));
	CHECK(system.WasReleased("Jump") && !system.IsHeld("Jump"));

	// Hold until released, merged with the device (the larger magnitude wins).
	CHECK(system.HoldInjected("Move", Value2{ 0.0f, 0.5f }));
	system.Update(Keys({}));
	CHECK(system.WasPressed("Move") && Near(system.ReadVector2("Move").y, 0.5f));
	system.Update(Keys({ Key::D }));
	CHECK(Near(system.ReadVector2("Move").x, 1.0f));
	CHECK(system.ReleaseInjected("Move"));
	system.Update(Keys({}));
	CHECK(system.WasReleased("Move"));
	CHECK(!system.TapInjected("NoSuchAction"));
	std::printf("injection ok\n");
}

void TestRebindSaveLoad() {
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / "GameEngineInputActionsSmoke";
	std::filesystem::remove_all(dir);
	const std::filesystem::path settings = dir / "User" / "InputBindings.yaml";

	{
		InputActionSystem system;
		system.AddAsset(Parse(kTestAsset));
		// Direct: Jump binding 0 -> K, Move composite Up -> I.
		CHECK(system.SetBindingOverride({ "Gameplay", "Jump", 0, kPathPart, "<keyboard>/K" }));
		CHECK(system.SetBindingOverride({ "Gameplay", "Move", 0, kPartUp, "<Keyboard>/i" }));
		CHECK(!system.SetBindingOverride({ "Gameplay", "Jump", 0, kPathPart, "<Keyboard>/bogus" }));
		CHECK(!system.SetBindingOverride({ "Gameplay", "Jump", 5, kPathPart, "<Keyboard>/k" }));
		CHECK(!system.SetBindingOverride({ "Gameplay", "Move", 0, kPathPart, "<Keyboard>/k" }));  // composite has parts
		CHECK(system.EffectivePath("Gameplay", "Jump", 0, kPathPart) == "<Keyboard>/k");

		system.Update(Keys({}));
		system.Update(Keys({ Key::Space }));
		CHECK(!system.IsHeld("Jump"));
		system.Update(Keys({ Key::K }));
		CHECK(system.WasPressed("Jump"));
		system.Update(Keys({ Key::W }));
		CHECK(!system.IsHeld("Move"));    // Up part replaced (W and Up arrow are gone)
		system.Update(Keys({ Key::I }));
		CHECK(Near(system.ReadVector2("Move").y, 1.0f));

		// Interactive: the first Update after the request is ignored (the click that started it),
		// then the next newly pressed control is taken. Escape cancels.
		CHECK(system.StartInteractiveRebind("Gameplay", "Undo", 0, kPathPart));
		system.Update(Keys({ Key::Q }));
		CHECK(system.IsRebinding());
		system.Update(Keys({}));
		system.Update(Keys({ Key::U }));
		CHECK(!system.IsRebinding());
		const auto completed = system.TakeCompletedRebind();
		CHECK(completed && completed->path == "<Keyboard>/u");
		system.Update(Keys({ Key::U, Key::LeftControl }));
		CHECK(system.WasPressed("Undo"));   // the modifier is kept
		CHECK(system.StartInteractiveRebind("Gameplay", "Jump", 0, kPathPart));
		system.Update(Keys({}));
		system.Update(Keys({ Key::Escape }));
		CHECK(!system.IsRebinding() && !system.TakeCompletedRebind());
		CHECK(system.EffectivePath("Gameplay", "Jump", 0, kPathPart) == "<Keyboard>/k");
		// Gamepad stick direction as a rebind target.
		CHECK(system.StartInteractiveRebind("Gameplay", "Move", 0, kPartLeft));
		system.Update(Pad(0.0f, 0.0f));
		system.Update(Pad(-0.9f, 0.0f));
		CHECK(system.EffectivePath("Gameplay", "Move", 0, kPartLeft) == "<Gamepad>/leftStick/left");

		std::string error;
		CHECK(SaveBindingOverridesFile(settings, system.BindingOverrides(), &error));
		CHECK(system.BindingOverrides().size() == 4);
	}

	{
		// A fresh system: the same asset, then the saved user settings.
		InputActionSystem system;
		std::vector<BindingOverride> loaded;
		std::string error;
		CHECK(LoadBindingOverridesFile(settings, loaded, &error));
		CHECK(loaded.size() == 4);
		// Overrides may arrive before their asset (user settings load first); they apply when it arrives.
		system.SetBindingOverrides(loaded);
		system.AddAsset(Parse(kTestAsset));
		CHECK(system.EffectivePath("Gameplay", "Jump", 0, kPathPart) == "<Keyboard>/k");
		CHECK(system.EffectivePath("Gameplay", "Move", 0, kPartUp) == "<Keyboard>/i");
		CHECK(system.EffectivePath("Gameplay", "Undo", 0, kPathPart) == "<Keyboard>/u");
		system.Update(Keys({}));
		system.Update(Keys({ Key::K }));
		CHECK(system.WasPressed("Jump"));
		system.Update(Keys({ Key::U, Key::LeftControl }));
		CHECK(system.WasPressed("Undo"));
		DeviceSnapshot left = Pad(-1.0f, 0.0f);
		system.Update(left);
		CHECK(system.ReadVector2("Move").x < -0.9f);

		// Reset to defaults.
		CHECK(system.RemoveBindingOverride("Gameplay", "Jump", 0, kPathPart));
		CHECK(system.EffectivePath("Gameplay", "Jump", 0, kPathPart) == "<Keyboard>/space");
		system.ClearBindingOverrides();
		CHECK(system.BindingOverrides().empty());
		system.Update(Keys({}));
		system.Update(Keys({ Key::Space }));
		CHECK(system.WasPressed("Jump"));
	}

	// Malformed settings are reported, not applied.
	std::vector<BindingOverride> bad;
	std::string error;
	CHECK(!ParseBindingOverridesYaml("Overrides: [{Action: Jump}]", bad, &error) && !error.empty());
	CHECK(ParseBindingOverridesYaml("", bad, &error) && bad.empty());
	std::filesystem::remove_all(dir);
	std::printf("rebind save/load ok\n");
}

// Rebinding from the in-game settings screen (PlayerControls / StartPlayerRebind).
void TestPlayerRebind() {
	InputActionSystem system;
	system.AddAsset(Parse(R"(
FormatVersion: 1
Name: P
Maps:
  - Name: Play
    Actions:
      - Name: Move
        Type: Vector2
        Bindings:
          - Composite: 2DVector
            Up: [<Keyboard>/w, <Keyboard>/upArrow]
            Down: <Keyboard>/s
            Left: <Keyboard>/a
            Right: <Keyboard>/d
          - Path: <Gamepad>/leftStick
      - Name: Look
        Type: Vector2
        Bindings: [{Path: <Mouse>/delta}]
      - Name: Jump
        Type: Button
        Bindings: [{Path: <Keyboard>/space}, {Path: <Gamepad>/buttonSouth}]
      - Name: Walk
        Type: Button
        Bindings: [{Path: <Keyboard>/shift}, {Path: <Gamepad>/leftTrigger}]
      - Name: Menu
        Type: Button
        Bindings: [{Path: <Keyboard>/escape}]
  - Name: UI
    Actions:
      - Name: Submit
        Type: Button
        Bindings: [{Path: <Keyboard>/enter}]
)"));
	const auto show = [&] {
		std::string text;
		for(const auto& c : system.PlayerControls()) text += c.action + c.partName + "=" + ControlPromptName(c.keyboard) + "|" + ControlPromptName(c.gamepad) + " ";
		return text;
	};
	CHECK(show() == "MoveUp=W| MoveDown=S| MoveLeft=A| MoveRight=D| Jump=Space|A Walk=Shift|LT ");

	const auto press = [&](Key key) { system.Update(Keys({})); system.Update(Keys({ key })); };
	system.Update(Keys({}));
	// Enter is taken as the new key and must not press the menu until it is released and pressed again.
	CHECK(system.StartPlayerRebind("Play", "Jump", kPathPart));
	press(Key::Enter);
	CHECK(system.IsPlayerRebinding() && !system.WasPressed("UI/Submit") && !system.IsHeld("Play/Jump"));
	system.Update(Keys({ Key::Enter }));
	CHECK(system.IsPlayerRebinding() && !system.IsHeld("UI/Submit"));
	system.Update(Keys({}));
	CHECK(!system.IsPlayerRebinding());
	press(Key::Enter);
	CHECK(system.WasPressed("Play/Jump") && system.WasPressed("UI/Submit"));

	// A key used by another action swaps; an alternative that remains is kept instead of the swap.
	CHECK(system.StartPlayerRebind("Play", "Jump", kPathPart));
	press(Key::S);
	CHECK(show() == "MoveUp=W| MoveDown=Enter| MoveLeft=A| MoveRight=D| Jump=S|A Walk=Shift|LT ");
	press(Key::Enter);
	CHECK(Near(system.ReadVector2("Play/Move").y, -1.0f));
	CHECK(system.StartPlayerRebind("Play", "Jump", kPathPart));
	press(Key::W);
	CHECK(show() == "MoveUp=Up Arrow| MoveDown=Enter| MoveLeft=A| MoveRight=D| Jump=W|A Walk=Shift|LT ");
	// Left shift overlaps "shift".
	CHECK(system.StartPlayerRebind("Play", "Jump", kPathPart));
	press(Key::LeftShift);
	CHECK(show() == "MoveUp=Up Arrow| MoveDown=Enter| MoveLeft=A| MoveRight=D| Jump=Left Shift|A Walk=W|LT ");

	// A tap that starts and ends between two frames still presses the action once.
	{
		struct TapInput final : platform::IInput {
			bool held = false, pressed = false;
			bool IsKeyHeld(Key key) const override { return key == Key::J && held; }
			bool WasKeyPressed(Key key) const override { return key == Key::J && pressed; }
			bool WasKeyReleased(Key key) const override { return key == Key::J && pressed && !held; }
			bool IsMouseHeld(platform::MouseButton) const override { return false; }
			float MouseX() const override { return 0; }
			float MouseY() const override { return 0; }
			float MouseWheel() const override { return 0; }
			platform::GamepadState Gamepad(int) const override { return {}; }
		} tap;
		InputActionSystem taps;
		taps.AddAsset(Parse("FormatVersion: 1\nName: T\nMaps:\n  - Name: T\n    Actions:\n      - Name: Go\n        Type: Button\n        Bindings: [{Path: <Keyboard>/j}]\n"));
		taps.Update(DeviceSnapshot::FromPlatform(tap));
		taps.Update(DeviceSnapshot::FromPlatform(tap));
		tap.pressed = true;
		taps.Update(DeviceSnapshot::FromPlatform(tap));
		CHECK(taps.WasPressed("T/Go"));
		tap.pressed = false;
		taps.Update(DeviceSnapshot::FromPlatform(tap));
		CHECK(!taps.IsHeld("T/Go") && !taps.WasPressed("T/Go"));
	}

	// The help text follows the assignment and the device in use; unknown marks stay visible.
	{
		InputActionSystem prompts;
		prompts.AddAsset(Parse(R"(FormatVersion: 1
Name: P
Maps:
  - Name: P
    Actions:
      - Name: Move
        Type: Vector2
        Bindings:
          - {Composite: 2DVector, Up: [<Keyboard>/w, <Keyboard>/upArrow], Down: <Keyboard>/s, Left: <Keyboard>/a, Right: <Keyboard>/d}
          - {Path: <Gamepad>/leftStick}
      - Name: Jump
        Type: Button
        Bindings: [{Path: <Keyboard>/space}, {Path: <Gamepad>/buttonSouth}]
      - Name: Save
        Type: Button
        Bindings: [{Path: <Keyboard>/f5}]
)"));
		const std::string_view help = "{P/Move} go, {P/Move/Up} up, {P/Jump} jump, {P/Save} save {P/None} {x";
		CHECK(prompts.FillPrompts(help) == "W S A D go, W up, Space jump, F5 save {P/None} {x");
		CHECK(prompts.StartPlayerRebind("P", "Jump", kPathPart));
		prompts.Update(Keys({}));
		prompts.Update(Keys({}));
		prompts.Update(Keys({ Key::J }));
		prompts.Update(Keys({}));
		CHECK(prompts.FillPrompts(help) == "W S A D go, W up, J jump, F5 save {P/None} {x");
		DeviceSnapshot snapshot;
		snapshot.gamepads[0].connected = true;
		prompts.Update(snapshot);
		snapshot.gamepads[0].buttons |= 1u << static_cast<uint32_t>(platform::GamepadButton::South);
		prompts.Update(snapshot);
		CHECK(prompts.UsingGamepad());
		CHECK(prompts.FillPrompts(help) == "Left Stick go, W up, A jump, F5 save {P/None} {x");
	}

	// The gamepad goes to the gamepad binding; Move has none, so it cancels.
	const auto pad = [&](platform::GamepadButton button) {
		system.Update(Keys({}));
		DeviceSnapshot snapshot;
		snapshot.gamepads[0].connected = true;
		system.Update(snapshot);
		snapshot.gamepads[0].buttons |= 1u << static_cast<uint32_t>(button);
		system.Update(snapshot);
	};
	CHECK(!system.UsingGamepad());
	CHECK(system.StartPlayerRebind("Play", "Jump", kPathPart));
	pad(platform::GamepadButton::West);
	CHECK(system.UsingGamepad());
	CHECK(system.StartPlayerRebind("Play", "Move", kPartUp));
	pad(platform::GamepadButton::North);
	CHECK(show() == "MoveUp=Up Arrow| MoveDown=Enter| MoveLeft=A| MoveRight=D| Jump=Left Shift|X Walk=W|LT ");
	// Escape cancels and does not reach the menu.
	CHECK(system.StartPlayerRebind("Play", "Jump", kPathPart));
	press(Key::Escape);
	CHECK(!system.IsHeld("Play/Menu"));
	system.Update(Keys({}));
	CHECK(!system.IsPlayerRebinding() && system.EffectivePath("Play", "Jump", 0, kPathPart) == "<Keyboard>/leftShift");
	CHECK(!system.StartPlayerRebind("Play", "Look", kPathPart) && !system.StartPlayerRebind("Play", "None", kPathPart));
	system.ClearBindingOverrides();
	CHECK(show() == "MoveUp=W| MoveDown=S| MoveLeft=A| MoveRight=D| Jump=Space|A Walk=Shift|LT ");
	std::printf("player rebind ok\n");
}

bool SameAsset(const InputActionAsset& a, const InputActionAsset& b) {
	if(a.maps.size() != b.maps.size()) return false;
	for(size_t m = 0; m < a.maps.size(); ++m) {
		const InputActionMap& ma = a.maps[m];
		const InputActionMap& mb = b.maps[m];
		if(ma.name != mb.name || ma.enabledByDefault != mb.enabledByDefault || ma.actions.size() != mb.actions.size()) return false;
		for(size_t i = 0; i < ma.actions.size(); ++i) {
			const InputAction& x = ma.actions[i];
			const InputAction& y = mb.actions[i];
			if(x.name != y.name || x.type != y.type || x.pressPoint != y.pressPoint || x.deadzoneMin != y.deadzoneMin ||
				x.deadzoneMax != y.deadzoneMax || x.bindings.size() != y.bindings.size()) return false;
			for(size_t k = 0; k < x.bindings.size(); ++k) {
				const InputBinding& p = x.bindings[k];
				const InputBinding& q = y.bindings[k];
				if(p.composite != q.composite || p.path != q.path || p.parts != q.parts || p.modifier != q.modifier ||
					p.scale != q.scale || p.normalize != q.normalize || p.hasDeadzone != q.hasDeadzone ||
					p.deadzoneMin != q.deadzoneMin || p.deadzoneMax != q.deadzoneMax) return false;
			}
		}
	}
	return true;
}

void TestAssetRoundTripAndTemplates() {
	const InputActionAsset original = Parse(kTestAsset);
	const std::string written = WriteInputActionsYaml(original);
	const InputActionAsset reparsed = Parse(written.c_str());
	CHECK(SameAsset(original, reparsed));

	InputActionAsset broken;
	std::string error;
	CHECK(!ParseInputActionsYaml("Maps: [{Name: A, Actions: [{Name: B, Type: Banana}]}]", broken, &error));
	CHECK(!ParseInputActionsYaml("Maps: [{Name: A, Actions: [{Name: B, Bindings: [{Composite: 2DVector, Up: <Keyboard>/w}, {Scale: 2}]}]}]", broken, &error));

	// Templates ship the same assets as the defaults compiled into the games; every path must parse.
	struct Entry { const char* game; const char* text; };
	const Entry entries[] = {
		{ "Shardfall", DemoGames::InputAssets::kShardfall },
		{ "NightApex", DemoGames::InputAssets::kNightApex },
		{ "PrismRun", DemoGames::InputAssets::kPrismRun },
		{ "ToppleYard", DemoGames::InputAssets::kToppleYard },
		{ "AssemblyArena", DemoGames::InputAssets::kAssemblyArena },
	};
	std::filesystem::path root = std::filesystem::current_path();
	for(int up = 0; up < 6 && !std::filesystem::exists(root / "Templates"); ++up) root = root.parent_path();
	const char* rootEnv = std::getenv("GE_REPOSITORY_ROOT");
	if(rootEnv && *rootEnv) root = rootEnv;
	for(const Entry& entry : entries) {
		const InputActionAsset embedded = Parse(entry.text);
		for(const InputActionMap& map : embedded.maps) {
			for(const InputAction& action : map.actions) {
				for(const InputBinding& binding : action.bindings) {
					if(binding.composite == CompositeType::None) CHECK(IsValidControlPath(binding.path));
					for(int p = 0; p < CompositePartCount(binding.composite); ++p) {
						CHECK(!binding.parts[static_cast<size_t>(p)].empty());
						for(const std::string& path : binding.parts[static_cast<size_t>(p)]) CHECK(IsValidControlPath(path));
					}
					if(!binding.modifier.empty()) CHECK(IsValidControlPath(binding.modifier));
				}
			}
		}
		const std::filesystem::path file = root / "Templates" / entry.game / "Asset" / "Input" / (std::string(entry.game) + ".inputactions");
		if(!std::filesystem::exists(file)) {
			std::printf("template asset not found (run from the repository): %s\n", file.string().c_str());
			CHECK(false);
		}
		InputActionAsset shipped;
		CHECK(LoadInputActionsFile(file, shipped, &error));
		CHECK(SameAsset(embedded, shipped));

		InputActionSystem system;
		CHECK(LoadInputActionsDirectory(file.parent_path(), system) == 1);
		CHECK(system.HasMap(embedded.maps.front().name));
	}
	std::printf("asset round trip and templates ok\n");
}

} // namespace

int main() {
	TestControlPaths();
	TestComposites();
	TestDeadzones();
	TestEdgesModifiersAndMaps();
	TestInjection();
	TestRebindSaveLoad();
	TestAssetRoundTripAndTemplates();
	std::printf("InputActionsSmokeTest passed\n");
	return 0;
}
