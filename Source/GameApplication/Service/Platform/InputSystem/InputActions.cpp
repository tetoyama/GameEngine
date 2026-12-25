// =======================================================================
//
// InputActions.cpp
//
// =======================================================================
#include "Platform/InputSystem/InputActions.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace input {
namespace {

using platform::Key;
using platform::GamepadButton;

std::string Lower(std::string_view text){
	std::string out(text);
	for(char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return out;
}

bool EqualsNoCase(std::string_view a, std::string_view b){
	if(a.size() != b.size()) return false;
	for(size_t i = 0; i < a.size(); ++i){
		if(std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
	}
	return true;
}

struct KeyName { const char* name; Key key; };

const std::vector<KeyName>& KeyNames(){
	static const std::vector<KeyName> names = [](){
		std::vector<KeyName> list;
		static const char* letters[] = { "a","b","c","d","e","f","g","h","i","j","k","l","m","n","o","p","q","r","s","t","u","v","w","x","y","z" };
		for(int i = 0; i < 26; ++i) list.push_back({ letters[i], static_cast<Key>(static_cast<int>(Key::A) + i) });
		static const char* digits[] = { "0","1","2","3","4","5","6","7","8","9" };
		for(int i = 0; i < 10; ++i) list.push_back({ digits[i], static_cast<Key>(static_cast<int>(Key::Num0) + i) });
		static const char* functions[] = { "f1","f2","f3","f4","f5","f6","f7","f8","f9","f10","f11","f12" };
		for(int i = 0; i < 12; ++i) list.push_back({ functions[i], static_cast<Key>(static_cast<int>(Key::F1) + i) });
		const KeyName named[] = {
			{ "space", Key::Space }, { "enter", Key::Enter }, { "escape", Key::Escape }, { "tab", Key::Tab },
			{ "backspace", Key::Backspace }, { "leftArrow", Key::Left }, { "rightArrow", Key::Right },
			{ "upArrow", Key::Up }, { "downArrow", Key::Down }, { "leftShift", Key::LeftShift },
			{ "rightShift", Key::RightShift }, { "leftCtrl", Key::LeftControl }, { "rightCtrl", Key::RightControl },
			{ "leftAlt", Key::LeftAlt }, { "rightAlt", Key::RightAlt }, { "comma", Key::Comma }, { "period", Key::Period },
			{ "minus", Key::Minus }, { "equals", Key::Equals }, { "slash", Key::Slash }, { "semicolon", Key::Semicolon },
			{ "quote", Key::Quote }, { "leftBracket", Key::LeftBracket }, { "rightBracket", Key::RightBracket },
			{ "backslash", Key::Backslash }, { "backquote", Key::Backquote }, { "home", Key::Home }, { "end", Key::End },
			{ "pageUp", Key::PageUp }, { "pageDown", Key::PageDown }, { "insert", Key::Insert }, { "delete", Key::Delete },
		};
		for(const KeyName& entry : named) list.push_back(entry);
		return list;
	}();
	return names;
}

struct PairName { const char* name; Key a; Key b; };
const PairName kPairs[] = {
	{ "shift", Key::LeftShift, Key::RightShift },
	{ "ctrl", Key::LeftControl, Key::RightControl },
	{ "alt", Key::LeftAlt, Key::RightAlt },
};

struct ButtonName { const char* name; GamepadButton button; };
const ButtonName kGamepadButtons[] = {
	{ "buttonSouth", GamepadButton::South }, { "buttonEast", GamepadButton::East },
	{ "buttonWest", GamepadButton::West }, { "buttonNorth", GamepadButton::North },
	{ "select", GamepadButton::Back }, { "start", GamepadButton::Start },
	{ "leftStickPress", GamepadButton::LeftStick }, { "rightStickPress", GamepadButton::RightStick },
	{ "leftShoulder", GamepadButton::LeftShoulder }, { "rightShoulder", GamepadButton::RightShoulder },
	{ "dpad/up", GamepadButton::DPadUp }, { "dpad/down", GamepadButton::DPadDown },
	{ "dpad/left", GamepadButton::DPadLeft }, { "dpad/right", GamepadButton::DPadRight },
};

const char* kMouseButtonNames[] = { "leftButton", "rightButton", "middleButton" };
const char* kStickSuffix[] = { "", "/x", "/y", "/up", "/down", "/left", "/right" };
const char* kScrollNames[] = { "scroll", "scroll/up", "scroll/down" };
const char* kDeltaNames[] = { "delta", "delta/x", "delta/y" };
const char* kPositionNames[] = { "position", "position/x", "position/y" };

const char* KeyToName(Key key){
	for(const KeyName& entry : KeyNames()) if(entry.key == key) return entry.name;
	return nullptr;
}

std::string DeviceToken(const Control& control){
	switch(control.Device()){
	case DeviceKind::Keyboard: return "<Keyboard>";
	case DeviceKind::Mouse: return "<Mouse>";
	case DeviceKind::Gamepad:
		return control.gamepad < 0 ? std::string("<Gamepad>") : "<Gamepad" + std::to_string(control.gamepad) + ">";
	default: return {};
	}
}

std::string ControlName(const Control& control){
	switch(control.kind){
	case ControlKind::Key: { const char* n = KeyToName(static_cast<Key>(control.a)); return n ? n : ""; }
	case ControlKind::AnyKey:
		for(const PairName& pair : kPairs) if(static_cast<uint16_t>(pair.a) == control.a) return pair.name;
		return {};
	case ControlKind::MouseButton: return control.a < kMouseButtonCount ? kMouseButtonNames[control.a] : "";
	case ControlKind::MouseScroll: return control.a < 3 ? kScrollNames[control.a] : "";
	case ControlKind::MouseDelta: return control.b < 3 ? kDeltaNames[control.b] : "";
	case ControlKind::MousePosition: return control.b < 3 ? kPositionNames[control.b] : "";
	case ControlKind::GamepadButton:
		for(const ButtonName& entry : kGamepadButtons) if(static_cast<uint16_t>(entry.button) == control.a) return entry.name;
		return {};
	case ControlKind::GamepadStick:
		return std::string(control.a == 0 ? "leftStick" : "rightStick") + (control.b < 7 ? kStickSuffix[control.b] : "");
	case ControlKind::GamepadTrigger: return control.a == 0 ? "leftTrigger" : "rightTrigger";
	case ControlKind::GamepadDpad: return "dpad";
	default: return {};
	}
}

std::string MakePath(const Control& control){
	const std::string name = ControlName(control);
	if(name.empty()) return {};
	return DeviceToken(control) + "/" + name;
}

float Clamp01(float v){ return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// どのパッドを読むか。gamepad < 0 なら、値の大きい (押されている) パッドを採る。
template<typename Fn>
Value2 ReadPads(const DeviceSnapshot& snapshot, int8_t gamepad, Fn read){
	if(gamepad >= 0){
		if(gamepad >= kMaxGamepads || !snapshot.gamepads[static_cast<size_t>(gamepad)].connected) return {};
		return read(snapshot.gamepads[static_cast<size_t>(gamepad)]);
	}
	Value2 best;
	for(const platform::GamepadState& pad : snapshot.gamepads){
		if(!pad.connected) continue;
		const Value2 v = read(pad);
		if(v.Magnitude() > best.Magnitude()) best = v;
	}
	return best;
}

} // namespace

float Value2::Magnitude() const { return std::sqrt(x * x + y * y); }

// ---------------------------------------------------------------- DeviceSnapshot

bool DeviceSnapshot::Key(platform::Key key) const {
	const size_t i = static_cast<size_t>(key);
	return i < keys.size() && keys[i];
}

void DeviceSnapshot::SetKey(platform::Key key, bool down){
	const size_t i = static_cast<size_t>(key);
	if(i < keys.size() && key != platform::Key::Unknown) keys[i] = down;
}

DeviceSnapshot DeviceSnapshot::FromPlatform(const platform::IInput& input){
	DeviceSnapshot snapshot;
	// 1 Frame の間に押して離したキーも、この Frame は押されたことにする。
	for(size_t i = 1; i < kKeyCount; ++i){
		const auto key = static_cast<platform::Key>(i);
		snapshot.keys[i] = input.IsKeyHeld(key) || input.WasKeyPressed(key);
	}
	for(size_t i = 0; i < kMouseButtonCount; ++i) snapshot.mouseButtons[i] = input.IsMouseHeld(static_cast<platform::MouseButton>(i));
	snapshot.mouseX = input.MouseX();
	snapshot.mouseY = input.MouseY();
	snapshot.scrollDelta = input.MouseWheel();
	for(int i = 0; i < kMaxGamepads; ++i) snapshot.gamepads[static_cast<size_t>(i)] = input.Gamepad(i);
	return snapshot;
}

// ---------------------------------------------------------------- Control

DeviceKind Control::Device() const {
	switch(kind){
	case ControlKind::Key:
	case ControlKind::AnyKey: return DeviceKind::Keyboard;
	case ControlKind::MouseButton:
	case ControlKind::MouseDelta:
	case ControlKind::MousePosition:
	case ControlKind::MouseScroll: return DeviceKind::Mouse;
	case ControlKind::GamepadButton:
	case ControlKind::GamepadStick:
	case ControlKind::GamepadTrigger:
	case ControlKind::GamepadDpad: return DeviceKind::Gamepad;
	default: return DeviceKind::None;
	}
}

bool Control::IsAnalog() const {
	return kind == ControlKind::GamepadStick || kind == ControlKind::GamepadTrigger;
}

bool Control::IsVector() const {
	return ((kind == ControlKind::GamepadStick || kind == ControlKind::MouseDelta || kind == ControlKind::MousePosition) && b == 0) || kind == ControlKind::GamepadDpad;
}

bool ParseControlPath(std::string_view path, Control& out){
	out = Control{};
	while(!path.empty() && std::isspace(static_cast<unsigned char>(path.front()))) path.remove_prefix(1);
	while(!path.empty() && std::isspace(static_cast<unsigned char>(path.back()))) path.remove_suffix(1);
	if(path.size() < 4 || path.front() != '<') return false;
	const size_t close = path.find('>');
	if(close == std::string_view::npos || close + 1 >= path.size() || path[close + 1] != '/') return false;
	const std::string device = Lower(path.substr(1, close - 1));
	const std::string_view name = path.substr(close + 2);
	if(name.empty()) return false;

	Control control;
	if(device == "keyboard"){
		for(const KeyName& entry : KeyNames()){
			if(EqualsNoCase(entry.name, name)){
				control.kind = ControlKind::Key;
				control.a = static_cast<uint16_t>(entry.key);
				out = control;
				return true;
			}
		}
		if(name.size() == 6 && EqualsNoCase(name.substr(0, 5), "digit") && std::isdigit(static_cast<unsigned char>(name[5]))){
			control.kind = ControlKind::Key;
			control.a = static_cast<uint16_t>(static_cast<int>(Key::Num0) + (name[5] - '0'));
			out = control;
			return true;
		}
		for(const PairName& pair : kPairs){
			if(EqualsNoCase(pair.name, name)){
				control.kind = ControlKind::AnyKey;
				control.a = static_cast<uint16_t>(pair.a);
				control.b = static_cast<uint16_t>(pair.b);
				out = control;
				return true;
			}
		}
		return false;
	}
	if(device == "mouse"){
		for(uint16_t i = 0; i < kMouseButtonCount; ++i){
			if(EqualsNoCase(kMouseButtonNames[i], name)){ control.kind = ControlKind::MouseButton; control.a = i; out = control; return true; }
		}
		for(uint16_t i = 0; i < 3; ++i){
			if(EqualsNoCase(kScrollNames[i], name)){ control.kind = ControlKind::MouseScroll; control.a = i; out = control; return true; }
		}
		for(uint16_t i = 0; i < 3; ++i){
			if(EqualsNoCase(kDeltaNames[i], name)){ control.kind = ControlKind::MouseDelta; control.b = i; out = control; return true; }
			if(EqualsNoCase(kPositionNames[i], name)){ control.kind = ControlKind::MousePosition; control.b = i; out = control; return true; }
		}
		if(EqualsNoCase(name, "scroll/y")){ control.kind = ControlKind::MouseScroll; control.a = 0; out = control; return true; }
		return false;
	}
	if(device.rfind("gamepad", 0) == 0){
		const std::string index = device.substr(7);
		if(!index.empty()){
			if(index.size() != 1 || index[0] < '0' || index[0] >= '0' + kMaxGamepads) return false;
			control.gamepad = static_cast<int8_t>(index[0] - '0');
		}
		for(const ButtonName& entry : kGamepadButtons){
			if(EqualsNoCase(entry.name, name)){
				control.kind = ControlKind::GamepadButton;
				control.a = static_cast<uint16_t>(entry.button);
				out = control;
				return true;
			}
		}
		if(EqualsNoCase(name, "dpad")){ control.kind = ControlKind::GamepadDpad; out = control; return true; }
		if(EqualsNoCase(name, "leftTrigger") || EqualsNoCase(name, "rightTrigger")){
			control.kind = ControlKind::GamepadTrigger;
			control.a = EqualsNoCase(name, "leftTrigger") ? 0 : 1;
			out = control;
			return true;
		}
		for(uint16_t stick = 0; stick < 2; ++stick){
			const std::string base = stick == 0 ? "leftStick" : "rightStick";
			for(uint16_t part = 0; part < 7; ++part){
				if(EqualsNoCase(base + kStickSuffix[part], name)){
					control.kind = ControlKind::GamepadStick;
					control.a = stick;
					control.b = part;
					out = control;
					return true;
				}
			}
		}
		return false;
	}
	return false;
}

bool IsValidControlPath(std::string_view path){
	Control control;
	return ParseControlPath(path, control);
}

std::string CanonicalControlPath(std::string_view path){
	Control control;
	if(!ParseControlPath(path, control)) return {};
	return MakePath(control);
}

std::string ControlDisplayName(std::string_view path){
	Control control;
	if(!ParseControlPath(path, control)) return std::string(path);
	std::string name = ControlName(control);
	if(control.kind == ControlKind::Key && name.size() == 1){
		name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
		return name;
	}
	std::string out;
	for(size_t i = 0; i < name.size(); ++i){
		const char c = name[i];
		if(c == '/'){ out += ' '; continue; }
		if(i == 0){ out += static_cast<char>(std::toupper(static_cast<unsigned char>(c))); continue; }
		if(std::isupper(static_cast<unsigned char>(c))) out += ' ';
		out += c;
	}
	if(control.Device() == DeviceKind::Gamepad) out = "Pad " + out;
	if(control.Device() == DeviceKind::Mouse) out = "Mouse " + out;
	return out;
}

std::string ControlPromptName(std::string_view path){
	Control control;
	if(!ParseControlPath(path, control)) return {};
	const std::string name = ControlName(control);
	static const std::pair<const char*, const char*> names[] = {
		{ "buttonSouth", "A" }, { "buttonEast", "B" }, { "buttonWest", "X" }, { "buttonNorth", "Y" }, { "select", "View" }, { "start", "Menu" },
		{ "leftShoulder", "LB" }, { "rightShoulder", "RB" }, { "leftTrigger", "LT" }, { "rightTrigger", "RT" },
		{ "leftStickPress", "LS" }, { "rightStickPress", "RS" }, { "leftButton", "Left Click" }, { "rightButton", "Right Click" }, { "middleButton", "Middle Click" },
	};
	for(const auto& [from, to] : names) if(name == from) return to;
	std::string shown = ControlDisplayName(path);
	for(const std::string_view prefix : { "Pad ", "Mouse " }) if(shown.starts_with(prefix)) shown.erase(0, prefix.size());
	if(!shown.empty()) shown[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(shown[0])));
	return shown;
}

Value2 ReadControl(const DeviceSnapshot& snapshot, const Control& control){
	switch(control.kind){
	case ControlKind::Key:
		return { control.a < kKeyCount && snapshot.keys[control.a] ? 1.0f : 0.0f, 0.0f };
	case ControlKind::AnyKey: {
		const bool down = (control.a < kKeyCount && snapshot.keys[control.a]) || (control.b < kKeyCount && snapshot.keys[control.b]);
		return { down ? 1.0f : 0.0f, 0.0f };
	}
	case ControlKind::MouseButton:
		return { control.a < kMouseButtonCount && snapshot.mouseButtons[control.a] ? 1.0f : 0.0f, 0.0f };
	case ControlKind::MouseDelta:
		if(control.b == 1) return { snapshot.mouseDeltaX, 0.0f };
		if(control.b == 2) return { snapshot.mouseDeltaY, 0.0f };
		return { snapshot.mouseDeltaX, snapshot.mouseDeltaY };
	case ControlKind::MousePosition:
		if(control.b == 1) return { snapshot.mouseX, 0.0f };
		if(control.b == 2) return { snapshot.mouseY, 0.0f };
		return { snapshot.mouseX, snapshot.mouseY };
	case ControlKind::MouseScroll: {
		const float d = snapshot.scrollDelta;
		if(control.a == 1) return { d > 0.0f ? d : 0.0f, 0.0f };
		if(control.a == 2) return { d < 0.0f ? -d : 0.0f, 0.0f };
		return { d, 0.0f };
	}
	case ControlKind::GamepadButton:
		return ReadPads(snapshot, control.gamepad, [&](const platform::GamepadState& pad){
			return Value2{ pad.Pressed(static_cast<GamepadButton>(control.a)) ? 1.0f : 0.0f, 0.0f };
		});
	case ControlKind::GamepadTrigger:
		return ReadPads(snapshot, control.gamepad, [&](const platform::GamepadState& pad){
			return Value2{ Clamp01(control.a == 0 ? pad.leftTrigger : pad.rightTrigger), 0.0f };
		});
	case ControlKind::GamepadDpad:
		return ReadPads(snapshot, control.gamepad, [](const platform::GamepadState& pad){
			const float x = (pad.Pressed(GamepadButton::DPadRight) ? 1.0f : 0.0f) - (pad.Pressed(GamepadButton::DPadLeft) ? 1.0f : 0.0f);
			const float y = (pad.Pressed(GamepadButton::DPadUp) ? 1.0f : 0.0f) - (pad.Pressed(GamepadButton::DPadDown) ? 1.0f : 0.0f);
			return Value2{ x, y };
		});
	case ControlKind::GamepadStick:
		return ReadPads(snapshot, control.gamepad, [&](const platform::GamepadState& pad){
			const float x = control.a == 0 ? pad.leftX : pad.rightX;
			const float y = control.a == 0 ? pad.leftY : pad.rightY;
			switch(control.b){
			case 0: return Value2{ x, y };
			case 1: return Value2{ x, 0.0f };
			case 2: return Value2{ y, 0.0f };
			case 3: return Value2{ y > 0.0f ? y : 0.0f, 0.0f };
			case 4: return Value2{ y < 0.0f ? -y : 0.0f, 0.0f };
			case 5: return Value2{ x < 0.0f ? -x : 0.0f, 0.0f };
			case 6: return Value2{ x > 0.0f ? x : 0.0f, 0.0f };
			default: return Value2{};
			}
		});
	default:
		return {};
	}
}

const std::vector<std::string>& KnownControlPaths(){
	static const std::vector<std::string> paths = [](){
		std::vector<std::string> list;
		for(const KeyName& entry : KeyNames()) list.push_back(std::string("<Keyboard>/") + entry.name);
		for(const PairName& pair : kPairs) list.push_back(std::string("<Keyboard>/") + pair.name);
		for(const char* name : kMouseButtonNames) list.push_back(std::string("<Mouse>/") + name);
		for(const char* name : kScrollNames) list.push_back(std::string("<Mouse>/") + name);
		for(const char* name : kDeltaNames) list.push_back(std::string("<Mouse>/") + name);
		for(const char* name : kPositionNames) list.push_back(std::string("<Mouse>/") + name);
		for(const ButtonName& entry : kGamepadButtons) list.push_back(std::string("<Gamepad>/") + entry.name);
		list.push_back("<Gamepad>/dpad");
		for(const char* stick : { "leftStick", "rightStick" }){
			for(const char* suffix : kStickSuffix) list.push_back(std::string("<Gamepad>/") + stick + suffix);
		}
		list.push_back("<Gamepad>/leftTrigger");
		list.push_back("<Gamepad>/rightTrigger");
		return list;
	}();
	return paths;
}

std::optional<std::string> DetectPressedControl(const DeviceSnapshot& previous, const DeviceSnapshot& current, float threshold){
	for(const KeyName& entry : KeyNames()){
		const size_t i = static_cast<size_t>(entry.key);
		if(current.keys[i] && !previous.keys[i]) return std::string("<Keyboard>/") + entry.name;
	}
	for(size_t i = 0; i < kMouseButtonCount; ++i){
		if(current.mouseButtons[i] && !previous.mouseButtons[i]) return std::string("<Mouse>/") + kMouseButtonNames[i];
	}
	for(int pad = 0; pad < kMaxGamepads; ++pad){
		const platform::GamepadState& now = current.gamepads[static_cast<size_t>(pad)];
		const platform::GamepadState& before = previous.gamepads[static_cast<size_t>(pad)];
		if(!now.connected) continue;
		for(const ButtonName& entry : kGamepadButtons){
			if(now.Pressed(entry.button) && !before.Pressed(entry.button)) return std::string("<Gamepad>/") + entry.name;
		}
		const float triggersNow[2] = { now.leftTrigger, now.rightTrigger };
		const float triggersBefore[2] = { before.leftTrigger, before.rightTrigger };
		for(int t = 0; t < 2; ++t){
			if(triggersNow[t] >= threshold && triggersBefore[t] < threshold) return std::string("<Gamepad>/") + (t == 0 ? "leftTrigger" : "rightTrigger");
		}
		for(int stick = 0; stick < 2; ++stick){
			const float xs[2] = { stick == 0 ? before.leftX : before.rightX, stick == 0 ? now.leftX : now.rightX };
			const float ys[2] = { stick == 0 ? before.leftY : before.rightY, stick == 0 ? now.leftY : now.rightY };
			const char* base = stick == 0 ? "<Gamepad>/leftStick" : "<Gamepad>/rightStick";
			const float dirsBefore[4] = { ys[0], -ys[0], -xs[0], xs[0] };
			const float dirsNow[4] = { ys[1], -ys[1], -xs[1], xs[1] };
			for(int d = 0; d < 4; ++d){
				if(dirsNow[d] >= threshold && dirsBefore[d] < threshold) return std::string(base) + kStickSuffix[3 + d];
			}
		}
	}
	return std::nullopt;
}

// ---------------------------------------------------------------- Deadzone

float ApplyAxisDeadzone(float value, float min, float max){
	const float magnitude = std::fabs(value);
	if(magnitude < min || magnitude <= 0.0f) return 0.0f;
	const float range = max - min;
	const float scaled = range > 1e-6f ? Clamp01((magnitude - min) / range) : 1.0f;
	return value < 0.0f ? -scaled : scaled;
}

Value2 ApplyRadialDeadzone(Value2 value, float min, float max){
	const float magnitude = value.Magnitude();
	if(magnitude <= 0.0f) return {};
	const float scaled = ApplyAxisDeadzone(magnitude, min, max);
	if(scaled <= 0.0f) return {};
	const float k = scaled / magnitude;
	return { value.x * k, value.y * k };
}

// ---------------------------------------------------------------- Asset model

const char* ActionTypeName(ActionType type){
	switch(type){
	case ActionType::Button: return "Button";
	case ActionType::Value: return "Value";
	case ActionType::Vector2: return "Vector2";
	}
	return "Button";
}

bool ParseActionType(std::string_view text, ActionType& out){
	if(EqualsNoCase(text, "Button")){ out = ActionType::Button; return true; }
	if(EqualsNoCase(text, "Value") || EqualsNoCase(text, "Axis")){ out = ActionType::Value; return true; }
	if(EqualsNoCase(text, "Vector2")){ out = ActionType::Vector2; return true; }
	return false;
}

const char* CompositeTypeName(CompositeType type){
	switch(type){
	case CompositeType::None: return "None";
	case CompositeType::Axis1D: return "1DAxis";
	case CompositeType::Vector2D: return "2DVector";
	}
	return "None";
}

bool ParseCompositeType(std::string_view text, CompositeType& out){
	if(text.empty() || EqualsNoCase(text, "None")){ out = CompositeType::None; return true; }
	if(EqualsNoCase(text, "1DAxis") || EqualsNoCase(text, "Axis")){ out = CompositeType::Axis1D; return true; }
	if(EqualsNoCase(text, "2DVector") || EqualsNoCase(text, "Dpad")){ out = CompositeType::Vector2D; return true; }
	return false;
}

int CompositePartCount(CompositeType type){
	switch(type){
	case CompositeType::Axis1D: return 2;
	case CompositeType::Vector2D: return 4;
	default: return 0;
	}
}

const char* CompositePartName(CompositeType type, int part){
	if(type == CompositeType::Axis1D){
		if(part == kPartNegative) return "Negative";
		if(part == kPartPositive) return "Positive";
	}
	if(type == CompositeType::Vector2D){
		static const char* names[] = { "Up", "Down", "Left", "Right" };
		if(part >= 0 && part < 4) return names[part];
	}
	return "";
}

int ParseCompositePart(CompositeType type, std::string_view name){
	for(int i = 0; i < CompositePartCount(type); ++i){
		if(EqualsNoCase(CompositePartName(type, i), name)) return i;
	}
	return -1;
}

const InputAction* InputActionMap::FindAction(std::string_view actionName) const {
	for(const InputAction& action : actions) if(action.name == actionName) return &action;
	return nullptr;
}

InputAction* InputActionMap::FindAction(std::string_view actionName){
	for(InputAction& action : actions) if(action.name == actionName) return &action;
	return nullptr;
}

const InputActionMap* InputActionAsset::FindMap(std::string_view mapName) const {
	for(const InputActionMap& map : maps) if(map.name == mapName) return &map;
	return nullptr;
}

InputActionMap* InputActionAsset::FindMap(std::string_view mapName){
	for(InputActionMap& map : maps) if(map.name == mapName) return &map;
	return nullptr;
}

// ---------------------------------------------------------------- InputActionSystem

void InputActionSystem::AddAsset(const InputActionAsset& asset, bool replaceExisting){
	for(const InputActionMap& map : asset.maps){
		bool found = false;
		for(InputActionMap& existing : m_maps){
			if(existing.name != map.name) continue;
			found = true;
			if(replaceExisting) existing = map;
		}
		if(!found) m_maps.push_back(map);
	}
	Rebuild();
}

void InputActionSystem::AddMap(const InputActionMap& map, bool replaceExisting){
	InputActionAsset asset;
	asset.maps.push_back(map);
	AddAsset(asset, replaceExisting);
}

bool InputActionSystem::RemoveMap(std::string_view mapName){
	const auto it = std::find_if(m_maps.begin(), m_maps.end(), [&](const InputActionMap& map){ return map.name == mapName; });
	if(it == m_maps.end()) return false;
	m_mapEnabled.erase(it->name);
	m_maps.erase(it);
	Rebuild();
	return true;
}

void InputActionSystem::Clear(){
	m_maps.clear();
	m_runtime.clear();
	m_index.clear();
	m_mapEnabled.clear();
	m_rebind = {};
}

bool InputActionSystem::HasMap(std::string_view mapName) const { return FindMap(mapName) != nullptr; }

const InputActionMap* InputActionSystem::FindMap(std::string_view mapName) const {
	for(const InputActionMap& map : m_maps) if(map.name == mapName) return &map;
	return nullptr;
}

std::vector<std::string> InputActionSystem::MapNames() const {
	std::vector<std::string> names;
	for(const InputActionMap& map : m_maps) names.push_back(map.name);
	return names;
}

bool InputActionSystem::EnableMap(std::string_view mapName, bool enable){
	for(size_t i = 0; i < m_maps.size(); ++i){
		if(m_maps[i].name != mapName) continue;
		MapRuntime& runtime = m_runtime[i];
		m_mapEnabled[m_maps[i].name] = enable;
		if(runtime.enabled == enable) return true;
		runtime.enabled = enable;
		for(ActionRuntime& action : runtime.actions){
			action.state = {};
			action.deviceHeld = false;
			action.primed = false;
			// 有効化した時点で押されているデバイスは「押しっぱなし」扱い (次の Update で押下エッジを出さない)。
			if(enable) Prime(action);
		}
		return true;
	}
	return false;
}

bool InputActionSystem::SwitchToMap(std::string_view mapName){
	if(!HasMap(mapName)) return false;
	for(const InputActionMap& map : m_maps) EnableMap(map.name, map.name == mapName);
	return true;
}

bool InputActionSystem::IsMapEnabled(std::string_view mapName) const {
	for(size_t i = 0; i < m_maps.size(); ++i) if(m_maps[i].name == mapName) return m_runtime[i].enabled;
	return false;
}

void InputActionSystem::Rebuild(){
	// 名前で前の Runtime 状態 (注入 / 押下状態) を引き継ぐ。Map の有効・無効は m_mapEnabled が持つ。
	std::unordered_map<std::string, ActionRuntime> previous;
	for(MapRuntime& map : m_runtime){
		for(ActionRuntime& action : map.actions){
			previous[action.mapName + "/" + action.actionName] = action;
		}
	}

	m_runtime.clear();
	m_index.clear();
	m_runtime.resize(m_maps.size());
	for(size_t m = 0; m < m_maps.size(); ++m){
		const InputActionMap& map = m_maps[m];
		MapRuntime& runtime = m_runtime[m];
		const auto it = m_mapEnabled.find(map.name);
		runtime.enabled = it != m_mapEnabled.end() ? it->second : map.enabledByDefault;
		m_mapEnabled[map.name] = runtime.enabled;
		runtime.actions.resize(map.actions.size());
		for(size_t a = 0; a < map.actions.size(); ++a){
			ActionRuntime& action = runtime.actions[a];
			const auto old = previous.find(map.name + "/" + map.actions[a].name);
			if(old != previous.end()) action = old->second;
			action.definition = &map.actions[a];
			action.mapName = map.name;
			action.actionName = map.actions[a].name;
			ResolveAction(action);
			if(old == previous.end() && runtime.enabled) Prime(action);
			m_index[map.name + "/" + map.actions[a].name].push_back({ m, a });
			m_index[map.actions[a].name].push_back({ m, a });
		}
	}
}

void InputActionSystem::ResolveAction(ActionRuntime& runtime) const {
	const InputAction& action = *runtime.definition;
	runtime.bindings.clear();
	runtime.bindings.resize(action.bindings.size());
	for(size_t i = 0; i < action.bindings.size(); ++i){
		ResolvedBinding& resolved = runtime.bindings[i];
		resolved.source = action.bindings[i];
		InputBinding& binding = resolved.source;
		for(const BindingOverride& o : m_overrides){
			if(o.map != runtime.mapName || o.action != action.name || o.binding != static_cast<int>(i)) continue;
			if(o.part == kPathPart) binding.path = o.path;
			else if(o.part == kModifierPart) binding.modifier = o.path;
			else if(o.part >= 0 && o.part < kMaxCompositeParts){
				binding.parts[static_cast<size_t>(o.part)].clear();
				if(!o.path.empty()) binding.parts[static_cast<size_t>(o.part)].push_back(o.path);
			}
		}
		resolved.hasModifier = !binding.modifier.empty() && ParseControlPath(binding.modifier, resolved.modifier);
		if(binding.composite == CompositeType::None){
			resolved.valid = ParseControlPath(binding.path, resolved.control);
		} else {
			resolved.valid = true;
			for(int p = 0; p < CompositePartCount(binding.composite); ++p){
				for(const std::string& path : binding.parts[static_cast<size_t>(p)]){
					Control control;
					if(ParseControlPath(path, control)) resolved.parts[static_cast<size_t>(p)].push_back(control);
				}
			}
		}
	}
}

Value2 InputActionSystem::EvaluateBinding(const ActionRuntime& runtime, const ResolvedBinding& resolved) const {
	if(!resolved.valid) return {};
	const InputBinding& binding = resolved.source;
	const InputAction& action = *runtime.definition;
	if(!binding.modifier.empty()){
		if(!resolved.hasModifier) return {};
		if(ReadControl(m_snapshot, resolved.modifier).Magnitude() < 0.5f) return {};
	}
	const float dzMin = binding.hasDeadzone ? binding.deadzoneMin : action.deadzoneMin;
	const float dzMax = binding.hasDeadzone ? binding.deadzoneMax : action.deadzoneMax;
	auto part = [&](int index){
		float best = 0.0f;
		for(const Control& control : resolved.parts[static_cast<size_t>(index)]){
			float v = std::fabs(ReadControl(m_snapshot, control).x);
			if(control.IsAnalog()) v = ApplyAxisDeadzone(v, dzMin, dzMax);
			best = (std::max)(best, v);
		}
		return best;
	};

	Value2 value;
	switch(binding.composite){
	case CompositeType::None: {
		value = ReadControl(m_snapshot, resolved.control);
		if(resolved.control.IsAnalog()){
			if(resolved.control.IsVector()) value = ApplyRadialDeadzone(value, dzMin, dzMax);
			else value.x = ApplyAxisDeadzone(value.x, dzMin, dzMax);
		}
		if(action.type != ActionType::Vector2 && resolved.control.IsVector()) value = { value.Magnitude(), 0.0f };
		break;
	}
	case CompositeType::Axis1D:
		value = { part(kPartPositive) - part(kPartNegative), 0.0f };
		break;
	case CompositeType::Vector2D: {
		value = { part(kPartRight) - part(kPartLeft), part(kPartUp) - part(kPartDown) };
		const float length = value.Magnitude();
		if(binding.normalize && length > 1.0f){ value.x /= length; value.y /= length; }
		if(action.type != ActionType::Vector2) value = { value.Magnitude(), 0.0f };
		break;
	}
	}
	value.x *= binding.scale;
	value.y *= binding.scale;
	return value;
}

Value2 InputActionSystem::EvaluateDevice(const ActionRuntime& runtime) const {
	// デバイスの値 = Binding の中で一番大きいもの。
	Value2 device;
	for(const ResolvedBinding& binding : runtime.bindings){
		const Value2 v = EvaluateBinding(runtime, binding);
		if(v.Magnitude() > device.Magnitude()) device = v;
	}
	return device;
}

void InputActionSystem::Prime(ActionRuntime& runtime) const {
	runtime.deviceHeld = Actuated(*runtime.definition, EvaluateDevice(runtime).Magnitude());
	runtime.primed = true;
}

bool InputActionSystem::Actuated(const InputAction& action, float magnitude){
	if(action.type == ActionType::Button) return magnitude >= action.pressPoint;
	return magnitude > 1e-4f;
}

void InputActionSystem::Update(const DeviceSnapshot& snapshot){
	m_previousSnapshot = m_snapshot;
	m_snapshot = snapshot;
	++m_frame;
	if(DetectPressedControl(m_previousSnapshot, m_snapshot)){
		bool pad = false;
		for(size_t i = 0; i < m_snapshot.gamepads.size() && !pad; ++i){
			DeviceSnapshot before, now;
			before.gamepads[i] = m_previousSnapshot.gamepads[i];
			now.gamepads[i] = m_snapshot.gamepads[i];
			pad = DetectPressedControl(before, now).has_value();
		}
		m_usingGamepad = pad;
	}
	const bool muted = IsPlayerRebinding();
	for(MapRuntime& map : m_runtime){
		for(ActionRuntime& runtime : map.actions){
			const InputAction& action = *runtime.definition;
			if(!map.enabled || muted){
				runtime.state = {};
				runtime.deviceHeld = false;
				runtime.primed = false;
				continue;
			}
			const Value2 device = EvaluateDevice(runtime);
			// 持続注入と Tap を合成する。
			Value2 merged = device;
			if(runtime.hasHold && runtime.hold.Magnitude() > merged.Magnitude()) merged = runtime.hold;
			if(runtime.tapFrames > 0){
				if(merged.Magnitude() < 1.0f) merged = action.type == ActionType::Vector2 ? Value2{ 0.0f, 1.0f } : Value2{ 1.0f, 0.0f };
				--runtime.tapFrames;
			}
			if(!runtime.primed){
				// 有効化直後: 押しっぱなしのデバイスでは押下エッジを出さない (注入は出す)。
				runtime.deviceHeld = Actuated(action, device.Magnitude());
				runtime.primed = true;
			}
			const float magnitude = merged.Magnitude();
			const bool held = Actuated(action, magnitude);
			ActionState& state = runtime.state;
			state.value = merged;
			state.magnitude = magnitude;
			state.pressed = held && !runtime.deviceHeld;
			state.released = !held && runtime.deviceHeld;
			state.held = held;
			runtime.deviceHeld = held;
		}
	}
	ProcessRebind();
	ProcessPlayerRebind();
}

InputActionSystem::ActionRuntime* InputActionSystem::Find(std::string_view name){
	return const_cast<ActionRuntime*>(static_cast<const InputActionSystem*>(this)->Find(name));
}

const InputActionSystem::ActionRuntime* InputActionSystem::Find(std::string_view name) const {
	const auto it = m_index.find(std::string(name));
	if(it == m_index.end() || it->second.empty()) return nullptr;
	for(const auto& [m, a] : it->second){
		if(m_runtime[m].enabled) return &m_runtime[m].actions[a];
	}
	const auto& [m, a] = it->second.front();
	return &m_runtime[m].actions[a];
}

bool InputActionSystem::HasAction(std::string_view name) const { return Find(name) != nullptr; }

ActionState InputActionSystem::State(std::string_view name) const {
	const auto it = m_index.find(std::string(name));
	if(it == m_index.end()) return {};
	for(const auto& [m, a] : it->second){
		if(m_runtime[m].enabled) return m_runtime[m].actions[a].state;
	}
	return {};
}

bool InputActionSystem::WasPressed(std::string_view name) const { return State(name).pressed; }
bool InputActionSystem::WasReleased(std::string_view name) const { return State(name).released; }
bool InputActionSystem::IsHeld(std::string_view name) const { return State(name).held; }

float InputActionSystem::ReadValue(std::string_view name) const {
	const ActionState state = State(name);
	const ActionRuntime* runtime = Find(name);
	if(runtime && runtime->definition->type == ActionType::Vector2) return state.magnitude;
	return state.value.x;
}

Value2 InputActionSystem::ReadVector2(std::string_view name) const { return State(name).value; }

bool InputActionSystem::Drive(std::string_view name, Value2 value, bool pressed, bool released){
	ActionRuntime* runtime = Find(name);
	if(!runtime) return false;
	ActionState& state = runtime->state;
	state.value = value;
	state.magnitude = value.Magnitude();
	state.held = Actuated(*runtime->definition, state.magnitude);
	state.pressed = pressed;
	state.released = released;
	return true;
}

bool InputActionSystem::Drive(std::string_view name, bool held, bool pressed, bool released){
	ActionRuntime* runtime = Find(name);
	if(!runtime) return false;
	const bool vector = runtime->definition->type == ActionType::Vector2;
	return Drive(name, held ? (vector ? Value2{ 0.0f, 1.0f } : Value2{ 1.0f, 0.0f }) : Value2{}, pressed, released);
}

bool InputActionSystem::HoldInjected(std::string_view name, Value2 value){
	ActionRuntime* runtime = Find(name);
	if(!runtime) return false;
	runtime->hasHold = true;
	runtime->hold = value;
	return true;
}

bool InputActionSystem::TapInjected(std::string_view name, int frames){
	ActionRuntime* runtime = Find(name);
	if(!runtime) return false;
	runtime->tapFrames = (std::max)(1, frames);
	return true;
}

bool InputActionSystem::ReleaseInjected(std::string_view name){
	ActionRuntime* runtime = Find(name);
	if(!runtime) return false;
	runtime->hasHold = false;
	runtime->hold = {};
	runtime->tapFrames = 0;
	return true;
}

void InputActionSystem::ReleaseAllInjected(){
	for(MapRuntime& map : m_runtime){
		for(ActionRuntime& runtime : map.actions){
			runtime.hasHold = false;
			runtime.hold = {};
			runtime.tapFrames = 0;
		}
	}
}

bool InputActionSystem::SetBindingOverride(const BindingOverride& value){
	const InputActionMap* map = FindMap(value.map);
	if(!map) return false;
	const InputAction* action = map->FindAction(value.action);
	if(!action || value.binding < 0 || value.binding >= static_cast<int>(action->bindings.size())) return false;
	const InputBinding& binding = action->bindings[static_cast<size_t>(value.binding)];
	if(value.part == kPathPart && binding.composite != CompositeType::None) return false;
	if(value.part >= 0 && value.part >= CompositePartCount(binding.composite)) return false;
	if(value.part < kModifierPart) return false;
	BindingOverride normalized = value;
	if(!normalized.path.empty()){
		normalized.path = CanonicalControlPath(value.path);
		if(normalized.path.empty()) return false;
	}
	bool replaced = false;
	for(BindingOverride& existing : m_overrides){
		if(existing.map == value.map && existing.action == value.action && existing.binding == value.binding &&
			existing.part == value.part){
			existing.path = normalized.path;
			replaced = true;
		}
	}
	if(!replaced) m_overrides.push_back(normalized);
	++m_overrideRevision;
	Rebuild();
	return true;
}

bool InputActionSystem::RemoveBindingOverride(std::string_view map, std::string_view action, int binding, int part){
	const auto it = std::remove_if(m_overrides.begin(), m_overrides.end(), [&](const BindingOverride& o){
		return o.map == map && o.action == action && o.binding == binding && o.part == part;
	});
	if(it == m_overrides.end()) return false;
	m_overrides.erase(it, m_overrides.end());
	++m_overrideRevision;
	Rebuild();
	return true;
}

void InputActionSystem::ClearBindingOverrides(){
	if(m_overrides.empty()) return;
	m_overrides.clear();
	++m_overrideRevision;
	Rebuild();
}

void InputActionSystem::SetBindingOverrides(const std::vector<BindingOverride>& overrides){
	// まだ読み込まれていない Map 向けの Override も保持する (後から Asset が来たときに効く)。
	m_overrides.clear();
	for(BindingOverride o : overrides){
		if(!o.path.empty()){
			const std::string canonical = CanonicalControlPath(o.path);
			if(canonical.empty()) continue;
			o.path = canonical;
		}
		m_overrides.push_back(std::move(o));
	}
	++m_overrideRevision;
	Rebuild();
}

std::string InputActionSystem::EffectivePath(std::string_view map, std::string_view action, int binding, int part) const {
	for(const BindingOverride& o : m_overrides){
		if(o.map == map && o.action == action && o.binding == binding && o.part == part) return o.path;
	}
	const InputActionMap* m = FindMap(map);
	const InputAction* a = m ? m->FindAction(action) : nullptr;
	if(!a || binding < 0 || binding >= static_cast<int>(a->bindings.size())) return {};
	const InputBinding& b = a->bindings[static_cast<size_t>(binding)];
	if(part == kPathPart) return b.path;
	if(part == kModifierPart) return b.modifier;
	if(part >= 0 && part < kMaxCompositeParts){
		const auto& paths = b.parts[static_cast<size_t>(part)];
		return paths.empty() ? std::string{} : paths.front();
	}
	return {};
}

bool InputActionSystem::StartInteractiveRebind(std::string_view map, std::string_view action, int binding, int part){
	const InputActionMap* m = FindMap(map);
	const InputAction* a = m ? m->FindAction(action) : nullptr;
	if(!a || binding < 0 || binding >= static_cast<int>(a->bindings.size())) return false;
	m_rebind = {};
	m_rebind.active = true;
	m_rebind.target.map = std::string(map);
	m_rebind.target.action = std::string(action);
	m_rebind.target.binding = binding;
	m_rebind.target.part = part;
	m_completedRebind.reset();
	return true;
}

void InputActionSystem::CancelInteractiveRebind(){ m_rebind = {}; }

std::optional<BindingOverride> InputActionSystem::TakeCompletedRebind(){
	std::optional<BindingOverride> result = std::move(m_completedRebind);
	m_completedRebind.reset();
	return result;
}

void InputActionSystem::ProcessRebind(){
	if(!m_rebind.active) return;
	if(!m_rebind.armed){
		m_rebind.armed = true;
		return;
	}
	const std::optional<std::string> pressed = DetectPressedControl(m_previousSnapshot, m_snapshot);
	if(!pressed) return;
	if(*pressed == "<Keyboard>/escape"){
		m_rebind = {};
		return;
	}
	BindingOverride result = m_rebind.target;
	result.path = *pressed;
	m_rebind = {};
	if(SetBindingOverride(result)) m_completedRebind = result;
}


// ---------------------------------------------------------------- 遊ぶ人が割り当てを変える画面

int InputActionSystem::FindPlayerBinding(const InputAction& action, int part, bool gamepad) const {
	for(size_t i = 0; i < action.bindings.size(); ++i){
		// 種類は Asset に書いた Path で決める (割り当てを変えても同じ種類の中だけなので変わらない)。
		const InputBinding& binding = action.bindings[i];
		std::string_view path;
		if(part == kPathPart){
			if(binding.composite != CompositeType::None || action.type == ActionType::Vector2) continue;
			path = binding.path;
		} else {
			if(part < 0 || part >= CompositePartCount(binding.composite) || binding.parts[static_cast<size_t>(part)].empty()) continue;
			path = binding.parts[static_cast<size_t>(part)].front();
		}
		Control control;
		if(!ParseControlPath(path, control) || control.IsVector()) continue;
		if(control.kind == ControlKind::MouseDelta || control.kind == ControlKind::MousePosition || (control.kind == ControlKind::MouseScroll && control.a == 0)) continue;
		if((control.Device() == DeviceKind::Gamepad) == gamepad) return static_cast<int>(i);
	}
	return -1;
}

std::vector<std::string> InputActionSystem::EffectivePaths(const InputActionMap& map, const InputAction& action, int binding, int part) const {
	for(const BindingOverride& o : m_overrides){
		if(o.map == map.name && o.action == action.name && o.binding == binding && o.part == part) return o.path.empty() ? std::vector<std::string>{} : std::vector<std::string>{ o.path };
	}
	const InputBinding& source = action.bindings[static_cast<size_t>(binding)];
	std::vector<std::string> paths;
	if(part == kPathPart) paths.push_back(source.path);
	else paths = source.parts[static_cast<size_t>(part)];
	for(std::string& path : paths) path = CanonicalControlPath(path);
	return paths;
}

std::vector<InputActionSystem::PlayerControl> InputActionSystem::PlayerControls() const {
	std::vector<PlayerControl> list;
	for(const InputActionMap& map : m_maps){
		if(map.name == "UI" || !IsMapEnabled(map.name)) continue;
		for(const InputAction& action : map.actions){
			const auto add = [&](int part, CompositeType composite){
				const int keyboard = FindPlayerBinding(action, part, false), gamepad = FindPlayerBinding(action, part, true);
				if(keyboard < 0 && gamepad < 0) return;
				PlayerControl control{ map.name, action.name, part, part == kPathPart ? "" : CompositePartName(composite, part), {}, {} };
				if(keyboard >= 0) if(const auto paths = EffectivePaths(map, action, keyboard, part); !paths.empty()) control.keyboard = paths.front();
				if(gamepad >= 0) if(const auto paths = EffectivePaths(map, action, gamepad, part); !paths.empty()) control.gamepad = paths.front();
				if(control.keyboard == "<Keyboard>/escape") return;
				list.push_back(std::move(control));
			};
			CompositeType composite = CompositeType::None;
			for(const InputBinding& binding : action.bindings) if(composite == CompositeType::None) composite = binding.composite;
			if(composite == CompositeType::None) add(kPathPart, composite);
			else for(int part = 0; part < CompositePartCount(composite); ++part) add(part, composite);
		}
	}
	return list;
}

std::string InputActionSystem::FillPrompts(std::string_view text) const {
	const auto prompt = [&](std::string_view id) -> std::string {
		const size_t slash = id.find('/');
		if(slash == std::string_view::npos) return {};
		const InputActionMap* map = FindMap(id.substr(0, slash));
		std::string_view name = id.substr(slash + 1), partName;
		if(const size_t second = name.find('/'); second != std::string_view::npos){
			partName = name.substr(second + 1);
			name = name.substr(0, second);
		}
		const InputAction* action = map ? map->FindAction(name) : nullptr;
		if(!action) return {};
		CompositeType composite = CompositeType::None;
		for(const InputBinding& binding : action->bindings) if(composite == CompositeType::None) composite = binding.composite;
		const auto find = [&](int part, bool gamepad) -> std::string {
			const int binding = FindPlayerBinding(*action, part, gamepad);
			if(binding < 0) return {};
			const auto paths = EffectivePaths(*map, *action, binding, part);
			return paths.empty() ? std::string{} : ControlPromptName(paths.front());
		};
		const auto device = [&](bool gamepad) -> std::string {
			if(!partName.empty()) return find(ParseCompositePart(composite, partName), gamepad);
			if(composite != CompositeType::None){
				std::string all;
				for(int part = 0; part < CompositePartCount(composite); ++part){
					const std::string one = find(part, gamepad);
					if(!one.empty()) all += (all.empty() ? "" : " ") + one;
				}
				if(!all.empty()) return all;
			}
			// Stick 全体や、その 1 軸。
			for(const InputBinding& binding : action->bindings){
				Control control;
				if(binding.composite != CompositeType::None || !ParseControlPath(binding.path, control)) continue;
				if((control.Device() == DeviceKind::Gamepad) != gamepad) continue;
				if(control.kind == ControlKind::GamepadStick && control.b <= 2) return control.a == 0 ? "Left Stick" : "Right Stick";
				if(const std::string one = find(kPathPart, gamepad); !one.empty()) return one;
				return ControlPromptName(binding.path);
			}
			return {};
		};
		const std::string first = device(m_usingGamepad);
		return first.empty() ? device(!m_usingGamepad) : first;
	};
	std::string out;
	while(!text.empty()){
		const size_t open = text.find('{');
		const size_t close = open == std::string_view::npos ? open : text.find('}', open);
		if(close == std::string_view::npos) break;
		out += text.substr(0, open);
		const std::string name = prompt(text.substr(open + 1, close - open - 1));
		out += name.empty() ? std::string(text.substr(open, close - open + 1)) : name;
		text.remove_prefix(close + 1);
	}
	return out += text;
}

bool InputActionSystem::StartPlayerRebind(std::string_view map, std::string_view action, int part){
	const InputActionMap* m = FindMap(map);
	const InputAction* a = m ? m->FindAction(action) : nullptr;
	if(!a || (FindPlayerBinding(*a, part, false) < 0 && FindPlayerBinding(*a, part, true) < 0)) return false;
	m_playerRebind = {};
	m_playerRebind.active = true;
	m_playerRebind.target.map = std::string(map);
	m_playerRebind.target.action = std::string(action);
	m_playerRebind.target.part = part;
	return true;
}

void InputActionSystem::CancelPlayerRebind(){ m_playerRebind = {}; }

void InputActionSystem::ProcessPlayerRebind(){
	if(m_mute && ReadControl(m_snapshot, m_muteUntil).Magnitude() < 0.3f) m_mute = false;
	if(!m_playerRebind.active) return;
	if(!m_playerRebind.armed){
		m_playerRebind.armed = true;
		return;
	}
	const std::optional<std::string> pressed = DetectPressedControl(m_previousSnapshot, m_snapshot);
	if(!pressed) return;
	BindingOverride target = m_playerRebind.target;
	m_playerRebind = {};
	// 決めたキーがそのままメニューの決定や「戻る」にならないよう、離すまで何も反応させない。
	m_mute = ParseControlPath(*pressed, m_muteUntil);
	if(*pressed == "<Keyboard>/escape") return;
	const InputActionMap* map = FindMap(target.map);
	const InputAction* action = map ? map->FindAction(target.action) : nullptr;
	if(!action) return;
	target.binding = FindPlayerBinding(*action, target.part, pressed->starts_with("<Gamepad>"));
	if(target.binding < 0) return;
	target.path = *pressed;
	AssignPlayerBinding(target);
}

// 同じ物を指すか ("shift" は左右どちらの Shift とも重なる)。
static bool Overlaps(const std::string& a, const std::string& b){
	Control x, y;
	if(!ParseControlPath(a, x) || !ParseControlPath(b, y)) return false;
	if(y.kind == ControlKind::AnyKey) std::swap(x, y);
	if(x.kind == ControlKind::AnyKey) return (y.kind == ControlKind::Key || y.kind == ControlKind::AnyKey) && (y.a == x.a || y.a == x.b);
	return a == b;
}

void InputActionSystem::AssignPlayerBinding(const BindingOverride& target){
	const InputActionMap map = *FindMap(target.map);     // SetBindingOverride は m_maps を変えないが、読み違えないよう写しを使う
	const InputAction& own = *map.FindAction(target.action);
	const std::vector<std::string> old = EffectivePaths(map, own, target.binding, target.part);
	if(std::find(old.begin(), old.end(), target.path) == old.end()){
		// 同じ Map で使われていたら入れ替える。別の割り当てが残るなら、それだけにする。
		for(const InputAction& action : map.actions){
			for(size_t i = 0; i < action.bindings.size(); ++i){
				const InputBinding& binding = action.bindings[i];
				if(binding.modifier != own.bindings[static_cast<size_t>(target.binding)].modifier) continue;
				const int first = binding.composite == CompositeType::None ? kPathPart : 0;
				const int last = binding.composite == CompositeType::None ? kPathPart : CompositePartCount(binding.composite) - 1;
				for(int part = first; part <= last; ++part){
					const std::vector<std::string> paths = EffectivePaths(map, action, static_cast<int>(i), part);
					const auto same = [&](const std::string& path){ return Overlaps(path, target.path); };
					if(std::none_of(paths.begin(), paths.end(), same)) continue;
					const auto rest = std::find_if_not(paths.begin(), paths.end(), same);
					SetBindingOverride({ map.name, action.name, static_cast<int>(i), part, rest != paths.end() ? *rest : old.empty() ? std::string() : old.front() });
				}
			}
		}
	}
	SetBindingOverride(target);
}

} // namespace input
