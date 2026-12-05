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

# ---------------------------------------------------------------- SDL3
find_package(SDL3 3.2 CONFIG QUIET)
if(NOT SDL3_FOUND)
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
  set(CMAKE_POLICY_DEFAULT_CMP0175 OLD)
  FetchContent_Declare(assimp
    URL https://codeload.github.com/assimp/assimp/tar.gz/refs/tags/v5.2.0
    URL_HASH SHA256=18723edbea249ea11e02f62e040869e6a733cd2e969e96da02c101c62677f72d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(assimp)
  target_compile_options(assimp PRIVATE -include stddef.h -Wno-error)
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
  "${GE_APP}/Service/Platform/SDL3/SDLPlatform.cpp"
  "${GE_APP}/Service/Graphics/RHI/SDL/SDLGPUBackend.cpp")
target_link_libraries(GameEnginePlayer PRIVATE ge_assets ge_assimp SDL3::SDL3)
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
set(GE_DXC_DXIL "${GE_DXC_DXIL_DEFAULT}" CACHE FILEPATH "dxc used for DXIL (needs dxil.dll for signing)")
if(NOT GE_DXC_DXIL)
  set(GE_DXC_DXIL "${GE_DXC_SPIRV}")
endif()
if(GE_TOOL_spirv_cross)
  set(GE_SPIRV_CROSS "${GE_TOOL_spirv_cross}" CACHE FILEPATH "spirv-cross")
else()
  find_program(GE_SPIRV_CROSS spirv-cross REQUIRED)
endif()
file(GLOB GE_SHADER_INCLUDES "${GE_SHADER_SOURCE}/*.hlsli")
set(GE_SHADER_FILES)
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
