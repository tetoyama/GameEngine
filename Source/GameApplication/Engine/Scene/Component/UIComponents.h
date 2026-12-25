// =======================================================================
//
// UIComponents.h
//
// Runtime UI (ISSUE-059) の Component。描画・入力・Layout は UISystem が行う。
//
//   UIRectComponent          Widget の RectTransform (anchorMin/Max, pivot, anchoredPosition, sizeDelta)。
//                            親は TransformComponent::parent (親も UIRect を持つとき、その Rect が基準)。
//   UIImageComponent         色か画像の板 (Runtime 2D Overlay へ描く)。角丸と、後ろの画面のぼかしも。Widget の状態色はここへ掛かる。
//   UITextComponent          文字列 (Runtime 2D Overlay)。状態色はここへも掛かる。
//   UIButtonComponent        Click。
//   UIToggleComponent        Click で isOn を反転。checkmark (名前) の表示を isOn に合わせる。
//   UISliderComponent        Drag / 左右キーで値。fill / handle (名前) の Rect を値に合わせる。
//   UIScrollViewComponent    content (名前) をスクロールし、子を自 Rect で切り抜く。
//   UILayoutGroupComponent   子を Horizontal / Vertical / Grid に並べる。
//   UICanvasScalerComponent  Reference Resolution に対する scale (子孫の Reference Pixel → 物理ピクセル)。
//
// 他の Entity は名前で参照する (Widget の子孫を先に、無ければ Scene 全体から探す)。
// 長さはすべて Reference Pixel。
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include "Interface/IComponent.h"
#include "System/UI/UILayoutMath.h"

#include <algorithm>
#include <memory>
#include <string>

struct TextureData;

namespace UIComponentDetail {

inline YAML::Node EncodeVec2(const ui::Vec2& value){
	YAML::Node node(YAML::NodeType::Sequence);
	node.SetStyle(YAML::EmitterStyle::Flow);
	node.push_back(value.x);
	node.push_back(value.y);
	return node;
}

inline void DecodeVec2(const YAML::Node& node, ui::Vec2& value){
	if(!node || !node.IsSequence() || node.size() < 2) return;
	value.x = node[0].as<float>();
	value.y = node[1].as<float>();
}

inline YAML::Node EncodeColor(const ui::Color& value){
	YAML::Node node(YAML::NodeType::Sequence);
	node.SetStyle(YAML::EmitterStyle::Flow);
	node.push_back(value.r);
	node.push_back(value.g);
	node.push_back(value.b);
	node.push_back(value.a);
	return node;
}

inline void DecodeColor(const YAML::Node& node, ui::Color& value){
	if(!node || !node.IsSequence() || node.size() < 3) return;
	value.r = (std::clamp)(node[0].as<float>(), 0.0f, 1.0f);
	value.g = (std::clamp)(node[1].as<float>(), 0.0f, 1.0f);
	value.b = (std::clamp)(node[2].as<float>(), 0.0f, 1.0f);
	value.a = node.size() >= 4 ? (std::clamp)(node[3].as<float>(), 0.0f, 1.0f) : 1.0f;
}

template<typename T>
inline void Read(const YAML::Node& node, const char* key, T& value){
	if(node[key]) value = node[key].as<T>();
}

template<typename Enum>
inline void ReadEnum(const YAML::Node& node, const char* key, Enum& value, int maxValue){
	if(node[key]) value = static_cast<Enum>((std::clamp)(node[key].as<int>(), 0, maxValue));
}

// enum を Combo で編集する (Undo 対象外。RenderLayerComponent と同じ扱い)。
template<typename Enum>
inline bool Combo(const char* label, Enum& value, const char* const* items, int count){
	int current = static_cast<int>(value);
	if(ImGui::Combo(label, &current, items, count)){
		value = static_cast<Enum>((std::clamp)(current, 0, count - 1));
		return true;
	}
	return false;
}

} // namespace UIComponentDetail

// ---------------------------------------------------------------- RectTransform

class UIRectComponent final : public IComponent {
public:
	ui::RectSpec rect;
	bool visible = true;          // false なら自分と子孫を描かず、入力も受けない
	bool raycastTarget = true;    // Image / Widget が Pointer を受け止めるか
	bool ignoreLayout = false;    // 親の LayoutGroup に並べられない

	YAML::Node encode() override{
		using namespace UIComponentDetail;
		YAML::Node node;
		node["AnchorMin"] = EncodeVec2(rect.anchorMin);
		node["AnchorMax"] = EncodeVec2(rect.anchorMax);
		node["Pivot"] = EncodeVec2(rect.pivot);
		node["AnchoredPosition"] = EncodeVec2(rect.anchoredPosition);
		node["SizeDelta"] = EncodeVec2(rect.sizeDelta);
		node["Visible"] = visible;
		node["RaycastTarget"] = raycastTarget;
		node["IgnoreLayout"] = ignoreLayout;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		using namespace UIComponentDetail;
		if(!node.IsMap()) return false;
		DecodeVec2(node["AnchorMin"], rect.anchorMin);
		DecodeVec2(node["AnchorMax"], rect.anchorMax);
		DecodeVec2(node["Pivot"], rect.pivot);
		DecodeVec2(node["AnchoredPosition"], rect.anchoredPosition);
		DecodeVec2(node["SizeDelta"], rect.sizeDelta);
		Read(node, "Visible", visible);
		Read(node, "RaycastTarget", raycastTarget);
		Read(node, "IgnoreLayout", ignoreLayout);
		return true;
	}

	void inspector(SceneContext*) override{
		ImGui::TextDisabled("Rect Transform (reference pixels, origin top-left)");
		ImGui::UndoDragFloat2("Anchor Min", &rect.anchorMin.x, 0.01f, 0.0f, 1.0f, "%.2f");
		ImGui::UndoDragFloat2("Anchor Max", &rect.anchorMax.x, 0.01f, 0.0f, 1.0f, "%.2f");
		ImGui::UndoDragFloat2("Pivot", &rect.pivot.x, 0.01f, 0.0f, 1.0f, "%.2f");
		ImGui::UndoDragFloat2("Anchored Position", &rect.anchoredPosition.x, 1.0f);
		ImGui::UndoDragFloat2("Size Delta", &rect.sizeDelta.x, 1.0f);
		ImGui::UndoCheckbox("Visible", &visible);
		ImGui::UndoCheckbox("Raycast Target", &raycastTarget);
		ImGui::UndoCheckbox("Ignore Layout", &ignoreLayout);
	}
};

// ---------------------------------------------------------------- Graphics

class UIImageComponent final : public IComponent {
public:
	ui::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };
	float radius = 0.0f;       // 角の丸み。大きくすると両端が半円になる
	float blur = 0.0f;         // 後ろのゲーム画面をぼかす半径。0 = ぼかさない
	std::string image;         // 画像の資産パス。空なら色で塗る。色は画像に掛かる
	float slice = 0.0f;        // 画像の端のこの幅 (画像のピクセル) は、板を大きくしても伸ばさない

	// 読み込んだ画像 (UISystem が用意する。保存しない)
	std::shared_ptr<TextureData> loaded;
	std::string loadedPath;

	YAML::Node encode() override{
		YAML::Node node;
		node["Color"] = UIComponentDetail::EncodeColor(color);
		if(radius > 0.0f) node["Radius"] = radius;
		if(blur > 0.0f) node["Blur"] = blur;
		if(!image.empty()) node["Image"] = image;
		if(slice > 0.0f) node["Slice"] = slice;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		if(!node.IsMap()) return false;
		UIComponentDetail::DecodeColor(node["Color"], color);
		// 既定値は保存しないので、無いキーは既定値へ戻す。
		radius = (std::max)(0.0f, node["Radius"] ? node["Radius"].as<float>() : 0.0f);
		blur = (std::max)(0.0f, node["Blur"] ? node["Blur"].as<float>() : 0.0f);
		image = node["Image"] ? node["Image"].as<std::string>() : std::string{};
		slice = (std::max)(0.0f, node["Slice"] ? node["Slice"].as<float>() : 0.0f);
		return true;
	}

	void inspector(SceneContext*) override{
		ImGui::UndoColorEdit4("Color", &color.r);
		ImGui::UndoDragFloat("Radius", &radius, 0.25f, 0.0f, 512.0f);
		ImGui::UndoDragFloat("Blur", &blur, 0.25f, 0.0f, 200.0f);
		ImGui::SetItemTooltip("Blurs the game behind. Lower the alpha of Color to see it");
		ImGui::UndoInputText("Image", &image);
		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) image = static_cast<const char*>(payload->Data);
			ImGui::EndDragDropTarget();
		}
		if(!image.empty()){
			ImGui::UndoDragFloat("Slice", &slice, 0.25f, 0.0f, 512.0f);
			ImGui::SetItemTooltip("Width of the picture's border, in its pixels, that is not stretched");
		}
	}
};

class UITextComponent final : public IComponent {
public:
	std::string text;
	float fontSize = 24.0f;
	ui::Color color{ 0.94f, 0.96f, 1.0f, 1.0f };
	ui::TextAlignH alignH = ui::TextAlignH::Left;
	ui::TextAlignV alignV = ui::TextAlignV::Top;
	bool shadow = true;

	YAML::Node encode() override{
		YAML::Node node;
		node["Text"] = text;
		node["FontSize"] = fontSize;
		node["Color"] = UIComponentDetail::EncodeColor(color);
		node["AlignH"] = static_cast<int>(alignH);
		node["AlignV"] = static_cast<int>(alignV);
		node["Shadow"] = shadow;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		using namespace UIComponentDetail;
		if(!node.IsMap()) return false;
		Read(node, "Text", text);
		Read(node, "FontSize", fontSize);
		fontSize = (std::clamp)(fontSize, 4.0f, 256.0f);
		DecodeColor(node["Color"], color);
		ReadEnum(node, "AlignH", alignH, 2);
		ReadEnum(node, "AlignV", alignV, 2);
		Read(node, "Shadow", shadow);
		return true;
	}

	void inspector(SceneContext*) override{
		static const char* const horizontal[] = { "Left", "Center", "Right" };
		static const char* const vertical[] = { "Top", "Middle", "Bottom" };
		ImGui::UndoInputText("Text", &text);
		ImGui::UndoDragFloat("Font Size", &fontSize, 0.5f, 4.0f, 256.0f);
		ImGui::UndoColorEdit4("Color", &color.r);
		UIComponentDetail::Combo("Align H", alignH, horizontal, 3);
		UIComponentDetail::Combo("Align V", alignV, vertical, 3);
		ImGui::UndoCheckbox("Shadow", &shadow);
	}
};

// ---------------------------------------------------------------- Selectables

// Button / Toggle / Slider 共通: 操作可否、状態ごとの色 (target の Image / Text の色に掛ける)、
// フォーカス移動 (Navigation) と選択中の枠。
struct UISelectableSettings {
	enum class Navigation : int { Automatic = 0, Horizontal, Vertical, Explicit, None };

	bool interactable = true;
	std::string targetGraphic;    // 状態色を掛ける Entity の名前 (空 = 自分)
	ui::Color normalColor{ 1.0f, 1.0f, 1.0f, 1.0f };
	ui::Color highlightedColor{ 0.92f, 0.92f, 0.92f, 1.0f };
	ui::Color pressedColor{ 0.78f, 0.78f, 0.78f, 1.0f };
	ui::Color selectedColor{ 0.96f, 0.96f, 0.96f, 1.0f };
	ui::Color disabledColor{ 0.78f, 0.78f, 0.78f, 0.5f };
	Navigation navigation = Navigation::Automatic;
	std::string navUp, navDown, navLeft, navRight;   // Explicit のときの移動先 (名前)
	bool defaultSelected = false;   // 何も選ばれていない時に表示されたら選ぶ
	bool showHighlight = true;      // 選択中に枠を描く
	ui::Color highlightColor{ 0.2f, 0.95f, 1.0f, 1.0f };
	float highlightThickness = 2.0f;
	float hoverScale = kHoverScale;   // Pointer を乗せた時の大きさ。Slider は Handle だけが変わる
	float pressScale = kPressScale;   // 押している間の大きさ
	static constexpr float kHoverScale = 1.04f, kPressScale = 0.95f;

	// 触った時の動き。UISystem が毎 Frame 進める (保存しない)。
	// Script は GetComponent で読んで、自前の絵も同じ動きにできる。
	struct Feel {
		bool started = false;
		ui::Spring scale;                       // 今の大きさ。乗せる・押す・離すで弾む
		float hover = 0.0f, press = 0.0f, focus = 0.0f;   // 0..1
		ui::Color color;                        // 今の状態色
	} feel;

	void Encode(YAML::Node& node) const{
		using namespace UIComponentDetail;
		node["Interactable"] = interactable;
		node["TargetGraphic"] = targetGraphic;
		node["NormalColor"] = EncodeColor(normalColor);
		node["HighlightedColor"] = EncodeColor(highlightedColor);
		node["PressedColor"] = EncodeColor(pressedColor);
		node["SelectedColor"] = EncodeColor(selectedColor);
		node["DisabledColor"] = EncodeColor(disabledColor);
		node["Navigation"] = static_cast<int>(navigation);
		node["NavUp"] = navUp;
		node["NavDown"] = navDown;
		node["NavLeft"] = navLeft;
		node["NavRight"] = navRight;
		node["DefaultSelected"] = defaultSelected;
		node["ShowHighlight"] = showHighlight;
		node["HighlightColor"] = EncodeColor(highlightColor);
		node["HighlightThickness"] = highlightThickness;
		if(hoverScale != kHoverScale) node["HoverScale"] = hoverScale;
		if(pressScale != kPressScale) node["PressScale"] = pressScale;
	}

	void Decode(const YAML::Node& node){
		using namespace UIComponentDetail;
		Read(node, "Interactable", interactable);
		Read(node, "TargetGraphic", targetGraphic);
		DecodeColor(node["NormalColor"], normalColor);
		DecodeColor(node["HighlightedColor"], highlightedColor);
		DecodeColor(node["PressedColor"], pressedColor);
		DecodeColor(node["SelectedColor"], selectedColor);
		DecodeColor(node["DisabledColor"], disabledColor);
		ReadEnum(node, "Navigation", navigation, 4);
		Read(node, "NavUp", navUp);
		Read(node, "NavDown", navDown);
		Read(node, "NavLeft", navLeft);
		Read(node, "NavRight", navRight);
		Read(node, "DefaultSelected", defaultSelected);
		Read(node, "ShowHighlight", showHighlight);
		DecodeColor(node["HighlightColor"], highlightColor);
		Read(node, "HighlightThickness", highlightThickness);
		highlightThickness = (std::clamp)(highlightThickness, 0.0f, 32.0f);
		// 既定値は保存しないので、無いキーは既定値へ戻す。
		hoverScale = (std::clamp)(node["HoverScale"] ? node["HoverScale"].as<float>() : kHoverScale, 0.5f, 2.0f);
		pressScale = (std::clamp)(node["PressScale"] ? node["PressScale"].as<float>() : kPressScale, 0.5f, 2.0f);
	}

	void Inspector(){
		static const char* const navigationItems[] = { "Automatic", "Horizontal", "Vertical", "Explicit", "None" };
		ImGui::UndoCheckbox("Interactable", &interactable);
		ImGui::UndoInputText("Target Graphic", &targetGraphic);
		if(ImGui::TreeNode("Transition Colors")){
			ImGui::UndoColorEdit4("Normal", &normalColor.r);
			ImGui::UndoColorEdit4("Highlighted", &highlightedColor.r);
			ImGui::UndoColorEdit4("Pressed", &pressedColor.r);
			ImGui::UndoColorEdit4("Selected", &selectedColor.r);
			ImGui::UndoColorEdit4("Disabled", &disabledColor.r);
			ImGui::TreePop();
		}
		ImGui::UndoDragFloat("Hover Scale", &hoverScale, 0.005f, 0.5f, 2.0f, "%.3f");
		ImGui::SetItemTooltip("Size while the pointer is over it. 1 = does not move. A slider moves only its handle");
		ImGui::UndoDragFloat("Press Scale", &pressScale, 0.005f, 0.5f, 2.0f, "%.3f");
		UIComponentDetail::Combo("Navigation", navigation, navigationItems, 5);
		if(navigation == Navigation::Explicit){
			ImGui::UndoInputText("Select On Up", &navUp);
			ImGui::UndoInputText("Select On Down", &navDown);
			ImGui::UndoInputText("Select On Left", &navLeft);
			ImGui::UndoInputText("Select On Right", &navRight);
		}
		ImGui::UndoCheckbox("Default Selected", &defaultSelected);
		ImGui::UndoCheckbox("Show Highlight", &showHighlight);
		if(showHighlight){
			ImGui::UndoColorEdit4("Highlight Color", &highlightColor.r);
			ImGui::UndoDragFloat("Highlight Thickness", &highlightThickness, 0.1f, 0.0f, 32.0f);
		}
	}
};

class UIButtonComponent final : public IComponent {
public:
	UISelectableSettings selectable;

	YAML::Node encode() override{
		YAML::Node node;
		selectable.Encode(node);
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		if(!node.IsMap()) return false;
		selectable.Decode(node);
		return true;
	}

	void inspector(SceneContext*) override{
		selectable.Inspector();
	}
};

class UIToggleComponent final : public IComponent {
public:
	UISelectableSettings selectable;
	bool isOn = false;
	std::string checkmark;   // isOn の時だけ表示する Entity の名前
	ui::Spring check;        // Checkmark の今の大きさ (保存しない)

	YAML::Node encode() override{
		YAML::Node node;
		selectable.Encode(node);
		node["IsOn"] = isOn;
		node["Checkmark"] = checkmark;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		if(!node.IsMap()) return false;
		selectable.Decode(node);
		UIComponentDetail::Read(node, "IsOn", isOn);
		UIComponentDetail::Read(node, "Checkmark", checkmark);
		return true;
	}

	void inspector(SceneContext*) override{
		ImGui::UndoCheckbox("Is On", &isOn);
		ImGui::UndoInputText("Checkmark", &checkmark);
		selectable.Inspector();
	}
};

class UISliderComponent final : public IComponent {
public:
	UISelectableSettings selectable;
	float minValue = 0.0f;
	float maxValue = 1.0f;
	float value = 0.0f;
	bool wholeNumbers = false;
	ui::SliderDirection direction = ui::SliderDirection::LeftToRight;
	float keyStep = 0.0f;    // 方向キー 1 回の変化量 (0 = 範囲の 1/10)
	std::string fill;        // 値に合わせて伸ばす Entity の名前
	std::string handle;      // 値の位置へ動かす Entity の名前
	float glide = 0.0f;      // 方向キーで変えた時、表示だけが遅れて追い付く分 (保存しない)

	YAML::Node encode() override{
		YAML::Node node;
		selectable.Encode(node);
		node["MinValue"] = minValue;
		node["MaxValue"] = maxValue;
		node["Value"] = value;
		node["WholeNumbers"] = wholeNumbers;
		node["Direction"] = static_cast<int>(direction);
		node["KeyStep"] = keyStep;
		node["Fill"] = fill;
		node["Handle"] = handle;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		using namespace UIComponentDetail;
		if(!node.IsMap()) return false;
		selectable.Decode(node);
		Read(node, "MinValue", minValue);
		Read(node, "MaxValue", maxValue);
		Read(node, "Value", value);
		Read(node, "WholeNumbers", wholeNumbers);
		ReadEnum(node, "Direction", direction, 3);
		Read(node, "KeyStep", keyStep);
		Read(node, "Fill", fill);
		Read(node, "Handle", handle);
		value = ui::SliderClampValue(value, minValue, maxValue, wholeNumbers);
		return true;
	}

	void inspector(SceneContext*) override{
		static const char* const directions[] = { "Left To Right", "Right To Left", "Bottom To Top", "Top To Bottom" };
		ImGui::UndoDragFloat("Min Value", &minValue, 0.01f);
		ImGui::UndoDragFloat("Max Value", &maxValue, 0.01f);
		if(ImGui::UndoSliderFloat("Value", &value, (std::min)(minValue, maxValue), (std::max)(minValue, maxValue))){
			value = ui::SliderClampValue(value, minValue, maxValue, wholeNumbers);
		}
		ImGui::UndoCheckbox("Whole Numbers", &wholeNumbers);
		UIComponentDetail::Combo("Direction", direction, directions, 4);
		ImGui::UndoDragFloat("Key Step", &keyStep, 0.01f, 0.0f, 1000.0f);
		ImGui::UndoInputText("Fill", &fill);
		ImGui::UndoInputText("Handle", &handle);
		selectable.Inspector();
	}
};

class UIScrollViewComponent final : public IComponent {
public:
	std::string content;           // スクロールする子 Entity の名前
	bool horizontal = false;
	bool vertical = true;
	float scrollSensitivity = 40.0f;   // ホイール 1 ノッチの移動量
	bool clip = true;               // 子孫を自 Rect で切り抜く
	ui::Vec2 scrollOffset{};        // 現在のスクロール量 (Reference Pixel、下・右が +)

	YAML::Node encode() override{
		YAML::Node node;
		node["Content"] = content;
		node["Horizontal"] = horizontal;
		node["Vertical"] = vertical;
		node["ScrollSensitivity"] = scrollSensitivity;
		node["Clip"] = clip;
		node["ScrollOffset"] = UIComponentDetail::EncodeVec2(scrollOffset);
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		using namespace UIComponentDetail;
		if(!node.IsMap()) return false;
		Read(node, "Content", content);
		Read(node, "Horizontal", horizontal);
		Read(node, "Vertical", vertical);
		Read(node, "ScrollSensitivity", scrollSensitivity);
		Read(node, "Clip", clip);
		DecodeVec2(node["ScrollOffset"], scrollOffset);
		return true;
	}

	void inspector(SceneContext*) override{
		ImGui::UndoInputText("Content", &content);
		ImGui::UndoCheckbox("Horizontal", &horizontal);
		ImGui::UndoCheckbox("Vertical", &vertical);
		ImGui::UndoDragFloat("Scroll Sensitivity", &scrollSensitivity, 1.0f, 0.0f, 1000.0f);
		ImGui::UndoCheckbox("Clip", &clip);
		ImGui::UndoDragFloat2("Scroll Offset", &scrollOffset.x, 1.0f);
	}
};

// ---------------------------------------------------------------- Layout

class UILayoutGroupComponent final : public IComponent {
public:
	ui::LayoutSettings layout;
	bool fitToContent = false;   // Horizontal: 幅、Vertical / Grid: 高さを子に合わせる (pivot 基準)

	YAML::Node encode() override{
		using namespace UIComponentDetail;
		YAML::Node node;
		node["Kind"] = static_cast<int>(layout.kind);
		YAML::Node padding(YAML::NodeType::Sequence);
		padding.SetStyle(YAML::EmitterStyle::Flow);
		padding.push_back(layout.padding.left);
		padding.push_back(layout.padding.right);
		padding.push_back(layout.padding.top);
		padding.push_back(layout.padding.bottom);
		node["Padding"] = padding;
		node["Spacing"] = EncodeVec2(layout.spacing);
		node["ChildAlignment"] = static_cast<int>(layout.alignment);
		node["ControlChildWidth"] = layout.controlChildWidth;
		node["ControlChildHeight"] = layout.controlChildHeight;
		node["ForceExpandWidth"] = layout.forceExpandWidth;
		node["ForceExpandHeight"] = layout.forceExpandHeight;
		node["CellSize"] = EncodeVec2(layout.cellSize);
		node["Constraint"] = static_cast<int>(layout.constraint);
		node["ConstraintCount"] = layout.constraintCount;
		node["FitToContent"] = fitToContent;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		using namespace UIComponentDetail;
		if(!node.IsMap()) return false;
		ReadEnum(node, "Kind", layout.kind, 2);
		if(const YAML::Node padding = node["Padding"]; padding && padding.IsSequence() && padding.size() >= 4){
			layout.padding.left = padding[0].as<float>();
			layout.padding.right = padding[1].as<float>();
			layout.padding.top = padding[2].as<float>();
			layout.padding.bottom = padding[3].as<float>();
		}
		DecodeVec2(node["Spacing"], layout.spacing);
		ReadEnum(node, "ChildAlignment", layout.alignment, 8);
		Read(node, "ControlChildWidth", layout.controlChildWidth);
		Read(node, "ControlChildHeight", layout.controlChildHeight);
		Read(node, "ForceExpandWidth", layout.forceExpandWidth);
		Read(node, "ForceExpandHeight", layout.forceExpandHeight);
		DecodeVec2(node["CellSize"], layout.cellSize);
		ReadEnum(node, "Constraint", layout.constraint, 2);
		Read(node, "ConstraintCount", layout.constraintCount);
		layout.constraintCount = (std::max)(1, layout.constraintCount);
		Read(node, "FitToContent", fitToContent);
		return true;
	}

	void inspector(SceneContext*) override{
		static const char* const kinds[] = { "Horizontal", "Vertical", "Grid" };
		static const char* const alignments[] = {
			"Upper Left", "Upper Center", "Upper Right", "Middle Left", "Middle Center", "Middle Right",
			"Lower Left", "Lower Center", "Lower Right" };
		static const char* const constraints[] = { "Flexible", "Fixed Column Count", "Fixed Row Count" };
		UIComponentDetail::Combo("Kind", layout.kind, kinds, 3);
		ImGui::UndoDragFloat4("Padding L R T B", &layout.padding.left, 0.5f);
		ImGui::UndoDragFloat2("Spacing", &layout.spacing.x, 0.5f);
		UIComponentDetail::Combo("Child Alignment", layout.alignment, alignments, 9);
		if(layout.kind == ui::LayoutKind::Grid){
			ImGui::UndoDragFloat2("Cell Size", &layout.cellSize.x, 1.0f, 0.0f, 4096.0f);
			UIComponentDetail::Combo("Constraint", layout.constraint, constraints, 3);
			if(layout.constraint != ui::GridConstraint::Flexible){
				ImGui::UndoDragInt("Constraint Count", &layout.constraintCount, 1.0f, 1, 256);
			}
		} else {
			ImGui::UndoCheckbox("Control Child Width", &layout.controlChildWidth);
			ImGui::UndoCheckbox("Control Child Height", &layout.controlChildHeight);
			ImGui::UndoCheckbox("Force Expand Width", &layout.forceExpandWidth);
			ImGui::UndoCheckbox("Force Expand Height", &layout.forceExpandHeight);
		}
		ImGui::UndoCheckbox("Fit To Content", &fitToContent);
	}
};

class UICanvasScalerComponent final : public IComponent {
public:
	ui::ScalerSettings scaler;

	YAML::Node encode() override{
		YAML::Node node;
		node["ScaleMode"] = static_cast<int>(scaler.mode);
		node["ScaleFactor"] = scaler.constantScale;
		node["ReferenceResolution"] = UIComponentDetail::EncodeVec2(scaler.referenceResolution);
		node["ScreenMatchMode"] = static_cast<int>(scaler.matchMode);
		node["Match"] = scaler.match;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		using namespace UIComponentDetail;
		if(!node.IsMap()) return false;
		ReadEnum(node, "ScaleMode", scaler.mode, 1);
		Read(node, "ScaleFactor", scaler.constantScale);
		DecodeVec2(node["ReferenceResolution"], scaler.referenceResolution);
		ReadEnum(node, "ScreenMatchMode", scaler.matchMode, 2);
		Read(node, "Match", scaler.match);
		scaler.match = (std::clamp)(scaler.match, 0.0f, 1.0f);
		return true;
	}

	void inspector(SceneContext*) override{
		static const char* const modes[] = { "Constant Pixel Size", "Scale With Screen Size" };
		static const char* const matchModes[] = { "Match Width Or Height", "Expand", "Shrink" };
		ImGui::TextDisabled("The canvas fills the player view; descendants scale by this factor.");
		UIComponentDetail::Combo("UI Scale Mode", scaler.mode, modes, 2);
		if(scaler.mode == ui::ScaleMode::ConstantPixelSize){
			ImGui::UndoDragFloat("Scale Factor", &scaler.constantScale, 0.01f, 0.05f, 16.0f);
		} else {
			ImGui::UndoDragFloat2("Reference Resolution", &scaler.referenceResolution.x, 1.0f, 1.0f, 16384.0f);
			UIComponentDetail::Combo("Screen Match Mode", scaler.matchMode, matchModes, 3);
			if(scaler.matchMode == ui::ScreenMatchMode::MatchWidthOrHeight){
				ImGui::UndoSliderFloat("Match (Width - Height)", &scaler.match, 0.0f, 1.0f, "%.2f");
			}
		}
	}
};

// Button / Toggle / Slider 共通 (UISelectableSettings::Encode)。
inline std::vector<schema::FieldDesc> UISelectableSchema(){
	namespace sc = schema;
	return {
		sc::Bool("Interactable"),
		sc::String("TargetGraphic", "Entity name whose Image / Text gets the state color (empty = self)."),
		sc::Color("NormalColor", 4).Seq(),
		sc::Color("HighlightedColor", 4).Seq(),
		sc::Color("PressedColor", 4).Seq(),
		sc::Color("SelectedColor", 4).Seq(),
		sc::Color("DisabledColor", 4).Seq(),
		sc::IntEnum("Navigation", { { "0", "Automatic" }, { "1", "Horizontal" }, { "2", "Vertical" }, { "3", "Explicit" }, { "4", "None" } }),
		sc::String("NavUp", "Explicit navigation target (entity name)."),
		sc::String("NavDown"),
		sc::String("NavLeft"),
		sc::String("NavRight"),
		sc::Bool("DefaultSelected", "Select when shown and nothing is selected."),
		sc::Bool("ShowHighlight", "Draw a frame while selected."),
		sc::Color("HighlightColor", 4).Seq(),
		sc::Float("HighlightThickness").Range(0, 32).Units("px"),
		sc::Float("HoverScale", "Size while the pointer is over the widget (default 1.04, 1 = does not move). A slider moves only its handle.").Range(0.5, 2).Conditional(),
		sc::Float("PressScale", "Size while the widget is held down (default 0.95). It springs back on release.").Range(0.5, 2).Conditional(),
	};
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UIRectComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Runtime UI rectangle (anchors / pivot / size in reference pixels).";
	desc.Add({
		sc::Vec2("AnchorMin").Seq(),
		sc::Vec2("AnchorMax").Seq(),
		sc::Vec2("Pivot").Seq(),
		sc::Vec2("AnchoredPosition").Seq().Units("px"),
		sc::Vec2("SizeDelta").Seq().Units("px"),
		sc::Bool("Visible"),
		sc::Bool("RaycastTarget", "Receives pointer events."),
		sc::Bool("IgnoreLayout", "Excluded from the parent's layout group."),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UIImageComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Panel filled with a color or a picture, with optional round corners and a blurred view of the game behind it.";
	desc.Add({
		sc::Color("Color", 4).Seq(),
		sc::Float("Radius", "Corner radius in reference pixels. Values above half the short side make a capsule.").Range(0, 100000).Conditional(),
		sc::Float("Blur", "Blur radius, in reference pixels, of the game behind the panel. Color is laid over it, so lower its alpha. Other UI behind the panel is not included.").Range(0, 200).Conditional(),
		sc::AssetRef("Image", "texture", "Picture drawn instead of a plain color. Color multiplies it.").Conditional(),
		sc::Float("Slice", "Border of the picture, in its pixels, that is not stretched.").Range(0, 100000).Conditional(),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UITextComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Runtime UI text.";
	desc.Add({
		sc::String("Text"),
		sc::Float("FontSize").Range(4, 256).Units("px"),
		sc::Color("Color", 4).Seq(),
		sc::IntEnum("AlignH", { { "0", "Left" }, { "1", "Center" }, { "2", "Right" } }),
		sc::IntEnum("AlignV", { { "0", "Top" }, { "1", "Middle" }, { "2", "Bottom" } }),
		sc::Bool("Shadow"),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UIButtonComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Clickable button.";
	desc.Add(UISelectableSchema());
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UIToggleComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "On / off toggle.";
	desc.Add(UISelectableSchema());
	desc.Add({
		sc::Bool("IsOn"),
		sc::String("Checkmark", "Entity name shown while on."),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UISliderComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Slider.";
	desc.Add(UISelectableSchema());
	desc.Add({
		sc::Float("MinValue"),
		sc::Float("MaxValue"),
		sc::Float("Value"),
		sc::Bool("WholeNumbers"),
		sc::IntEnum("Direction", { { "0", "LeftToRight" }, { "1", "RightToLeft" }, { "2", "BottomToTop" }, { "3", "TopToBottom" } }),
		sc::Float("KeyStep", "Value change per navigation key press.").Min(0),
		sc::String("Fill", "Fill entity name."),
		sc::String("Handle", "Handle entity name."),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UIScrollViewComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Scrollable area.";
	desc.Add({
		sc::String("Content", "Child entity name that scrolls."),
		sc::Bool("Horizontal"),
		sc::Bool("Vertical"),
		sc::Float("ScrollSensitivity", "Scroll amount per wheel notch.").Units("px"),
		sc::Bool("Clip", "Clip descendants to this rect."),
		sc::Vec2("ScrollOffset", "Current scroll offset.").Seq().Units("px").RuntimeState(),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UILayoutGroupComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Lays out child rects horizontally, vertically or in a grid.";
	desc.Add({
		sc::IntEnum("Kind", { { "0", "Horizontal" }, { "1", "Vertical" }, { "2", "Grid" } }),
		sc::FloatArray("Padding", 4, "[left, right, top, bottom].").Units("px"),
		sc::Vec2("Spacing").Seq().Units("px"),
		sc::IntEnum("ChildAlignment", { { "0", "UpperLeft" }, { "1", "UpperCenter" }, { "2", "UpperRight" }, { "3", "MiddleLeft" }, { "4", "MiddleCenter" }, { "5", "MiddleRight" }, { "6", "LowerLeft" }, { "7", "LowerCenter" }, { "8", "LowerRight" } }),
		sc::Bool("ControlChildWidth"),
		sc::Bool("ControlChildHeight"),
		sc::Bool("ForceExpandWidth"),
		sc::Bool("ForceExpandHeight"),
		sc::Vec2("CellSize", "Grid cell size.").Seq().Units("px"),
		sc::IntEnum("Constraint", { { "0", "Flexible" }, { "1", "FixedColumnCount" }, { "2", "FixedRowCount" } }),
		sc::Int("ConstraintCount").Min(1),
		sc::Bool("FitToContent", "Resize this rect to fit the children."),
	});
}

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<UICanvasScalerComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "UI";
	desc.description = "Scales the UI from the reference resolution to the screen.";
	desc.Add({
		sc::IntEnum("ScaleMode", { { "0", "ConstantPixelSize" }, { "1", "ScaleWithScreenSize" } }),
		sc::Float("ScaleFactor", "Scale for ConstantPixelSize."),
		sc::Vec2("ReferenceResolution").Seq().Units("px"),
		sc::IntEnum("ScreenMatchMode", { { "0", "MatchWidthOrHeight" }, { "1", "Expand" }, { "2", "Shrink" } }),
		sc::Float("Match", "0 = match width, 1 = match height.").Range(0, 1),
	});
}
