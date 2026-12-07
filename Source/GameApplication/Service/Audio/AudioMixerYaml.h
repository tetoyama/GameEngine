// =======================================================================
//
// AudioMixerYaml.h
//
// .audiomixer (YAML) の読み書き (ISSUE-061)。Editor と Portable Player で共有する。
//
//   AudioMixer:
//     Groups:
//       - { Name: Master, Volume: 1 }
//       - { Name: BGM, Parent: Master, Volume: 0.8, Mute: false, Solo: false }
//       - { Name: SE, Parent: Master }
//     Ducking:
//       - { Target: BGM, Trigger: Voice, DuckVolume: 0.35, Attack: 0.08, Release: 0.6 }
//
// =======================================================================
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "Audio/AudioMixerGraph.h"

namespace audio {

inline constexpr const char* kMixerExtension = ".audiomixer";
inline constexpr const char* kDefaultMixerPath = "Asset/Audio/Default.audiomixer";

// 失敗時は nullopt と error。
std::optional<MixerDesc> ParseMixerYaml(std::string_view text, std::string* error = nullptr);
std::string EmitMixerYaml(const MixerDesc& desc);

} // namespace audio
