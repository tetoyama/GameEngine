// =======================================================================
//
// Win32KeyMap.h
//
// platform::Key (物理キー位置) → Win32 Virtual-Key Code。
// Win32Platform (IInput Adapter) と InputService (Input Action の Device Snapshot) が共有する。
//
// =======================================================================
#pragma once

#include <windows.h>

#include "Platform/Abstraction/PlatformInterfaces.h"

namespace platform {

inline int ToVirtualKey(Key key){
	const int k = static_cast<int>(key);
	if(key >= Key::A && key <= Key::Z) return 'A' + (k - static_cast<int>(Key::A));
	if(key >= Key::Num0 && key <= Key::Num9) return '0' + (k - static_cast<int>(Key::Num0));
	if(key >= Key::F1 && key <= Key::F12) return VK_F1 + (k - static_cast<int>(Key::F1));
	switch(key){
	case Key::Space: return VK_SPACE;
	case Key::Enter: return VK_RETURN;
	case Key::Escape: return VK_ESCAPE;
	case Key::Tab: return VK_TAB;
	case Key::Backspace: return VK_BACK;
	case Key::Left: return VK_LEFT;
	case Key::Right: return VK_RIGHT;
	case Key::Up: return VK_UP;
	case Key::Down: return VK_DOWN;
	case Key::LeftShift: return VK_LSHIFT;
	case Key::RightShift: return VK_RSHIFT;
	case Key::LeftControl: return VK_LCONTROL;
	case Key::RightControl: return VK_RCONTROL;
	case Key::LeftAlt: return VK_LMENU;
	case Key::RightAlt: return VK_RMENU;
	case Key::Comma: return VK_OEM_COMMA;
	case Key::Period: return VK_OEM_PERIOD;
	case Key::Minus: return VK_OEM_MINUS;
	case Key::Equals: return VK_OEM_PLUS;
	case Key::Slash: return VK_OEM_2;
	case Key::Semicolon: return VK_OEM_1;
	case Key::Quote: return VK_OEM_7;
	case Key::LeftBracket: return VK_OEM_4;
	case Key::RightBracket: return VK_OEM_6;
	case Key::Backslash: return VK_OEM_5;
	case Key::Backquote: return VK_OEM_3;
	case Key::Home: return VK_HOME;
	case Key::End: return VK_END;
	case Key::PageUp: return VK_PRIOR;
	case Key::PageDown: return VK_NEXT;
	case Key::Insert: return VK_INSERT;
	case Key::Delete: return VK_DELETE;
	default: return 0;
	}
}

} // namespace platform
