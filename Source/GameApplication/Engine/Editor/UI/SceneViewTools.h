// =======================================================================
//
// SceneViewTools.h
//
// シーンビューの操作 (ISSUE-055): ギズモの設定 (操作・空間・ピボット・スナップ・グリッド)、
// 複数選択をまとめて動かす計算、Frame Selected の計算、矩形選択の投影。
// ViewWindow と自動化 API が同じ関数を使う。
//
// =======================================================================
#pragma once

#include <vector>

#include <DirectXMath.h>

#include <Backends/myVector2.h>
#include <Backends/myVector3.h>

#include "Entity/Entity.h"
#include "Scene/Component/CullingComponent.h"
#include "Scene/sceneManager.h"

class EditorService;
class ComponentRegistry;
struct SceneContext;

namespace SceneViewTools {

enum class GizmoOperation { Universal, Translate, Rotate, Scale };
enum class GizmoSpace { Local, Global };
// Center: 選択の中心を軸に動かす。Pivot: 各オブジェクトがそれぞれの原点を軸に回転・拡大する。
enum class GizmoPivot { Center, Pivot };

struct Settings {
	GizmoOperation operation = GizmoOperation::Universal;
	GizmoSpace space = GizmoSpace::Local;
	GizmoPivot pivot = GizmoPivot::Pivot;

	// スナップ。snapEnabled が false でも Ctrl を押している間だけ有効になる。
	bool snapEnabled = false;
	float translateSnap = 0.25f; // ワールド単位
	float rotateSnap = 15.0f;    // 度
	float scaleSnap = 0.1f;      // 倍率の刻み

	bool showGrid = true;
	float gridSpacing = 1.0f;
};

const char* OperationName(GizmoOperation operation);
const char* SpaceName(GizmoSpace space);
const char* PivotName(GizmoPivot pivot);
bool ParseOperation(const char* text, GizmoOperation* out);
bool ParseSpace(const char* text, GizmoSpace* out);
bool ParsePivot(const char* text, GizmoPivot* out);

// ギズモの 1 回のドラッグ。開始時の各 Entity の状態を持ち、毎 Frame 開始時からの差分で計算する。
struct DragTarget {
	Entity entity{};
	DirectX::XMFLOAT4X4 startWorld{};
	Vector3 startPosition;
	DirectX::XMFLOAT4 startRotation{ 0.0f, 0.0f, 0.0f, 1.0f };
	Vector3 startScale{ 1.0f, 1.0f, 1.0f };
};

struct DragState {
	bool active = false;
	SceneContext* context = nullptr;
	SceneManagerState startState = SceneManagerState::Stopped;
	GizmoOperation lockedOperation = GizmoOperation::Translate;
	DirectX::XMFLOAT4X4 gizmoStart{};
	// Active Entity の開始時のワールド回転 (Pivot + Local で平行移動の向きに使う)
	DirectX::XMFLOAT4X4 activeStartRotation{};
	std::vector<DragTarget> targets;
};

// 選択から求めたギズモの行列 (拡大なし)。選択が無ければ false。
bool ComputeGizmoMatrix(EditorService* editor, const Settings& settings, DirectX::XMFLOAT4X4* gizmo);

// ドラッグ開始。選択の最上位 Entity (祖先が選択されていないもの) を対象にする。
bool BeginDrag(EditorService* editor, const Settings& settings, GizmoOperation operation, const DirectX::XMFLOAT4X4& gizmoStart, DragState* drag);

// ギズモの現在の行列から各 Entity の Transform を更新する (コマンドは積まない)。
// snap が true なら、ギズモ座標系での移動・回転・拡大を設定の刻みに丸める。
// 丸めたあとのギズモ行列を返す。
DirectX::XMFLOAT4X4 ApplyDrag(EditorService* editor, const Settings& settings, const DragState& drag, const DirectX::XMFLOAT4X4& gizmoNow, bool snap);

// ドラッグ終了。変化があれば 1 つの合成コマンド (TransformChangeCommand の集まり) を Undo に積む。
// Edit 中 (Stopped) に始まり Stopped のまま終わったときだけ積む。積んだら true。
bool EndDrag(EditorService* editor, DragState* drag);

// ギズモ座標系での変化 (平行移動・回転 (度、XYZ オイラー)・拡大) を選択に適用する。
// 自動化 API 用。1 回の Undo で戻る。
bool ApplyDelta(
	EditorService* editor,
	const Settings& settings,
	const Vector3& translation,
	const Vector3& rotationDegrees,
	const Vector3& scale,
	bool snap
);

// entity だけの (子孫を含まない) 世界座標の境界。形を持たなければ false。
// CullingComponent の境界があればそれを、無ければモデルや Mesh の頂点から求める。
bool EntityWorldBounds(ComponentRegistry* registry, Entity entity, EntityAABB* bounds);
// root と子孫をまとめた境界。形が 1 つも無ければ false (bounds は root の位置の点)。
bool HierarchyWorldBounds(ComponentRegistry* registry, Entity root, EntityAABB* bounds);

// 選択中の Entity を、真下にある当たり判定の上に置く。1 回の Undo で戻る。動かした数を返す。
std::size_t SnapSelectionToGround(EditorService* editor);

// 選択 (と子孫) の境界球。形の無い物は位置の点を使う。
bool ComputeSelectionBounds(EditorService* editor, Vector3* center, float* radius);

// カメラの向きを保ったまま、境界球が画面に収まる位置を返す。
Vector3 FramePosition(const Vector3& center, float radius, const Vector3& cameraFront, float verticalFov, float aspect);

// エディタカメラの View / Projection (RenderSystem::EditorView と同じ設定)。
inline constexpr float kEditorCameraFov = DirectX::XM_PIDIV4;
inline constexpr float kEditorCameraNear = 0.01f;
inline constexpr float kEditorCameraFar = 1000.0f;
DirectX::XMMATRIX EditorViewMatrix(const Vector3& position, const Vector3& rotationEuler);
DirectX::XMMATRIX EditorProjectionMatrix(float aspect);

// 矩形 (ビューポート内の画素、左上原点) に投影位置が入る Entity。選択中の Scene を優先する。
struct RectSelectResult {
	SceneContext* context = nullptr;
	std::vector<Entity> entities;
};
RectSelectResult EntitiesInRect(
	EditorService* editor,
	const DirectX::XMMATRIX& viewProjection,
	const Vector2& viewportSize,
	const Vector2& rectMin,
	const Vector2& rectMax
);

} // namespace SceneViewTools
