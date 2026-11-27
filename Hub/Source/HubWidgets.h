// =======================================================================
//
// HubWidgets.h
//
// Hub の画面間で共有する小さなImGuiヘルパーと配色。
//
// =======================================================================
#pragma once

#include "HubSettings.h"
#include "HubText.h"

#include "imgui.h"

#include <string>
#include <vector>

namespace hub {

inline constexpr ImVec4 kAccent      = ImVec4(0.33f, 0.58f, 0.98f, 1.00f);
inline constexpr ImVec4 kTextDim     = ImVec4(0.58f, 0.61f, 0.67f, 1.00f);
inline constexpr ImVec4 kTextWarn    = ImVec4(0.98f, 0.76f, 0.35f, 1.00f);
inline constexpr ImVec4 kTextError   = ImVec4(0.98f, 0.45f, 0.45f, 1.00f);
inline constexpr ImVec4 kTextOk      = ImVec4(0.45f, 0.85f, 0.55f, 1.00f);
inline constexpr ImVec4 kBadgeCore   = ImVec4(0.45f, 0.35f, 0.75f, 1.00f);
inline constexpr ImVec4 kBadgeReq    = ImVec4(0.62f, 0.30f, 0.30f, 1.00f);
inline constexpr ImVec4 kBadgeCap    = ImVec4(0.20f, 0.36f, 0.48f, 1.00f);

inline void Badge(const char* text, ImVec4 color) {
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImVec2 padding(6.0f, 1.0f);
	const ImVec2 textSize = ImGui::CalcTextSize(text);
	const ImVec2 pos = ImGui::GetCursorScreenPos();
	const ImVec2 size(textSize.x + padding.x * 2.0f, textSize.y + padding.y * 2.0f);
	draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ImGui::GetColorU32(color), size.y * 0.5f);
	draw->AddText(ImVec2(pos.x + padding.x, pos.y + padding.y), IM_COL32(240, 240, 245, 255), text);
	ImGui::Dummy(size);
}

inline void DimText(const std::string& text) {
	ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
	ImGui::TextUnformatted(text.c_str());
	ImGui::PopStyleColor();
}

inline void ColoredWrapped(ImVec4 color, const std::string& text) {
	ImGui::PushStyleColor(ImGuiCol_Text, color);
	ImGui::TextWrapped("%s", text.c_str());
	ImGui::PopStyleColor();
}

inline bool PrimaryButton(const char* label, ImVec2 size = ImVec2(0, 0)) {
	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.45f, 0.85f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.54f, 0.95f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.18f, 0.38f, 0.75f, 1.0f));
	const bool pressed = ImGui::Button(label, size);
	ImGui::PopStyleColor(3);
	return pressed;
}

inline std::string Join(const std::vector<std::string>& items, const char* separator = ", ") {
	std::string result;
	for(size_t i = 0; i < items.size(); ++i){
		if(i) result += separator;
		result += items[i];
	}
	return result;
}

inline int CategoryOrder(const std::string& category) {
	if(category == "Core") return 0;
	if(category == "Feature") return 1;
	if(category == "Editor") return 2;
	if(category == "Game") return 3;
	return 4;
}

inline std::string EngineDisplayName(const EngineInstall& engine) {
	if(!engine.label.empty()) return engine.label;
	return PathToUtf8(engine.exePath.parent_path().filename()) + " / " + PathToUtf8(engine.exePath.filename());
}


} // namespace hub
