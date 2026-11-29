// =======================================================================
//
// PngWriter.h
//
// Capture 用の最小 PNG Encoder (RGB 8bit, 無圧縮 Deflate Block + 行 Filter なし)。
// 外部ライブラリなしで Web / 各 OS で同じ出力になる。サイズは大きいが検証専用。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace player {

// rgba: width * height * 4 (行間詰め)。Alpha は捨てる (D3D11 版 Capture と同じく不透明)。
std::vector<std::byte> EncodePngRgb(std::span<const std::byte> rgba, uint32_t width, uint32_t height);

} // namespace player
