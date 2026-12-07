// =======================================================================
//
// InputActionsYaml.h
//
// .inputactions Asset と User Settings (Rebind の Override) の YAML 形式。
//
//   FormatVersion: 1
//   Name: Shardfall
//   Maps:
//     - Name: Gameplay
//       Enabled: true                 # 省略時 true (起動時に有効)
//       Actions:
//         - Name: Move
//           Type: Vector2             # Button / Value / Vector2
//           Deadzone: [0.2, 0.95]     # Stick / Trigger に掛ける (省略時 0.2, 0.95)
//           Bindings:
//             - Composite: 2DVector   # WASD → Vector2 (Up / Down / Left / Right、各 Part は Path か Path の列)
//               Up: [<Keyboard>/w, <Keyboard>/upArrow]
//               Down: <Keyboard>/s
//               Left: <Keyboard>/a
//               Right: <Keyboard>/d
//               Normalize: true
//             - Path: <Gamepad>/leftStick
//               Deadzone: [0.25, 0.9]
//         - Name: Undo
//           Type: Button
//           PressPoint: 0.5
//           Bindings:
//             - {Path: <Keyboard>/z, Modifier: <Keyboard>/ctrl}
//
//   User Settings (InputBindings.yaml):
//   FormatVersion: 1
//   Overrides:
//     - {Map: Gameplay, Action: Jump, Binding: 0, Part: Path, Path: <Keyboard>/k}
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "Platform/InputSystem/InputActions.h"

namespace input {

inline constexpr int kInputActionsFormatVersion = 1;
inline constexpr const char* kInputActionsExtension = ".inputactions";

bool ParseInputActionsYaml(std::string_view text, InputActionAsset& out, std::string* error = nullptr);
std::string WriteInputActionsYaml(const InputActionAsset& asset);
bool LoadInputActionsFile(const std::filesystem::path& path, InputActionAsset& out, std::string* error = nullptr);
bool SaveInputActionsFile(const std::filesystem::path& path, const InputActionAsset& asset, std::string* error = nullptr);

bool ParseBindingOverridesYaml(std::string_view text, std::vector<BindingOverride>& out, std::string* error = nullptr);
std::string WriteBindingOverridesYaml(const std::vector<BindingOverride>& overrides);
bool LoadBindingOverridesFile(const std::filesystem::path& path, std::vector<BindingOverride>& out, std::string* error = nullptr);
bool SaveBindingOverridesFile(const std::filesystem::path& path, const std::vector<BindingOverride>& overrides,
	std::string* error = nullptr);

// directory 直下の *.inputactions をすべて読んで system へ足す (名前順)。読めた Asset の数を返す。
int LoadInputActionsDirectory(const std::filesystem::path& directory, InputActionSystem& system,
	std::vector<std::string>* errors = nullptr);

} // namespace input
