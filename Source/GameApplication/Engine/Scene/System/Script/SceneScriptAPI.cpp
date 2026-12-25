#include "SceneScriptAPI.h"

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <typeindex>

#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "DebugTools/debugSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Registry/componentRegistry.h"

namespace {

uint8_t FindEntity(SceneContext* scene, const char* name, Entity* out){
	if(!scene || !scene->component || !name || !out) return 0;
	for(const Entity entity : scene->component->FindEntitiesWithComponent<NameComponent>()){
		const NameComponent* component = scene->component->GetComponent<NameComponent>(entity);
		if(!component || component->name != name) continue;
		*out = entity;
		return 1;
	}
	return 0;
}

void* GetComponent(SceneContext* scene, Entity entity, const std::type_info* type){
	if(!scene || !scene->component || !scene->entity || !type || !scene->entity->IsAlive(entity)) return nullptr;
	const ComponentTypeID id = scene->component->GetComponentIDByTypeIndex(std::type_index(*type));
	return id == INVALID_COMPONENT_TYPE_ID ? nullptr : scene->component->GetComponentByID(entity, id).data;
}

bool SceneFileExists(SceneContext* scene, const char* path){
	if(!scene || !scene->manager || !scene->manager->sceneManager || !path || !*path) return false;
	std::error_code error;
	if(std::filesystem::is_regular_file(project::PathFromEngineString(path), error)) return true;
	if(scene->manager->debug) scene->manager->debug->LOG_ERROR((std::string("LoadScene: the scene does not exist: ") + path).c_str());
	return false;
}

uint8_t LoadScene(SceneContext* scene, const char* path){
	if(!SceneFileExists(scene, path)) return 0;
	auto next = std::make_shared<Scene>();
	next->ScenePath = path;
	next->SceneName = project::PathToUtf8(project::PathFromEngineString(path).stem());
	scene->manager->sceneManager->DeferredLoadScene(std::move(next));
	return 1;
}

uint8_t LoadSceneInBackground(SceneContext* scene, const char* path){
	if(!SceneFileExists(scene, path)) return 0;
	scene->manager->sceneManager->LoadSceneInBackground(path);
	return 1;
}

float BackgroundLoadProgress(SceneContext* scene){
	if(!scene || !scene->manager || !scene->manager->sceneManager) return -1.0f;
	return scene->manager->sceneManager->BackgroundSceneLoadProgress();
}

} // namespace

const ScriptSceneAPI* ScriptSceneAPI::Table(){
	static const ScriptSceneAPI table = { sizeof(ScriptSceneAPI), &FindEntity, &GetComponent, &LoadScene, &LoadSceneInBackground, &BackgroundLoadProgress };
	return &table;
}
