// =======================================================================
//
// ClipEditYaml.h
//
// `.clip` Asset (ClipEdit.h) の読み書き。
//
// =======================================================================
#pragma once

#include <filesystem>
#include <string>

#include "ClipEdit.h"

namespace clipedit {

bool IsClipFile(const std::filesystem::path& path);
bool Load(const std::filesystem::path& path, ClipEdit& out, std::string* error = nullptr);
bool Save(const std::filesystem::path& path, const ClipEdit& edit, std::string* error = nullptr);

std::string ToYaml(const ClipEdit& edit);
bool FromYaml(const std::string& text, ClipEdit& out, std::string* error = nullptr);

} // namespace clipedit
