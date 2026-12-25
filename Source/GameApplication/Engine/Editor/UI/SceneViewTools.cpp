// =======================================================================
//
// SceneViewTools.cpp
//
// 行列は DirectXMath の行ベクトル規約 (p_world = p_local * M)。
// ギズモ行列 G0 (ドラッグ開始時) と現在の G から、ギズモ座標系での変化 D = G * G0^-1 を求める。
// ImGuizmo は 1 回のドラッグで移動・回転・拡大のどれか 1 つしか変えないので、
// D を拡大・回転・平行移動に分解し、それぞれを刻みに丸めてから組み直せる。
//
// =======================================================================
#include "SceneViewTools.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#include "Editor/editorService.h"
#include "Editor/Command/CompositeCommand.h"
#include "Editor/Command/TransformChangeCommand.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/CullingComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/2DspriteRendererComponent.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Physic/physicSystem.h"
#include "Scene/System/Render/Culling/CullingBoundsRuntime.h"
#include "Scene/System/Render/Culling/MeshCullingBoundsProvider.h"
#include "Scene/System/Render/Culling/ModelCullingBoundsProvider.h"
#include "Scene/System/Render/Culling/TerrainCullingBoundsProvider.h"

using namespace DirectX;

namespace SceneViewTools {

namespace {

XMMATRIX Load(const XMFLOAT4X4& matrix){ return XMLoadFloat4x4(&matrix); }

XMFLOAT4X4 Store(FXMMATRIX matrix){
	XMFLOAT4X4 result;
	XMStoreFloat4x4(&result, matrix);
	return result;
}

Vector3 Translation(FXMMATRIX matrix){
	XMFLOAT3 value;
	XMStoreFloat3(&value, matrix.r[3]);
	return Vector3(value.x, value.y, value.z);
}

// 拡大を除いた回転だけの行列。
XMMATRIX RotationOnly(FXMMATRIX matrix){
	XMVECTOR scale, rotation, translation;
	if(!XMMatrixDecompose(&scale, &rotation, &translation, matrix)) return XMMatrixIdentity();
	return XMMatrixRotationQuaternion(XMQuaternionNormalize(rotation));
}

float RoundTo(float value, float step){
	if(!(step > 0.0f)) return value;
	return std::round(value / step) * step;
}

bool SceneUsable(SceneContext* context){
	return context && context->entity && context->component;
}

bool IsSprite(ComponentRegistry* registry, Entity entity){
	return registry->GetComponent<SpriteRendererComponent>(entity) != nullptr;
}

} // namespace

const char* OperationName(GizmoOperation operation){
	switch(operation){
	case GizmoOperation::Universal: return "universal";
	case GizmoOperation::Translate: return "translate";
	case GizmoOperation::Rotate: return "rotate";
	case GizmoOperation::Scale: return "scale";
	}
	return "universal";
}

const char* SpaceName(GizmoSpace space){
	return space == GizmoSpace::Global ? "global" : "local";
}

const char* PivotName(GizmoPivot pivot){
	return pivot == GizmoPivot::Center ? "center" : "pivot";
}

bool ParseOperation(const char* text, GizmoOperation* out){
	if(!text) return false;
	if(std::strcmp(text, "universal") == 0){ *out = GizmoOperation::Universal; return true; }
	if(std::strcmp(text, "translate") == 0 || std::strcmp(text, "move") == 0){ *out = GizmoOperation::Translate; return true; }
	if(std::strcmp(text, "rotate") == 0){ *out = GizmoOperation::Rotate; return true; }
	if(std::strcmp(text, "scale") == 0){ *out = GizmoOperation::Scale; return true; }
	return false;
}

bool ParseSpace(const char* text, GizmoSpace* out){
	if(!text) return false;
	if(std::strcmp(text, "local") == 0){ *out = GizmoSpace::Local; return true; }
	if(std::strcmp(text, "global") == 0 || std::strcmp(text, "world") == 0){ *out = GizmoSpace::Global; return true; }
	return false;
}

bool ParsePivot(const char* text, GizmoPivot* out){
	if(!text) return false;
	if(std::strcmp(text, "pivot") == 0){ *out = GizmoPivot::Pivot; return true; }
	if(std::strcmp(text, "center") == 0){ *out = GizmoPivot::Center; return true; }
	return false;
}

bool ComputeGizmoMatrix(EditorService* editor, const Settings& settings, XMFLOAT4X4* gizmo){
	if(!editor || !gizmo) return false;
	EditorSelection& selection = editor->selection;
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return false;
	ComponentRegistry* registry = context->component;

	const TransformComponent* activeTransform = registry->GetComponent<TransformComponent>(selection.Active());
	if(!activeTransform) return false;
	const XMMATRIX activeWorld = activeTransform->CalculateWorldMatrix(activeTransform, registry);

	Vector3 origin = Translation(activeWorld);
	if(settings.pivot == GizmoPivot::Center){
		// 最上位 Entity のワールド位置の平均。
		Vector3 sum(0.0f, 0.0f, 0.0f);
		int count = 0;
		for(Entity entity : selection.TopLevelEntities()){
			const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
			if(!transform) continue;
			sum += Translation(transform->CalculateWorldMatrix(transform, registry));
			++count;
		}
		if(count > 0) origin = sum / static_cast<float>(count);
	}

	const XMMATRIX rotation = settings.space == GizmoSpace::Local
		? RotationOnly(activeWorld)
		: XMMatrixIdentity();
	*gizmo = Store(rotation * XMMatrixTranslation(origin.x, origin.y, origin.z));
	return true;
}

bool BeginDrag(EditorService* editor, const Settings& settings, GizmoOperation operation, const XMFLOAT4X4& gizmoStart, DragState* drag){
	(void)settings;
	if(!editor || !drag) return false;
	*drag = DragState{};
	EditorSelection& selection = editor->selection;
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return false;
	ComponentRegistry* registry = context->component;

	for(Entity entity : selection.TopLevelEntities()){
		const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		if(!transform) continue;
		DragTarget target;
		target.entity = entity;
		target.startWorld = Store(transform->CalculateWorldMatrix(transform, registry));
		target.startPosition = transform->position;
		target.startRotation = transform->GetRotation();
		target.startScale = transform->scale;
		drag->targets.push_back(target);
	}
	if(drag->targets.empty()) return false;

	const TransformComponent* activeTransform = registry->GetComponent<TransformComponent>(selection.Active());
	drag->activeStartRotation = Store(activeTransform
		? RotationOnly(activeTransform->CalculateWorldMatrix(activeTransform, registry))
		: XMMatrixIdentity());
	drag->active = true;
	drag->context = context;
	drag->startState = editor->sceneManager ? editor->sceneManager->State : SceneManagerState::Stopped;
	drag->lockedOperation = operation;
	drag->gizmoStart = gizmoStart;
	return true;
}

XMFLOAT4X4 ApplyDrag(EditorService* editor, const Settings& settings, const DragState& drag, const XMFLOAT4X4& gizmoNow, bool snap){
	if(!editor || !drag.active || !SceneUsable(drag.context)) return gizmoNow;
	ComponentRegistry* registry = drag.context->component;
	EntityRegistry* entities = drag.context->entity;

	const XMMATRIX gizmoStart = Load(drag.gizmoStart);
	const XMMATRIX gizmoStartInverse = XMMatrixInverse(nullptr, gizmoStart);

	// ギズモ座標系での変化 D (G = D * G0)。
	XMMATRIX delta = Load(gizmoNow) * gizmoStartInverse;
	XMVECTOR deltaScale, deltaRotation, deltaTranslation;
	if(!XMMatrixDecompose(&deltaScale, &deltaRotation, &deltaTranslation, delta)){
		return gizmoNow;
	}
	deltaRotation = XMQuaternionNormalize(deltaRotation);

	if(snap){
		XMFLOAT3 translation, scale;
		XMStoreFloat3(&translation, deltaTranslation);
		XMStoreFloat3(&scale, deltaScale);
		translation.x = RoundTo(translation.x, settings.translateSnap);
		translation.y = RoundTo(translation.y, settings.translateSnap);
		translation.z = RoundTo(translation.z, settings.translateSnap);
		if(settings.scaleSnap > 0.0f){
			scale.x = (std::max)(RoundTo(scale.x, settings.scaleSnap), settings.scaleSnap);
			scale.y = (std::max)(RoundTo(scale.y, settings.scaleSnap), settings.scaleSnap);
			scale.z = (std::max)(RoundTo(scale.z, settings.scaleSnap), settings.scaleSnap);
		}
		deltaTranslation = XMLoadFloat3(&translation);
		deltaScale = XMLoadFloat3(&scale);

		// 回転は軸と角度に分け、角度を刻みに丸める。
		XMVECTOR axis;
		float angle = 0.0f;
		XMQuaternionToAxisAngle(&axis, &angle, deltaRotation);
		if(angle > XM_PI) angle -= XM_2PI;
		const float stepRadians = XMConvertToRadians(settings.rotateSnap);
		const float snapped = RoundTo(angle, stepRadians);
		deltaRotation = (std::fabs(snapped) < 1.0e-6f || XMVector3Equal(XMVector3LengthSq(axis), XMVectorZero()))
			? XMQuaternionIdentity()
			: XMQuaternionRotationAxis(XMVector3Normalize(axis), snapped);
	}

	const XMMATRIX linear = XMMatrixScalingFromVector(deltaScale) * XMMatrixRotationQuaternion(deltaRotation);
	const XMMATRIX deltaSnapped = linear * XMMatrixTranslationFromVector(deltaTranslation);
	const XMMATRIX gizmoResult = deltaSnapped * gizmoStart;

	// ギズモ座標系の平行移動をワールドの向きへ。
	const XMVECTOR worldTranslation = XMVector3TransformNormal(deltaTranslation, RotationOnly(gizmoStart));

	for(const DragTarget& target : drag.targets){
		if(!entities->IsAlive(target.entity)) continue;
		TransformComponent* transform = registry->GetComponent<TransformComponent>(target.entity);
		if(!transform) continue;

		const XMMATRIX startWorld = Load(target.startWorld);
		XMMATRIX newWorld;
		if(settings.pivot == GizmoPivot::Center || drag.targets.size() == 1){
			// 選択全体をギズモと一緒に動かす。
			newWorld = startWorld * gizmoStartInverse * gizmoResult;
		} else{
			// 各オブジェクトが自分の原点を軸に回転・拡大し、平行移動は全員同じ量。
			const Vector3 pivot = Translation(startWorld);
			const XMMATRIX frameRotation = settings.space == GizmoSpace::Local
				? RotationOnly(startWorld)
				: XMMatrixIdentity();
			const XMMATRIX frame = frameRotation * XMMatrixTranslation(pivot.x, pivot.y, pivot.z);
			newWorld = startWorld * XMMatrixInverse(nullptr, frame) * linear * frame *
				XMMatrixTranslationFromVector(worldTranslation);
		}

		// 親のワールド行列を外してローカルへ (親は動いていない)。
		XMMATRIX local = newWorld;
		if(transform->parent){
			if(const TransformComponent* parentTransform = registry->GetComponent<TransformComponent>(transform->parent)){
				const XMMATRIX parentWorld = parentTransform->CalculateWorldMatrix(parentTransform, registry);
				local = newWorld * XMMatrixInverse(nullptr, parentWorld);
			}
		}

		XMVECTOR scale, rotation, translation;
		if(!XMMatrixDecompose(&scale, &rotation, &translation, local)) continue;
		XMFLOAT3 position3, scale3;
		XMFLOAT4 rotation4;
		XMStoreFloat3(&position3, translation);
		XMStoreFloat3(&scale3, scale);
		XMStoreFloat4(&rotation4, XMQuaternionNormalize(rotation));

		// 動かしていない成分は開始時の値のまま (分解の誤差で値が揺れないように)。
		if(drag.lockedOperation == GizmoOperation::Translate){
			transform->position = position3;
			transform->SetRotation(target.startRotation);
			transform->scale = target.startScale;
		} else if(drag.lockedOperation == GizmoOperation::Scale && settings.pivot == GizmoPivot::Pivot){
			transform->position = target.startPosition;
			transform->SetRotation(target.startRotation);
			transform->scale = scale3;
		} else if(drag.lockedOperation == GizmoOperation::Rotate && settings.pivot == GizmoPivot::Pivot){
			transform->position = target.startPosition;
			transform->SetRotation(rotation4);
			transform->scale = target.startScale;
		} else{
			transform->position = position3;
			transform->SetRotation(rotation4);
			transform->scale = scale3;
		}
	}
	return Store(gizmoResult);
}

bool EndDrag(EditorService* editor, DragState* drag){
	if(!editor || !drag || !drag->active) return false;
	const DragState finished = std::move(*drag);
	*drag = DragState{};
	if(!SceneUsable(finished.context)) return false;

	const SceneManagerState state = editor->sceneManager ? editor->sceneManager->State : SceneManagerState::Stopped;
	if(finished.startState != SceneManagerState::Stopped || state != SceneManagerState::Stopped) return false;

	ComponentRegistry* registry = finished.context->component;
	auto composite = std::make_unique<CompositeCommand>(
		finished.targets.size() == 1 ? "トランスフォームを変更" : "トランスフォームを変更 (" + std::to_string(finished.targets.size()) + ")"
	);
	for(const DragTarget& target : finished.targets){
		if(!finished.context->entity->IsAlive(target.entity)) continue;
		TransformComponent* transform = registry->GetComponent<TransformComponent>(target.entity);
		if(!transform) continue;
		const XMFLOAT4& rotation = transform->GetRotation();
		const bool unchanged = transform->position == target.startPosition &&
			transform->scale == target.startScale &&
			rotation.x == target.startRotation.x && rotation.y == target.startRotation.y &&
			rotation.z == target.startRotation.z && rotation.w == target.startRotation.w;
		if(unchanged) continue;
		composite->Add(std::make_unique<TransformChangeCommand>(
			finished.context, target.entity,
			target.startPosition, target.startRotation, target.startScale,
			transform->position, transform->GetRotation(), transform->scale
		));
	}
	if(composite->Empty()) return false;
	// 値は適用済みなので Push (Execute しない)。
	editor->commandManager.Push(std::move(composite));
	return true;
}

bool ApplyDelta(
	EditorService* editor,
	const Settings& settings,
	const Vector3& translation,
	const Vector3& rotationDegrees,
	const Vector3& scale,
	bool snap
){
	XMFLOAT4X4 gizmoStart;
	if(!ComputeGizmoMatrix(editor, settings, &gizmoStart)) return false;

	const bool translates = translation.x != 0.0f || translation.y != 0.0f || translation.z != 0.0f;
	const bool rotates = rotationDegrees.x != 0.0f || rotationDegrees.y != 0.0f || rotationDegrees.z != 0.0f;
	const bool scales = scale.x != 1.0f || scale.y != 1.0f || scale.z != 1.0f;
	GizmoOperation operation = GizmoOperation::Universal;
	if(translates && !rotates && !scales) operation = GizmoOperation::Translate;
	if(!translates && rotates && !scales) operation = GizmoOperation::Rotate;
	if(!translates && !rotates && scales) operation = GizmoOperation::Scale;

	DragState drag;
	if(!BeginDrag(editor, settings, operation, gizmoStart, &drag)) return false;

	const XMMATRIX delta =
		XMMatrixScaling(scale.x, scale.y, scale.z) *
		XMMatrixRotationRollPitchYaw(
			XMConvertToRadians(rotationDegrees.x),
			XMConvertToRadians(rotationDegrees.y),
			XMConvertToRadians(rotationDegrees.z)
		) *
		XMMatrixTranslation(translation.x, translation.y, translation.z);
	const XMFLOAT4X4 gizmoNow = Store(delta * Load(gizmoStart));
	ApplyDrag(editor, settings, drag, gizmoNow, snap);
	EndDrag(editor, &drag);
	return true;
}

bool EntityWorldBounds(ComponentRegistry* registry, Entity entity, EntityAABB* bounds){
	const TransformComponent* transform = registry ? registry->GetComponent<TransformComponent>(entity) : nullptr;
	if(!transform || !bounds || IsSprite(registry, entity)) return false;
	const CullingComponent* culling = registry->GetComponent<CullingComponent>(entity);
	if(culling && culling->boundsValid && culling->worldBounds.IsValid()){
		*bounds = culling->worldBounds;
		return true;
	}

	EntityAABB local;
	bool found = false;
	if(const ModelRendererComponent* renderer = registry->GetComponent<ModelRendererComponent>(entity); renderer && renderer->model){
		// 頂点を全部見るので、モデルごとに 1 度だけ計算する。
		static std::unordered_map<std::uint64_t, std::pair<bool, EntityAABB>> known;
		if(known.size() > 4096) known.clear();
		const std::uint64_t key = ModelCullingBoundsProvider::MakeSourceRevision(*renderer) * 31 + renderer->model->GetGeometryRevision();
		const auto [entry, inserted] = known.try_emplace(key);
		if(inserted){
			for(const ModelMeshGeometryCpuData& mesh : renderer->model->MeshGeometry){
				for(const VERTEX_3D& vertex : mesh.vertices){
					ModelCullingBoundsProvider::ExpandBounds(entry->second.second, entry->second.first,
						Vector3(vertex.Position.x, vertex.Position.y, vertex.Position.z));
				}
			}
		}
		found = entry->second.first;
		local = entry->second.second;
	}
	if(const MeshRendererComponent* mesh = found ? nullptr : registry->GetComponent<MeshRendererComponent>(entity)){
		found = MeshCullingBoundsProvider::TryBuildLocalBounds(*mesh, local);
	}
	if(const TerrainComponent* terrain = found ? nullptr : registry->GetComponent<TerrainComponent>(entity)){
		found = TerrainCullingBoundsProvider::TryBuildLocalBounds(*terrain, local);
	}
	if(!found) return false;
	*bounds = CullingBoundsRuntime::TransformBounds(local, transform->CalculateWorldMatrix(transform, registry));
	return bounds->IsValid();
}

namespace {

// root と子孫を順に渡す。親子が循環していても止まる。
template<class Visit>
void ForEachInHierarchy(ComponentRegistry* registry, std::vector<Entity> stack, Visit&& visit){
	std::unordered_set<uint32_t> visited;
	while(!stack.empty() && visited.size() < 100000){
		const Entity entity = stack.back();
		stack.pop_back();
		if(!visited.insert(entity.GetIndex()).second) continue;
		const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
		if(!transform) continue;
		visit(entity, *transform);
		for(Entity child : transform->children) stack.push_back(child);
	}
}

void Include(EntityAABB& total, bool& any, const EntityAABB& part){
	ModelCullingBoundsProvider::ExpandBounds(total, any, part.min);
	ModelCullingBoundsProvider::ExpandBounds(total, any, part.max);
}

} // namespace

bool HierarchyWorldBounds(ComponentRegistry* registry, Entity root, EntityAABB* bounds){
	bool any = false;
	ForEachInHierarchy(registry, { root }, [&](Entity entity, const TransformComponent&){
		EntityAABB part;
		if(EntityWorldBounds(registry, entity, &part)) Include(*bounds, any, part);
	});
	if(any) return true;
	if(const TransformComponent* transform = registry->GetComponent<TransformComponent>(root)){
		bounds->min = bounds->max = Translation(transform->CalculateWorldMatrix(transform, registry));
	}
	return false;
}

namespace {

// 停止中は物理の形が無いので、モデルの三角形へ真下に線を下ろす。骨で動くモデルは見ない。
bool ModelGroundBelow(ComponentRegistry* registry, const std::vector<Entity>& entities, const std::unordered_set<uint32_t>& own, const Vector3& origin, float* height){
	bool found = false;
	for(const Entity entity : entities){
		if(own.contains(entity.GetIndex())) continue;
		const ModelRendererComponent* renderer = registry->GetComponent<ModelRendererComponent>(entity);
		const TransformComponent* transform = renderer ? registry->GetComponent<TransformComponent>(entity) : nullptr;
		EntityAABB bounds;
		if(!transform || !renderer->model || !renderer->model->AiScene || ModelCullingBoundsProvider::HasSkinnedMesh(*renderer->model->AiScene) || !EntityWorldBounds(registry, entity, &bounds)) continue;
		if(origin.x < bounds.min.x || origin.x > bounds.max.x || origin.z < bounds.min.z || origin.z > bounds.max.z || bounds.min.y > origin.y || (found && bounds.max.y <= *height)) continue;
		const XMMATRIX world = transform->CalculateWorldMatrix(transform, registry);
		const aiScene& scene = *renderer->model->AiScene;
		for(unsigned int m = 0; m < scene.mNumMeshes; ++m){
			const aiMesh* mesh = scene.mMeshes[m];
			if(!mesh || !mesh->HasPositions()) continue;
			std::vector<XMFLOAT3> points(mesh->mNumVertices);
			for(unsigned int i = 0; i < mesh->mNumVertices; ++i){
				const Vector3 local = ModelCullingBoundsProvider::ToRenderPosition(mesh->mVertices[i], renderer->model->isBlender);
				XMStoreFloat3(&points[i], XMVector3TransformCoord(XMVectorSet(local.x, local.y, local.z, 1.0f), world));
			}
			for(unsigned int f = 0; f < mesh->mNumFaces; ++f){
				const aiFace& face = mesh->mFaces[f];
				if(face.mNumIndices != 3) continue;
				const XMFLOAT3 &a = points[face.mIndices[0]], &b = points[face.mIndices[1]], &c = points[face.mIndices[2]];
				const float area = (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
				if(std::fabs(area) < 1.0e-9f) continue;
				const float u = ((origin.x - a.x) * (c.z - a.z) - (c.x - a.x) * (origin.z - a.z)) / area;
				const float v = ((b.x - a.x) * (origin.z - a.z) - (origin.x - a.x) * (b.z - a.z)) / area;
				if(u < 0.0f || v < 0.0f || u + v > 1.0f) continue;
				const float y = a.y + (b.y - a.y) * u + (c.y - a.y) * v;
				if(y > origin.y || (found && y <= *height)) continue;
				*height = y;
				found = true;
			}
		}
	}
	return found;
}

} // namespace

std::size_t SnapSelectionToGround(EditorService* editor){
	if(!editor || !editor->sceneManager) return 0;
	EditorSelection& selection = editor->selection;
	SceneContext* context = selection.Context();
	SystemRegistry* systems = editor->sceneManager->GetSystemRegistry();
	const PhysicSystem* physics = systems ? systems->GetSystem<PhysicSystem>() : nullptr;
	if(!SceneUsable(context) || selection.Empty()) return 0;
	ComponentRegistry* registry = context->component;
	const std::vector<Entity> entities(context->entity->GetAllAlive().begin(), context->entity->GetAllAlive().end());

	auto composite = std::make_unique<CompositeCommand>("床に置く");
	for(Entity root : selection.TopLevelEntities()){
		TransformComponent* transform = registry->GetComponent<TransformComponent>(root);
		if(!transform || IsSprite(registry, root)) continue;
		EntityAABB bounds;
		HierarchyWorldBounds(registry, root, &bounds);
		std::unordered_set<uint32_t> own;
		ForEachInHierarchy(registry, { root }, [&](Entity entity, const TransformComponent&){ own.insert(entity.GetIndex()); });

		// 上端から下ろすので、床に埋まっている物は床の上まで上がる。
		const Vector3 origin((bounds.min.x + bounds.max.x) * 0.5f, bounds.max.y + 0.01f, (bounds.min.z + bounds.max.z) * 0.5f);
		std::vector<PhysicsQueryHit> hits;
		if(physics) physics->RaycastAll(origin, Vector3(0.0f, -1.0f, 0.0f), 10000.0f, hits);
		const auto ground = std::find_if(hits.begin(), hits.end(), [&](const PhysicsQueryHit& hit){
			return hit.normal.y > 0.0f && !(hit.entity.GetScene() == context && own.contains(hit.entity.GetEntityID().GetIndex()));
		});
		float height = ground == hits.end() ? 0.0f : ground->point.y;
		if(float seen = 0.0f; ModelGroundBelow(registry, entities, own, origin, &seen)) height = ground == hits.end() ? seen : (std::max)(height, seen);
		else if(ground == hits.end()) continue;
		const float offset = height - bounds.min.y;
		if(std::fabs(offset) < 1.0e-4f) continue;

		// 世界の上下の移動を、親の座標へ直す。
		XMVECTOR move = XMVectorSet(0.0f, offset, 0.0f, 0.0f);
		if(const TransformComponent* parent = transform->parent ? registry->GetComponent<TransformComponent>(transform->parent) : nullptr){
			move = XMVector3TransformNormal(move, XMMatrixInverse(nullptr, parent->CalculateWorldMatrix(parent, registry)));
		}
		const Vector3 target = transform->position + Vector3(XMVectorGetX(move), XMVectorGetY(move), XMVectorGetZ(move));
		composite->Add(std::make_unique<TransformChangeCommand>(context, root,
			transform->position, transform->GetRotation(), transform->scale,
			target, transform->GetRotation(), transform->scale));
	}
	const std::size_t count = composite->Size();
	if(count > 0) editor->commandManager.Execute(std::move(composite));
	return count;
}

bool ComputeSelectionBounds(EditorService* editor, Vector3* center, float* radius){
	if(!editor || !center || !radius) return false;
	EditorSelection& selection = editor->selection;
	SceneContext* context = selection.Context();
	if(!SceneUsable(context) || selection.Empty()) return false;
	ComponentRegistry* registry = context->component;

	bool any = false;
	EntityAABB total;
	ForEachInHierarchy(registry, selection.Entities(), [&](Entity entity, const TransformComponent& transform){
		if(IsSprite(registry, entity)) return;
		EntityAABB part;
		if(!EntityWorldBounds(registry, entity, &part)) part.min = part.max = Translation(transform.CalculateWorldMatrix(&transform, registry));
		Include(total, any, part);
	});
	if(!any) return false;

	*center = (total.min + total.max) * 0.5f;
	*radius = (std::max)((total.max - total.min).length() * 0.5f, 0.5f);
	return true;
}

Vector3 FramePosition(const Vector3& center, float radius, const Vector3& cameraFront, float verticalFov, float aspect){
	const float safeAspect = aspect > 0.01f ? aspect : 1.0f;
	const float horizontalFov = 2.0f * std::atan(std::tan(verticalFov * 0.5f) * safeAspect);
	const float fov = (std::min)(verticalFov, horizontalFov);
	// 境界球が視錐台に接する距離に少し余白を足す。
	const float distance = radius / std::sin(fov * 0.5f) * 1.1f;
	Vector3 front = cameraFront.normalize();
	if(front.length() < 0.5f) front = Vector3(0.0f, 0.0f, 1.0f);
	return center - front * distance;
}

XMMATRIX EditorViewMatrix(const Vector3& position, const Vector3& rotationEuler){
	TransformComponent camera;
	camera.position = position;
	camera.SetRotationEuler(rotationEuler);
	return XMMatrixLookAtLH(
		position.ToXMVECTOR(),
		(position + camera.front()).ToXMVECTOR(),
		XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
	);
}

XMMATRIX EditorProjectionMatrix(float aspect){
	return XMMatrixPerspectiveFovLH(kEditorCameraFov, aspect > 0.01f ? aspect : 1.0f, kEditorCameraNear, kEditorCameraFar);
}

RectSelectResult EntitiesInRect(
	EditorService* editor,
	const XMMATRIX& viewProjection,
	const Vector2& viewportSize,
	const Vector2& rectMin,
	const Vector2& rectMax
){
	RectSelectResult best;
	if(!editor || !editor->sceneManager || viewportSize.x <= 0.0f || viewportSize.y <= 0.0f) return best;

	SceneContext* preferred = editor->selection.Context();
	for(auto& scenePair : editor->sceneManager->GetActiveScenes()){
		if(!scenePair.second) continue;
		SceneContext* context = scenePair.second->GetSceneContext();
		if(!SceneUsable(context)) continue;
		ComponentRegistry* registry = context->component;

		RectSelectResult result;
		result.context = context;
		std::vector<Entity> alive(context->entity->GetAllAlive().begin(), context->entity->GetAllAlive().end());
		std::sort(alive.begin(), alive.end());
		for(Entity entity : alive){
			const TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
			if(!transform || IsSprite(registry, entity)) continue;

			Vector3 point;
			if(EntityAABB bounds; EntityWorldBounds(registry, entity, &bounds)){
				point = (bounds.min + bounds.max) * 0.5f;
			} else{
				point = Translation(transform->CalculateWorldMatrix(transform, registry));
			}

			const XMVECTOR clip = XMVector4Transform(XMVectorSet(point.x, point.y, point.z, 1.0f), viewProjection);
			const float w = XMVectorGetW(clip);
			if(w <= kEditorCameraNear) continue; // カメラの後ろ
			const float ndcX = XMVectorGetX(clip) / w;
			const float ndcY = XMVectorGetY(clip) / w;
			const float pixelX = (ndcX * 0.5f + 0.5f) * viewportSize.x;
			const float pixelY = (0.5f - ndcY * 0.5f) * viewportSize.y;
			if(pixelX < rectMin.x || pixelX > rectMax.x || pixelY < rectMin.y || pixelY > rectMax.y) continue;
			result.entities.push_back(entity);
		}

		if(result.entities.empty()) continue;
		if(context == preferred) return result;
		if(result.entities.size() > best.entities.size()) best = std::move(result);
	}
	return best;
}

} // namespace SceneViewTools
