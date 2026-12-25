// =======================================================================
//
// ScenePlacement.cpp
//
// =======================================================================
#include "ScenePlacement.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include <DirectXMath.h>

#include "Assets/AssetDatabase.h"
#include "Editor/editorService.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"
#include "Editor/Command/ComponentCommand.h"
#include "Editor/Command/ComponentYamlChangeCommand.h"
#include "Editor/Command/EntityCommand.h"
#include "Editor/Command/PrefabCommand.h"
#include "Editor/UI/SceneViewTools.h"
#include "Project/ProjectAssetPaths.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"

using namespace DirectX;

namespace ScenePlacement {

namespace {

// 上向きを normal に合わせ、底が面に付く位置へ動かす。
void RestOn(SceneContext* context, Entity entity, const Surface& surface, bool align, float grid){
	ComponentRegistry* registry = context->component;
	TransformComponent* transform = registry->GetComponent<TransformComponent>(entity);
	if(!transform) return;
	const XMVECTOR normal = XMVector3Normalize(surface.normal.ToXMVECTOR());
	const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);

	// 傾けた後の世界の軸で測ると箱が膨らむので、底の深さは傾ける前の向きで測る。
	transform->position = Vector3(0.0f, 0.0f, 0.0f);
	EntityAABB bounds;
	SceneViewTools::HierarchyWorldBounds(registry, entity, &bounds);
	const float depth = bounds.min.y;

	XMVECTOR direction = up;
	if(align){
		const XMVECTOR axis = XMVector3Cross(up, normal);
		const float cosine = std::clamp(XMVectorGetX(XMVector3Dot(up, normal)), -1.0f, 1.0f);
		if(XMVectorGetX(XMVector3LengthSq(axis)) > 1.0e-8f){
			XMFLOAT4 rotation;
			XMStoreFloat4(&rotation, XMQuaternionMultiply(transform->rotationVector(), XMQuaternionRotationAxis(axis, std::acos(cosine))));
			transform->SetRotation(rotation);
			direction = normal;
		} else if(cosine < 0.0f){
			XMFLOAT4 rotation;
			XMStoreFloat4(&rotation, XMQuaternionMultiply(transform->rotationVector(), XMQuaternionRotationAxis(XMVectorSet(1, 0, 0, 0), XM_PI)));
			transform->SetRotation(rotation);
			direction = normal;
		}
	}
	const XMVECTOR position = surface.position.ToXMVECTOR() - direction * depth;
	transform->position = Vector3(XMVectorGetX(position), XMVectorGetY(position), XMVectorGetZ(position));
	if(grid > 0.0f){
		transform->position.x = std::round(transform->position.x / grid) * grid;
		transform->position.z = std::round(transform->position.z / grid) * grid;
	}
}

// Component の 1 項目だけを変える。無ければその項目で追加する。
void SetField(EditorService* editor, SceneContext* context, Entity entity, const std::string& component, const char* field, const std::string& value){
	ComponentRegistry* registry = context->component;
	const ComponentTypeID typeID = registry->GetComponentIDByName(component);
	if(const ComponentView view = registry->GetComponentByID(entity, typeID)){
		const YAML::Node before = registry->EncodeComponent(view);
		YAML::Node after = YAML::Clone(before);
		after[field] = value;
		// 別のグラフになるので、前のグラフの変数の値は残さない。
		after.remove("GraphValues");
		after.remove("GraphImages");
		editor->commandManager.Execute(std::make_unique<ComponentYamlChangeCommand>(context, entity, typeID, before, after));
		return;
	}
	YAML::Node values;
	values[field] = value;
	editor->commandManager.Execute(std::make_unique<ComponentAddCommand>(context, entity, component,
		[registry, component, values](Entity target){ registry->CreateFromYAML(component, target, values); }));
}

} // namespace

Kind KindOf(const std::filesystem::path& path){
	std::wstring extension = path.extension().wstring();
	std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
	if(extension == L".prefab") return Kind::Prefab;
	if(extension == L".matgraph") return Kind::MaterialGraph;
	for(const wchar_t* model : { L".fbx", L".obj", L".glb", L".gltf", L".vrm", L".dae" }) if(extension == model) return Kind::Model;
	for(const wchar_t* image : { L".png", L".tga", L".jpg", L".jpeg", L".bmp", L".dds", L".hdr" }) if(extension == image) return Kind::Texture;
	return Kind::None;
}

const char* Describe(EditorService* editor, const std::filesystem::path& path, const Surface& surface){
	(void)editor;
	switch(KindOf(path)){
	case Kind::Model: return "ここにモデルを置く (Shift: 面の向きに合わせる)";
	case Kind::Prefab: return "ここに Prefab を置く (Shift: 面の向きに合わせる)";
	case Kind::Texture: return surface.entity ? "この物の画像にする" : nullptr;
	case Kind::MaterialGraph: return surface.entity ? "この物の材質グラフにする" : nullptr;
	case Kind::None: break;
	}
	return nullptr;
}

Entity Place(EditorService* editor, const std::string& path, const Surface& surface, bool alignToSurface, float grid, std::string* error){
	std::string ignored;
	if(!error) error = &ignored;
	SceneContext* context = surface.context;
	if(!editor || !context || !context->component || !context->entity){
		*error = "置く先の Scene がありません";
		return {};
	}
	if(!editor->sceneManager || editor->sceneManager->State != SceneManagerState::Stopped){
		*error = "再生中は置けません。停止してから置いてください";
		return {};
	}
	const std::filesystem::path file = project::PathFromEngineString(path);
	std::string asset = path;
	if(const assets::AssetDatabase* database = assets::ActiveAssetDatabase()) asset = database->ToLogicalPath(path).value_or(path);

	const Kind kind = KindOf(file);
	if(kind == Kind::Prefab){
		// コマンドの写しは置く前に取られるので、Redo でも同じ位置へ動かす。
		struct Placed { Entity entity{}; Vector3 position; XMFLOAT4 rotation{}; };
		const auto placed = std::make_shared<Placed>();
		editor->commandManager.Execute(std::make_unique<PrefabInstantiateCommand>(context, asset, false,
			[placed, editor, surface, alignToSurface, grid](EntityRef reference){
				TransformComponent* transform = reference ? reference.GetScene()->component->GetComponent<TransformComponent>(reference.GetEntityID()) : nullptr;
				if(!transform) return;
				if(!placed->entity){
					RestOn(reference.GetScene(), reference.GetEntityID(), surface, alignToSurface, grid);
					placed->position = transform->position;
					placed->rotation = transform->GetRotation();
				}
				transform->position = placed->position;
				transform->SetRotation(placed->rotation);
				placed->entity = reference.GetEntityID();
				editor->selection.Select(reference.GetScene(), reference.GetEntityID());
			}));
		if(!placed->entity) *error = "Prefab を置けません: " + path;
		return placed->entity;
	}
	if(kind == Kind::Model){
		const Entity entity = context->entity->Create();
		YAML::Node name, model;
		name["Name"] = project::PathToUtf8(file.stem());
		model["FilePath"] = asset;
		context->component->CreateFromYAML("NameComponent", entity, name);
		context->component->CreateFromYAML("TransformComponent", entity, YAML::Node(YAML::NodeType::Map));
		context->component->CreateFromYAML("ModelRendererComponent", entity, model);
		context->component->CreateFromYAML("CullingComponent", entity, YAML::Node(YAML::NodeType::Map));
		const ModelRendererComponent* renderer = context->component->GetComponent<ModelRendererComponent>(entity);
		if(!renderer || !renderer->model){
			EntityCommandHelper::DestroyRecursive(entity, context);
			*error = "モデルを読めません: " + path;
			return {};
		}
		RestOn(context, entity, surface, alignToSurface, grid);
		editor->commandManager.Push(std::make_unique<EntityRecreateCommand>(context, entity, "モデルを置く: " + name["Name"].as<std::string>()));
		editor->selection.Select(context, entity);
		return entity;
	}
	if(kind == Kind::Texture || kind == Kind::MaterialGraph){
		if(!surface.entity || !context->entity->IsAlive(surface.entity)){
			*error = "画像と材質グラフは、物の上に落としてください";
			return {};
		}
		if(kind == Kind::Texture) SetField(editor, context, surface.entity, "TextureComponent", "FilePath", asset);
		else SetField(editor, context, surface.entity, "MaterialComponent", "Graph", asset);
		editor->selection.Select(context, surface.entity);
		return surface.entity;
	}
	*error = "この種類は、画面には置けません: " + path;
	return {};
}

} // namespace ScenePlacement
