// =======================================================================
// 
// InputSystem.cpp
// 
// =======================================================================
#include "InputSystem.h"
#include "buildSetting.h"      // _EDITOR
#include <windowsx.h>
#include <cassert>
#include <winerror.h>
#include <memory>
#include <optional>
#include <algorithm>
#include <cmath>
#include <Xinput.h>
#include <cstdlib>

#include "Platform/InputSystem/InputActionsYaml.h"
#include "Project/ProjectPaths.h"
#include "Platform/Windows/Win32KeyMap.h"


#pragma comment(lib, "xinput.lib")


InputService::InputService(){
	for(auto& g : m_gamepads) g = GamepadState{};
}

InputService::~InputService(){}

void InputService::ShowPlayerView(const RECT& rect, HWND host, bool covered){
	m_view = rect;
	m_viewHost = host ? host : m_window;
	m_viewCovered = covered;
	m_viewUpdate = m_updates;
}

std::optional<RECT> InputService::PlayerView() const{
#ifdef _EDITOR
	// ゲームモードはウィンドウ全体が Player View。
	if(!project::LaunchOptions().gameMode){
		if(m_viewUpdate == 0 || m_updates - m_viewUpdate > 1 || m_view.right - m_view.left <= 1 || m_view.bottom - m_view.top <= 1) return std::nullopt;
		return m_view;
	}
#endif
	RECT rect{};
	if(!GetClientRect(m_window, &rect)) return std::nullopt;
	return rect;
}

bool InputService::IsOverPlayerView(const WindowInputState& state) const{
#ifdef _EDITOR
	if(!project::LaunchOptions().gameMode){
		const std::optional<RECT> view = PlayerView();
		return view && !m_viewCovered && PtInRect(&*view, POINT{state.mouseState.x, state.mouseState.y});
	}
#endif
	return true;
}

// Main Window の外へ出した Play View には、Main Window のマウスの message が届かない。
void InputService::ReadFloatingView(){
	const auto it = m_windowStates.find(m_window);
	if(it == m_windowStates.end() || !PlayerView() || m_viewHost == m_window || !m_viewHost || GetForegroundWindow() != m_viewHost) return;
	POINT cursor{};
	if(GetCursorPos(&cursor) && ScreenToClient(m_window, &cursor)) OnMouseMove(it->second, cursor.x, cursor.y);
	static constexpr int kButtons[MouseButtonCount] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
	for(int button = 0; button < MouseButtonCount; ++button){
		const bool down = (GetAsyncKeyState(kButtons[button]) & 0x8000) != 0;
		if(down == m_floatingDown[button]) continue;
		m_floatingDown[button] = down;
		if(down) OnMouseButtonDown(it->second, button);
		else OnMouseButtonUp(it->second, button);
	}
}

void InputService::RegisterWindow(HWND hwnd){
	m_windowStates[hwnd] = WindowInputState{};
}

void InputService::UnregisterWindow(HWND hwnd){
	m_windowStates.erase(hwnd);
}

void InputService::Initialize(HWND window){
	m_window = window;
	m_mode = MousePositionMode_ABSOLUTE;
	m_lastX = m_lastY = 0;
	m_relativeX = m_relativeY = INT32_MAX;
	m_inFocus = true;
	// 単一ウィンドウ用の初期化。マルチウィンドウでは RegisterWindow を使う。
	m_windowStates[window] = WindowInputState{};
	// カーソルが画面の端にあっても、加速の掛からない移動量が届くようにする。
	RAWINPUTDEVICE mouse{0x01, 0x02, 0, window};
	RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
}

void InputService::MessageUpdateInput(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam){
	auto it = m_windowStates.find(hWnd);
	if(it == m_windowStates.end()) return;
	WindowInputState& state = it->second;

	bool down = false;

	switch(message){
		case WM_SIZE:
		case WM_MOVE:
			// ウィンドウサイズ・位置の更新
			break;
		case WM_ACTIVATEAPP:
			// Alt+Tab で離れると KEYUP が届かず、キーが押されたままになる。
			if(wParam == FALSE){
				ReleaseAllInputs(state);
				StopRumble();
				FreeCursor();
			}
			break;
		case WM_KEYDOWN:
		case WM_SYSKEYDOWN:
			down = true;
			break;
		case WM_KEYUP:
		case WM_SYSKEYUP:
			break;
		case WM_INPUT:
			OnRawInput(reinterpret_cast<HRAWINPUT>(lParam));
			break;
		case WM_MOUSEMOVE:
			OnMouseMove(state, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
			break;
		case WM_LBUTTONDOWN:
			OnMouseMove(state, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
			OnMouseButtonDown(state, 0);
			break;
		case WM_LBUTTONUP:
			OnMouseButtonUp(state, 0);
			break;
		case WM_RBUTTONDOWN:
			OnMouseButtonDown(state, 1);
			break;
		case WM_RBUTTONUP:
			OnMouseButtonUp(state, 1);
			break;
		case WM_MBUTTONDOWN:
			OnMouseButtonDown(state, 2);
			break;
		case WM_MBUTTONUP:
			OnMouseButtonUp(state, 2);
			break;
		case WM_XBUTTONDOWN:
			if(GET_XBUTTON_WPARAM(wParam) == XBUTTON1) OnMouseButtonDown(state, 3);
			if(GET_XBUTTON_WPARAM(wParam) == XBUTTON2) OnMouseButtonDown(state, 4);
			break;
		case WM_XBUTTONUP:
			if(GET_XBUTTON_WPARAM(wParam) == XBUTTON1) OnMouseButtonUp(state, 3);
			if(GET_XBUTTON_WPARAM(wParam) == XBUTTON2) OnMouseButtonUp(state, 4);
			break;
		case WM_MOUSEWHEEL:
			OnMouseWheel(state, GET_WHEEL_DELTA_WPARAM(wParam));
			break;
		default:
			break;
	}

	// 下はキーの message だけ (WM_MOUSEMOVE などの wParam は VK と重なる)。
	if(message != WM_KEYDOWN && message != WM_SYSKEYDOWN && message != WM_KEYUP && message != WM_SYSKEYUP) return;

	// キーコード変換
	int vk = (int)wParam;
	switch(vk){
		case VK_SHIFT:
			vk = (int)MapVirtualKey(((unsigned int)lParam & 0x00ff0000) >> 16u, MAPVK_VSC_TO_VK_EX);
			if(!down){
				OnKeyUp(state, VK_LSHIFT);
				OnKeyUp(state, VK_RSHIFT);
			}
			break;
		case VK_CONTROL:
			vk = ((UINT)lParam & 0x01000000) ? VK_RCONTROL : VK_LCONTROL;
			break;
		case VK_MENU:
			vk = ((UINT)lParam & 0x01000000) ? VK_RMENU : VK_LMENU;
			break;
	}

	if(message == WM_KEYDOWN || message == WM_SYSKEYDOWN){
		OnKeyDown(state, vk);
	} else if(message == WM_KEYUP || message == WM_SYSKEYUP){
		OnKeyUp(state, vk);
	}
}

void InputService::Update(){
	++m_updates;
	ReadFloatingView();
	for(auto& winPair : m_windowStates){
		WindowInputState& state = winPair.second;

		// PollEvents() 中に受け取った Win32 Message のエッジを、この
		// Update() から次の Update() まで Script へ公開する。
		for(int i = 0; i < MouseButtonCount; ++i){
			state.mouseState.buttonPressed[i] =
				state.mouseState.pendingPressed[i];
			state.mouseState.buttonReleased[i] =
				state.mouseState.pendingReleased[i];
			state.mouseState.pendingPressed[i] = false;
			state.mouseState.pendingReleased[i] = false;
		}

		// キーボードもマウスと同じラッチ契約に統一する。
		// 短いEnter/C/Space入力でもScene Updateまで確実に残る。
		for(auto& [key, keyState] : state.keyStates){
			(void)key;
			keyState.pressed = keyState.pendingPressed;
			keyState.released = keyState.pendingReleased;
			keyState.pendingPressed = false;
			keyState.pendingReleased = false;

			if(keyState.isDown){
				keyState.frameCount = keyState.pressed
					? 1
					: (std::max)(1, keyState.frameCount + 1);
			}else{
				keyState.frameCount = 0;
			}
		}
	}
	UpdateGamepads();
	ApplyCursorLock();

	// Input Action はデバイスの状態が確定した後で評価する (Script の Update より前)。
	m_actions.Update(CaptureDevices());
	if(m_autoSaveUserBindings && m_actions.OverrideRevision() != m_savedOverrideRevision){
		SaveUserBindings();
	}
}

input::DeviceSnapshot InputService::CaptureDevices(){
	input::DeviceSnapshot snapshot;
	const auto it = m_windowStates.find(m_window);
	const WindowInputState* state = it != m_windowStates.end() ? &it->second : nullptr;

	// Win32 Message のキー状態に加え、Main Window (か Editor の子ウィンドウ) が前面のときは
	// GetAsyncKeyState も見る。Editor の Play View がフォーカスを持つ間も操作できるようにするためで、
	// デモゲームが従来 IsKeyHeld で個別に行っていたフォールバックと同じ。
	const bool focused = IsFocused();
	for(size_t i = 1; i < input::kKeyCount; ++i){
		const int vk = platform::ToVirtualKey(static_cast<platform::Key>(i));
		if(vk == 0) continue;
		bool down = false;
		if(state){
			const auto key = state->keyStates.find(vk);
			// 1 Frame の間に押して離したキーも、この Frame は押されたことにする (コマ落ち中の素早い一押しを落とさない)。
			down = key != state->keyStates.end() && (key->second.isDown || key->second.pressed);
		}
		if(!down && focused) down = (GetAsyncKeyState(vk) & 0x8000) != 0;
		snapshot.keys[i] = down;
	}
	if(state){
		for(size_t i = 0; i < input::kMouseButtonCount && i < static_cast<size_t>(MouseButtonCount); ++i){
			snapshot.mouseButtons[i] = state->mouseState.buttonDown[i] || state->mouseState.buttonPressed[i];
		}
		snapshot.mouseX = static_cast<float>(GetMouseX(m_window));
		snapshot.mouseY = static_cast<float>(GetMouseY(m_window));
		snapshot.mouseDeltaX = static_cast<float>(m_deltaX);
		snapshot.mouseDeltaY = static_cast<float>(-m_deltaY);
		m_deltaX = m_deltaY = 0;
		const int wheel = state->mouseState.wheel;
		snapshot.scrollDelta = static_cast<float>(wheel - m_lastWheel) / static_cast<float>(WHEEL_DELTA);
		m_lastWheel = wheel;
	}
	for(int i = 0; i < GamepadCount && i < input::kMaxGamepads; ++i) snapshot.gamepads[static_cast<size_t>(i)] = GetGamepadState(i);
	return snapshot;
}

int InputService::LoadInputActions(const std::filesystem::path& directory, std::vector<std::string>* errors){
	return input::LoadInputActionsDirectory(directory, m_actions, errors);
}

void InputService::SetUserBindingsPath(std::filesystem::path path, bool autoSave){
	m_userBindingsPath = std::move(path);
	m_autoSaveUserBindings = autoSave && !m_userBindingsPath.empty();
	m_savedOverrideRevision = m_actions.OverrideRevision();
}

bool InputService::LoadUserBindings(std::string* error){
	if(m_userBindingsPath.empty()) return false;
	std::error_code ec;
	if(!std::filesystem::exists(m_userBindingsPath, ec)) return false;
	std::vector<input::BindingOverride> overrides;
	if(!input::LoadBindingOverridesFile(m_userBindingsPath, overrides, error)) return false;
	m_actions.SetBindingOverrides(overrides);
	m_savedOverrideRevision = m_actions.OverrideRevision();
	return true;
}

bool InputService::SaveUserBindings(std::string* error){
	if(m_userBindingsPath.empty()) return false;
	m_savedOverrideRevision = m_actions.OverrideRevision();
	return input::SaveBindingOverridesFile(m_userBindingsPath, m_actions.BindingOverrides(), error);
}

std::filesystem::path InputService::DefaultUserBindingsPath(const std::string& projectName){
	std::filesystem::path base;
	wchar_t* appData = nullptr;
	size_t length = 0;
	if(_wdupenv_s(&appData, &length, L"APPDATA") == 0 && appData){
		base = appData;
		free(appData);
	}
	if(base.empty()) return {};
	std::string name = projectName.empty() ? std::string("Default") : projectName;
	for(char& c : name){
		if(c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
	}
	return base / "GameEngine" / std::filesystem::path(std::u8string(name.begin(), name.end())) / "InputBindings.yaml";
}

bool InputService::IsKeyDown(HWND hwnd, int key) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return false;
	auto kit = it->second.keyStates.find(key);
	if(kit == it->second.keyStates.end()) return false;
	return kit->second.pressed;
}

bool InputService::IsKeyUp(HWND hwnd, int key) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return false;
	auto kit = it->second.keyStates.find(key);
	if(kit == it->second.keyStates.end()) return false;
	return kit->second.released;
}

bool InputService::IsKey(HWND hwnd, int key) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return false;
	auto kit = it->second.keyStates.find(key);
	if(kit == it->second.keyStates.end()) return false;
	return kit->second.isDown;
}

bool InputService::IsMouseDown(HWND hwnd, int button) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return false;
	if(button < 0 || button >= MouseButtonCount) return false;
	return it->second.mouseState.buttonDown[button];
}

bool InputService::IsMouseUp(HWND hwnd, int button) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return false;
	if(button < 0 || button >= MouseButtonCount) return false;
	return !it->second.mouseState.buttonDown[button];
}

bool InputService::IsMouse(HWND hwnd, int button) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return false;
	if(button < 0 || button >= MouseButtonCount) return false;
	return it->second.mouseState.buttonPressed[button];
}

int InputService::GetMouseX(HWND hwnd) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return 0;
	const std::optional<RECT> view = PlayerView();
	return view ? it->second.mouseState.x - view->left : kNowhere;
}

int InputService::GetMouseY(HWND hwnd) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return 0;
	const std::optional<RECT> view = PlayerView();
	return view ? it->second.mouseState.y - view->top : kNowhere;
}

int InputService::GetMouseWheel(HWND hwnd) const{
	auto it = m_windowStates.find(hwnd);
	if(it == m_windowStates.end()) return 0;
	return it->second.mouseState.wheel;
}

void InputService::OnKeyDown(WindowInputState& state, int key){
	auto& keyState = state.keyStates[key];
	if(!keyState.isDown){
		keyState.pendingPressed = true;
	}
	keyState.isDown = true;
}

void InputService::OnKeyUp(WindowInputState& state, int key){
	auto& keyState = state.keyStates[key];
	if(keyState.isDown){
		keyState.pendingReleased = true;
	}
	keyState.isDown = false;
}

void InputService::OnMouseMove(WindowInputState& state, int x, int y){
	state.mouseState.x = x;
	state.mouseState.y = y;
}

void InputService::OnMouseButtonDown(WindowInputState& state, int button){
	if(button < 0 || button >= MouseButtonCount) return;
	if(!IsOverPlayerView(state)) return;               // Editor のほかの Panel を押しただけ
	if(button == 0) m_lockSuspended = false;
	if(!state.mouseState.buttonDown[button]){
		state.mouseState.pendingPressed[button] = true;
	}
	state.mouseState.buttonDown[button] = true;
}

void InputService::OnMouseButtonUp(WindowInputState& state, int button){
	if(button < 0 || button >= MouseButtonCount) return;
	if(state.mouseState.buttonDown[button]){
		state.mouseState.pendingReleased[button] = true;
	}
	state.mouseState.buttonDown[button] = false;
}

void InputService::OnMouseWheel(WindowInputState& state, int delta){
	state.mouseState.wheel += delta;
}

void InputService::UpdateGamepads(){
	for(int i = 0; i < GamepadCount; ++i){
		// 接続されていない番号の XInputGetState は遅い (数 ms かかることがある) ので、約 1 秒おきに調べる。
		if(!m_gamepads[i].connected && m_gamepadRetry[i] > 0){
			--m_gamepadRetry[i];
			continue;
		}
		m_gamepadRetry[i] = 60 + i * 5;
		XINPUT_STATE state;
		DWORD result = XInputGetState(i, &state);
		m_gamepads[i].connected = (result == ERROR_SUCCESS);
		if(m_gamepads[i].connected){
			m_gamepads[i].pad = state.Gamepad;
		} else{
			ZeroMemory(&m_gamepads[i].pad, sizeof(XINPUT_GAMEPAD));
		}
		if(m_rumble[i].active && std::chrono::steady_clock::now() >= m_rumble[i].until) SetRumble(i, 0.0f, 0.0f, 0.0f);
	}
}

void InputService::SetRumble(int id, float low, float high, float seconds){
	if(id < 0 || id >= GamepadCount || !m_gamepads[id].connected) return;
	auto motor = [](float value){ return static_cast<WORD>((std::isfinite(value) ? (std::clamp)(value, 0.0f, 1.0f) : 0.0f) * 65535.0f); };
	const float duration = std::isfinite(seconds) ? (std::clamp)(seconds, 0.0f, 10.0f) : 0.0f;
	XINPUT_VIBRATION vibration{};
	if(duration > 0.0f){
		vibration.wLeftMotorSpeed = motor(low);
		vibration.wRightMotorSpeed = motor(high);
	}
	m_rumble[id].active = vibration.wLeftMotorSpeed != 0 || vibration.wRightMotorSpeed != 0;
	m_rumble[id].until = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(duration * 1000.0f));
	XInputSetState(static_cast<DWORD>(id), &vibration);
}

void InputService::StopRumble(){
	for(int i = 0; i < GamepadCount; ++i) if(m_rumble[i].active) SetRumble(i, 0.0f, 0.0f, 0.0f);
}

void InputService::ReleaseAllInputs(WindowInputState& state){
	for(auto& [key, keyState] : state.keyStates) if(keyState.isDown) OnKeyUp(state, key);
	for(int button = 0; button < MouseButtonCount; ++button) if(state.mouseState.buttonDown[button]) OnMouseButtonUp(state, button);
}

bool InputService::IsFocused() const{
	const HWND foreground = GetForegroundWindow();
	return m_window && foreground && (foreground == m_window || IsChild(m_window, foreground) || (foreground == m_viewHost && PlayerView()));
}

void InputService::OnRawInput(HRAWINPUT handle){
	RAWINPUT raw{};
	UINT size = sizeof(raw);
	if(GetRawInputData(handle, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) return;
	// リモート操作やペンは絶対位置で届くので使わない。
	if(raw.header.dwType != RIM_TYPEMOUSE || (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) return;
	m_deltaX += raw.data.mouse.lLastX;
	m_deltaY += raw.data.mouse.lLastY;
}

void InputService::SetCursorLocked(bool locked){
	if(m_lockRequested == locked) return;
	m_lockRequested = locked;
	m_lockSuspended = false;
	if(!locked) FreeCursor();
}

bool InputService::SuspendCursorLock(){
	if(!m_lockApplied) return false;
	m_lockSuspended = true;
	FreeCursor();
	return true;
}

void InputService::FreeCursor(){
	if(!m_lockApplied) return;
	m_lockApplied = false;
	ClipCursor(nullptr);
	SetCursorPos(m_lockReturn.x, m_lockReturn.y);
	ShowCursor(TRUE);
}

void InputService::ApplyCursorLock(){
	if(!m_lockRequested) return;
	const std::optional<RECT> view = !m_lockSuspended && IsFocused() ? PlayerView() : std::nullopt;
	if(!view){
		FreeCursor();
		return;
	}
	if(!m_lockApplied){
		GetCursorPos(&m_lockReturn);
		ShowCursor(FALSE);
		m_lockApplied = true;
		m_deltaX = m_deltaY = 0;       // 留める前の動きで視点を回さない
	}
	// ウィンドウの移動や大きさの変更に付いて行くよう、毎回かけ直す。
	POINT center{(view->left + view->right) / 2, (view->top + view->bottom) / 2};
	ClientToScreen(m_window, &center);
	const RECT point{center.x, center.y, center.x + 1, center.y + 1};
	ClipCursor(&point);
}

void InputService::ClipToWindow(HWND hwnd){
	RECT rect;
	GetClientRect(hwnd, &rect);
	ClipCursor(&rect);
}

bool InputService::IsGamepadConnected(int id) const{
	if(id < 0 || id >= GamepadCount) return false;
	return m_gamepads[id].connected;
}

bool InputService::GetGamepadButton(int id, int button) const{
	if(id < 0 || id >= GamepadCount) return false;
	return (m_gamepads[id].pad.wButtons & button) != 0;
}

POINT InputService::GetGamepadLeftStick(int id) const{
	POINT pt = {0, 0};
	if(id < 0 || id >= GamepadCount || !m_gamepads[id].connected) return pt;
	pt.x = m_gamepads[id].pad.sThumbLX;
	pt.y = m_gamepads[id].pad.sThumbLY;
	if(std::abs(pt.x) < XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) pt.x = 0;
	if(std::abs(pt.y) < XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) pt.y = 0;
	return pt;
}

POINT InputService::GetGamepadRightStick(int id) const{
	POINT pt = {0, 0};
	if(id < 0 || id >= GamepadCount || !m_gamepads[id].connected) return pt;
	pt.x = m_gamepads[id].pad.sThumbRX;
	pt.y = m_gamepads[id].pad.sThumbRY;
	if(std::abs(pt.x) < XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) pt.x = 0;
	if(std::abs(pt.y) < XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) pt.y = 0;
	return pt;
}

platform::GamepadState InputService::GetGamepadState(int id) const{
	platform::GamepadState state;
	if(id < 0 || id >= GamepadCount || !m_gamepads[id].connected) return state;
	const XINPUT_GAMEPAD& pad = m_gamepads[id].pad;
	auto axis = [](SHORT value){ return (std::max)(-1.0f, (std::min)(1.0f, static_cast<float>(value) / 32767.0f)); };
	state.connected = true;
	state.leftX = axis(pad.sThumbLX);
	state.leftY = axis(pad.sThumbLY);
	state.rightX = axis(pad.sThumbRX);
	state.rightY = axis(pad.sThumbRY);
	state.leftTrigger = static_cast<float>(pad.bLeftTrigger) / 255.0f;
	state.rightTrigger = static_cast<float>(pad.bRightTrigger) / 255.0f;
	static constexpr std::array<WORD, static_cast<size_t>(platform::GamepadButton::Count)> map{
		XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
		XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB,
		XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
		XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT };
	for(size_t i = 0; i < map.size(); ++i) if((pad.wButtons & map[i]) != 0) state.buttons |= 1u << i;
	return state;
}

bool InputService::GetGamepadTrigger(int id, int trigger) const{
	if(id < 0 || id >= GamepadCount) return false;
	return (m_gamepads[id].pad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) || (m_gamepads[id].pad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD);
}