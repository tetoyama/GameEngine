// Needed before the first imgui.h include: the Dear ImGui sources compiled
// into this test below (link support) require it.
#define IMGUI_DEFINE_MATH_OPERATORS
#include <cassert>

#include "Engine/Scene/System/Render/Culling/MeshCullingBoundsProvider.h"
#include "Engine/Scene/System/Render/Culling/ModelCullingBoundsProvider.h"
#include "Engine/Scene/System/Render/Culling/TerrainCullingBoundsProvider.h"
#include "Engine/Scene/System/Render/Culling/WaveCullingBoundsProvider.h"

// ---- Link support (standalone smoke build) --------------------------------
// The renderer / terrain / wave components carry editor inspector code, so
// their vtables reference Dear ImGui and a few engine services that this
// headless test never calls. Link Dear ImGui as extra TUs and stub the rest.
// smoke: sources Source/GameApplication/Backends/ImGui/imgui.cpp Source/GameApplication/Backends/ImGui/imgui_draw.cpp Source/GameApplication/Backends/ImGui/imgui_tables.cpp Source/GameApplication/Backends/ImGui/imgui_widgets.cpp

std::atomic<ComponentTypeID> ComponentType::s_nextID{0};

namespace ImGui {
bool UndoCheckbox(const char* label, bool* value){ return Checkbox(label, value); }
bool UndoDragFloat(const char* label, float* value, float speed, float minimum, float maximum, const char* format){
	return DragFloat(label, value, speed, minimum, maximum, format);
}
bool UndoDragInt(const char* label, int* value, float speed, int minimum, int maximum){
	return DragInt(label, value, speed, minimum, maximum);
}
} // namespace ImGui

void DebugLogService::Log(LogLevel, const std::string&, const std::string&, const std::string&, int){}
void ModelData::LoadAnimation(const char*, const char*){}

namespace project {
std::string ResolveAssetPathWithFallback(std::string_view path){ return std::string(path); }
} // namespace project
// ----------------------------------------------------------------------------

int main(){
	EntityRegistry entities;
	SceneContext context{};
	ComponentRegistry components(&entities, &context);
	context.entity = &entities;
	context.component = &components;
	// ComponentRef<T>解決用のテスト向け自己解決resolver。
	context.contextID = 1;
	context.resolverOwner = &context;
	context.resolver = [](void* owner, uint32_t) -> SceneContext* {
		return static_cast<SceneContext*>(owner);
	};

	const Entity entity = entities.Create();
	assert(entity);

	auto culling = components.AddComponent<CullingComponent>(entity);
	auto model = components.AddComponent<ModelRendererComponent>(entity);
	auto* mesh = components.AddComponent<MeshRendererComponent>(entity).TryGet();
	auto* terrain = components.AddComponent<TerrainComponent>(entity).TryGet();
	auto* wave = components.AddComponent<WaveComponent>(entity).TryGet();
	assert(culling && model && mesh && terrain && wave);

	// Model resourceなし、Mesh metadataなし、Terrain無効ならWaveへFallbackする。
	terrain->Scale = 0;
	wave->Resolution = 8;
	wave->Amplitude = 2.0f;
	ModelCullingBoundsProvider::UpdateScene(components);
	MeshCullingBoundsProvider::UpdateScene(components);
	TerrainCullingBoundsProvider::UpdateScene(components);
	const auto waveFallback = WaveCullingBoundsProvider::UpdateScene(components);
	assert(waveFallback.updated == 1);
	assert(culling->sourceRevision ==
		WaveCullingBoundsProvider::MakeSourceRevision(*wave));
	assert(culling->localBounds.min.y == -2.0f);
	assert(culling->localBounds.max.y == 2.0f);

	// Terrainが有効になればWaveより優先する。
	terrain->Scale = 1;
	terrain->CurrentScale = 1;
	terrain->HeightMap = {0.0f, 3.0f, -1.0f, 2.0f};
	const auto terrainUpdate = TerrainCullingBoundsProvider::UpdateScene(components);
	const auto waveSkipped = WaveCullingBoundsProvider::UpdateScene(components);
	assert(terrainUpdate.updated == 1);
	assert(waveSkipped.skippedHigherPrioritySource == 1);
	assert(culling->sourceRevision ==
		TerrainCullingBoundsProvider::MakeSourceRevision(*terrain));
	assert(culling->localBounds.min.y == -1.0f);
	assert(culling->localBounds.max.y == 3.0f);

	// Mesh metadataが有効になればTerrainより優先する。
	mesh->mesh.SetLocalBounds(
		Vector3(-4.0f, -5.0f, -6.0f),
		Vector3(7.0f, 8.0f, 9.0f)
	);
	const auto meshUpdate = MeshCullingBoundsProvider::UpdateScene(components);
	const auto terrainSkipped = TerrainCullingBoundsProvider::UpdateScene(components);
	assert(meshUpdate.updated == 1);
	assert(terrainSkipped.skippedHigherPrioritySource == 1);
	assert(culling->sourceRevision ==
		MeshCullingBoundsProvider::MakeSourceRevision(*mesh));
	assert(culling->localBounds.min.x == -4.0f);
	assert(culling->localBounds.max.z == 9.0f);
	return 0;
}
