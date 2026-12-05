# Effekseer (vendored runtime source)

| | |
|---|---|
| Upstream | https://github.com/effekseer/Effekseer |
| Release tag | `1808` (Effekseer 1.80) |
| Commit | `b5700082b49bc5f919610880dafddc90211a9a4e` (2026-10-30) |
| License | MIT (`LICENSE`, copied from the repository root; the same text as `LICENSE_RUNTIME_DIRECTX`) |
| Bundled third party | `3rdParty/stb_effekseer/stb_image_effekseer.h` (stb_image 2.25 with Effekseer changes, MIT / public domain) |

## What is copied (unmodified)

| Folder here | Upstream path |
|---|---|
| `Effekseer/` | `Dev/Cpp/Effekseer/` (runtime core) |
| `EffekseerRendererCommon/` | `Dev/Cpp/EffekseerRendererCommon/` |
| `EffekseerRendererDX11/` | `Dev/Cpp/EffekseerRendererDX11/` (fallback renderer, see below) |
| `EffekseerMaterialCompiler/{Common,HLSLGenerator,DirectX11}/` | `Dev/Cpp/EffekseerMaterialCompiler/...` (needed by the DX11 material loader) |
| `3rdParty/stb_effekseer/` | `Dev/Cpp/3rdParty/stb_effekseer/` |

Not copied: the editor, viewer, tools, tests, sound backends (the engine never set a sound player), and the other
renderers (DX9 / DX12 / GL / Metal / Vulkan / LLGI / WebGPU).

Local files (not from upstream): `Effekseer.vcxproj`, `CMakeLists.txt`, this file.

## Local modifications (keep when updating)

| File | Change | Why |
|---|---|---|
| `Effekseer/Effekseer/Effekseer.Manager.cpp` (`ManagerImplemented::Flip`) | `renderingDrawSetMaps_` keeps its map nodes between frames (ordered merge with `drawSets_`) instead of `clear()` + insert | One heap allocation per playing effect per frame (~470 B each); measured 99 allocations / 45 KB per frame in `Templates/EffectsShowcase` perf |
| `Effekseer/Effekseer/Utils/Effekseer.CustomAllocator.cpp` | `#include <cstdlib>`; the old-Emscripten branch (`__EMSCRIPTEN_minor__ < 38`) now also requires `__EMSCRIPTEN_major__ < 2` | Emscripten 7.0 matched the 1.37 check and took the `malloc` branch without a declaration (web build of the portable player, ISSUE-041) |

## Build

- `Effekseer.vcxproj` is a static library in `GameEngine.sln`; `GameEngine.vcxproj` links it through a ProjectReference
  (the prebuilt `Effekseer*.lib` / `EffekseerRendererDX11*.lib` / `EffekseerSoundXAudio2*.lib` are gone).
- **Optimized in every configuration**: `/O2 /Ob2 /Oi /Ot`, `/Zi` debug info, no runtime checks. Debug keeps `/MTd`
  and `_DEBUG` so the CRT and `_ITERATOR_DEBUG_LEVEL` match the engine (std types cross the boundary).
- SIMD: the x64 SSE2 path (`EFK_SIMD_SSE2`). AVX2 is not enabled: Effekseer's SIMD headers are public and engine code
  compiled for SSE2 includes them, so mixing instruction sets would break the ODR.
- `CMakeLists.txt` defines the same targets for the portable CMake build: `Effekseer` (core),
  `EffekseerRendererCommon`, and on Windows `EffekseerRendererDX11`.

## Updating

1. `git clone --depth 1 --branch <tag> https://github.com/effekseer/Effekseer.git`
2. Replace the folders in the table above with the new `Dev/Cpp/...` copies.
3. Regenerate the file lists in `Effekseer.vcxproj` (all `*.cpp` / `*.h` under the copied folders).
4. Update the tag / commit here and in `THIRD_PARTY_NOTICES.md`.
5. Rebuild the engine shaders that come from `EffekseerRendererDX11/EffekseerRendererDX11/Shader/*.fx`
   (FxCompile items in `GameEngine.vcxproj`, output `Asset/Shader/Effekseer/`).
