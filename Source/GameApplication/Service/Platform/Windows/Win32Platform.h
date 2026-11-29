// =======================================================================
//
// Win32Platform.h
//
// platform::IPlatform の Windows 実装。既存の Engine Service
// (MainWindow = Win32 Window, InputService = Win32 Message + XInput,
//  AudioContext = XAudio2) を包む Adapter で、Editor / D3D11 の動作は変えない。
//
// Editor の Main Loop (Engine::Run) は従来どおり WindowService / InputService を
// 直接呼ぶ。この Adapter は IPlatform 越しに書かれた Game runtime
// (Portable Player と同じコード) を Windows ネイティブ実装の上で動かすためのもの。
//
// =======================================================================
#pragma once

#include <memory>

#include "Platform/Abstraction/PlatformInterfaces.h"

class MainWindow;
class WindowService;
class InputService;
class AudioContext;

namespace platform {

struct Win32PlatformDesc {
	WindowService* windows = nullptr;   // 必須 (Main Window は WindowService::Initialize 済み)
	InputService* input = nullptr;      // 必須
	AudioContext* audio = nullptr;      // 任意 (engine.audio.xaudio2 が無効なら nullptr = 無音)
};

std::unique_ptr<IPlatform> CreateWin32Platform(const Win32PlatformDesc& desc);

} // namespace platform
