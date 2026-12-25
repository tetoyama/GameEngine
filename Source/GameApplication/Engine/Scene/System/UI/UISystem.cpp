// =======================================================================
//
// UISystem.cpp
//
// =======================================================================
#include "UISystem.h"

#include "scene.h"
#include "sceneManager.h"
#include "Registry/systemRegistry.h"
#include "Registry/componentRegistry.h"
#include "Registry/entityRegistry.h"
#include "Component/UIComponents.h"
#include "Component/transformComponent.h"
#include "Component/entityNameComponent.h"
#include "Resources/Data/TextureData.h"
#include "Resources/resourceService.h"
#include "Graphics/mainRenderer.h"
#include "Graphics/graphicsContext.h"
#include "Platform/InputSystem/InputSystem.h"
#include "Platform/InputSystem/InputActionsYaml.h"
#include "Project/ProjectPaths.h"
#include "GameRuntime/GameRuntimeService.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

// =======================================================================
// Tree: UIRectComponent を持つ Entity の階層と、解決済みの Rect (物理ピクセル)
// =======================================================================

struct UISystem::Tree {
	struct Node {
		Entity entity{};
		int parent = -1;
		std::vector<int> children;
		UIRectComponent* rect = nullptr;
		UIImageComponent* image = nullptr;
		UITextComponent* text = nullptr;
		UIButtonComponent* button = nullptr;
		UIToggleComponent* toggle = nullptr;
		UISliderComponent* slider = nullptr;
		UIScrollViewComponent* scroll = nullptr;
		UILayoutGroupComponent* layout = nullptr;
		UICanvasScalerComponent* scaler = nullptr;
		std::string name;

		ui::Rect resolved;
		float scale = 1.0f;
		bool visible = false;
		bool hasClip = false;
		ui::Rect clip;
		int order = -1;

		int sliderOwner = -1;   // この Node を Fill (role 1) / Handle (role 2) に使う Slider
		int sliderRole = 0;
		int toggleOwner = -1;   // この Node を Checkmark に使う Toggle
		int scrollOwner = -1;   // この Node を Content に使う ScrollView

		UISelectableSettings* Selectable() const {
			if(button) return &button->selectable;
			if(toggle) return &toggle->selectable;
			if(slider) return &slider->selectable;
			return nullptr;
		}
		bool Interactable() const {
			const UISelectableSettings* selectable = Selectable();
			return selectable && selectable->interactable && visible;
		}
		const char* Kind() const {
			if(button) return "Button";
			if(toggle) return "Toggle";
			if(slider) return "Slider";
			if(scroll) return "ScrollView";
			if(image) return "Image";
			if(text) return "Text";
			return "Rect";
		}
	};

	SceneContext* context = nullptr;
	ui::Vec2 screen{};
	std::vector<Node> nodes;
	std::vector<int> roots;
	std::vector<int> drawOrder;
	std::unordered_map<uint32_t, int> byIndex;

	int Find(Entity entity) const {
		if(!entity) return -1;
		const auto found = byIndex.find(entity.GetIndex());
		if(found == byIndex.end()) return -1;
		return nodes[static_cast<size_t>(found->second)].entity == entity ? found->second : -1;
	}

	// origin の子孫から先に探し、無ければ全体から (描画順で最初のもの)。
	int FindByName(std::string_view name, int origin = -1) const {
		if(name.empty()) return -1;
		if(origin >= 0) {
			std::vector<int> stack(nodes[static_cast<size_t>(origin)].children.rbegin(), nodes[static_cast<size_t>(origin)].children.rend());
			while(!stack.empty()) {
				const int index = stack.back();
				stack.pop_back();
				const Node& node = nodes[static_cast<size_t>(index)];
				if(node.name == name) return index;
				stack.insert(stack.end(), node.children.rbegin(), node.children.rend());
			}
		}
		for(int index : drawOrder) if(nodes[static_cast<size_t>(index)].name == name) return index;
		for(int index = 0; index < static_cast<int>(nodes.size()); ++index) if(nodes[static_cast<size_t>(index)].name == name) return index;
		return -1;
	}

	int SelectableHandler(int index) const {
		while(index >= 0) {
			if(nodes[static_cast<size_t>(index)].Selectable()) return index;
			index = nodes[static_cast<size_t>(index)].parent;
		}
		return -1;
	}

	int ScrollHandler(int index) const {
		while(index >= 0) {
			if(nodes[static_cast<size_t>(index)].scroll) return index;
			index = nodes[static_cast<size_t>(index)].parent;
		}
		return -1;
	}

	bool IsDescendant(int index, int ancestor) const {
		while(index >= 0) {
			if(index == ancestor) return true;
			index = nodes[static_cast<size_t>(index)].parent;
		}
		return false;
	}
};

namespace {

using Tree = UISystem::Tree;
using Node = UISystem::Tree::Node;

std::vector<ui::Vec2> LayoutChildSizes(const Tree& tree, const Node& node, float scale, std::vector<int>* laidOut){
	std::vector<ui::Vec2> sizes;
	for(int child : node.children){
		const Node& c = tree.nodes[static_cast<size_t>(child)];
		if(!c.rect || c.rect->ignoreLayout || !c.rect->visible) continue;
		sizes.push_back({ c.rect->rect.sizeDelta.x * scale, c.rect->rect.sizeDelta.y * scale });
		if(laidOut) laidOut->push_back(child);
	}
	return sizes;
}

void Resolve(Tree& tree, int index, const ui::Rect& parentRect, float parentScale, bool parentVisible,
	bool hasClip, const ui::Rect& clip, const ui::Rect* forced){
	Node& node = tree.nodes[static_cast<size_t>(index)];
	node.scale = node.scaler ? ui::CanvasScaleFactor(node.scaler->scaler, parentRect.w, parentRect.h) : parentScale;
	const float scale = node.scale;
	const ui::RectSpec& spec = node.rect->rect;

	ui::Rect rect = forced ? *forced : (node.scaler ? parentRect : ui::ResolveRect(parentRect, spec, scale));

	std::vector<int> laidOut;
	std::vector<ui::Vec2> childSizes;
	if(node.layout) childSizes = LayoutChildSizes(tree, node, scale, &laidOut);
	if(node.layout && node.layout->fitToContent){
		const ui::Vec2 preferred = ui::PreferredLayoutSize(node.layout->layout, childSizes, scale, rect.w);
		rect = node.layout->layout.kind == ui::LayoutKind::Horizontal
			? ui::ResizeAroundPivot(rect, spec.pivot, preferred.x, rect.h)
			: ui::ResizeAroundPivot(rect, spec.pivot, rect.w, preferred.y);
	}

	if(node.sliderOwner >= 0){
		const Node& owner = tree.nodes[static_cast<size_t>(node.sliderOwner)];
		if(owner.order >= 0 && owner.slider){
			const UISliderComponent& slider = *owner.slider;
			const float t = ui::SliderNormalized(slider.value + slider.glide, slider.minValue, slider.maxValue);
			if(node.sliderRole == 1){
				rect = ui::SliderFillRect(parentRect, slider.direction, t);
			} else {
				const ui::Vec2 center = ui::SliderHandleCenter(parentRect, slider.direction, t);
				if(ui::SliderIsHorizontal(slider.direction)) rect.x = center.x - rect.w * 0.5f;
				else rect.y = center.y - rect.h * 0.5f;
			}
		}
	}

	if(node.scrollOwner >= 0){
		Node& owner = tree.nodes[static_cast<size_t>(node.scrollOwner)];
		if(owner.order >= 0 && owner.scroll && scale > 0.0f){
			UIScrollViewComponent& scroll = *owner.scroll;
			ui::Vec2 offset = ui::ClampScrollOffset(scroll.scrollOffset, { rect.w / scale, rect.h / scale },
				{ owner.resolved.w / scale, owner.resolved.h / scale });
			if(!scroll.horizontal) offset.x = 0.0f;
			if(!scroll.vertical) offset.y = 0.0f;
			scroll.scrollOffset = offset;
			rect = rect.Translated(-offset.x * scale, -offset.y * scale);
		}
	}

	node.resolved = rect;
	bool visible = parentVisible && node.rect->visible;
	if(node.toggleOwner >= 0){
		const Node& owner = tree.nodes[static_cast<size_t>(node.toggleOwner)];
		if(owner.toggle) visible = visible && owner.toggle->isOn;
	}
	node.visible = visible;
	node.hasClip = hasClip;
	node.clip = clip;
	node.order = static_cast<int>(tree.drawOrder.size());
	tree.drawOrder.push_back(index);

	bool childHasClip = hasClip;
	ui::Rect childClip = clip;
	if(node.scroll && node.scroll->clip){
		childClip = hasClip ? ui::Intersect(clip, rect) : rect;
		childHasClip = true;
	}

	std::vector<ui::Rect> laidRects;
	if(node.layout) laidRects = ui::ComputeLayout(rect, node.layout->layout, childSizes, scale);

	// children は Resolve 中に増えないので、コピーせずに添字で回す。
	for(size_t i = 0; i < tree.nodes[static_cast<size_t>(index)].children.size(); ++i){
		const int child = tree.nodes[static_cast<size_t>(index)].children[i];
		const ui::Rect* childForced = nullptr;
		for(size_t k = 0; k < laidOut.size(); ++k){
			if(laidOut[k] == child){ childForced = &laidRects[k]; break; }
		}
		Resolve(tree, child, rect, scale, visible, childHasClip, childClip, childForced);
	}
}

// 描く時だけ、index と子孫を index の中心のまわりで拡大する。
void Grow(Tree& tree, int index, float scale){
	const ui::Rect rect = tree.nodes[static_cast<size_t>(index)].resolved;
	const ui::Vec2 center{ rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f };
	std::vector<int> stack{ index };
	while(!stack.empty()){
		Node& node = tree.nodes[static_cast<size_t>(stack.back())];
		stack.pop_back();
		node.resolved = ui::ScaleAround(node.resolved, center, scale);
		node.scale *= scale;
		stack.insert(stack.end(), node.children.begin(), node.children.end());
	}
}

Tree BuildTree(SceneContext* context, ui::Vec2 screen){
	Tree tree;
	tree.context = context;
	tree.screen = screen;
	if(!context || !context->component) return tree;
	ComponentRegistry* components = context->component;

	std::vector<Entity> entities = components->FindEntitiesWithComponent<UIRectComponent>();
	if(entities.empty()) return tree;
	std::sort(entities.begin(), entities.end(),
		[](const Entity& a, const Entity& b){ return a.GetIndex() < b.GetIndex(); });

	tree.nodes.reserve(entities.size());
	for(const Entity entity : entities){
		Node node;
		node.entity = entity;
		node.rect = components->GetComponent<UIRectComponent>(entity);
		if(!node.rect) continue;
		node.image = components->GetComponent<UIImageComponent>(entity);
		node.text = components->GetComponent<UITextComponent>(entity);
		node.button = components->GetComponent<UIButtonComponent>(entity);
		node.toggle = components->GetComponent<UIToggleComponent>(entity);
		node.slider = components->GetComponent<UISliderComponent>(entity);
		node.scroll = components->GetComponent<UIScrollViewComponent>(entity);
		node.layout = components->GetComponent<UILayoutGroupComponent>(entity);
		node.scaler = components->GetComponent<UICanvasScalerComponent>(entity);
		if(const NameComponent* name = components->GetComponent<NameComponent>(entity)) node.name = name->name;
		tree.byIndex[entity.GetIndex()] = static_cast<int>(tree.nodes.size());
		tree.nodes.push_back(std::move(node));
	}

	for(int index = 0; index < static_cast<int>(tree.nodes.size()); ++index){
		Node& node = tree.nodes[static_cast<size_t>(index)];
		int parent = -1;
		if(const TransformComponent* transform = components->GetComponent<TransformComponent>(node.entity)){
			if(transform->parent){
				const auto found = tree.byIndex.find(transform->parent.GetIndex());
				if(found != tree.byIndex.end() && found->second != index) parent = found->second;
			}
		}
		// 循環 (壊れたデータ) は根として扱う。
		for(int walk = parent, guard = 0; walk >= 0 && guard <= static_cast<int>(tree.nodes.size()); ++guard){
			if(walk == index){ parent = -1; break; }
			const TransformComponent* t = components->GetComponent<TransformComponent>(tree.nodes[static_cast<size_t>(walk)].entity);
			const auto found = t && t->parent ? tree.byIndex.find(t->parent.GetIndex()) : tree.byIndex.end();
			walk = found != tree.byIndex.end() ? found->second : -1;
		}
		node.parent = parent;
		if(parent >= 0) tree.nodes[static_cast<size_t>(parent)].children.push_back(index);
		else tree.roots.push_back(index);
	}

	// 名前で参照される Node の役割。
	for(int index = 0; index < static_cast<int>(tree.nodes.size()); ++index){
		const Node& node = tree.nodes[static_cast<size_t>(index)];
		if(node.slider){
			if(const int fill = tree.FindByName(node.slider->fill, index); fill >= 0 && fill != index){
				tree.nodes[static_cast<size_t>(fill)].sliderOwner = index;
				tree.nodes[static_cast<size_t>(fill)].sliderRole = 1;
			}
			if(const int handle = tree.FindByName(node.slider->handle, index); handle >= 0 && handle != index){
				tree.nodes[static_cast<size_t>(handle)].sliderOwner = index;
				tree.nodes[static_cast<size_t>(handle)].sliderRole = 2;
			}
		}
		if(node.toggle){
			if(const int mark = tree.FindByName(node.toggle->checkmark, index); mark >= 0 && mark != index){
				tree.nodes[static_cast<size_t>(mark)].toggleOwner = index;
			}
		}
		if(node.scroll){
			if(const int content = tree.FindByName(node.scroll->content, index); content >= 0 && content != index){
				tree.nodes[static_cast<size_t>(content)].scrollOwner = index;
			}
		}
	}

	const ui::Rect screenRect{ 0.0f, 0.0f, screen.x, screen.y };
	for(size_t i = 0; i < tree.roots.size(); ++i){
		Resolve(tree, tree.roots[i], screenRect, 1.0f, true, false, ui::Rect{}, nullptr);
	}
	return tree;
}

// 名前で 1 つの Widget を引く。BuildTree は全 Widget のレイアウトまで計算するので、Script が毎フレーム何度も呼ぶ
// SetVisible / SetText などには重い。同じ名前が 2 つ以上あるときだけ BuildTree の順 (描画順) で選ぶ。
Entity FindWidget(SceneContext* context, std::string_view name, ui::Vec2 screen){
	if(!context || !context->component || name.empty()) return {};
	Entity found{};
	for(const Entity entity : context->component->FindEntitiesWithComponent<UIRectComponent>()){
		const NameComponent* candidate = context->component->GetComponent<NameComponent>(entity);
		if(!candidate || candidate->name != name) continue;
		if(found){
			const Tree tree = BuildTree(context, screen);
			const int index = tree.FindByName(name);
			return index < 0 ? Entity{} : tree.nodes[static_cast<size_t>(index)].entity;
		}
		found = entity;
	}
	return found;
}

UISelectableSettings* SelectableOf(ComponentRegistry& components, Entity entity){
	if(auto* button = components.GetComponent<UIButtonComponent>(entity)) return &button->selectable;
	if(auto* toggle = components.GetComponent<UIToggleComponent>(entity)) return &toggle->selectable;
	if(auto* slider = components.GetComponent<UISliderComponent>(entity)) return &slider->selectable;
	return nullptr;
}

std::vector<ui::HitCandidate> HitCandidates(const Tree& tree, std::vector<int>& nodeOfCandidate){
	std::vector<ui::HitCandidate> candidates;
	nodeOfCandidate.clear();
	for(int index : tree.drawOrder){
		const Node& node = tree.nodes[static_cast<size_t>(index)];
		if(!node.visible || !node.rect->raycastTarget) continue;
		if(!node.image && !node.Selectable() && !node.scroll) continue;
		candidates.push_back(ui::HitCandidate{ node.resolved, node.clip, node.hasClip, true });
		nodeOfCandidate.push_back(index);
	}
	return candidates;
}

ScriptUIEvent MakeEvent(ScriptUIEventKind kind, const Node* node, float value, ui::Vec2 pointer){
	ScriptUIEvent event{};
	event.kind = kind;
	event.value = value;
	event.pointerX = pointer.x;
	event.pointerY = pointer.y;
	if(node){
		event.entity = node->entity;
		const size_t length = (std::min)(node->name.size(), kScriptUIWidgetNameSize - 1);
		std::memcpy(event.widget, node->name.data(), length);
		event.widget[length] = '\0';
	}
	return event;
}

std::wstring Widen(std::string_view text){
	if(text.empty()) return {};
	const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	if(length <= 0) return std::wstring(text.begin(), text.end());
	std::wstring result(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
	return result;
}

D2D1::ColorF ToD2D(const ui::Color& color){
	return D2D1::ColorF(color.r, color.g, color.b, color.a);
}

UISystem* SystemOf(SceneContext* context){
	return context && context->system ? context->system->GetSystem<UISystem>() : nullptr;
}

} // namespace

// =======================================================================
// Default action map
// =======================================================================

const char* UISystem::DefaultActionMapYaml(){
	return
		"FormatVersion: 1\n"
		"Name: UI\n"
		"Maps:\n"
		"  - Name: UI\n"
		"    Actions:\n"
		"      - Name: Navigate\n"
		"        Type: Vector2\n"
		"        Bindings:\n"
		"          - Composite: 2DVector\n"
		"            Up: [<Keyboard>/upArrow, <Keyboard>/w]\n"
		"            Down: [<Keyboard>/downArrow, <Keyboard>/s]\n"
		"            Left: [<Keyboard>/leftArrow, <Keyboard>/a]\n"
		"            Right: [<Keyboard>/rightArrow, <Keyboard>/d]\n"
		"          - Path: <Gamepad>/dpad\n"
		"          - Path: <Gamepad>/leftStick\n"
		"      - Name: Submit\n"
		"        Type: Button\n"
		"        Bindings:\n"
		"          - Path: <Keyboard>/enter\n"
		"          - Path: <Gamepad>/buttonSouth\n"
		"      - Name: Cancel\n"
		"        Type: Button\n"
		"        Bindings:\n"
		"          - Path: <Keyboard>/escape\n"
		"          - Path: <Gamepad>/buttonEast\n"
		"      - Name: Pause\n"
		"        Type: Button\n"
		"        Bindings:\n"
		"          - Path: <Keyboard>/escape\n"
		"          - Path: <Gamepad>/start\n";
}

// =======================================================================
// Lifecycle / tasks
// =======================================================================

void UISystem::Initialize(){
	EnsureActionMap();
}

void UISystem::Finalize(){
	m_states.clear();
	m_events.clear();
}

void UISystem::Start(){
	m_states.clear();
	m_events.clear();
	EnsureActionMap();
}

void UISystem::Stop(){
	m_states.clear();
	m_events.clear();
	m_pointerOverride = false;
}

void UISystem::RegisterTasks(SystemScheduleBuilder& builder){
	// Script (Default) より前に入力を処理し、この Frame のイベントを Script の Update から読めるようにする。
	builder.AddTask(
		"UISystem.Frame.Input",
		SystemTaskDomain::Frame,
		SystemPhase::Early,
		0,
		[this](const SystemTaskContext& context){
			// 時間を止めていてもメニューは動かす。
			UpdateFrame(m_context ? m_context->unscaledDeltaTime : context.deltaTime);
		}
	);
	// Custom Script の OnDraw (Default, priority 0) の後、RenderSystem の Submit (Late) の前。
	builder.AddTask(
		"UISystem.Render.Draw",
		SystemTaskDomain::Render,
		SystemPhase::Default,
		100,
		[this](const SystemTaskContext&){ DrawAll(); }
	);
}

void UISystem::EnsureActionMap() const{
	if(!m_context || !m_context->input) return;
	input::InputActionSystem& actions = m_context->input->Actions();
	if(actions.HasMap("UI")) return;
	input::InputActionAsset asset;
	if(input::ParseInputActionsYaml(DefaultActionMapYaml(), asset)) actions.AddAsset(asset, false);
}

ui::Vec2 UISystem::ScreenSize() const{
	ui::Vec2 size{ 1280.0f, 720.0f };
	if(m_context){
		if(std::isfinite(m_context->PlayerScreenSize.x) && m_context->PlayerScreenSize.x > 1.0f) size.x = m_context->PlayerScreenSize.x;
		if(std::isfinite(m_context->PlayerScreenSize.y) && m_context->PlayerScreenSize.y > 1.0f) size.y = m_context->PlayerScreenSize.y;
	}
	return size;
}

UISystem::Pointer UISystem::ReadPointer() const{
	if(m_pointerOverride) return m_overridePointer;
	Pointer pointer;
	// 非対話起動 (検証) では実マウスを読まない (非表示ウィンドウ上のカーソル位置で結果が変わらないように)。
	if(!m_context || !m_context->input || !(project::IsInteractiveLaunch() || project::LaunchOptions().windowMouse)) return pointer;
	const input::DeviceSnapshot& snapshot = m_context->input->Actions().Snapshot();
	const ui::Vec2 screen = ScreenSize();
	float scaleX = 1.0f;
	float scaleY = 1.0f;
	const std::optional<RECT> view = m_context->input->PlayerView();
	if(!view) return pointer;
	if(view->right > view->left && view->bottom > view->top){          // 画面の大きさと描いた大きさが違う時
		scaleX = screen.x / static_cast<float>(view->right - view->left);
		scaleY = screen.y / static_cast<float>(view->bottom - view->top);
	}
	pointer.position = { snapshot.mouseX * scaleX, snapshot.mouseY * scaleY };
	pointer.down = snapshot.mouseButtons[static_cast<size_t>(platform::MouseButton::Left)] && !m_context->input->Actions().IsPlayerRebinding();
	pointer.wheel = snapshot.scrollDelta;
	pointer.valid = true;
	return pointer;
}

void UISystem::SetPointerOverride(float x, float y, bool down){
	m_pointerOverride = true;
	m_overridePointer.position = { x, y };
	m_overridePointer.down = down;
	m_overridePointer.wheel = 0.0f;
	m_overridePointer.valid = true;
}

void UISystem::ClearPointerOverride(){
	m_pointerOverride = false;
	m_overridePointer = Pointer{};
}

UISystem::SceneState* UISystem::State(const SceneContext* context){
	if(!context) return nullptr;
	return &m_states[context->contextID];
}

const UISystem::SceneState* UISystem::State(const SceneContext* context) const{
	if(!context) return nullptr;
	const auto found = m_states.find(context->contextID);
	return found == m_states.end() ? nullptr : &found->second;
}

// =======================================================================
// Frame: input → events
// =======================================================================

void UISystem::UpdateFrame(float deltaTime){
	++m_frame;
	m_events.clear();
	if(!m_context || !m_context->sceneManager) return;
	EnsureActionMap();
	const Pointer pointer = ReadPointer();
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		(void)name;
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component) continue;
		UpdateScene(context, deltaTime, pointer);
	}
}

void UISystem::Emit(SceneContext* context, ScriptUIEventKind kind, const Tree& tree, int node, float value, ui::Vec2 pointer){
	EventRecord record;
	record.contextID = context ? context->contextID : 0;
	record.event = MakeEvent(kind, node >= 0 ? &tree.nodes[static_cast<size_t>(node)] : nullptr, value, pointer);
	m_events.push_back(record);
}

void UISystem::ChangeSelection(SceneContext* context, SceneState& state, const Tree& tree, int node){
	const int current = tree.Find(state.selected);
	if(current == node && (node >= 0 || !state.selected)) return;
	if(current >= 0) Emit(context, ScriptUIEventKind::Deselect, tree, current);
	// 見えている Widget どうしなら、枠を前の場所から滑らせる。
	const bool slide = node >= 0 && current >= 0 && tree.nodes[static_cast<size_t>(current)].visible;
	state.ringFrom = slide ? state.selected : Entity{};
	state.ringTime = slide ? 0.0f : 1.0f;
	state.selected = node >= 0 ? tree.nodes[static_cast<size_t>(node)].entity : Entity{};
	if(node >= 0) Emit(context, ScriptUIEventKind::Select, tree, node);
}

void UISystem::Click(SceneContext* context, const Tree& tree, int node){
	const Node& target = tree.nodes[static_cast<size_t>(node)];
	// キーやパッドで決めた時も、押し込んで戻る。マウスでは、離した時の弾みが強くなる。
	if(UISelectableSettings* selectable = target.Selectable()){
		if(selectable->feel.press < 0.5f) selectable->feel.scale.speed -= 60.0f * (1.0f - selectable->pressScale);
		selectable->feel.press = 1.0f;
	}
	if(target.toggle){
		target.toggle->isOn = !target.toggle->isOn;
		Emit(context, ScriptUIEventKind::ValueChanged, tree, node, target.toggle->isOn ? 1.0f : 0.0f);
		Emit(context, ScriptUIEventKind::Click, tree, node, target.toggle->isOn ? 1.0f : 0.0f);
	} else if(target.button){
		Emit(context, ScriptUIEventKind::Click, tree, node);
	}
}

bool UISystem::StepSlider(SceneContext* context, const Tree& tree, int node, ui::NavDirection direction){
	UISliderComponent* slider = tree.nodes[static_cast<size_t>(node)].slider;
	if(!slider) return false;
	const bool horizontal = ui::SliderIsHorizontal(slider->direction);
	const bool alongAxis = horizontal
		? (direction == ui::NavDirection::Left || direction == ui::NavDirection::Right)
		: (direction == ui::NavDirection::Up || direction == ui::NavDirection::Down);
	if(!alongAxis) return false;
	float sign = 1.0f;
	switch(slider->direction){
	case ui::SliderDirection::LeftToRight: sign = direction == ui::NavDirection::Right ? 1.0f : -1.0f; break;
	case ui::SliderDirection::RightToLeft: sign = direction == ui::NavDirection::Left ? 1.0f : -1.0f; break;
	case ui::SliderDirection::BottomToTop: sign = direction == ui::NavDirection::Up ? 1.0f : -1.0f; break;
	case ui::SliderDirection::TopToBottom: sign = direction == ui::NavDirection::Down ? 1.0f : -1.0f; break;
	}
	float step = slider->keyStep > 0.0f ? slider->keyStep : (slider->maxValue - slider->minValue) * 0.1f;
	if(slider->wholeNumbers) step = (std::max)(1.0f, std::round(std::fabs(step)));
	const float next = ui::SliderClampValue(slider->value + sign * std::fabs(step), slider->minValue, slider->maxValue, slider->wholeNumbers);
	if(next != slider->value){
		slider->glide += slider->value - next;
		slider->value = next;
		Emit(context, ScriptUIEventKind::ValueChanged, tree, node, next);
	}
	return true;
}

void UISystem::RevealInScroll(Tree& tree, int node){
	const Node& target = tree.nodes[static_cast<size_t>(node)];
	for(int walk = target.parent; walk >= 0; walk = tree.nodes[static_cast<size_t>(walk)].parent){
		Node& view = tree.nodes[static_cast<size_t>(walk)];
		if(!view.scroll || view.scale <= 0.0f) continue;
		const ui::Vec2 delta = ui::ScrollDeltaToReveal(view.resolved, target.resolved);
		view.scroll->scrollOffset.x += delta.x / view.scale;
		view.scroll->scrollOffset.y += delta.y / view.scale;
		break;
	}
}

void UISystem::UpdateScene(SceneContext* context, float deltaTime, const Pointer& pointer){
	SceneState& state = *State(context);
	Tree tree = BuildTree(context, ScreenSize());
	if(tree.nodes.empty()){
		state = SceneState{};
		return;
	}

	// ---- 選択の検証と既定の選択
	int selected = tree.Find(state.selected);
	if(state.selected && (selected < 0 || !tree.nodes[static_cast<size_t>(selected)].Interactable())){
		if(selected >= 0) Emit(context, ScriptUIEventKind::Deselect, tree, selected);
		state.selected = {};
		selected = -1;
	}
	if(selected < 0){
		for(int index : tree.drawOrder){
			const Node& node = tree.nodes[static_cast<size_t>(index)];
			const UISelectableSettings* selectable = node.Selectable();
			if(selectable && selectable->defaultSelected && node.Interactable()){
				ChangeSelection(context, state, tree, index);
				selected = index;
				break;
			}
		}
	}

	// ---- API から積まれた Click
	for(const Entity entity : state.pendingClicks){
		const int index = tree.Find(entity);
		if(index >= 0 && tree.nodes[static_cast<size_t>(index)].Interactable()) Click(context, tree, index);
	}
	state.pendingClicks.clear();

	// ---- Pointer
	if(pointer.valid){
		const ui::Vec2 point = pointer.position;
		std::vector<int> nodeOfCandidate;
		const std::vector<ui::HitCandidate> candidates = HitCandidates(tree, nodeOfCandidate);
		const int hitCandidate = ui::HitTest(candidates, point.x, point.y);
		const int hit = hitCandidate >= 0 ? nodeOfCandidate[static_cast<size_t>(hitCandidate)] : -1;
		int handler = hit >= 0 ? tree.SelectableHandler(hit) : -1;
		if(handler >= 0 && !tree.nodes[static_cast<size_t>(handler)].Interactable()) handler = -1;

		const int hovered = tree.Find(state.hovered);
		if(handler != hovered){
			if(hovered >= 0) Emit(context, ScriptUIEventKind::PointerExit, tree, hovered, 0.0f, point);
			if(handler >= 0) Emit(context, ScriptUIEventKind::PointerEnter, tree, handler, 0.0f, point);
			state.hovered = handler >= 0 ? tree.nodes[static_cast<size_t>(handler)].entity : Entity{};
		}

		auto applySliderPoint = [&](int index){
			UISliderComponent* slider = tree.nodes[static_cast<size_t>(index)].slider;
			if(!slider) return;
			const float value = ui::SliderValueFromPoint(tree.nodes[static_cast<size_t>(index)].resolved, slider->direction,
				point.x, point.y, slider->minValue, slider->maxValue, slider->wholeNumbers);
			slider->glide = 0.0f;
			if(value != slider->value){
				slider->value = value;
				Emit(context, ScriptUIEventKind::ValueChanged, tree, index, value, point);
			}
		};

		if(pointer.down && !state.pointerWasDown){
			state.pressPoint = point;
			state.scrollDragging = false;
			const int scroll = hit >= 0 ? tree.ScrollHandler(hit) : -1;
			state.scrollTarget = scroll >= 0 ? tree.nodes[static_cast<size_t>(scroll)].entity : Entity{};
			if(handler >= 0){
				state.pressed = tree.nodes[static_cast<size_t>(handler)].entity;
				Emit(context, ScriptUIEventKind::PointerDown, tree, handler, 0.0f, point);
				ChangeSelection(context, state, tree, handler);
				if(tree.nodes[static_cast<size_t>(handler)].slider){
					state.sliderDrag = state.pressed;
					state.scrollTarget = {};
					applySliderPoint(handler);
				}
			}
		} else if(pointer.down && state.pointerWasDown){
			if(const int slider = tree.Find(state.sliderDrag); slider >= 0){
				applySliderPoint(slider);
			} else if(const int scroll = tree.Find(state.scrollTarget); scroll >= 0){
				const float dx = point.x - state.pressPoint.x;
				const float dy = point.y - state.pressPoint.y;
				if(!state.scrollDragging && dx * dx + dy * dy > 36.0f){
					state.scrollDragging = true;
					// Drag になったら Click にしない。
					if(const int pressed = tree.Find(state.pressed); pressed >= 0){
						Emit(context, ScriptUIEventKind::PointerUp, tree, pressed, 0.0f, point);
					}
					state.pressed = {};
				}
				if(state.scrollDragging && state.hasLastPoint){
					Node& view = tree.nodes[static_cast<size_t>(scroll)];
					const float scale = view.scale > 0.0f ? view.scale : 1.0f;
					if(view.scroll->horizontal) view.scroll->scrollOffset.x -= (point.x - state.lastPoint.x) / scale;
					if(view.scroll->vertical) view.scroll->scrollOffset.y -= (point.y - state.lastPoint.y) / scale;
					Emit(context, ScriptUIEventKind::Scroll, tree, scroll, view.scroll->scrollOffset.y, point);
				}
			}
		} else if(!pointer.down && state.pointerWasDown){
			if(const int pressed = tree.Find(state.pressed); pressed >= 0){
				Emit(context, ScriptUIEventKind::PointerUp, tree, pressed, 0.0f, point);
				if(pressed == handler && !state.scrollDragging) Click(context, tree, pressed);
			}
			state.pressed = {};
			state.sliderDrag = {};
			state.scrollTarget = {};
			state.scrollDragging = false;
		}

		if(pointer.wheel != 0.0f && hit >= 0){
			if(const int scroll = tree.ScrollHandler(hit); scroll >= 0){
				UIScrollViewComponent& view = *tree.nodes[static_cast<size_t>(scroll)].scroll;
				if(view.vertical) view.scrollOffset.y -= pointer.wheel * view.scrollSensitivity;
				else if(view.horizontal) view.scrollOffset.x -= pointer.wheel * view.scrollSensitivity;
				Emit(context, ScriptUIEventKind::Scroll, tree, scroll, view.scrollOffset.y, point);
			}
		}
		state.pointerWasDown = pointer.down;
		state.lastPoint = point;
		state.hasLastPoint = true;
	} else {
		state.pointerWasDown = false;
		state.hasLastPoint = false;
		if(const int hovered = tree.Find(state.hovered); hovered >= 0){
			Emit(context, ScriptUIEventKind::PointerExit, tree, hovered);
		}
		state.hovered = {};
		state.pressed = {};
		state.sliderDrag = {};
		state.scrollTarget = {};
	}

	// ---- Navigation (Input Action)
	const input::InputActionSystem* actions = m_context && m_context->input ? &m_context->input->Actions() : nullptr;
	ui::NavDirection held = ui::NavDirection::None;
	if(actions && actions->HasAction(kNavigateAction)){
		const input::Value2 value = actions->ReadVector2(kNavigateAction);
		held = ui::DirectionFromVector(value.x, value.y);
	}
	ui::NavDirection step = state.repeat.Step(held, deltaTime);
	if(state.pendingNavigate != ui::NavDirection::None){
		step = state.pendingNavigate;
		state.pendingNavigate = ui::NavDirection::None;
	}
	selected = tree.Find(state.selected);
	if(step != ui::NavDirection::None){
		std::vector<int> navigable;
		std::vector<ui::Rect> rects;
		int current = -1;
		for(int index : tree.drawOrder){
			const Node& node = tree.nodes[static_cast<size_t>(index)];
			const UISelectableSettings* selectable = node.Selectable();
			if(!selectable || !node.Interactable()) continue;
			if(selectable->navigation == UISelectableSettings::Navigation::None && index != selected) continue;
			if(index == selected) current = static_cast<int>(navigable.size());
			navigable.push_back(index);
			rects.push_back(node.resolved);
		}
		if(selected < 0){
			if(!navigable.empty()){
				ChangeSelection(context, state, tree, navigable.front());
				RevealInScroll(tree, navigable.front());
			}
		} else if(!StepSlider(context, tree, selected, step)){
			const UISelectableSettings& from = *tree.nodes[static_cast<size_t>(selected)].Selectable();
			int target = -1;
			using Navigation = UISelectableSettings::Navigation;
			const bool horizontalStep = step == ui::NavDirection::Left || step == ui::NavDirection::Right;
			if(from.navigation == Navigation::Explicit){
				const std::string& name = step == ui::NavDirection::Up ? from.navUp : step == ui::NavDirection::Down ? from.navDown
					: step == ui::NavDirection::Left ? from.navLeft : from.navRight;
				const int found = tree.FindByName(name);
				if(found >= 0 && tree.nodes[static_cast<size_t>(found)].Interactable()) target = found;
			} else if(from.navigation == Navigation::Automatic ||
				(from.navigation == Navigation::Horizontal && horizontalStep) ||
				(from.navigation == Navigation::Vertical && !horizontalStep)){
				const int found = ui::FindNavigationTarget(rects, current, step);
				if(found >= 0) target = navigable[static_cast<size_t>(found)];
			}
			if(target >= 0){
				ChangeSelection(context, state, tree, target);
				RevealInScroll(tree, target);
			}
		}
	}

	selected = tree.Find(state.selected);
	if(actions && actions->HasAction(kSubmitAction) && actions->WasPressed(kSubmitAction) && selected >= 0){
		Emit(context, ScriptUIEventKind::Submit, tree, selected);
		const Node& node = tree.nodes[static_cast<size_t>(selected)];
		if(node.button || node.toggle) Click(context, tree, selected);
	}
	if(actions && actions->HasAction(kCancelAction) && actions->WasPressed(kCancelAction)){
		// 何も選ばれていなくても Cancel は出す (ポーズ画面を閉じる等)。
		bool anyVisible = false;
		for(int index : tree.drawOrder) if(tree.nodes[static_cast<size_t>(index)].visible){ anyVisible = true; break; }
		if(anyVisible) Emit(context, ScriptUIEventKind::Cancel, tree, selected);
	}
	Animate(context, state, tree, deltaTime);
}

void UISystem::Animate(SceneContext* context, SceneState& state, Tree& tree, float deltaTime){
	(void)context;
	const float dt = std::isfinite(deltaTime) ? (std::clamp)(deltaTime, 0.0f, 0.1f) : 0.0f;
	const int selected = tree.Find(state.selected);
	const int hovered = tree.Find(state.hovered);
	const int pressed = tree.Find(state.pressed);
	const int dragged = tree.Find(state.sliderDrag);
	for(int index : tree.drawOrder){
		Node& node = tree.nodes[static_cast<size_t>(index)];
		UISelectableSettings* selectable = node.Selectable();
		if(!selectable) continue;
		UISelectableSettings::Feel& feel = selectable->feel;
		if(!node.visible){           // 次に見えた時は、動きの途中からではなく落ち着いた姿で出す
			feel.started = false;
			continue;
		}
		const bool over = index == hovered && selectable->interactable;
		const bool held = index == dragged || (index == pressed && over);
		const ui::Color color = !selectable->interactable ? selectable->disabledColor
			: held ? selectable->pressedColor
			: over ? selectable->highlightedColor
			: index == selected ? selectable->selectedColor
			: selectable->normalColor;
		const float scale = held ? selectable->pressScale : over ? selectable->hoverScale : 1.0f;
		if(!feel.started){
			feel = {};
			feel.started = true;
			feel.color = color;
			feel.focus = index == selected ? 1.0f : 0.0f;
			if(node.toggle) node.toggle->check = { node.toggle->isOn ? 1.0f : 0.0f, 0.0f };
			if(node.slider) node.slider->glide = 0.0f;
		}
		feel.scale.Step(scale, dt);
		feel.color = ui::Approach(feel.color, color, held ? 40.0f : 18.0f, dt);
		feel.hover = ui::Approach(feel.hover, over || held ? 1.0f : 0.0f, 18.0f, dt);
		feel.press = ui::Approach(feel.press, held ? 1.0f : 0.0f, held ? 40.0f : 12.0f, dt);
		feel.focus = ui::Approach(feel.focus, index == selected ? 1.0f : 0.0f, 18.0f, dt);
		if(node.toggle) node.toggle->check.Step(node.toggle->isOn ? 1.0f : 0.0f, dt);
		if(node.slider) node.slider->glide *= std::exp(-20.0f * dt);
	}
	state.ringTime = (std::min)(1.0f, state.ringTime + dt / 0.16f);
}

// =======================================================================
// Render: Runtime 2D Overlay
// =======================================================================

void UISystem::DrawAll(){
	if(!m_context || !m_context->sceneManager || !m_context->renderer) return;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		(void)name;
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component) continue;
		DrawScene(context);
	}
}

void UISystem::DrawScene(SceneContext* context){
	Tree tree = BuildTree(context, ScreenSize());
	if(tree.drawOrder.empty()) return;
	MainRenderer* renderer = m_context->renderer;
	const SceneState* state = State(context);
	const int selected = state ? tree.Find(state->selected) : -1;

	// 状態色 (target の Image / Text に掛ける) と、触った時の大きさ。
	// 大きさは子孫ごと見た目だけに掛ける。Layout と当たり判定は元の大きさのまま (縁で震えないように)。
	std::vector<ui::Color> tint(tree.nodes.size(), ui::Color{});
	std::vector<float> grow(tree.nodes.size(), 1.0f);
	for(int index : tree.drawOrder){
		const Node& node = tree.nodes[static_cast<size_t>(index)];
		const UISelectableSettings* selectable = node.Selectable();
		if(!selectable) continue;
		const UISelectableSettings::Feel& feel = selectable->feel;
		const ui::Color color = feel.started ? feel.color : !selectable->interactable ? selectable->disabledColor
			: index == selected ? selectable->selectedColor : selectable->normalColor;
		if(feel.started && !node.slider) grow[static_cast<size_t>(index)] = (std::max)(0.0f, feel.scale.value);
		const int target = selectable->targetGraphic.empty() ? index : tree.FindByName(selectable->targetGraphic, index);
		if(target >= 0) tint[static_cast<size_t>(target)] = color;
	}
	for(int index : tree.drawOrder){      // 親が先に来るので、親の分を掛けながら 1 回で決まる
		const Node& node = tree.nodes[static_cast<size_t>(index)];
		float own = grow[static_cast<size_t>(index)];
		if(node.toggleOwner >= 0){
			const Node& owner = tree.nodes[static_cast<size_t>(node.toggleOwner)];
			if(owner.toggle && owner.toggle->selectable.feel.started) own *= (std::max)(0.0f, owner.toggle->check.value);
		}
		if(node.sliderOwner >= 0 && node.sliderRole == 2){
			const UISelectableSettings::Feel& feel = tree.nodes[static_cast<size_t>(node.sliderOwner)].slider->selectable.feel;
			// 小さいつまみは少しの変化では見えないので、大きめに動かす。
			if(feel.started) own *= (std::max)(0.0f, 1.0f + 3.0f * (feel.scale.value - 1.0f));
		}
		if(own != 1.0f) Grow(tree, index, (std::max)(0.01f, own));
	}

	const auto panelOf = [](const Node& node, const ui::Rect& rect){
		Panel2D panel;
		panel.x = rect.x;
		panel.y = rect.y;
		panel.width = rect.w;
		panel.height = rect.h;
		panel.clipped = node.hasClip;
		if(node.hasClip) panel.clip = D2D1::RectF(node.clip.x, node.clip.y, node.clip.Right(), node.clip.Bottom());
		return panel;
	};

	for(int index : tree.drawOrder){
		const Node& node = tree.nodes[static_cast<size_t>(index)];
		if(!node.visible) continue;
		const ui::Color& stateColor = tint[static_cast<size_t>(index)];
		if(node.image){
			const ui::Color color = ui::Multiply(node.image->color, stateColor);
			const ui::Rect rect = node.hasClip ? ui::Intersect(node.resolved, node.clip) : node.resolved;
			if(color.a > 0.0f && !rect.Empty()){
				UIImageComponent& image = *node.image;
				if(image.loadedPath != image.image){
					image.loadedPath = image.image;
					image.loaded = image.image.empty() ? nullptr : m_context->resource->Load<TextureData>(image.image);
				}
				Panel2D panel = panelOf(node, node.resolved);
				panel.color = ToD2D(color);
				panel.radius = image.radius * node.scale;
				panel.blur = image.blur * node.scale;
				if(image.loaded) panel.image = image.loaded->pTexture;
				panel.slice = image.slice;
				panel.sliceScale = node.scale;
				renderer->DrawPanel2D(std::move(panel));
			}
		}
		if(node.text && !node.text->text.empty()){
			const ui::Color color = ui::Multiply(node.text->color, stateColor);
			if(color.a <= 0.0f) continue;
			const std::string shown = game::ResolveText(node.text->text); // "@key" は多言語の表から
			const float size = node.text->fontSize * node.scale;
			const ui::Vec2 origin = ui::TextOrigin(node.resolved, shown, size, node.text->alignH, node.text->alignV);
			const ui::Rect box{ origin.x, origin.y, ui::EstimateTextWidth(shown, size), ui::EstimateLineHeight(size) };
			if(node.hasClip && !ui::InsideOf(box, node.clip, 2.0f)) continue;
			const std::wstring text = Widen(shown);
			if(node.text->shadow){
				// DemoHud (MiniGameRuntimeUi) と同じ影。薄い文字では影が文字の中から透けるので、文字より速く薄くする。
				const float offset = (std::max)(1.0f, 2.0f * node.scale);
				renderer->DrawText2D(text, origin.x + offset, origin.y + offset, size, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.82f * color.a * color.a));
			}
			renderer->DrawText2D(text, origin.x, origin.y, size, ToD2D(color));
		}
	}

	// 選択中の Widget の枠 (最前面)。選択が移ると、前の Widget から滑って来る。
	if(selected >= 0){
		const Node& node = tree.nodes[static_cast<size_t>(selected)];
		const UISelectableSettings* selectable = node.Selectable();
		if(node.visible && selectable && selectable->showHighlight && selectable->highlightThickness > 0.0f &&
			selectable->highlightColor.a > 0.0f){
			// 線の中心を通る矩形。板の角丸に沿わせる。
			const float t = selectable->highlightThickness * node.scale;
			ui::Rect r = node.resolved;
			if(const int from = tree.Find(state->ringFrom); from >= 0 && state->ringTime < 1.0f){
				const float left = 1.0f - state->ringTime;
				r = ui::Lerp(tree.nodes[static_cast<size_t>(from)].resolved, r, 1.0f - left * left * left);
			}
			Panel2D ring = panelOf(node, { r.x - t * 0.5f, r.y - t * 0.5f, r.w + t, r.h + t });
			ring.color = ToD2D(selectable->highlightColor);
			ring.outline = t;
			if(node.image && node.image->radius > 0.0f){
				ring.radius = (std::min)(node.image->radius * node.scale, (std::min)(r.w, r.h) * 0.5f) + t * 0.5f;
			}
			renderer->DrawPanel2D(std::move(ring));
		}
	}
}

// =======================================================================
// Queries / commands
// =======================================================================

bool UISystem::HasEvent(const SceneContext* context, std::string_view widget, ScriptUIEventKind kind) const{
	const uint32_t id = context ? context->contextID : 0;
	for(const EventRecord& record : m_events){
		if(record.contextID == id && record.event.kind == kind && widget == record.event.widget) return true;
	}
	return false;
}

bool UISystem::AnyEvent(const SceneContext* context, ScriptUIEventKind kind) const{
	const uint32_t id = context ? context->contextID : 0;
	for(const EventRecord& record : m_events){
		if(record.contextID == id && record.event.kind == kind) return true;
	}
	return false;
}

std::string UISystem::SelectedName(SceneContext* context) const{
	const SceneState* state = State(context);
	if(!state || !state->selected || !context || !context->component) return {};
	const NameComponent* name = context->component->GetComponent<NameComponent>(state->selected);
	return name ? name->name : std::string{};
}

std::vector<UISystem::WidgetInfo> UISystem::Widgets(SceneContext* context) const{
	std::vector<WidgetInfo> result;
	const Tree tree = BuildTree(context, ScreenSize());
	const SceneState* state = State(context);
	for(int index : tree.drawOrder){
		const Node& node = tree.nodes[static_cast<size_t>(index)];
		WidgetInfo info;
		info.entity = node.entity;
		info.name = node.name;
		info.kind = node.Kind();
		info.rect = node.resolved;
		info.visible = node.visible;
		info.interactable = node.Interactable();
		info.selected = state && state->selected == node.entity;
		info.hovered = state && state->hovered == node.entity;
		info.pressed = state && state->pressed == node.entity;
		if(node.slider) info.value = node.slider->value;
		else if(node.toggle) info.value = node.toggle->isOn ? 1.0f : 0.0f;
		if(node.text) info.text = node.text->text;
		info.drawOrder = node.order;
		result.push_back(std::move(info));
	}
	return result;
}

bool UISystem::Select(SceneContext* context, std::string_view widget){
	SceneState* state = State(context);
	if(!state) return false;
	Tree tree = BuildTree(context, ScreenSize());
	const int index = tree.FindByName(widget);
	if(index < 0 || !tree.nodes[static_cast<size_t>(index)].Interactable()) return false;
	ChangeSelection(context, *state, tree, index);
	RevealInScroll(tree, index);
	return true;
}

bool UISystem::RequestClick(SceneContext* context, std::string_view widget){
	SceneState* state = State(context);
	if(!state) return false;
	const Tree tree = BuildTree(context, ScreenSize());
	const int index = tree.FindByName(widget);
	if(index < 0) return false;
	const Node& node = tree.nodes[static_cast<size_t>(index)];
	if(!(node.button || node.toggle) || !node.Interactable()) return false;
	state->pendingClicks.push_back(node.entity);
	return true;
}

bool UISystem::RequestNavigate(SceneContext* context, ui::NavDirection direction){
	SceneState* state = State(context);
	if(!state || direction == ui::NavDirection::None) return false;
	state->pendingNavigate = direction;
	return true;
}

bool UISystem::SetInteractable(SceneContext* context, std::string_view widget, bool interactable){
	const Entity entity = FindWidget(context, widget, ScreenSize());
	if(!entity) return false;
	UISelectableSettings* selectable = SelectableOf(*context->component, entity);
	if(!selectable) return false;
	selectable->interactable = interactable;
	return true;
}

bool UISystem::SetVisible(SceneContext* context, std::string_view widget, bool visible){
	const Entity entity = FindWidget(context, widget, ScreenSize());
	UIRectComponent* rect = entity ? context->component->GetComponent<UIRectComponent>(entity) : nullptr;
	if(!rect) return false;
	rect->visible = visible;
	return true;
}

bool UISystem::SetText(SceneContext* context, std::string_view widget, std::string_view text){
	if(const Entity entity = FindWidget(context, widget, ScreenSize())){
		if(UITextComponent* own = context->component->GetComponent<UITextComponent>(entity)){
			own->text = std::string(text);
			return true;
		}
	}
	const Tree tree = BuildTree(context, ScreenSize());
	const int index = tree.FindByName(widget);
	if(index < 0) return false;
	// 自分か、最初の子孫の Text (Button のラベル)。
	std::vector<int> stack{ index };
	while(!stack.empty()){
		const int current = stack.front();
		stack.erase(stack.begin());
		const Node& node = tree.nodes[static_cast<size_t>(current)];
		if(node.text){
			node.text->text = std::string(text);
			return true;
		}
		stack.insert(stack.end(), node.children.begin(), node.children.end());
	}
	return false;
}

std::optional<float> UISystem::GetValue(SceneContext* context, std::string_view widget) const{
	const Entity entity = FindWidget(context, widget, ScreenSize());
	if(!entity) return std::nullopt;
	if(const auto* slider = context->component->GetComponent<UISliderComponent>(entity)) return slider->value;
	if(const auto* toggle = context->component->GetComponent<UIToggleComponent>(entity)) return toggle->isOn ? 1.0f : 0.0f;
	if(const auto* scroll = context->component->GetComponent<UIScrollViewComponent>(entity)) return scroll->scrollOffset.y;
	return std::nullopt;
}

bool UISystem::SetValue(SceneContext* context, std::string_view widget, float value){
	const Entity entity = FindWidget(context, widget, ScreenSize());
	if(!entity) return false;
	if(auto* slider = context->component->GetComponent<UISliderComponent>(entity)){
		slider->value = ui::SliderClampValue(value, slider->minValue, slider->maxValue, slider->wholeNumbers);
		return true;
	}
	if(auto* toggle = context->component->GetComponent<UIToggleComponent>(entity)){
		toggle->isOn = value >= 0.5f;
		return true;
	}
	if(auto* scroll = context->component->GetComponent<UIScrollViewComponent>(entity)){
		scroll->scrollOffset.y = value;
		return true;
	}
	return false;
}

// =======================================================================
// Script DLL C ABI (owner = SceneContext*)
// =======================================================================

namespace {

uint32_t ScriptUIEventCount(void* owner, uint64_t* frame){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	if(frame) *frame = system ? system->Frame() : 0;
	if(!system) return 0;
	uint32_t count = 0;
	for(const UISystem::EventRecord& record : system->Events()) if(record.contextID == context->contextID) ++count;
	return count;
}

uint8_t ScriptUIGetEvent(void* owner, uint32_t index, ScriptUIEvent* out){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	if(!system || !out) return 0;
	uint32_t current = 0;
	for(const UISystem::EventRecord& record : system->Events()){
		if(record.contextID != context->contextID) continue;
		if(current++ == index){
			*out = record.event;
			return 1;
		}
	}
	return 0;
}

uint8_t ScriptUISelect(void* owner, const char* widget){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	return system && widget && system->Select(context, widget) ? 1 : 0;
}

uint8_t ScriptUIClick(void* owner, const char* widget){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	return system && widget && system->RequestClick(context, widget) ? 1 : 0;
}

uint8_t ScriptUISetInteractable(void* owner, const char* widget, uint8_t value){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	return system && widget && system->SetInteractable(context, widget, value != 0) ? 1 : 0;
}

uint8_t ScriptUISetVisible(void* owner, const char* widget, uint8_t value){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	return system && widget && system->SetVisible(context, widget, value != 0) ? 1 : 0;
}

uint8_t ScriptUIGetValue(void* owner, const char* widget, float* out){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	if(!system || !widget) return 0;
	const std::optional<float> value = system->GetValue(context, widget);
	if(!value) return 0;
	if(out) *out = *value;
	return 1;
}

uint8_t ScriptUISetValue(void* owner, const char* widget, float value){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	return system && widget && system->SetValue(context, widget, value) ? 1 : 0;
}

uint8_t ScriptUISetText(void* owner, const char* widget, const char* text){
	SceneContext* context = static_cast<SceneContext*>(owner);
	UISystem* system = SystemOf(context);
	return system && widget && system->SetText(context, widget, text ? text : "") ? 1 : 0;
}

} // namespace

void UISystem::InstallScriptAPI(SceneContext* context){
	if(!context) return;
	context->scriptUI = ScriptUIAPI{
		context,
		&ScriptUIEventCount,
		&ScriptUIGetEvent,
		&ScriptUISelect,
		&ScriptUIClick,
		&ScriptUISetInteractable,
		&ScriptUISetVisible,
		&ScriptUIGetValue,
		&ScriptUISetValue,
		&ScriptUISetText
	};
}
