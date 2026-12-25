// =======================================================================
//
// ViewWindow.h
//
// =======================================================================
#pragma once
#include "GameApplication.h"

#include "Editor/editorService.h"
#include "Editor/InterFace/IEditorUI.h"
#include "Editor/UI/SceneViewTools.h"
#include "Scene/sceneManager.h"

#include <unordered_set>
#include <string>
#include "Entity/Entity.h"

#include <Backends/myVector3.h>
#include <memory>
#include <DirectXMath.h>

#include "Backends/ImGui/imgui.h"
#include "Editor/UI/EditorCameraBookmarks.h"
#include "Editor/UI/ScenePlacement.h"

struct TextureData;
struct SceneContext;

// ビューウィンドウ（シーンプレビュー）UI
class ViewWindow : public IEditorUI {

public:
	void Initialize(EditorService* editor) override;
	void Finalize() override {}
	void Draw(const EditorDrawContext ctx) override;

	Vector3 m_EditorCameraPosition = Vector3(0.0f, 5.0f, -20.0f);
	Vector3 m_editorCameraRotation = Vector3(0.0f, 0.0f, 0.0f);

	bool mouseOnEditor = false;
	float cameraMoveSpeed = 10.0f;

	// シーンビューの操作設定 (ISSUE-055): 操作・空間・ピボット・スナップ・グリッド。
	SceneViewTools::Settings sceneView;

	// 選択範囲 (子孫を含む) が画面に収まるようにエディタカメラを動かす (F キー)。
	// 選択が無ければ false。
	bool FrameSelected();

	// カメラの位置の記憶 (1〜9)。Scene ごとに Library/EditorCameras.yaml へ残す。覚えていなければ false。
	void StoreCamera(int slot);
	bool RecallCamera(int slot);

private:
	EditorService* m_editor = nullptr;

	void EditorView(const EditorDrawContext ctx);

	// Playback belongs to the global transport. Viewport-local controls remain
	// contextual to the editor camera and render presentation. The legacy
	// method and textures remain temporarily until the CPP cleanup is isolated.
	void ControlButton();
	void DrawRenderLayerToggleUI();
	void DrawSceneToolsToolbar();
	void HandleSceneViewShortcuts();
	void UpdateGizmo(const ImVec2& viewportSize);
	void UpdateSpriteGizmo(const ImVec2& viewportSize);
	void DrawSelectionOverlay(const ImVec2& imagePos, const ImVec2& imageSize);
	void UpdatePicking(bool imagePressed, const ImVec2& imagePos, const ImVec2& imageSize);
	// Assets Browser から落とした物を、カーソルの下の面に置く。
	void AcceptAssetDrop(const ImVec2& imagePos, const ImVec2& imageSize);
	// カーソルの下に見えている面。何も無ければ高さ 0 の平面か、カメラの前方。
	void SurfaceAt(const ImVec2& mousePos, const ImVec2& imagePos, const ImVec2& imageSize, ScenePlacement::Surface* surface);
	void UpdateSavedCameras();
	// GBuffer の ID で 1 点を選ぶ。背景なら context は nullptr。
	bool PickAt(const ImVec2& mousePos, const ImVec2& imagePos, const ImVec2& imageSize, SceneContext** context, Entity* entity);

	EditorCameraBookmarks m_cameras;
	float m_MouseWheel = 0.0f;

	// 複数選択ギズモのドラッグ (Undo 1 回分の開始状態)
	SceneViewTools::DragState m_drag;
	// ドラッグ中に ImGuizmo が書き換えるギズモ行列 (丸める前)
	DirectX::XMFLOAT4X4 m_gizmoMatrix{};
	SceneViewTools::GizmoOperation m_hoveredOperation = SceneViewTools::GizmoOperation::Translate;

	// 2D (Sprite) の単一選択ギズモ (従来の経路)
	bool               m_wasUsingGizmo = false;
	Entity             m_gizmoEntity   = 0;
	SceneManagerState  m_gizmoStartState = SceneManagerState::Stopped; // ドラッグ開始時のシーン状態
	Vector3            m_gizmoStartPos;
	DirectX::XMFLOAT4  m_gizmoStartRot{0.f, 0.f, 0.f, 1.f};
	Vector3            m_gizmoStartScale{1.f, 1.f, 1.f};

	// クリック選択 / 矩形選択
	bool   m_pickPending = false;
	bool   m_rectDragging = false;
	bool   m_pickDoubleClick = false;
	ImVec2 m_pickStart{};
	ImDrawList* m_viewportDrawList = nullptr;
	bool   m_viewportFocused = false;
	bool   m_viewportHovered = false;

	std::shared_ptr<TextureData> PlayButtonTexture;
	std::shared_ptr<TextureData> PauseButtonTexture;
	std::shared_ptr<TextureData> StopButtonTexture;
	std::shared_ptr<TextureData> StepButtonTexture;
};
