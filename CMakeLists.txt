# =======================================================================
# Portable build (Game runtime only). The Windows editor stays on GameEngine.sln.
#
#   GameEnginePlayer       SDL3 + SDL_GPU (D3D12 / Vulkan / Metal) player, no Win32 code paths
#   GameEngineAssetPacker  collects a project's scene references into a .gepak archive
#
# Configure (Windows, Debug):
#   cmake -S . -B build-portable -DSDL3_DIR=<SDL3 devel>/cmake
#   cmake --build build-portable --config Debug
# Without SDL3_DIR, SDL3 is fetched and built from source.
# Shader cross-compilation needs DXC and spirv-cross (Vulkan SDK; on Windows the
# Windows SDK dxc + dxil.dll is preferred for signed DXIL).
# See Docs/Design/Portable_And_Web_Plan.md.
# =======================================================================
cmake_minimum_required(VERSION 3.24)
# CXX only: on this Windows toolchain CMake 4.0 / 3.x crash (0xC0000409) while enabling C,
# and when the source or build path contains non-ASCII characters
# (Tools/Portable/Build-PortablePlayer.ps1 configures through an ASCII junction).
project(GameEnginePortable LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  add_compile_options(/utf-8 /MP)
endif()

set(GE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Source")
set(GE_APP "${GE_SOURCE}/GameApplication")

# ---------------------------------------------------------------- Web (Emscripten + WebGPU)
# emcmake cmake ... (Tools/Web/Build-WebPlayer.ps1)。Single-threaded、Browser の WebGPU (emdawnwebgpu port)。
# SDL3 は Emscripten の sdl3 port (Window / Input / Audio)。描画は SDL_GPU ではなく RHI の WebGPU Backend。
# C++ 例外は wasm 例外 (-fwasm-exceptions)。Assimp を含む全 Target で揃える。
if(EMSCRIPTEN)
  add_compile_options(-fwasm-exceptions)
  add_link_options(-fwasm-exceptions)
  # Debug でも -O1 (-O0 の wasm は数倍遅く Lighting の Shader 呼び出し以前に CPU 側が重い)。関数名は -g2 で残す。
  set(CMAKE_CXX_FLAGS_DEBUG "-O1 -g2" CACHE STRING "" FORCE)
  set(CMAKE_C_FLAGS_DEBUG "-O1 -g2" CACHE STRING "" FORCE)
  add_library(ge_sdl3 INTERFACE)
  target_compile_options(ge_sdl3 INTERFACE --use-port=sdl3)
  target_link_options(ge_sdl3 INTERFACE --use-port=sdl3)
  add_library(SDL3::SDL3 ALIAS ge_sdl3)
  add_library(ge_webgpu INTERFACE)
  target_compile_options(ge_webgpu INTERFACE --use-port=emdawnwebgpu)
  target_link_options(ge_webgpu INTERFACE --use-port=emdawnwebgpu)
endif()

# ---------------------------------------------------------------- SDL3
if(NOT EMSCRIPTEN)
  find_package(SDL3 3.2 CONFIG QUIET)
endif()
if(NOT EMSCRIPTEN AND NOT SDL3_FOUND)
  enable_language(C)
  include(FetchContent)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz
    URL_HASH SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(SDL3)
endif()

# ---------------------------------------------------------------- yaml-cpp (vendored sources)
file(GLOB GE_YAML_SOURCES CONFIGURE_DEPENDS
  "${GE_APP}/Backends/yaml-cpp/*.cpp" "${GE_APP}/Backends/yaml-cpp/contrib/*.cpp")
add_library(ge_yaml STATIC ${GE_YAML_SOURCES})
target_include_directories(ge_yaml PUBLIC "${GE_APP}/Backends" "${GE_APP}/Backends/yaml-cpp")
target_compile_definitions(ge_yaml PUBLIC YAML_CPP_STATIC_DEFINE)
if(MSVC)
  target_compile_options(ge_yaml PRIVATE /W0)
else()
  target_compile_options(ge_yaml PRIVATE -w)
endif()

# ---------------------------------------------------------------- Assimp
if(WIN32)
  # Share the editor's prebuilt Assimp (headers in Backends/Assimp, DLL at the repository root).
  add_library(ge_assimp INTERFACE)
  target_link_libraries(ge_assimp INTERFACE "${GE_APP}/Backends/Assimp/assimp-vc143-mt.lib")
  set(GE_ASSIMP_DLL "${CMAKE_CURRENT_SOURCE_DIR}/assimp-vc143-mt.dll")
else()
  enable_language(C)
  include(FetchContent)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
  set(ASSIMP_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
  set(ASSIMP_NO_EXPORT ON CACHE BOOL "" FORCE)
  set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
  set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
  set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
  if(EMSCRIPTEN)
    # wasm サイズと Build 時間を抑える: Template が使う OBJ / FBX と glTF だけ。
    # 本命は Packer で Mesh を独自形式に変換して Runtime から Assimp を外すこと (Portable_And_Web_Plan W4)。
    set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_OBJ_IMPORTER ON CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_FBX_IMPORTER ON CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "" FORCE)
  endif()
  set(CMAKE_POLICY_DEFAULT_CMP0175 OLD)
  FetchContent_Declare(assimp
    URL https://codeload.github.com/assimp/assimp/tar.gz/refs/tags/v5.2.0
    URL_HASH SHA256=18723edbea249ea11e02f62e040869e6a733cd2e969e96da02c101c62677f72d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(assimp)
  target_compile_options(assimp PRIVATE -include stddef.h -Wno-error)
  # Assimp 5.2.0 は std::exception_ptr を <exception> 無しで使う (新しい libc++ / Emscripten 7 で不完全型)。
  target_compile_options(assimp PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include exception>")
  add_library(ge_assimp INTERFACE)
  target_link_libraries(ge_assimp INTERFACE assimp)
endif()

# ---------------------------------------------------------------- shared engine code
set(GE_INCLUDES
  "${GE_APP}/Engine/Scene" "${GE_APP}/Engine" "${GE_APP}/Backends" "${GE_APP}/Service"
  "${GE_APP}" "${GE_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}")
set(GE_DEFINES GAMEENGINE_PORTABLE _CRT_SECURE_NO_WARNINGS $<$<PLATFORM_ID:Windows>:NOMINMAX>)

# Asset access layer + project manifest (no OS, no graphics). Used by the packer and the player.
add_library(ge_assets STATIC
  "${GE_APP}/Engine/Assets/AssetPack.cpp"
  "${GE_APP}/Engine/Assets/AssetFileSystem.cpp"
  "${GE_APP}/Engine/Assets/AssetDependencies.cpp"
  "${GE_APP}/Service/Project/ProjectManifest.cpp")
target_include_directories(ge_assets PUBLIC ${GE_INCLUDES})
target_compile_definitions(ge_assets PUBLIC ${GE_DEFINES})
target_link_libraries(ge_assets PUBLIC ge_yaml)

if(MSVC)
  set(GE_WARNINGS /W4 /permissive- /wd4324)
else()
  set(GE_WARNINGS -Wall -Wextra)
endif()

# ---------------------------------------------------------------- packer
add_executable(GameEngineAssetPacker "${CMAKE_CURRENT_SOURCE_DIR}/Tools/AssetPacker/AssetPackerMain.cpp")
target_link_libraries(GameEngineAssetPacker PRIVATE ge_assets)
target_compile_options(GameEngineAssetPacker PRIVATE ${GE_WARNINGS})

# ---------------------------------------------------------------- player
add_executable(GameEnginePlayer
  "${GE_SOURCE}/Player/PlayerMain.cpp"
  "${GE_SOURCE}/Player/PlayerApplication.cpp"
  "${GE_SOURCE}/Player/PlayerModules.cpp"
  "${GE_SOURCE}/Player/PlayerScene.cpp"
  "${GE_SOURCE}/Player/PlayerAssetDecoders.cpp"
  "${GE_SOURCE}/Player/PlayerRenderer.cpp"
  "${GE_SOURCE}/Player/PngWriter.cpp"
  "${GE_APP}/Engine/engineContext.cpp"
  "${GE_APP}/Engine/Module/ModuleRegistry.cpp"
  "${GE_APP}/Service/Project/ProjectPaths.cpp"
  "${GE_APP}/Service/Platform/Abstraction/StdFileSystem.cpp"
  "${GE_APP}/Service/Platform/SDL3/SDLPlatform.cpp")
target_link_libraries(GameEnginePlayer PRIVATE ge_assets ge_assimp SDL3::SDL3)
if(EMSCRIPTEN)
  target_sources(GameEnginePlayer PRIVATE "${GE_APP}/Service/Graphics/RHI/WebGPU/WebGPUBackend.cpp")
  target_link_libraries(GameEnginePlayer PRIVATE ge_webgpu)
  # index.html (Tools/Web/index.html) が .gepak を fetch して MEMFS に置いてから callMain する。
  target_link_options(GameEnginePlayer PRIVATE
    -sMODULARIZE=1 -sEXPORT_NAME=createGameEnginePlayer -sENVIRONMENT=web
    -sINVOKE_RUN=0 -sEXIT_RUNTIME=0 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB -sSTACK_SIZE=1MB
    -sASSERTIONS=1 "-sEXPORTED_RUNTIME_METHODS=callMain,FS")
else()
  target_sources(GameEnginePlayer PRIVATE "${GE_APP}/Service/Graphics/RHI/SDL/SDLGPUBackend.cpp")
endif()
if(WIN32)
  # UTF-8 argv (activeCodePage) instead of wWinMain / CommandLineToArgvW.
  target_sources(GameEnginePlayer PRIVATE "${GE_SOURCE}/Player/GameEnginePlayer.manifest")
  target_sources(GameEngineAssetPacker PRIVATE "${GE_SOURCE}/Player/GameEnginePlayer.manifest")
endif()
target_compile_options(GameEnginePlayer PRIVATE ${GE_WARNINGS})

# ---------------------------------------------------------------- shaders: HLSL -> DXIL / SPIR-V / MSL
set(GE_SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Asset/Shader/Portable")
set(GE_SHADER_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set(GE_SHADERS Geometry.vert GBuffer.frag Shadow.frag Fullscreen.vert Lighting.frag Output.frag)
file(GLOB GE_WINDOWS_SDK_DXC "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/dxc.exe")
list(SORT GE_WINDOWS_SDK_DXC COMPARE NATURAL ORDER DESCENDING)
if(GE_WINDOWS_SDK_DXC)
  list(GET GE_WINDOWS_SDK_DXC 0 GE_DXC_DXIL_DEFAULT)
endif()
# Look in the Vulkan SDK directly before find_program(): on the development machine
# find_program() crashes CMake (0xC0000409) while scanning some search directories.
foreach(tool dxc spirv-cross)
  string(MAKE_C_IDENTIFIER "${tool}" var)
  foreach(dir "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
    if(NOT GE_TOOL_${var} AND EXISTS "${dir}/${tool}${CMAKE_EXECUTABLE_SUFFIX}")
      set(GE_TOOL_${var} "${dir}/${tool}${CMAKE_EXECUTABLE_SUFFIX}")
    endif()
  endforeach()
endforeach()
if(GE_TOOL_dxc)
  set(GE_DXC_SPIRV "${GE_TOOL_dxc}" CACHE FILEPATH "dxc used for SPIR-V")
else()
  find_program(GE_DXC_SPIRV dxc REQUIRED)
endif()
file(GLOB GE_SHADER_INCLUDES "${GE_SHADER_SOURCE}/*.hlsli")
set(GE_SHADER_FILES)
if(EMSCRIPTEN)
  # WebGPU: HLSL -(DXC, -D GE_WEBGPU)-> SPIR-V -(Tint)-> WGSL。Tint は Dawn Release の tint.exe
  # (Tools/Web/Build-WebPlayer.ps1 が固定版を用意して -DGE_TINT=... で渡す)。
  set(GE_TINT "" CACHE FILEPATH "tint (SPIR-V -> WGSL)")
  if(NOT GE_TINT)
    message(FATAL_ERROR "GE_TINT is required for the web build (Tools/Web/Build-WebPlayer.ps1 sets it)")
  endif()
  foreach(shader IN LISTS GE_SHADERS)
    if(shader MATCHES "\\.vert$")
      set(profile vs_6_0)
    else()
      set(profile ps_6_0)
    endif()
    set(src "${GE_SHADER_SOURCE}/${shader}.hlsl")
    set(spv "${GE_SHADER_OUTPUT}/${shader}.webgpu.spv")
    set(wgsl "${GE_SHADER_OUTPUT}/${shader}.wgsl")
    add_custom_command(OUTPUT "${wgsl}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${GE_SHADER_OUTPUT}"
      COMMAND "${GE_DXC_SPIRV}" -nologo -spirv -fspv-target-env=vulkan1.0 -fvk-use-dx-layout -D GE_WEBGPU=1 -T ${profile} -E main -Fo "${spv}" "${src}"
      COMMAND "${GE_TINT}" --format wgsl -o "${wgsl}" "${spv}"
      COMMAND "${CMAKE_COMMAND}" -E remove "${spv}"
      DEPENDS "${src}" ${GE_SHADER_INCLUDES} COMMENT "WGSL ${shader}" VERBATIM)
    list(APPEND GE_SHADER_FILES "${wgsl}")
  endforeach()
  add_custom_target(GameEnginePortableShaders DEPENDS ${GE_SHADER_FILES})
  add_dependencies(GameEnginePlayer GameEnginePortableShaders)
  return()
endif()
set(GE_DXC_DXIL "${GE_DXC_DXIL_DEFAULT}" CACHE FILEPATH "dxc used for DXIL (needs dxil.dll for signing)")
if(NOT GE_DXC_DXIL)
  set(GE_DXC_DXIL "${GE_DXC_SPIRV}")
endif()
if(GE_TOOL_spirv_cross)
  set(GE_SPIRV_CROSS "${GE_TOOL_spirv_cross}" CACHE FILEPATH "spirv-cross")
else()
  find_program(GE_SPIRV_CROSS spirv-cross REQUIRED)
endif()
foreach(shader IN LISTS GE_SHADERS)
  if(shader MATCHES "\\.vert$")
    set(profile vs_6_0)
  else()
    set(profile ps_6_0)
  endif()
  set(src "${GE_SHADER_SOURCE}/${shader}.hlsl")
  set(dxil "${GE_SHADER_OUTPUT}/${shader}.dxil")
  set(spv "${GE_SHADER_OUTPUT}/${shader}.spv")
  set(msl "${GE_SHADER_OUTPUT}/${shader}.msl")
  add_custom_command(OUTPUT "${dxil}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GE_SHADER_OUTPUT}"
    COMMAND "${GE_DXC_DXIL}" -nologo -T ${profile} -E main -Fo "${dxil}" "${src}"
    DEPENDS "${src}" ${GE_SHADER_INCLUDES} COMMENT "DXIL ${shader}" VERBATIM)
  add_custom_command(OUTPUT "${spv}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GE_SHADER_OUTPUT}"
    COMMAND "${GE_DXC_SPIRV}" -nologo -spirv -fspv-target-env=vulkan1.0 -fvk-use-dx-layout -T ${profile} -E main -Fo "${spv}" "${src}"
    DEPENDS "${src}" ${GE_SHADER_INCLUDES} COMMENT "SPIR-V ${shader}" VERBATIM)
  add_custom_command(OUTPUT "${msl}"
    COMMAND "${GE_SPIRV_CROSS}" "${spv}" --msl --msl-version 20100 --msl-decoration-binding --output "${msl}"
    DEPENDS "${spv}" COMMENT "MSL ${shader}" VERBATIM)
  list(APPEND GE_SHADER_FILES "${dxil}" "${spv}" "${msl}")
endforeach()
add_custom_target(GameEnginePortableShaders DEPENDS ${GE_SHADER_FILES})
add_dependencies(GameEnginePlayer GameEnginePortableShaders)

add_custom_command(TARGET GameEnginePlayer POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${GE_SHADER_OUTPUT}" "$<TARGET_FILE_DIR:GameEnginePlayer>/shaders")
get_target_property(GE_SDL_TYPE SDL3::SDL3 TYPE)
if(WIN32 AND GE_SDL_TYPE STREQUAL "SHARED_LIBRARY")
  add_custom_command(TARGET GameEnginePlayer POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:SDL3::SDL3>" "$<TARGET_FILE_DIR:GameEnginePlayer>")
endif()
if(GE_ASSIMP_DLL)
  add_custom_command(TARGET GameEnginePlayer POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${GE_ASSIMP_DLL}" "$<TARGET_FILE_DIR:GameEnginePlayer>")
endif()
