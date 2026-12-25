// =======================================================================
//
// PlayerScene.cpp
//
// =======================================================================
#include "Player/PlayerScene.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <yaml-cpp/yaml.h>

namespace player {
namespace {

float F(const YAML::Node& node, const char* key, float fallback){
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	try { return value.as<float>(); } catch(...) { return fallback; }
}
int I(const YAML::Node& node, const char* key, int fallback){
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	try { return value.as<int>(); } catch(...) {
		try { return value.as<bool>() ? 1 : 0; } catch(...) { return fallback; }
	}
}
bool B(const YAML::Node& node, const char* key, bool fallback){
	const YAML::Node value = node[key];
	if(!value || !value.IsScalar()) return fallback;
	try { return value.as<bool>(); } catch(...) {
		try { return value.as<int>() != 0; } catch(...) { return fallback; }
	}
}
std::string S(const YAML::Node& node, const char* key){
	const YAML::Node value = node[key];
	return value && value.IsScalar() ? value.Scalar() : std::string{};
}
Float3 V3(const YAML::Node& node, const char* key, Float3 fallback){
	const YAML::Node value = node[key];
	if(!value) return fallback;
	if(value.IsMap()) return { F(value, "x", fallback.x), F(value, "y", fallback.y), F(value, "z", fallback.z) };
	if(value.IsSequence() && value.size() >= 3) return { value[0].as<float>(), value[1].as<float>(), value[2].as<float>() };
	return fallback;
}
Float4 V4(const YAML::Node& node, const char* key, Float4 fallback){
	const YAML::Node value = node[key];
	if(!value) return fallback;
	if(value.IsMap()) return { F(value, "x", fallback.x), F(value, "y", fallback.y), F(value, "z", fallback.z), F(value, "w", fallback.w) };
	if(value.IsSequence() && value.size() >= 4) return { value[0].as<float>(), value[1].as<float>(), value[2].as<float>(), value[3].as<float>() };
	return fallback;
}

// TextureComponent::ResolveUVMatrixBuffer と同じ契約 (AnimationNum の Slice 選択込み)。
Float4 ResolveUV(float sliceX, float sliceY, int frame){
	Float4 uv{ 0, 0, 1, 1 };
	if(sliceX <= 0 || sliceY <= 0) return uv;
	auto count = [](float v){ return v >= 1.0f ? std::max(1, static_cast<int>(std::floor(v + 0.0001f))) : 1; };
	const int columns = count(sliceX), rows = count(sliceY);
	const int safe = std::clamp(frame, 0, std::max(0, columns * rows - 1));
	const float spanX = 1.0f / sliceX, spanY = 1.0f / sliceY;
	if(sliceX >= 1.0f){ uv.x = (safe % columns) * spanX; uv.z = uv.x + spanX; } else { uv.x = 0; uv.z = spanX; }
	if(sliceY >= 1.0f){ uv.y = (safe / columns) * spanY; uv.w = uv.y + spanY; } else { uv.y = 0; uv.w = spanY; }
	return uv;
}

struct EntityData {
	int id = 0;
	int parent = 0;
	Matrix local;
	Float3 position;
	Float4 rotation{ 0, 0, 0, 1 };
	Float3 scale{ 1, 1, 1 };
	std::optional<SceneObject> object;
	std::optional<SceneEffect> effect;
	std::optional<SceneAudioSource> audio;
	std::optional<SceneCamera> camera;
	std::optional<SceneDirectionalLight> light;
};

} // namespace

std::optional<PlayerScene> LoadPlayerScene(std::string_view yamlText, std::string* error, const assets::GuidToPath& guids, assets::ReferenceStats* references){
	YAML::Node root;
	try { root = YAML::Load(std::string(yamlText)); }
	catch(const std::exception& exception){
		if(error) *error = exception.what();
		return std::nullopt;
	}
	const YAML::Node entities = root["Entities"];
	if(!entities || !entities.IsSequence()){
		if(error) *error = "scene has no Entities list";
		return std::nullopt;
	}
	{
		assets::ReferenceStats stats = assets::ResolveAssetReferences(entities, guids);
		if(references) *references = std::move(stats);
	}
	PlayerScene scene;
	std::vector<EntityData> list;
	// ISSUE-064: Portable Player は LOD 選択を持たないので、LODGroup の Level 1 以降の Renderer を描かず Level 0 だけ描く。
	std::unordered_set<int> lodHiddenRenderers;
	for(const YAML::Node& entityNode : entities){
		EntityData entity;
		entity.id = I(entityNode, "Entity", 0);
		std::string name;
		bool hasModel = false, hasEnvironment = false;
		SceneObject object;
		const YAML::Node components = entityNode["Components"];
		if(components && components.IsSequence()){
			for(const YAML::Node& component : components){
				const std::string type = S(component, "Component");
				if(type == "NameComponent"){
					name = S(component, "Name");
				} else if(type == "TransformComponent"){
					entity.position = V3(component, "Position", {});
					entity.rotation = V4(component, "Rotation", { 0, 0, 0, 1 });
					const Float3 scale = V3(component, "Scale", { 1, 1, 1 });
					entity.scale = scale;
					entity.parent = I(component, "Parent", 0);
					entity.local = Multiply(Multiply(Scaling(scale),
						RotationQuaternion(entity.rotation.x, entity.rotation.y, entity.rotation.z, entity.rotation.w)),
						Translation(entity.position));
				} else if(type == "CameraComponent"){
					SceneCamera camera;
					camera.lockToTarget = B(component, "isLock", false);
					camera.target = V3(component, "Target", {});
					camera.nearZ = F(component, "NearClip", 0.1f);
					camera.farZ = F(component, "FarClip", 1000.0f);
					camera.fovY = F(component, "FOV", 1.0f);
					entity.camera = camera;
				} else if(type == "LightComponent"){
					const int lightType = I(component, "LightType", 0);
					if(B(component, "Enable", true) && (lightType == 1 || lightType == 4)){
						SceneDirectionalLight light;
						const Float4 direction = V4(component, "Direction", { 0, -1, 0, 0 });
						light.direction = Normalize({ direction.x, direction.y, direction.z });
						const Float4 diffuse = V4(component, "Diffuse", { 1, 1, 1, 1 });
						const Float4 ambient = V4(component, "Ambient", { 0, 0, 0, 1 });
						light.diffuse = { diffuse.x, diffuse.y, diffuse.z };
						light.ambient = { ambient.x, ambient.y, ambient.z };
						light.castShadow = B(component, "CastShadow", true);
						light.depthBias = V4(component, "Param", { 0, 0, 0, 0.002f }).w;
						entity.light = light;
					} else {
						++scene.unsupportedComponents["LightComponent(type " + std::to_string(lightType) + ")"];
					}
				} else if(type == "MaterialComponent"){
					object.material.shaderId = I(component, "ShaderID", 1);
					if(object.material.shaderId == 5) object.material.shaderId = 2;     // MToon は 3 段階のトゥーンで代える
					const YAML::Node material = component["Material"];
					if(material){
						object.material.baseColor = V4(material, "BaseColor", { 1, 1, 1, 1 });
						object.material.metallic = F(material, "Metallic", 0);
						object.material.roughness = F(material, "Roughness", 0.5f);
						object.material.ao = F(material, "AO", 0);
						object.material.emissiveColor = V3(material, "EmissiveColor", {});
						object.material.emissiveIntensity = F(material, "EmissiveIntensity", 0);
						object.material.useDiffuseTexture = B(material, "UseDiffuseTexture", false);
						object.material.useEnvironmentMap = B(material, "UseEnvironmentMap", false);
					}
				} else if(type == "TextureComponent"){
					object.texturePath = S(component, "FilePath");
					object.uvTransform = ResolveUV(F(component, "UV_Slice_X", 1), F(component, "UV_Slice_Y", 1), I(component, "AnimationNum", 0));
				} else if(type == "ModelRendererComponent"){
					object.modelPath = S(component, "FilePath");
					object.modelIsBlender = B(component, "isBlender", false);
					hasModel = !object.modelPath.empty();
				} else if(type == "EnvironmentMapComponent"){
					hasEnvironment = B(component, "enabled", true);
				} else if(type == "EffectComponent"){
					SceneEffect effect;
					effect.filePath = S(component, "FilePath");
					effect.loop = B(component, "Loop", false);
					effect.playOnStart = B(component, "PlayOnStart", false);
					effect.timeScale = F(component, "TimeScale", 1.0f);
					effect.maxPlayTime = F(component, "MaxPlayTime", 0.0f);
					effect.cullRadius = F(component, "CullRadius", 10.0f);
					effect.pauseWhenOffscreen = B(component, "PauseWhenOffscreen", true);
					if(!effect.filePath.empty()) entity.effect = std::move(effect);
				} else if(type == "AudioComponent"){
					SceneAudioSource source;
					source.filePath = S(component, "FilePath");
					const std::string group = S(component, "Group");
					if(!group.empty()) source.group = group;
					source.loop = B(component, "Loop", false);
					source.playOnStart = B(component, "PlayOnStart", false);
					source.volume = std::max(0.0f, F(component, "Volume", 1.0f));
					audio::SpatialSettings& spatial = source.spatial;
					spatial.spatialBlend = std::clamp(F(component, "SpatialBlend", 0.0f), 0.0f, 1.0f);
					spatial.attenuation.minDistance = std::max(0.01f, F(component, "MinDistance", 1.0f));
					spatial.attenuation.maxDistance = std::max(spatial.attenuation.minDistance + 0.01f, F(component, "MaxDistance", 50.0f));
					spatial.attenuation.rolloff = audio::RolloffFromName(S(component, "Rolloff").c_str(), audio::Rolloff::Logarithmic);
					if(const YAML::Node curve = component["CustomCurve"]; curve && curve.IsSequence()){
						for(const YAML::Node& key : curve){
							if(key.IsSequence() && key.size() >= 2){
								try { spatial.attenuation.curve.push_back({ key[0].as<float>(), key[1].as<float>() }); } catch(...) {}
							}
						}
					}
					spatial.dopplerLevel = F(component, "DopplerLevel", 1.0f);
					spatial.spread = F(component, "Spread", 0.0f);
					spatial.coneInnerAngle = F(component, "ConeInnerAngle", 360.0f);
					spatial.coneOuterAngle = F(component, "ConeOuterAngle", 360.0f);
					spatial.coneOuterGain = F(component, "ConeOuterVolume", 1.0f);
					if(!source.filePath.empty()) entity.audio = std::move(source);
				} else if(type == "LODGroupComponent"){
					const YAML::Node levels = component["Levels"];
					if(levels && levels.IsSequence()){
						for(size_t level = 1; level < levels.size(); ++level){
							const YAML::Node renderers = levels[level]["Renderers"];
							if(!renderers || !renderers.IsSequence()) continue;
							for(const YAML::Node& renderer : renderers){
								try { lodHiddenRenderers.insert(renderer.as<int>()); } catch(...) {}
							}
						}
					}
					++scene.unsupportedComponents["LODGroupComponent(level 0 only)"];
				} else if(!type.empty()){
					++scene.unsupportedComponents[type];
				}
			}
		}
		object.name = name;
		if(entity.effect) entity.effect->name = name;
		if(entity.audio) entity.audio->name = name;
		object.isEnvironment = hasEnvironment;
		if(hasEnvironment && !object.texturePath.empty()) scene.environmentTexture = object.texturePath;
		if(hasModel) entity.object = std::move(object);
		list.push_back(std::move(entity));
	}
	scene.entityCount = list.size();

	// Parent 階層を解決 (World = Local * ParentWorld)。
	std::unordered_map<int, size_t> byId;
	for(size_t i = 0; i < list.size(); ++i) byId[list[i].id] = i;
	std::vector<int> state(list.size(), 0);
	std::vector<Matrix> world(list.size());
	std::function<const Matrix&(size_t)> resolve = [&](size_t index) -> const Matrix& {
		if(state[index] == 2) return world[index];
		if(state[index] == 1){ world[index] = list[index].local; state[index] = 2; return world[index]; } // 循環: 親を無視
		state[index] = 1;
		Matrix result = list[index].local;
		auto parent = byId.find(list[index].parent);
		if(list[index].parent != 0 && parent != byId.end()) result = Multiply(result, resolve(parent->second));
		world[index] = result;
		state[index] = 2;
		return world[index];
	};

	for(size_t i = 0; i < list.size(); ++i){
		EntityData& entity = list[i];
		const Matrix& matrix = resolve(i);
		if(entity.object && !lodHiddenRenderers.contains(entity.id)){
			entity.object->world = matrix;
			scene.objects.push_back(std::move(*entity.object));
		}
		if(entity.camera && !scene.camera){
			SceneCamera camera = *entity.camera;
			camera.position = { matrix.at(3, 0), matrix.at(3, 1), matrix.at(3, 2) };
			camera.forward = Normalize({ matrix.at(2, 0), matrix.at(2, 1), matrix.at(2, 2) });
			camera.up = Normalize({ matrix.at(1, 0), matrix.at(1, 1), matrix.at(1, 2) });
			scene.camera = camera;
		}
		if(entity.light && !scene.light) scene.light = entity.light;
		if(entity.effect){
			entity.effect->world = matrix;
			entity.effect->position = entity.position;
			entity.effect->maxScale = std::max({ std::fabs(entity.scale.x), std::fabs(entity.scale.y), std::fabs(entity.scale.z) });
			scene.effects.push_back(std::move(*entity.effect));
		}
		if(entity.audio){
			entity.audio->position = { matrix.at(3, 0), matrix.at(3, 1), matrix.at(3, 2) };
			entity.audio->forward = Normalize({ matrix.at(2, 0), matrix.at(2, 1), matrix.at(2, 2) });
			scene.audioSources.push_back(std::move(*entity.audio));
		}
	}
	return scene;
}

} // namespace player
