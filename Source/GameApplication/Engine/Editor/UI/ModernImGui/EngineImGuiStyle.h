// =======================================================================
//
// EngineImGuiStyle.h
//
// エンジン標準の ImGui テーマ。
// ImGuiService (Service 層) は Editor を知らないため、Engine 側がこの関数を
// ImGuiServiceHooks::applyStyle として Initialize に渡す。
//
// =======================================================================
#pragma once

#include "ModernImGui.h"

namespace MImGui {

inline void ApplyEngineStyle(){
	// Preserve the dark editor identity while lifting the entire luminance
	// range enough that adjacent surfaces remain readable on ordinary displays.
	Theme& theme = GetTheme();
	theme.window        = ImVec4(0.095f, 0.102f, 0.116f, 1.000f);
	theme.panel         = ImVec4(0.122f, 0.132f, 0.150f, 1.000f);
	theme.raised        = ImVec4(0.162f, 0.174f, 0.198f, 1.000f);
	theme.hover         = ImVec4(0.218f, 0.233f, 0.264f, 1.000f);
	theme.pressed       = ImVec4(0.258f, 0.276f, 0.314f, 1.000f);
	theme.selected      = ImVec4(0.150f, 0.320f, 0.565f, 1.000f);
	theme.textPrimary   = ImVec4(0.955f, 0.962f, 0.975f, 1.000f);
	theme.textSecondary = ImVec4(0.785f, 0.805f, 0.840f, 1.000f);
	theme.textDisabled  = ImVec4(0.555f, 0.575f, 0.615f, 1.000f);
	theme.separator     = ImVec4(1.000f, 1.000f, 1.000f, 0.180f);
	theme.outline       = ImVec4(1.000f, 1.000f, 1.000f, 0.235f);

	ApplyTheme();

	// Stock ImGui areas not yet wrapped still need the same hierarchy. Active
	// tabs and plotting surfaces receive an explicit lift rather than inheriting
	// near-black defaults.
	ImGuiStyle& style = ImGui::GetStyle();
	ImVec4* colors = style.Colors;
	colors[ImGuiCol_TitleBg]                = theme.window;
	colors[ImGuiCol_TitleBgActive]          = theme.panel;
	colors[ImGuiCol_TitleBgCollapsed]       = theme.window;
	colors[ImGuiCol_MenuBarBg]              = theme.window;
	colors[ImGuiCol_Tab]                    = theme.panel;
	colors[ImGuiCol_TabHovered]             = theme.hover;
	colors[ImGuiCol_TabActive]              = theme.raised;
	colors[ImGuiCol_TabUnfocused]           = theme.window;
	colors[ImGuiCol_TabUnfocusedActive]     = theme.panel;
	colors[ImGuiCol_TableBorderStrong]      = theme.outline;
	colors[ImGuiCol_TableBorderLight]       = theme.separator;
	colors[ImGuiCol_TableRowBgAlt]          = ImVec4(1.0f, 1.0f, 1.0f, 0.025f);
	colors[ImGuiCol_PlotLines]              = theme.textSecondary;
	colors[ImGuiCol_PlotLinesHovered]       = theme.accentHover;
	colors[ImGuiCol_PlotHistogram]          = theme.accent;
	colors[ImGuiCol_PlotHistogramHovered]   = theme.accentHover;
	colors[ImGuiCol_DockingPreview]         = ImVec4(theme.accent.x, theme.accent.y, theme.accent.z, 0.70f);
	colors[ImGuiCol_DockingEmptyBg]         = theme.window;

	// Thin strokes clarify panel and field boundaries without returning to the
	// heavy boxed appearance of stock ImGui.
	style.WindowBorderSize = 1.0f;
	style.ChildBorderSize = 1.0f;
	style.FrameBorderSize = 1.0f;
	style.PopupBorderSize = 1.0f;
}

} // namespace MImGui
