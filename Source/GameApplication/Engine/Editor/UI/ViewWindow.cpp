// =======================================================================
// 
// ViewWindow.cpp
// 
// =======================================================================
#include "ViewWindow.h"
#include "VoxelStructurePanel.h"
#include "Project/ProjectAssetPaths.h"
#include "Backends/ImGui/imgui.h"
#include "Backends/ImGui/imgui_internal.h"
#include "Backends/ImGui/ImGuizmo.h"
#include "DebugTools/ImGuiSystem.h"
#include <d3d11.h>
#include <cstdio>
#include "scene.h"
#include "sceneManager.h"
#include "Service/Graphics/graphicsContext.h"
#include "Editor/UI/ClipEditorPanel.h"
#include "Editor/UI/MenuBar.h"
#include "Editor/UI/ModernImGui/EditorIconWidgets.h"
#include <Component/RenderLayerComponent.h>
#include "Registry/systemRegistry.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "System/Render/RenderSystem/RenderPass/EditorView/EditorPass.h"
#include "Resources/resourceService.h"
#include "Resources/Loader/textureLoader.h"
#include "Hierarchy.h"
#include "Registry/componentRegistry.h"
#include "Component/transformComponent.h"
#include "Editor/Command/TransformChangeCommand.h"
#include <System/Render/RenderSystem/RenderTarget/renderTarget.h>
#include "System/Render/RenderSystem/RenderPass/GBuffer/GBufferPass.h"
#include "System/Render/RenderSystem/RenderPass/PhysXDebug/PhysXDebugPass.h"
#include "Scene/Component/CullingComponent.h"
#include "Scene/Component/LightProbeComponents.h"
#include "Scene/Component/decalComponent.h"
#include "Scene/Component/LODGroupComponent.h"
#include "System/Render/Lod/LodRuntime.h"
#include "Scene/Component/2DspriteRendererComponent.h"
#include "Editor/UI/SceneViewTools.h"

#include <algorithm>

#include <cmath>
using namespace DirectX;

void ViewWindow::Initialize(EditorService* editor) {
	ResourceService* resourceService = editor->resourceService;

	m_editor = editor;
	// ボタンテクスチャ読み込み
	PlayButtonTexture = resourceService->Load<TextureData>(project::EngineAssetPath("Asset/Texture/UI/Control/Play.png"));
	PauseButtonTexture = resourceService->Load<TextureData>(project::EngineAssetPath("Asset/Texture/UI/Control/Pause.png"));
	StopButtonTexture = resourceService->Load<TextureData>(project::EngineAssetPath("Asset/Texture/UI/Control/Stop.png"));
	StepButtonTexture = resourceService->Load<TextureData>(project::EngineAssetPath("Asset/Texture/UI/Control/Step.png"));

	ImGui::SetWindowFocus("Editor View");
}

namespace {

// Play View は 1 フレーム遅れて開くため、ImGui は新しく増えたタブとしてそちらを選ぶ。
// 保存されたレイアウトで Editor View が前なら、起動直後の間だけ選び直す。
void KeepSavedTabAtStartup(){
	static bool wasSelected = false;
	static bool known = false;
	const ImGuiWindow* window = ImGui::GetCurrentWindow();
	ImGuiDockNode* node = window->DockNode;
	if(!node || ImGui::GetFrameCount() >= 10) return;
	if(!known && node->SelectedTabId){
		known = true;
		wasSelected = node->SelectedTabId == window->TabId;
	}
	if(wasSelected && node->TabBar && node->TabBar->SelectedTabId != window->TabId){
		ImGui::SetWindowFocus();
	}
}

} // namespace

void ViewWindow::Draw(const EditorDrawContext ctx) {

	EditorView(ctx);
}

void ViewWindow::EditorView(const EditorDrawContext ctx){

	GraphicsContext* graphicsContext = m_editor->sceneManager->GetContext()->graphics;
	ID3D11DeviceContext* deviceContext = graphicsContext ? graphicsContext->GetDeviceContext() : nullptr;
	SystemRegistry* registry = m_editor->sceneManager->GetSystemRegistry();
	RenderSystem* renderSystem = registry ? registry->GetSystem<RenderSystem>() : nullptr;
	if(!graphicsContext || !deviceContext || !renderSystem || !renderSystem->m_EditorPass) return;

	bool* showEditor = &m_editor->GetUI<MenuBar>()->showEditorView;

	if(!*showEditor){
		return;
	}

	ImGuiWindowFlags toolbar_window_flags = MImGui::StartupWindowFlags();
	ImGui::Begin("Editor View", showEditor, toolbar_window_flags);
	KeepSavedTabAtStartup();

	const MImGui::Theme& modernTheme = MImGui::GetTheme();
	ImGui::PushStyleColor(ImGuiCol_ChildBg, modernTheme.panel);
	ImGui::PushStyleColor(ImGuiCol_Border, MImGui::EffectiveOutline());
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, modernTheme.cornerRadius);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
	if(ImGui::BeginChild(
		"ViewportToolbar",
		ImVec2(0.0f, modernTheme.compactHeight + 8.0f),
		true,
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
	)){
		DrawRenderLayerToggleUI();
		ImGui::SameLine();
		DrawSceneToolsToolbar();

		char cameraLabel[64]{};
		std::snprintf(cameraLabel, sizeof(cameraLabel), "Camera  %.2f", cameraMoveSpeed);
		const float cameraLabelWidth = ImGui::CalcTextSize(cameraLabel).x;
		ImGui::SameLine();   // 残りの幅を、ボタンの右端から測る
		const float cameraTargetX =
			ImGui::GetWindowContentRegionMax().x - cameraLabelWidth;
		if(cameraTargetX > ImGui::GetCursorPosX() + 12.0f){
			ImGui::SetCursorPosX(cameraTargetX);
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", cameraLabel);
		}
	}
	ImGui::EndChild();
	ImGui::PopStyleVar(3);
	ImGui::PopStyleColor(2);
	ImGui::Dummy(ImVec2(0.0f, 2.0f));

	ImVec2 avail = ImGui::GetContentRegionAvail(); // ウィンドウ内の利用可能サイズ

	m_editor->sceneManager->GetContext()->EditorScreenSize = Vector2(avail.x, avail.y);

	ImVec2 cursor = ImGui::GetCursorPos();

	// ImGuizmo の描画領域を設定
	ImGuizmo::SetRect(
		ImGui::GetWindowPos().x + cursor.x,
		ImGui::GetWindowPos().y + cursor.y,
		avail.x,
		avail.y
	);
	ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());

	// レンダーターゲットの表示
	ImGui::Image((ImTextureRef)renderSystem->m_EditorPass->result, avail);

	// クリック判定の情報を一時保存（ギズモ操作が確定した後に Pick するため）
	m_viewportHovered = ImGui::IsItemHovered();
	AcceptAssetDrop(ImGui::GetItemRectMin(), ImGui::GetItemRectSize());
	const bool imagePressed = m_viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	const ImVec2 imagePos = ImGui::GetItemRectMin();
	const ImVec2 imageSize = ImGui::GetItemRectSize();
	m_viewportDrawList = ImGui::GetWindowDrawList();
	m_viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

	// ImGuiIO を取得
	ImGuiIO& io = ImGui::GetIO();

	// マウスホイールの値をリセット
	m_MouseWheel = 0.0f;
	mouseOnEditor = false;

	// マウスカーソルの位置を取得
	POINT cursorPos;
	if(GetCursorPos(&cursorPos)){
		HWND hwnd = GetActiveWindow();
		if(hwnd){
			ScreenToClient(hwnd, &cursorPos);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			ImVec2 mousePos = io.MousePos;

			// マウスカーソルがウィンドウ内にあるかを判定
			if(drawList->GetClipRectMin().x <= mousePos.x && mousePos.x <= drawList->GetClipRectMax().x &&
			   drawList->GetClipRectMin().y <= mousePos.y && mousePos.y <= drawList->GetClipRectMax().y){

				mouseOnEditor = true;
				m_MouseWheel = io.MouseWheel;
			}
		}
	}

	ImGui::End();

	// --- カメラ操作ロジック ---
	if(mouseOnEditor){
		ImGuiIO& io = ImGui::GetIO();
		static bool isCameraBufferActive = false;
		if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)){
			isCameraBufferActive = true;
		} else if(!ImGui::IsMouseDown(ImGuiMouseButton_Right)){
			isCameraBufferActive = false;
		}

		Vector3 velocity = {0,0,0};
		float speed = cameraMoveSpeed;
		if(isCameraBufferActive){
			float mouseSensitivity = 0.005f;
			m_editorCameraRotation.y += io.MouseDelta.x * mouseSensitivity;
			m_editorCameraRotation.x += io.MouseDelta.y * mouseSensitivity;

			const float pitchLimit = DirectX::XM_PIDIV2 - 0.01f;
			if(m_editorCameraRotation.x > pitchLimit) m_editorCameraRotation.x = pitchLimit;
			if(m_editorCameraRotation.x < -pitchLimit) m_editorCameraRotation.x = -pitchLimit;

			TransformComponent transform;
			transform.position = m_EditorCameraPosition;
			transform.SetRotationEuler(m_editorCameraRotation);
			Vector3 front = transform.front();
			Vector3 right = transform.right();
			Vector3 up = Vector3(0, 1, 0);

			if(ImGui::IsKeyDown(ImGuiKey_W)) velocity += front;
			if(ImGui::IsKeyDown(ImGuiKey_S)) velocity -= front;
			if(ImGui::IsKeyDown(ImGuiKey_A)) velocity -= right;
			if(ImGui::IsKeyDown(ImGuiKey_D)) velocity += right;
			if(ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_LeftShift)) velocity -= up;
			if(ImGui::IsKeyDown(ImGuiKey_E) || ImGui::IsKeyDown(ImGuiKey_Space)) velocity += up;
			if(velocity.length() > 0.0f){
				m_EditorCameraPosition += velocity.normalize() * speed * (std::min)(io.DeltaTime, 0.1f);   // CPU の処理時間ではなく、実際に進んだ時間
			}

			if(m_MouseWheel != 0.0f){
				cameraMoveSpeed = (std::max)(0.25f, cameraMoveSpeed + m_MouseWheel * 0.25f);   // 0 以下だと動かない / 逆に動く
			}
		} else{
			TransformComponent transform;
			transform.position = m_EditorCameraPosition;
			transform.SetRotationEuler(m_editorCameraRotation);
			Vector3 front = transform.front();
			Vector3 right = transform.right();
			Vector3 up = transform.up();
			if(ImGui::IsMouseDown(ImGuiMouseButton_Middle)){
				float panSensitivity = 0.1f;
				m_EditorCameraPosition -= right * io.MouseDelta.x * panSensitivity;
				m_EditorCameraPosition += up * io.MouseDelta.y * panSensitivity;
			}
			if(m_MouseWheel != 0.0f){
				m_EditorCameraPosition += front * m_MouseWheel * 2.0f;
			}
		}
	}

	// グリッドは Editor View の Debug Line (PhysXDebugPass) で描く。
	if(PhysXDebugPass* debugPass = renderSystem->m_EditorPass->physXDebugPass){
		debugPass->showEditorGrid = sceneView.showGrid;
		debugPass->editorGridSpacing = sceneView.gridSpacing;
	}

	UpdateSavedCameras();
	HandleSceneViewShortcuts();

	// --- ギズモおよび選択オブジェクトの更新 ---
	ClipEditorPanel::Used clip;
	if(ClipEditorPanel::IsOpen() && !m_drag.active && imageSize.x > 0.0f && imageSize.y > 0.0f && m_editor->GetUI<MenuBar>()->showEditorView){
		using namespace SceneViewTools;
		const bool move = sceneView.operation == GizmoOperation::Translate;
		clip = ClipEditorPanel::UpdateView({ m_viewportDrawList, imagePos, imageSize,
			EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation), EditorProjectionMatrix(imageSize.x / imageSize.y),
			imagePressed, move, sceneView.space == GizmoSpace::Local,
			sceneView.snapEnabled || ImGui::GetIO().KeyCtrl ? (move ? sceneView.translateSnap : sceneView.rotateSnap) : 0.0f });
	}
	if(!clip.gizmo) UpdateGizmo(avail);
	DrawSelectionOverlay(imagePos, imageSize);

	// --- ギズモ操作が確定した後に最終的な Pick / 矩形選択を行う ---
	// ブロックの世界の構造物を選んだり置いたりしている間は、クリックをそちらへ渡す。
	bool taken = clip.press;
	if(VoxelStructurePanel* structures = m_editor->GetUI<VoxelStructurePanel>()){
		VoxelStructurePanel::SceneViewState state;
		state.draw = m_viewportDrawList;
		state.position = imagePos;
		state.size = imageSize;
		state.eye = m_EditorCameraPosition;
		XMFLOAT4X4 viewProjection;
		XMStoreFloat4x4(&viewProjection, SceneViewTools::EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation) * SceneViewTools::EditorProjectionMatrix(imageSize.y > 0.0f ? imageSize.x / imageSize.y : 1.0f));
		std::copy_n(&viewProjection.m[0][0], 16, state.viewProjection.begin());
		state.hovered = m_viewportHovered && !clip.press && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing();
		taken |= structures->SceneView(state);
	}
	UpdatePicking(imagePressed && !taken, imagePos, imageSize);
}

bool ViewWindow::FrameSelected(){
	Vector3 center;
	float radius = 0.0f;
	if(!SceneViewTools::ComputeSelectionBounds(m_editor, &center, &radius)) return false;

	TransformComponent camera;
	camera.position = m_EditorCameraPosition;
	camera.SetRotationEuler(m_editorCameraRotation);
	const Vector2 screen = m_editor->sceneManager->GetContext()->EditorScreenSize;
	const float aspect = screen.y > 0.0f ? screen.x / screen.y : 1.0f;
	m_EditorCameraPosition = SceneViewTools::FramePosition(
		center,
		radius,
		camera.front(),
		SceneViewTools::kEditorCameraFov,
		aspect
	);
	return true;
}

void ViewWindow::DrawSceneToolsToolbar(){
	using namespace SceneViewTools;
	const MImGui::Theme& theme = MImGui::GetTheme();
	const float height = theme.compactHeight;

	struct OperationButton {
		const char* label;
		const char* tooltip;
		GizmoOperation operation;
	};
	static const OperationButton operations[] = {
		{ "Move##GizmoOp", "Move (W)", GizmoOperation::Translate },
		{ "Rotate##GizmoOp", "Rotate (E)", GizmoOperation::Rotate },
		{ "Scale##GizmoOp", "Scale (R)", GizmoOperation::Scale },
		{ "All##GizmoOp", "Move / Rotate / Scale (Y)", GizmoOperation::Universal },
	};
	for(const OperationButton& button : operations){
		const bool selected = sceneView.operation == button.operation;
		if(MImGui::Button(button.label, ImVec2(0.0f, height), selected ? MImGui::ButtonKind::Primary : MImGui::ButtonKind::Secondary)){
			sceneView.operation = button.operation;
		}
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", button.tooltip);
		ImGui::SameLine(0.0f, 3.0f);
	}

	ImGui::SameLine(0.0f, 8.0f);
	if(MImGui::Button(sceneView.pivot == GizmoPivot::Pivot ? "Pivot##GizmoPivot" : "Center##GizmoPivot", ImVec2(0.0f, height), MImGui::ButtonKind::Secondary)){
		sceneView.pivot = sceneView.pivot == GizmoPivot::Pivot ? GizmoPivot::Center : GizmoPivot::Pivot;
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Pivot: each object turns around its own origin\nCenter: the selection turns around its center (Z)");
	ImGui::SameLine(0.0f, 3.0f);
	if(MImGui::Button(sceneView.space == GizmoSpace::Local ? "Local##GizmoSpace" : "Global##GizmoSpace", ImVec2(0.0f, height), MImGui::ButtonKind::Secondary)){
		sceneView.space = sceneView.space == GizmoSpace::Local ? GizmoSpace::Global : GizmoSpace::Local;
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Gizmo axes: Local / Global (X)");

	ImGui::SameLine(0.0f, 8.0f);
	if(MImGui::Button("Snap##SceneSnap", ImVec2(0.0f, height), sceneView.snapEnabled ? MImGui::ButtonKind::Primary : MImGui::ButtonKind::Secondary)){
		ImGui::OpenPopup("SceneSnapPopup");
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Snap settings. Hold Ctrl while dragging to snap temporarily.");
	if(ImGui::BeginPopup("SceneSnapPopup")){
		ImGui::TextUnformatted("Snap");
		ImGui::TextDisabled("Hold Ctrl while dragging to snap temporarily.");
		ImGui::Separator();
		MImGui::Toggle("Always snap", &sceneView.snapEnabled);
		ImGui::SetNextItemWidth(120.0f);
		ImGui::DragFloat("Move", &sceneView.translateSnap, 0.01f, 0.001f, 1000.0f, "%.3f");
		ImGui::SetNextItemWidth(120.0f);
		ImGui::DragFloat("Rotate (deg)", &sceneView.rotateSnap, 0.5f, 0.1f, 180.0f, "%.1f");
		ImGui::SetNextItemWidth(120.0f);
		ImGui::DragFloat("Scale", &sceneView.scaleSnap, 0.01f, 0.001f, 100.0f, "%.3f");
		ImGui::Separator();
		MImGui::Toggle("Grid", &sceneView.showGrid);
		ImGui::SetNextItemWidth(120.0f);
		ImGui::DragFloat("Grid size", &sceneView.gridSpacing, 0.05f, 0.01f, 1000.0f, "%.2f");
		ImGui::EndPopup();
	}
	ImGui::SameLine(0.0f, 3.0f);
	if(MImGui::Button("Grid##SceneGrid", ImVec2(0.0f, height), sceneView.showGrid ? MImGui::ButtonKind::Primary : MImGui::ButtonKind::Secondary)){
		sceneView.showGrid = !sceneView.showGrid;
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Show the ground grid");
}

void ViewWindow::HandleSceneViewShortcuts(){
	using namespace SceneViewTools;
	// 右ドラッグ中は WASD / Q / E がカメラ移動。入力欄の編集中も効かない。
	if(!(m_viewportFocused || m_viewportHovered)) return;
	if(ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsAnyItemActive()) return;
	if(m_drag.active) return;
	const ImGuiIO& io = ImGui::GetIO();
	// 1〜9: 覚えたカメラへ。Ctrl + 1〜9: 今のカメラを覚える。
	if(!io.KeyAlt && !io.KeyShift){
		for(int slot = 1; slot <= EditorCameraBookmarks::kSlots; ++slot){
			if(!ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_0 + slot), false)) continue;
			if(io.KeyCtrl) StoreCamera(slot);
			else RecallCamera(slot);
		}
	}
	if(io.KeyCtrl || io.KeyAlt){
		if(m_viewportFocused) Hierarchy::HandleSelectionShortcuts(m_editor);
		return;
	}
	if(ImGui::IsKeyPressed(ImGuiKey_W, false)) sceneView.operation = GizmoOperation::Translate;
	if(ImGui::IsKeyPressed(ImGuiKey_E, false)) sceneView.operation = GizmoOperation::Rotate;
	if(ImGui::IsKeyPressed(ImGuiKey_R, false)) sceneView.operation = GizmoOperation::Scale;
	if(ImGui::IsKeyPressed(ImGuiKey_Y, false)) sceneView.operation = GizmoOperation::Universal;
	if(ImGui::IsKeyPressed(ImGuiKey_X, false)){
		sceneView.space = sceneView.space == GizmoSpace::Local ? GizmoSpace::Global : GizmoSpace::Local;
	}
	if(ImGui::IsKeyPressed(ImGuiKey_Z, false)){
		sceneView.pivot = sceneView.pivot == GizmoPivot::Pivot ? GizmoPivot::Center : GizmoPivot::Pivot;
	}
	if(ImGui::IsKeyPressed(ImGuiKey_End, false)) SnapSelectionToGround(m_editor);
	// F / Delete / Ctrl+D
	if(m_viewportFocused || m_viewportHovered) Hierarchy::HandleSelectionShortcuts(m_editor);
}

void ViewWindow::UpdateGizmo(const ImVec2& viewportSize){
	using namespace SceneViewTools;
	EditorSelection& selection = m_editor->selection;
	SceneContext* context = selection.Context();
	const bool show = m_editor->GetUI<MenuBar>()->showEditorView;

	if(selection.Empty() || !context || !show){
		if(m_drag.active) EndDrag(m_editor, &m_drag);
		return;
	}

	ComponentRegistry* registry = context->component;
	const Entity active = selection.Active();
	if(!selection.IsMulti() && registry->GetComponent<SpriteRendererComponent>(active)){
		if(m_drag.active) EndDrag(m_editor, &m_drag);
		UpdateSpriteGizmo(viewportSize);
		return;
	}

	if(!m_drag.active){
		XMFLOAT4X4 gizmo;
		if(!ComputeGizmoMatrix(m_editor, sceneView, &gizmo)) return;
		m_gizmoMatrix = gizmo;
	}

	const float aspect = viewportSize.y > 0.0f ? viewportSize.x / viewportSize.y : 1.0f;
	XMFLOAT4X4 view, projection;
	XMStoreFloat4x4(&view, EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation));
	XMStoreFloat4x4(&projection, EditorProjectionMatrix(aspect));

	ImGuizmo::OPERATION operationBits = ImGuizmo::TRANSLATE | ImGuizmo::ROTATE | ImGuizmo::SCALE;
	switch(sceneView.operation){
	case GizmoOperation::Translate: operationBits = ImGuizmo::TRANSLATE; break;
	case GizmoOperation::Rotate: operationBits = ImGuizmo::ROTATE; break;
	case GizmoOperation::Scale: operationBits = ImGuizmo::SCALE; break;
	case GizmoOperation::Universal: break;
	}

	// スナップ: 設定で有効、または Ctrl を押している間だけ。
	const bool snapActive = sceneView.snapEnabled || ImGui::GetIO().KeyCtrl;
	const GizmoOperation snapOperation = m_drag.active
		? m_drag.lockedOperation
		: (sceneView.operation != GizmoOperation::Universal ? sceneView.operation : m_hoveredOperation);
	float snapValues[3] = { 0.0f, 0.0f, 0.0f };
	switch(snapOperation){
	case GizmoOperation::Rotate:
		snapValues[0] = snapValues[1] = snapValues[2] = sceneView.rotateSnap;
		break;
	case GizmoOperation::Scale:
		snapValues[0] = snapValues[1] = snapValues[2] = sceneView.scaleSnap;
		break;
	default:
		snapValues[0] = snapValues[1] = snapValues[2] = sceneView.translateSnap;
		break;
	}

	const XMFLOAT4X4 beforeManipulate = m_gizmoMatrix;
	ImGuizmo::SetOrthographic(false);
	ImGuizmo::Manipulate(
		&view.m[0][0],
		&projection.m[0][0],
		operationBits,
		sceneView.space == GizmoSpace::Local ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
		&m_gizmoMatrix.m[0][0],
		nullptr,
		snapActive ? snapValues : nullptr
	);

	const bool usingNow = ImGuizmo::IsUsing();
	if(!usingNow && !m_drag.active){
		// Universal のときは、つかむ前に指している部分で操作を決める。
		if(sceneView.operation != GizmoOperation::Universal){
			m_hoveredOperation = sceneView.operation;
		} else if(ImGuizmo::IsOver(ImGuizmo::TRANSLATE)){
			m_hoveredOperation = GizmoOperation::Translate;
		} else if(ImGuizmo::IsOver(ImGuizmo::ROTATE)){
			m_hoveredOperation = GizmoOperation::Rotate;
		} else if(ImGuizmo::IsOver(ImGuizmo::SCALE)){
			m_hoveredOperation = GizmoOperation::Scale;
		}
	}

	if(usingNow && !m_drag.active){
		const GizmoOperation operation = sceneView.operation != GizmoOperation::Universal
			? sceneView.operation
			: m_hoveredOperation;
		BeginDrag(m_editor, sceneView, operation, beforeManipulate, &m_drag);
	}
	if(usingNow && m_drag.active){
		ApplyDrag(m_editor, sceneView, m_drag, m_gizmoMatrix, snapActive);
	}
	if(!usingNow && m_drag.active){
		EndDrag(m_editor, &m_drag);
	}
}

void ViewWindow::UpdateSpriteGizmo(const ImVec2& viewportSize){
	EditorSelection& selection = m_editor->selection;
	SceneContext* context = selection.Context();
	const Entity selectedEntity = selection.Active();
	ComponentRegistry* registry = context->component;
	TransformComponent* transform = registry->GetComponent<TransformComponent>(selectedEntity);
	auto* sprite = registry->GetComponent<SpriteRendererComponent>(selectedEntity);
	if(!transform || !sprite) return;

	const Vector2 editorViewport(viewportSize.x, viewportSize.y);
	TransformComponent rectTransform =
		transform->CalculateRectTransform(editorViewport, *sprite, *transform);
	DirectX::XMMATRIX World = rectTransform.CalculateWorldMatrix(&rectTransform, registry);
	DirectX::XMMATRIX modelMatrix = m_editor->sceneManager->GetContext()->imgui->RenderGizmo2D(
		World,
		DirectX::XMFLOAT2(editorViewport.x, editorViewport.y)
	);

	bool isUsingNow = ImGuizmo::IsUsing();

	if(isUsingNow && !m_wasUsingGizmo){
		m_gizmoEntity = selectedEntity;
		m_gizmoStartPos = transform->position;
		m_gizmoStartRot = transform->GetRotation();
		m_gizmoStartScale = transform->scale;
		m_gizmoStartState = m_editor->sceneManager->State;
	}

	if(isUsingNow){
		DirectX::XMVECTOR scale, rotationQuat, translation;
		DirectX::XMMatrixDecompose(&scale, &rotationQuat, &translation, modelMatrix);

		DirectX::XMFLOAT3 scale3, translation3;
		DirectX::XMStoreFloat3(&scale3, scale);
		DirectX::XMStoreFloat3(&translation3, translation);
		DirectX::XMFLOAT4 quat;
		DirectX::XMStoreFloat4(&quat, rotationQuat);

		TransformComponent edited;
		edited.position = translation3;
		edited.SetRotation(quat);
		edited.scale = scale3;
		edited = transform->ReverseCalculateRectTransform(editorViewport, *sprite, edited);
		transform->position = edited.position;
		transform->SetRotation(edited.GetRotation());
		transform->scale = edited.scale;
	}

	if(!isUsingNow && m_wasUsingGizmo && m_gizmoEntity != 0){
		if(m_gizmoStartState == SceneManagerState::Stopped && m_editor->sceneManager->State == SceneManagerState::Stopped){
			auto cmd = std::make_unique<TransformChangeCommand>(
				context, m_gizmoEntity,
				m_gizmoStartPos, m_gizmoStartRot, m_gizmoStartScale,
				transform->position, transform->GetRotation(), transform->scale);
			m_editor->commandManager.Push(std::move(cmd));
		}
		m_gizmoEntity = 0;
	}
	m_wasUsingGizmo = isUsingNow;
}

void ViewWindow::DrawSelectionOverlay(const ImVec2& imagePos, const ImVec2& imageSize){
	EditorSelection& selection = m_editor->selection;
	SceneContext* context = selection.Context();
	if(!m_viewportDrawList || selection.Empty() || !context || imageSize.x <= 0.0f || imageSize.y <= 0.0f) return;
	ComponentRegistry* registry = context->component;

	const float aspect = imageSize.x / imageSize.y;
	const XMMATRIX viewProjection =
		SceneViewTools::EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation) *
		SceneViewTools::EditorProjectionMatrix(aspect);

	auto project = [&](const Vector3& point, ImVec2* out){
		const XMVECTOR clip = XMVector4Transform(XMVectorSet(point.x, point.y, point.z, 1.0f), viewProjection);
		const float w = XMVectorGetW(clip);
		if(w <= SceneViewTools::kEditorCameraNear) return false;
		out->x = imagePos.x + (XMVectorGetX(clip) / w * 0.5f + 0.5f) * imageSize.x;
		out->y = imagePos.y + (0.5f - XMVectorGetY(clip) / w * 0.5f) * imageSize.y;
		return true;
	};

	m_viewportDrawList->PushClipRect(imagePos, ImVec2(imagePos.x + imageSize.x, imagePos.y + imageSize.y), true);

	// ISSUE-064: Probe / LOD Group の Gizmo (選択中の Entity だけ)。
	static const int boxEdges[12][2] = {
		{0,1},{2,3},{4,5},{6,7},{0,2},{1,3},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7}
	};
	auto drawBox = [&](const Vector3& minimum, const Vector3& maximum, ImU32 color, float thickness){
		ImVec2 corners[8];
		for(int index = 0; index < 8; ++index){
			const Vector3 corner(
				(index & 1) ? maximum.x : minimum.x,
				(index & 2) ? maximum.y : minimum.y,
				(index & 4) ? maximum.z : minimum.z
			);
			if(!project(corner, &corners[index])) return;
		}
		for(const auto& edge : boxEdges){
			m_viewportDrawList->AddLine(corners[edge[0]], corners[edge[1]], color, thickness);
		}
	};
	auto worldPositionAndScale = [&](Entity entity, Vector3& position, Vector3& scale){
		position = Vector3(0.0f, 0.0f, 0.0f);
		scale = Vector3(1.0f, 1.0f, 1.0f);
		const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		if(!transform) return;
		XMVECTOR s{}, r{}, t{};
		XMMatrixDecompose(&s, &r, &t, transform->CalculateWorldMatrix(transform, registry));
		position = Vector3(XMVectorGetX(t), XMVectorGetY(t), XMVectorGetZ(t));
		scale = Vector3(XMVectorGetX(s), XMVectorGetY(s), XMVectorGetZ(s));
	};
	for(Entity entity : selection.Entities()){
		if(const LightProbeGroupComponent* probes = registry->GetComponent<LightProbeGroupComponent>(entity)){
			Vector3 center, scale;
			worldPositionAndScale(entity, center, scale);
			const Vector3 half(std::fabs(probes->size.x * scale.x) * 0.5f, std::fabs(probes->size.y * scale.y) * 0.5f, std::fabs(probes->size.z * scale.z) * 0.5f);
			const Vector3 minimum(center.x - half.x, center.y - half.y, center.z - half.z);
			const Vector3 maximum(center.x + half.x, center.y + half.y, center.z + half.z);
			drawBox(minimum, maximum, IM_COL32(255, 230, 80, 220), 1.5f);
			const int dims[3] = {(std::max)(probes->dimsX, 2), (std::max)(probes->dimsY, 2), (std::max)(probes->dimsZ, 2)};
			for(int z = 0; z < dims[2]; ++z) for(int y = 0; y < dims[1]; ++y) for(int x = 0; x < dims[0]; ++x){
				const Vector3 point(
					minimum.x + (maximum.x - minimum.x) * (static_cast<float>(x) + 0.5f) / static_cast<float>(dims[0]),
					minimum.y + (maximum.y - minimum.y) * (static_cast<float>(y) + 0.5f) / static_cast<float>(dims[1]),
					minimum.z + (maximum.z - minimum.z) * (static_cast<float>(z) + 0.5f) / static_cast<float>(dims[2]));
				ImVec2 screen;
				if(project(point, &screen)){
					m_viewportDrawList->AddCircleFilled(screen, 3.0f, IM_COL32(255, 230, 80, 230));
				}
			}
		}
		if(const ReflectionProbeComponent* reflection = registry->GetComponent<ReflectionProbeComponent>(entity)){
			Vector3 center, scale;
			worldPositionAndScale(entity, center, scale);
			const Vector3 half(std::fabs(reflection->boxSize.x * scale.x) * 0.5f, std::fabs(reflection->boxSize.y * scale.y) * 0.5f, std::fabs(reflection->boxSize.z * scale.z) * 0.5f);
			drawBox(Vector3(center.x - half.x, center.y - half.y, center.z - half.z),
				Vector3(center.x + half.x, center.y + half.y, center.z + half.z), IM_COL32(80, 230, 255, 220), 1.5f);
			const float blend = (std::max)(reflection->blendDistance, 0.0f);
			if(blend > 0.0f){
				// 外側の Blend 範囲。
				drawBox(Vector3(center.x - half.x - blend, center.y - half.y - blend, center.z - half.z - blend),
					Vector3(center.x + half.x + blend, center.y + half.y + blend, center.z + half.z + blend), IM_COL32(80, 230, 255, 90), 1.0f);
			}
			ImVec2 screen;
			if(project(center, &screen)){
				m_viewportDrawList->AddCircle(screen, 7.0f, IM_COL32(80, 230, 255, 255), 16, 2.0f);
			}
		}
		if(const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity); transform && registry->HasComponent<DecalComponent>(entity)){
			// 投影する箱と、向き (局所の -Y) の矢印。
			const XMMATRIX world = transform->CalculateWorldMatrix(transform, registry);
			const auto corner = [&](float x, float y, float z, ImVec2* out){
				XMFLOAT3 point;
				XMStoreFloat3(&point, XMVector3TransformCoord(XMVectorSet(x, y, z, 1.0f), world));
				return project(Vector3(point.x, point.y, point.z), out);
			};
			const ImU32 color = IM_COL32(255, 150, 220, 220);
			ImVec2 a, b;
			for(const auto& edge : boxEdges){
				const auto at = [&](int index, ImVec2* out){ return corner((index & 1) - 0.5f, ((index >> 1) & 1) - 0.5f, ((index >> 2) & 1) - 0.5f, out); };
				if(at(edge[0], &a) && at(edge[1], &b)) m_viewportDrawList->AddLine(a, b, color, 1.5f);
			}
			if(corner(0.0f, 0.5f, 0.0f, &a) && corner(0.0f, -0.5f, 0.0f, &b)){
				m_viewportDrawList->AddLine(a, b, color, 2.0f);
				m_viewportDrawList->AddCircleFilled(b, 4.0f, color);
			}
		}
		if(const LODGroupComponent* lod = registry->GetComponent<LODGroupComponent>(entity)){
			for(const LodRuntime::GroupRecord& group : LodRuntime::Groups()){
				if(group.owner != entity || group.sceneContextID != context->contextID || !group.boundsValid) continue;
				static const ImU32 levelColors[4] = {
					IM_COL32(80, 255, 120, 220), IM_COL32(255, 220, 60, 220),
					IM_COL32(255, 140, 40, 220), IM_COL32(255, 70, 70, 220)
				};
				const ImU32 color = lod->debugLevel < 0 ? IM_COL32(160, 160, 160, 200) : levelColors[(std::min)(lod->debugLevel, 3)];
				drawBox(Vector3(group.boundsMin[0], group.boundsMin[1], group.boundsMin[2]),
					Vector3(group.boundsMax[0], group.boundsMax[1], group.boundsMax[2]), color, 2.0f);
				ImVec2 screen;
				const Vector3 top((group.boundsMin[0] + group.boundsMax[0]) * 0.5f, group.boundsMax[1], (group.boundsMin[2] + group.boundsMax[2]) * 0.5f);
				if(project(top, &screen)){
					char label[64];
					if(lod->debugLevel >= 0) std::snprintf(label, sizeof(label), "LOD%d  %.2f", lod->debugLevel, lod->debugScreenHeight);
					else std::snprintf(label, sizeof(label), "Culled  %.2f", lod->debugScreenHeight);
					m_viewportDrawList->AddText(ImVec2(screen.x + 4.0f, screen.y - 16.0f), color, label);
				}
			}
		}
	}

	for(Entity entity : selection.Entities()){
		const CullingComponent* culling = registry->GetComponent<CullingComponent>(entity);
		if(!culling || !culling->boundsValid || !culling->worldBounds.IsValid()) continue;
		const Vector3& minimum = culling->worldBounds.min;
		const Vector3& maximum = culling->worldBounds.max;
		ImVec2 corners[8];
		bool visible = true;
		for(int index = 0; index < 8 && visible; ++index){
			const Vector3 corner(
				(index & 1) ? maximum.x : minimum.x,
				(index & 2) ? maximum.y : minimum.y,
				(index & 4) ? maximum.z : minimum.z
			);
			visible = project(corner, &corners[index]);
		}
		if(!visible) continue;
		const ImU32 color = entity == selection.Active()
			? IM_COL32(255, 170, 40, 220)
			: IM_COL32(90, 170, 255, 200);
		static const int edges[12][2] = {
			{0,1},{2,3},{4,5},{6,7},{0,2},{1,3},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7}
		};
		for(const auto& edge : edges){
			m_viewportDrawList->AddLine(corners[edge[0]], corners[edge[1]], color, 1.0f);
		}
	}
	m_viewportDrawList->PopClipRect();
}

void ViewWindow::SurfaceAt(const ImVec2& mousePos, const ImVec2& imagePos, const ImVec2& imageSize, ScenePlacement::Surface* surface){
	*surface = {};
	SceneContext* context = nullptr;
	Entity entity{};
	if(PickAt(mousePos, imagePos, imageSize, &context, &entity) && context){
		GraphicsContext* graphics = m_editor->sceneManager->GetContext()->graphics;
		auto* gBuffer = m_editor->sceneManager->GetSystemRegistry()->GetSystem<RenderSystem>()->m_EditorPass->gBufferPass;
		const Vector2 uv((mousePos.x - imagePos.x) / imageSize.x, (mousePos.y - imagePos.y) / imageSize.y);
		const PickResult position = gBuffer->pRenderTargets[GBufferSlot_Position]->Pick(uv, graphics);
		const PickResult normal = gBuffer->pRenderTargets[GBufferSlot_Normal]->Pick(uv, graphics);
		surface->position = Vector3(position.f[0], position.f[1], position.f[2]);
		surface->normal = Vector3(normal.f[0] * 2.0f - 1.0f, normal.f[1] * 2.0f - 1.0f, normal.f[2] * 2.0f - 1.0f).normalize();
		surface->context = context;
		surface->entity = entity;
		return;
	}

	const float aspect = imageSize.y > 0.0f ? imageSize.x / imageSize.y : 1.0f;
	const float x = (mousePos.x - imagePos.x) / imageSize.x * 2.0f - 1.0f;
	const float y = 1.0f - (mousePos.y - imagePos.y) / imageSize.y * 2.0f;
	const XMMATRIX inverse = XMMatrixInverse(nullptr,
		SceneViewTools::EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation) * SceneViewTools::EditorProjectionMatrix(aspect));
	const XMVECTOR start = m_EditorCameraPosition.ToXMVECTOR();
	const XMVECTOR direction = XMVector3Normalize(XMVector3TransformCoord(XMVectorSet(x, y, 0.5f, 1.0f), inverse) - start);
	float distance = 10.0f;
	if(const float down = XMVectorGetY(direction); std::fabs(down) > 1.0e-4f){
		const float plane = -m_EditorCameraPosition.y / down;
		if(plane > 0.0f && plane < 200.0f) distance = plane;
	}
	const XMVECTOR point = start + direction * distance;
	surface->position = Vector3(XMVectorGetX(point), XMVectorGetY(point), XMVectorGetZ(point));
}

void ViewWindow::AcceptAssetDrop(const ImVec2& imagePos, const ImVec2& imageSize){
	if(!ImGui::BeginDragDropTarget()) return;
	if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH", ImGuiDragDropFlags_AcceptBeforeDelivery)){
		const std::filesystem::path path = static_cast<const char*>(payload->Data);
		ScenePlacement::Surface surface;
		SurfaceAt(ImGui::GetIO().MousePos, imagePos, imageSize, &surface);
		if(payload->IsDelivery()){
			if(!surface.context) surface.context = m_editor->GetUI<MenuBar>()->PasteTarget();
			std::string error;
			// Shift: 面の向きに合わせて傾ける。Ctrl / 設定のスナップ: 位置を刻みに揃える。
			const float grid = sceneView.snapEnabled || ImGui::GetIO().KeyCtrl ? sceneView.translateSnap : 0.0f;
			if(!ScenePlacement::Place(m_editor, project::PathToUtf8(path), surface, ImGui::GetIO().KeyShift, grid, &error) && m_editor->debugLogSystem){
				m_editor->debugLogSystem->LOG_WARNING(error);
			}
		} else{
			const float aspect = imageSize.y > 0.0f ? imageSize.x / imageSize.y : 1.0f;
			const char* action = ScenePlacement::Describe(m_editor, path, surface);
			// 置く場所に、面に沿った輪を描く。
			const XMMATRIX viewProjection = SceneViewTools::EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation) * SceneViewTools::EditorProjectionMatrix(aspect);
			const XMVECTOR up = surface.normal.ToXMVECTOR();
			const XMVECTOR side = XMVector3Normalize(XMVector3Cross(up, std::fabs(surface.normal.y) < 0.9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0)));
			const XMVECTOR front = XMVector3Cross(up, side);
			const float radius = (surface.position - m_EditorCameraPosition).length() * 0.03f;
			ImVec2 points[24];
			bool visible = action != nullptr;
			for(int i = 0; i < 24 && visible; ++i){
				const float angle = XM_2PI * static_cast<float>(i) / 24.0f;
				const XMVECTOR world = surface.position.ToXMVECTOR() + (side * std::cos(angle) + front * std::sin(angle)) * radius;
				const XMVECTOR clip = XMVector4Transform(XMVectorSetW(world, 1.0f), viewProjection);
				const float w = XMVectorGetW(clip);
				visible = w > SceneViewTools::kEditorCameraNear;
				if(visible) points[i] = ImVec2(imagePos.x + (XMVectorGetX(clip) / w * 0.5f + 0.5f) * imageSize.x, imagePos.y + (0.5f - XMVectorGetY(clip) / w * 0.5f) * imageSize.y);
			}
			if(visible) ImGui::GetWindowDrawList()->AddPolyline(points, 24, IM_COL32(255, 170, 40, 255), ImDrawFlags_Closed, 2.5f);
			ImGui::SetTooltip("%s", action ? action : "この種類は、画面には置けません");
		}
	}
	ImGui::EndDragDropTarget();
}

void ViewWindow::StoreCamera(int slot){
	m_cameras.Store(slot, { m_EditorCameraPosition, m_editorCameraRotation });
	if(m_editor->debugLogSystem) m_editor->debugLogSystem->LOG_INFO("カメラの位置を " + std::to_string(slot) + " に覚えました");
}

bool ViewWindow::RecallCamera(int slot){
	const EditorCameraBookmarks::Pose* pose = m_cameras.Find(slot);
	if(!pose) return false;
	m_EditorCameraPosition = pose->position;
	m_editorCameraRotation = pose->rotation;
	return true;
}

void ViewWindow::UpdateSavedCameras(){
	std::string scene;
	for(const auto& [name, opened] : m_editor->sceneManager->GetActiveScenes()){
		if(opened && !opened->ScenePath.empty() && (scene.empty() || opened->ScenePath < scene)) scene = opened->ScenePath;
	}
	EditorCameraBookmarks::Pose pose{ m_EditorCameraPosition, m_editorCameraRotation };
	if(m_cameras.Update(scene, &pose)){
		m_EditorCameraPosition = pose.position;
		m_editorCameraRotation = pose.rotation;
	}
}

bool ViewWindow::PickAt(const ImVec2& mousePos, const ImVec2& imagePos, const ImVec2& imageSize, SceneContext** context, Entity* entity){
	*context = nullptr;
	*entity = {};
	if(imageSize.x <= 0.0f || imageSize.y <= 0.0f) return false;
	SystemRegistry* systems = m_editor->sceneManager->GetSystemRegistry();
	RenderSystem* renderSystem = systems ? systems->GetSystem<RenderSystem>() : nullptr;
	GraphicsContext* graphicsContext = m_editor->sceneManager->GetContext()->graphics;
	if(!renderSystem || !renderSystem->m_EditorPass || !graphicsContext) return false;
	auto gBufferPass = renderSystem->m_EditorPass->gBufferPass;
	if(!gBufferPass) return false;

	Vector2 uv;
	uv.x = (mousePos.x - imagePos.x) / imageSize.x;
	uv.y = (mousePos.y - imagePos.y) / imageSize.y;

	RenderTarget* paramTarget = gBufferPass->pRenderTargets[GBufferSlot_Param];
	PickResult result = paramTarget->Pick(uv, graphicsContext);

	uint32_t sceneID_val = result.u[0];  // x : SceneID
	uint32_t objectID_val = result.u[1]; // y : ObjectID

	// [M-1修正] 背景（非描画）Pixelは無効ID sentinelでClearされている。
	if(sceneID_val == GBufferParam_InvalidID || objectID_val == GBufferParam_InvalidID){
		return true;
	}

	// 管理テーブルから安全にコンテキストを復元
	SceneContext* recoveredContext = m_editor->sceneManager->GetContextFromID(sceneID_val);
	if(!recoveredContext) return true;
	const Entity pickedEntity = recoveredContext->entity->Resolve(objectID_val);
	if(!pickedEntity) return true;
	*context = recoveredContext;
	*entity = pickedEntity;
	return true;
}

void ViewWindow::UpdatePicking(bool imagePressed, const ImVec2& imagePos, const ImVec2& imageSize){
	ImGuiIO& io = ImGui::GetIO();
	if(imagePressed && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing() && !m_drag.active){
		m_pickPending = true;
		m_rectDragging = false;
		m_pickStart = io.MousePos;
		m_pickDoubleClick = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
	}
	if(!m_pickPending) return;

	const ImVec2 current = io.MousePos;
	const float dx = current.x - m_pickStart.x;
	const float dy = current.y - m_pickStart.y;
	if(!m_rectDragging && dx * dx + dy * dy > 16.0f){
		m_rectDragging = true;
	}

	const ImVec2 rectMin((std::min)(m_pickStart.x, current.x), (std::min)(m_pickStart.y, current.y));
	const ImVec2 rectMax((std::max)(m_pickStart.x, current.x), (std::max)(m_pickStart.y, current.y));
	if(m_rectDragging && m_viewportDrawList){
		m_viewportDrawList->PushClipRect(imagePos, ImVec2(imagePos.x + imageSize.x, imagePos.y + imageSize.y), true);
		m_viewportDrawList->AddRectFilled(rectMin, rectMax, IM_COL32(90, 170, 255, 40));
		m_viewportDrawList->AddRect(rectMin, rectMax, IM_COL32(90, 170, 255, 200));
		m_viewportDrawList->PopClipRect();
	}

	if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;

	// 離したので確定する。
	m_pickPending = false;
	EditorSelection& selection = m_editor->selection;
	const bool additive = io.KeyCtrl || io.KeyShift;

	if(m_rectDragging){
		m_rectDragging = false;
		const float aspect = imageSize.y > 0.0f ? imageSize.x / imageSize.y : 1.0f;
		const XMMATRIX viewProjection =
			SceneViewTools::EditorViewMatrix(m_EditorCameraPosition, m_editorCameraRotation) *
			SceneViewTools::EditorProjectionMatrix(aspect);
		const SceneViewTools::RectSelectResult result = SceneViewTools::EntitiesInRect(
			m_editor,
			viewProjection,
			Vector2(imageSize.x, imageSize.y),
			Vector2(rectMin.x - imagePos.x, rectMin.y - imagePos.y),
			Vector2(rectMax.x - imagePos.x, rectMax.y - imagePos.y)
		);
		if(result.context){
			selection.SetMany(result.context, result.entities, additive);
		} else if(!additive){
			selection.Clear();
		}
		return;
	}

	SceneContext* pickedContext = nullptr;
	Entity pickedEntity{};
	if(!PickAt(m_pickStart, imagePos, imageSize, &pickedContext, &pickedEntity)) return;
	if(!pickedContext){
		// 何も無いところのクリックは選択解除 (Ctrl / Shift 中は維持)。
		if(!additive) selection.Clear();
		return;
	}

	if(io.KeyCtrl){
		selection.Toggle(pickedContext, pickedEntity);
	} else if(io.KeyShift){
		selection.Add(pickedContext, pickedEntity);
	} else{
		selection.Select(pickedContext, pickedEntity);
	}

	// ダブルクリックで選択にカメラを合わせる。
	if(m_pickDoubleClick){
		FrameSelected();
	}
}

void ViewWindow::ControlButton() {
	const MImGui::Theme& theme = MImGui::GetTheme();
	const SceneManagerState state = m_editor->sceneManager->State;
	const ImVec2 controlSize(54.0f, theme.compactHeight);

	if(state == SceneManagerState::Stopped){
		ImGui::BeginDisabled();
		MImGui::Button(
			"Stop##ViewportStop",
			controlSize,
			MImGui::ButtonKind::Ghost
		);
		ImGui::EndDisabled();
	} else if(MImGui::Button(
		"Stop##ViewportStop",
		controlSize,
		MImGui::ButtonKind::Secondary
	)){
		m_editor->sceneManager->State = SceneManagerState::Stopped;
		ImGui::SetWindowFocus("Editor View");
	}

	ImGui::SameLine(0.0f, 5.0f);
	if(state == SceneManagerState::Playing){
		if(MImGui::Button(
			"Pause##ViewportPause",
			controlSize,
			MImGui::ButtonKind::Primary
		)){
			m_editor->sceneManager->State = SceneManagerState::Paused;
		}
	} else if(MImGui::Button(
		"Play##ViewportPlay",
		controlSize,
		MImGui::ButtonKind::Primary
	)){
		m_editor->sceneManager->State = SceneManagerState::Playing;
		ImGui::SetWindowFocus("Play View");
	}

	ImGui::SameLine(0.0f, 5.0f);
	if(MImGui::Button(
		"Step##ViewportStep",
		controlSize,
		MImGui::ButtonKind::Secondary
	)){
		m_editor->sceneManager->State = SceneManagerState::Step;
	}
}

void ViewWindow::DrawRenderLayerToggleUI() {
	SystemRegistry* registry = m_editor->sceneManager->GetSystemRegistry();
	RenderSystem* renderSystem =
		registry ? registry->GetSystem<RenderSystem>() : nullptr;
	if(!renderSystem) return;

	const int layerCount = static_cast<int>(RenderLayer::MaxRenderLayer);
	int visibleCount = 0;
	for(int index = 0; index < layerCount; ++index){
		if(renderSystem->editorRenderLayerVisible[index]) ++visibleCount;
	}

	char preview[64]{};
	std::snprintf(preview, sizeof(preview), "Layers  %d/%d", visibleCount, layerCount);
	if(MImGui::IconButton(
		"ViewportLayers",
		preview,
		m_editor->icons.Get(EditorIcon::Layers),
		ImVec2(132.0f, MImGui::GetTheme().compactHeight),
		MImGui::ButtonKind::Secondary,
		14.0f
	)){
		ImGui::OpenPopup("ViewportRenderLayersPopup");
	}

	ImGui::SetNextWindowSizeConstraints(ImVec2(250.0f, 0.0f), ImVec2(360.0f, 520.0f));
	if(ImGui::BeginPopup("ViewportRenderLayersPopup")){
		ImGui::TextUnformatted("Editor Render Layers");
		ImGui::TextDisabled("Choose which passes are visible in this viewport.");
		ImGui::Separator();

		for(int index = 0; index < layerCount; ++index){
			ImGui::PushID(index);
			bool visible = renderSystem->editorRenderLayerVisible[index];
			if(MImGui::Toggle(
				GetRenderLayerName(static_cast<RenderLayer>(index)),
				&visible
			)){
				renderSystem->editorRenderLayerVisible[index] = visible;
			}
			ImGui::PopID();
		}

		ImGui::Separator();
		const float halfWidth =
			(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
		if(MImGui::Button("Show All", ImVec2(halfWidth, MImGui::GetTheme().compactHeight))){
			for(int index = 0; index < layerCount; ++index){
				renderSystem->editorRenderLayerVisible[index] = true;
			}
		}
		ImGui::SameLine();
		if(MImGui::Button("Hide All", ImVec2(halfWidth, MImGui::GetTheme().compactHeight))){
			for(int index = 0; index < layerCount; ++index){
				renderSystem->editorRenderLayerVisible[index] = false;
			}
		}
		ImGui::EndPopup();
	}
}
