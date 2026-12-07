// =======================================================================
//
// CullingSystem.h
//
// =======================================================================
#pragma once

#include <cstddef>
#include <utility>

#include "Interface/ISystem.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/CullingComponent.h"
#include "Scene/Component/meshRendererComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/terrainComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/waveComponent.h"
#include "CullingBoundsIncremental.h"
#include "CullingBoundsUpdater.h"
#include "Diagnostics/PerfCounters.h"
#include "Scene/ChangeTracking/ChangeTrackingSettings.h"
#include "MeshCullingBoundsProvider.h"
#include "ModelCullingBoundsProvider.h"
#include "TerrainCullingBoundsProvider.h"
#include "WaveCullingBoundsProvider.h"

struct SceneManagerContext;

class CullingSystem final : public ISystem {
public:
	explicit CullingSystem(SceneManagerContext* context)
		: m_context(context) {
	}

	const char* GetSystemName() const override {
		return "CullingSystem";
	}

	void RegisterTasks(SystemScheduleBuilder& builder) override {
		SystemAccess access;
		access
			.ReadComponent<TransformComponent>()
			.ReadComponent<ModelRendererComponent>()
			.ReadComponent<MeshRendererComponent>()
			.ReadComponent<TerrainComponent>()
			.ReadComponent<WaveComponent>()
			.WriteComponent<CullingComponent>()
			.ReadResource<SceneManager>();

		builder.AddTask(
			"CullingSystem.Bounds.Update",
			SystemTaskDomain::Render,
			SystemPhase::Early,
			-100,
			std::move(access),
			ThreadAffinity::AnyWorker,
			[this](const SystemTaskContext&){ UpdateBounds(); }
		);
	}

private:
	void UpdateBounds(){
		if(!m_context || !m_context->sceneManager) return;

		std::size_t providerCalls = 0;
		std::size_t worldBoundsUpdated = 0;
		for(auto& [sceneName, scene] :
			m_context->sceneManager->GetActiveScenes()){
			(void)sceneName;
			if(!scene) continue;

			SceneContext* context = scene->GetSceneContext();
			if(!context || !context->component) continue;

			if(ChangeTracking::Enabled()){
				// ISSUE-052: 変化したEntityだけProviderとWorld Boundsを更新する。
				const CullingBoundsIncremental::Stats stats =
					CullingBoundsIncremental::UpdateScene(*context->component);
				providerCalls += stats.providerCalls;
				worldBoundsUpdated += stats.worldBoundsUpdated;
				continue;
			}
			// --render-change-tracking off: 従来どおり全件。
			ModelCullingBoundsProvider::UpdateScene(*context->component);
			MeshCullingBoundsProvider::UpdateScene(*context->component);
			TerrainCullingBoundsProvider::UpdateScene(*context->component);
			WaveCullingBoundsProvider::UpdateScene(*context->component);
			const CullingBoundsUpdater::UpdateResult result =
				CullingBoundsUpdater::UpdateScene(*context->component);
			providerCalls += result.visited;
			worldBoundsUpdated += result.updated;
		}
		diagnostics::SetPerfCounter("culling.boundsProviderCalls", static_cast<double>(providerCalls));
		diagnostics::SetPerfCounter("culling.worldBoundsUpdated", static_cast<double>(worldBoundsUpdated));
	}

	SceneManagerContext* m_context = nullptr;
};
