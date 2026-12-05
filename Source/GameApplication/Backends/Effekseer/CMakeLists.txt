# Effekseer runtime (vendored source, see VERSION.md) for the portable CMake build.
#
#   add_subdirectory(Source/GameApplication/Backends/Effekseer)
#   target_link_libraries(<engine> PRIVATE Effekseer::Runtime)
#
# Targets:
#   EffekseerCore            Dev/Cpp/Effekseer (platform independent)
#   EffekseerRendererCommon  shared renderer code (sprite/ribbon/ring/track/model batching, loaders)
#   EffekseerRendererDX11    Windows only, the legacy fallback renderer (GAMEENGINE_EFFEKSEER_DX11=ON)
#   Effekseer::Runtime       interface target: core + common (+ DX11 on Windows when enabled)
#
# The engine's own renderer backend on the engine RHI (Service/Graphics/Effekseer) is compiled with the engine,
# not here, because it includes engine headers.
#
# Options:
#   GAMEENGINE_EFFEKSEER_DX11       build the DX11 fallback renderer (default ON on WIN32)
#   GAMEENGINE_EFFEKSEER_OPTIMIZE   compile Effekseer optimized even in Debug (default ON, like the .vcxproj)
cmake_minimum_required(VERSION 3.20)

option(GAMEENGINE_EFFEKSEER_DX11 "Build the Effekseer DX11 fallback renderer" ${WIN32})
option(GAMEENGINE_EFFEKSEER_OPTIMIZE "Compile Effekseer optimized in every configuration" ON)

set(EFK_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
# Public headers are SYSTEM for consumers: the engine builds with -Wall -Wextra / /W4 and Effekseer headers are not warning-clean.

# MSVC_RUNTIME_CHECKS needs CMP0184 (CMake 3.30); with older policies /RTC1 comes from CMAKE_CXX_FLAGS_DEBUG,
# so strip it for this directory when Effekseer is compiled with /O2.
if(MSVC AND GAMEENGINE_EFFEKSEER_OPTIMIZE)
  string(REGEX REPLACE "/RTC[1csu]*" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
endif()

file(GLOB_RECURSE EFK_CORE_SOURCES CONFIGURE_DEPENDS ${EFK_ROOT}/Effekseer/Effekseer/*.cpp)
add_library(EffekseerCore STATIC ${EFK_CORE_SOURCES})
target_include_directories(EffekseerCore SYSTEM PUBLIC ${EFK_ROOT}/Effekseer PRIVATE ${EFK_ROOT})
target_compile_features(EffekseerCore PUBLIC cxx_std_17)
find_package(Threads REQUIRED)
target_link_libraries(EffekseerCore PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(EffekseerCore PUBLIC ws2_32)
endif()

file(GLOB EFK_COMMON_SOURCES CONFIGURE_DEPENDS
     ${EFK_ROOT}/EffekseerRendererCommon/EffekseerRendererCommon/*.cpp)
add_library(EffekseerRendererCommon STATIC ${EFK_COMMON_SOURCES})
target_include_directories(EffekseerRendererCommon SYSTEM PUBLIC ${EFK_ROOT}/EffekseerRendererCommon PRIVATE ${EFK_ROOT})
target_link_libraries(EffekseerRendererCommon PUBLIC EffekseerCore)

set(EFK_TARGETS EffekseerCore EffekseerRendererCommon)

if(GAMEENGINE_EFFEKSEER_DX11 AND WIN32)
  file(GLOB_RECURSE EFK_DX11_SOURCES CONFIGURE_DEPENDS
       ${EFK_ROOT}/EffekseerRendererDX11/EffekseerRendererDX11/*.cpp
       ${EFK_ROOT}/EffekseerMaterialCompiler/*.cpp)
  add_library(EffekseerRendererDX11 STATIC ${EFK_DX11_SOURCES})
  target_include_directories(EffekseerRendererDX11 SYSTEM PUBLIC ${EFK_ROOT}/EffekseerRendererDX11 PRIVATE ${EFK_ROOT})
  target_link_libraries(EffekseerRendererDX11 PUBLIC EffekseerRendererCommon d3d11 d3dcompiler)
  list(APPEND EFK_TARGETS EffekseerRendererDX11)
endif()

foreach(target ${EFK_TARGETS})
  if(MSVC)
    target_compile_options(${target} PRIVATE /utf-8 /bigobj /W3 /wd4244 /wd4267 /wd4305 /wd4996 /wd4819)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
    if(GAMEENGINE_EFFEKSEER_OPTIMIZE)
      # /O2 with debug info in every configuration; drop /RTC1 (incompatible with /O2).
      target_compile_options(${target} PRIVATE $<$<CONFIG:Debug>:/O2 /Ob2 /Oi /Ot /Zi>)
      set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_CHECKS "")
    endif()
  else()
    target_compile_options(${target} PRIVATE -w)
    if(GAMEENGINE_EFFEKSEER_OPTIMIZE)
      target_compile_options(${target} PRIVATE $<$<CONFIG:Debug>:-O2 -g>)
    endif()
  endif()
endforeach()

add_library(EffekseerRuntime INTERFACE)
target_link_libraries(EffekseerRuntime INTERFACE ${EFK_TARGETS})
add_library(Effekseer::Runtime ALIAS EffekseerRuntime)
