// =======================================================================
//
// AnimatorControllerYaml.h
//
// `.animator` Asset (ISSUE-060) の YAML 形式。
//
//   FormatVersion: 1
//   Name: Character
//   ApplyRootMotion: false             # true なら RootMotionBone の水平移動を Entity の移動に回す
//   RootMotionBone: mixamorig:Hips
//   Parameters:
//     - {Name: Speed, Type: Float, Default: 0}      # Float / Int / Bool / Trigger
//     - {Name: Jump, Type: Trigger}
//   Layers:
//     - Name: Base Layer
//       Weight: 1                      # Base Layer は常に 1
//       Blending: Override             # Override / Additive
//       Mask: [mixamorig:Spine]        # この Bone とその子孫だけ (省略 = 全 Bone)
//       DefaultState: Locomotion
//       AnyStatePosition: [-260, 0]
//       States:
//         - Name: Locomotion
//           Position: [0, 0]           # Editor の Node 位置
//           Speed: 1
//           SpeedParameter: ""         # Float Parameter を速度に掛ける
//           TimeParameter: ""          # Float Parameter を再生位置 (0〜1) にする (省略 = 時間で進む)
//           Loop: true
//           Motion:
//             Type: BlendTree1D        # Clip / BlendTree1D / BlendTree2DFreeformDirectional
//             ParameterX: Speed
//             ParameterY: ""
//             Children:
//               - {Clip: Asset/Model/Characters/Motion/Idle.glb, Threshold: 0}
//               - {Clip: Asset/Model/Characters/Motion/Run.glb, Threshold: 1, Speed: 1}
//               # 2D: {Clip: ..., Position: [0, 1]}
//           Events:
//             - {Name: Footstep, Time: 0.25, Float: 0, Int: 0, String: ""}
//         - Name: Jump
//           Clip: Asset/Model/Characters/Motion/JumpUp.glb   # Motion: {Type: Clip, Clip: ...} の省略形
//           Loop: false
//       Transitions:
//         - From: Locomotion           # AnyState (または省略) で Any State から
//           To: Jump
//           Conditions:
//             - {Parameter: Jump, Mode: If}         # If / IfNot / Greater / Less / Equals / NotEqual
//             - {Parameter: Speed, Mode: Greater, Threshold: 0.5}
//           HasExitTime: false
//           ExitTime: 0.9              # 正規化時間
//           Duration: 0.15             # Crossfade 秒数
//           Offset: 0                  # 遷移先の開始正規化時間
//           Interruption: None         # None / Source / Destination / SourceThenDestination / DestinationThenSource
//           CanTransitionToSelf: false
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "System/Animation/AnimatorController.h"

namespace animator {

inline constexpr int kAnimatorFormatVersion = 1;
inline constexpr const char* kAnimatorExtension = ".animator";

bool ParseAnimatorYaml(std::string_view text, ControllerAsset& out, std::string* error = nullptr);
std::string WriteAnimatorYaml(const ControllerAsset& asset);
bool LoadAnimatorFile(const std::filesystem::path& path, ControllerAsset& out, std::string* error = nullptr);
bool SaveAnimatorFile(const std::filesystem::path& path, const ControllerAsset& asset, std::string* error = nullptr);

// Asset の参照整合性 (State 名・Parameter 名・Blend Tree の Parameter) を調べ、問題を 1 行ずつ返す。
std::string ValidateAnimator(const ControllerAsset& asset);

} // namespace animator
