// =======================================================================
//
// PlayerScene.h
//
// .scene (Editor が保存する ECS Scene YAML) を Portable Player 用の
// 描画スナップショットへ読み替える。ECS / Script / Physics は持たない。
//
// 対応 Component (描画に必要な部分集合):
//   TransformComponent (Parent 階層込み), CameraComponent (isLock / Target),
//   LightComponent (Directional / CSM 1 灯), MaterialComponent, TextureComponent,
//   ModelRendererComponent, EnvironmentMapComponent,
//   AudioComponent (位置・Group・距離減衰・パン。再生は Source/Player/PlayerAudio.cpp)
// 未対応 Component は読み飛ばし、種類ごとの件数を unsupportedComponents に残す。
//
// =======================================================================
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "Assets/AssetReferences.h"
#include <vector>

#include "Player/PlayerMath.h"
#include "Audio/AudioMath.h"

namespace player {

struct SceneMaterial {
	int shaderId = 1;            // 0 Unlit, 1 PBR, 2 PBRToon, 3 Toon, 4 RimToon
	Float4 baseColor{ 1, 1, 1, 1 };
	float metallic = 0, roughness = 0.5f, ao = 0;
	Float3 emissiveColor{};
	float emissiveIntensity = 0;
	bool useDiffuseTexture = false;
	bool useEnvironmentMap = false;
};

struct SceneObject {
	std::string name;
	Matrix world;
	std::string modelPath;
	bool modelIsBlender = false;
	std::string texturePath;
	Float4 uvTransform{ 0, 0, 1, 1 };  // UVStart.xy, UVEnd.xy
	SceneMaterial material;
	bool isEnvironment = false;       // EnvironmentMapComponent (Sky)
};

struct SceneCamera {
	Float3 position{ 0, 0, -10 };
	Float3 target{ 0, 0, 0 };
	Float3 forward{ 0, 0, 1 };
	Float3 up{ 0, 1, 0 };
	bool lockToTarget = false;
	float fovY = 1.0f, nearZ = 0.1f, farZ = 1000.0f;
};

struct SceneDirectionalLight {
	Float3 direction{ 0, -1, 0 };
	Float3 diffuse{ 1, 1, 1 };
	Float3 ambient{ 0, 0, 0 };
	bool castShadow = true;
	float depthBias = 0.002f;
};

// EffectComponent (Effekseer)。再生は Source/Player/PlayerEffects.cpp。
struct SceneEffect {
	std::string name;
	std::string filePath;
	Matrix world;                 // Base Matrix
	Float3 position;              // Culling 中心 (D3D11 版と同じく Transform の Position)
	float maxScale = 1.0f;
	bool loop = false;
	bool playOnStart = false;
	float timeScale = 1.0f;
	float maxPlayTime = 0.0f;     // 秒、0 = 無制限
	float cullRadius = 10.0f;
	bool pauseWhenOffscreen = true;
};

// AudioComponent (ISSUE-061)。Player の Scene は静止スナップショットなので位置は固定。
struct SceneAudioSource {
	std::string name;
	std::string filePath;
	std::string group = "SE";
	Float3 position;
	Float3 forward{ 0, 0, 1 };
	bool loop = false;
	bool playOnStart = false;
	float volume = 1.0f;
	audio::SpatialSettings spatial;   // spatialBlend 0 = 2D
};

struct PlayerScene {
	std::vector<SceneObject> objects;
	std::vector<SceneEffect> effects;
	std::vector<SceneAudioSource> audioSources;
	std::optional<SceneCamera> camera;
	std::optional<SceneDirectionalLight> light;
	std::string environmentTexture;    // EnvironmentMapComponent の Entity の Texture
	std::map<std::string, int> unsupportedComponents;
	size_t entityCount = 0;
};

// 失敗時は nullopt と error。GUID 参照 (ISSUE-053) は guids で今のパスへ解決する。
// 解決できない GUID (と guids 無し) は保存時のパスで読む。
std::optional<PlayerScene> LoadPlayerScene(std::string_view yamlText, std::string* error = nullptr,
	const assets::GuidToPath& guids = {}, assets::ReferenceStats* references = nullptr);

} // namespace player
