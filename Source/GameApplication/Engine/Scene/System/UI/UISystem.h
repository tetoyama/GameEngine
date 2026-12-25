// =======================================================================
//
// UISystem.h
//
// Runtime UI (ISSUE-059)。UIComponents.h の Widget を毎 Frame:
//
//   Frame  (Early, 再生中)  : Layout → Pointer の Raycast (描画順の最前面) → Hover / Press / Click /
//                             Slider・Scroll の Drag → Input Action "UI/Navigate" "UI/Submit" "UI/Cancel"
//                             によるフォーカス移動 → イベントを積む (Script の Update より前)。
//   Render (Default の後)   : Layout → Image / Text / 選択枠を Runtime 2D Overlay (PlayerPass) へ描く。
//                             Custom Script の OnDraw (デモの HUD) より手前に重なる。Edit 中も描く。
//
// 座標は Player View の物理ピクセル (SceneManagerContext::PlayerScreenSize)。
// Widget は Entity 名で指す (Script ABI / Automation / C++ Script 共通)。
//
// =======================================================================
#pragma once

#include "Interface/ISystem.h"
#include "Entity/Entity.h"
#include "System/Script/ScriptModuleAPI.h"
#include "System/UI/UILayoutMath.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct SceneManagerContext;
struct SceneContext;

class UISystem final : public ISystem {
public:
	// 既定の "UI" Action Map (Project に同名の Map があればそちらを使う)。
	static constexpr const char* kNavigateAction = "UI/Navigate";
	static constexpr const char* kSubmitAction = "UI/Submit";
	static constexpr const char* kCancelAction = "UI/Cancel";
	static const char* DefaultActionMapYaml();

	explicit UISystem(SceneManagerContext* context) : m_context(context) {}

	const char* GetSystemName() const override { return "UISystem"; }
	void Initialize() override;
	void Finalize() override;
	void Start() override;
	void Stop() override;
	void RegisterTasks(SystemScheduleBuilder& builder) override;

	// Scene::Initialize から呼ぶ。SceneContext::scriptUI (Script DLL 用 C ABI) を設定する。
	static void InstallScriptAPI(SceneContext* context);

	struct EventRecord {
		uint32_t contextID = 0;
		ScriptUIEvent event;
	};

	struct WidgetInfo {
		Entity entity{};
		std::string name;
		std::string kind;      // "Button" / "Toggle" / "Slider" / "ScrollView" / "Image" / "Text" / "Rect"
		ui::Rect rect;
		bool visible = false;
		bool interactable = false;
		bool selected = false;
		bool hovered = false;
		bool pressed = false;
		float value = 0.0f;
		std::string text;
		int drawOrder = -1;
	};

	// ---- 読み取り (この UI Frame のイベント。次の Frame 更新で消える)
	uint64_t Frame() const noexcept { return m_frame; }
	const std::vector<EventRecord>& Events() const noexcept { return m_events; }
	bool HasEvent(const SceneContext* context, std::string_view widget, ScriptUIEventKind kind) const;
	bool WasClicked(const SceneContext* context, std::string_view widget) const {
		return HasEvent(context, widget, ScriptUIEventKind::Click);
	}
	// widget を問わず kind のイベントがあったか。
	bool AnyEvent(const SceneContext* context, ScriptUIEventKind kind) const;
	std::string SelectedName(SceneContext* context) const;
	std::vector<WidgetInfo> Widgets(SceneContext* context) const;

	// ---- 操作 (名前で指す)。失敗 (見つからない / 非表示 / 操作不可) は false。
	bool Select(SceneContext* context, std::string_view widget);
	// 次の UI Frame 更新で Click させる (Button: Click、Toggle: 反転 + ValueChanged + Click)。
	bool RequestClick(SceneContext* context, std::string_view widget);
	// 選択中の Widget から方向へフォーカスを移す (次の UI Frame 更新で)。
	bool RequestNavigate(SceneContext* context, ui::NavDirection direction);
	bool SetInteractable(SceneContext* context, std::string_view widget, bool interactable);
	bool SetVisible(SceneContext* context, std::string_view widget, bool visible);
	bool SetText(SceneContext* context, std::string_view widget, std::string_view text);
	std::optional<float> GetValue(SceneContext* context, std::string_view widget) const;
	bool SetValue(SceneContext* context, std::string_view widget, float value);

	// Automation 用: Pointer をデバイスの代わりに使う (Player View の物理ピクセル)。
	void SetPointerOverride(float x, float y, bool down);
	void ClearPointerOverride();

	struct Tree;

private:
	struct SceneState {
		Entity hovered{};
		Entity pressed{};
		Entity selected{};
		Entity sliderDrag{};
		Entity scrollTarget{};
		bool scrollDragging = false;
		bool pointerWasDown = false;
		ui::Vec2 pressPoint{};
		ui::Vec2 lastPoint{};
		bool hasLastPoint = false;
		std::vector<Entity> pendingClicks;
		ui::NavDirection pendingNavigate = ui::NavDirection::None;
		ui::NavigationRepeat repeat;
		Entity ringFrom{};        // 選択の枠が滑って来る元
		float ringTime = 1.0f;    // 0..1。1 = 着いた
	};

	struct Pointer {
		ui::Vec2 position{};
		bool down = false;
		float wheel = 0.0f;
		bool valid = false;
	};

	void UpdateFrame(float deltaTime);
	void UpdateScene(SceneContext* context, float deltaTime, const Pointer& pointer);
	// 触った時の動きを進める。
	void Animate(SceneContext* context, SceneState& state, Tree& tree, float deltaTime);
	void DrawAll();
	void DrawScene(SceneContext* context);
	void EnsureActionMap() const;
	Pointer ReadPointer() const;
	ui::Vec2 ScreenSize() const;

	void Emit(SceneContext* context, ScriptUIEventKind kind, const Tree& tree, int node, float value = 0.0f,
		ui::Vec2 pointer = {});
	void ChangeSelection(SceneContext* context, SceneState& state, const Tree& tree, int node);
	void Click(SceneContext* context, const Tree& tree, int node);
	bool StepSlider(SceneContext* context, const Tree& tree, int node, ui::NavDirection direction);
	void RevealInScroll(Tree& tree, int node);

	SceneState* State(const SceneContext* context);
	const SceneState* State(const SceneContext* context) const;

	SceneManagerContext* m_context = nullptr;
	std::unordered_map<uint32_t, SceneState> m_states;
	std::vector<EventRecord> m_events;
	uint64_t m_frame = 0;
	bool m_pointerOverride = false;
	Pointer m_overridePointer;
};
