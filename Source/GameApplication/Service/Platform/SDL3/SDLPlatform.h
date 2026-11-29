// =======================================================================
//
// SDLPlatform.h
//
// platform::IPlatform の SDL3 実装 (Portable Player: Windows / macOS / Linux,
// 将来 Emscripten)。SDL のヘッダはこの実装ファイルの外へ出さない。
//
// =======================================================================
#pragma once

#include <memory>

#include "Platform/Abstraction/PlatformInterfaces.h"

namespace platform {

struct SDLPlatformDesc {
	// false にすると SDL Audio を初期化しない (engine.audio.sdl3 が無効な Project / 検証)。
	bool enableAudio = true;
	bool enableGamepad = true;
};

// SDL_Init を行う。失敗時は nullptr (SDL_GetError() を error へ)。
std::unique_ptr<IPlatform> CreateSDLPlatform(const SDLPlatformDesc& desc, std::string* error = nullptr);

} // namespace platform
