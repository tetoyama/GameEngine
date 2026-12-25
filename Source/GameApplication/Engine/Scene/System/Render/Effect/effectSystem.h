// =======================================================================
// 
// effectSystem.h
// 
// =======================================================================
#pragma once
#include "Interface/ISystem.h"
#include "Resources/resourceService.h"
#include "Graphics/GraphicsContext.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/registry/ComponentRegistry.h"
#include "Component/EffectComponent.h"
#include "Audio/audioContext.h"
#include "Scene/component/transformComponent.h"
#include "Diagnostics/PerfCounters.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <vector>
#include "Graphics/renderEffectSystem.h"

// Effekseerエフェクトの更新・管理を行うシステム
class EffectSystem: public ISystem {
public:

	const char* GetSystemName() const override{
		return "EffectSystem";
	}
	EffectSystem(SceneManagerContext* context)
		: m_context(context){}

	void Initialize() override{
		m_audioContext = m_context->audio;
	}

	void Finalize() override{
		StopAllEffects();
	}

	void Start() override{
		// Play 開始毎に Instance Seed の列を巻き戻す（Edit Mode 中のプレビュー再生回数に左右されない）。
		if(RenderEffectSystem* effects = m_context->graphics ? m_context->graphics->GetEffectSystem() : nullptr){
			std::lock_guard<std::recursive_mutex> lock(effects->Mutex());
			effects->ResetRandomSeed();
		}
		for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			auto context = scene->GetSceneContext();
			auto entities = context->component->FindEntitiesWithComponent<EffectComponent>();

			for(auto entity : entities){
				auto* comp = context->component->GetComponent<EffectComponent>(entity);
				if(!comp) continue;

				if(!comp->m_EffectData && !comp->FilePath.empty()){
					comp->m_EffectData =
						m_context->resource->Load<EffectData>(comp->FilePath);
				}

				if(comp->PlayOnStart){
					comp->Play(context);
				}
			}
		}
	}

	// Scene停止時はTempLoadや未使用Resource解放より先に、
	// Effekseer側が保持するEffect / Texture参照を必ず切る。
	void Stop() override{
		StopAllEffects();
	}

	void RegisterTasks(SystemScheduleBuilder& builder) override{

		using EffectUpdateQuery = ECSQuery::ComponentQueryView<
			ECSQuery::Read<TransformComponent>,
			ECSQuery::Write<EffectComponent>
		>;

		// Effekseerの更新はJob System（AnyWorker）で行う。Managerへのアクセスは
		// RenderEffectSystem::Mutex() で直列化され、描画（Main Thread）とComponentの再生操作もこれを取る。
		// Job Systemが動いていないとき（Single Thread構成）と `--effekseer-update main` はMain Threadで実行する。
		builder.AddQueryTask<EffectUpdateQuery>(
			"EffectSystem.Runtime.Simulate",
			SystemTaskDomain::Frame,
			SystemPhase::Late,
			0,
			StructuralAccess::None,
			RenderEffectSystem::UpdateOnWorkerThread() ? ThreadAffinity::AnyWorker : ThreadAffinity::MainThread,
			[this](const SystemTaskContext& context){
				Simulate(context.deltaTime, true);
				m_simulatedThisFrame.store(true, std::memory_order_release);
			}
		);

		// Edit Mode（Frame Domainが回らない）でもBase Matrixを反映する。Play中はSimulate済みなので何もしない。
		builder.AddQueryTask<EffectUpdateQuery>(
			"EffectSystem.Render.Commit",
			SystemTaskDomain::Render,
			SystemPhase::Early,
			0,
			StructuralAccess::None,
			ThreadAffinity::MainThread,
			[this](const SystemTaskContext&){
				if(!m_simulatedThisFrame.exchange(false, std::memory_order_acq_rel)){
					Simulate(0.0f, false);
				}
			}
		);
	}

	// 1 Frame分の更新。advance=false は時間を進めずBase Matrixだけ反映する（Edit Mode）。
	void Simulate(float dt, bool advance){
		RenderEffectSystem* effects = m_context->graphics->GetEffectSystem();
		auto manager = m_context->graphics->GetEffectManager();
		if(!effects || manager == nullptr) return;

		std::lock_guard<std::recursive_mutex> lock(effects->Mutex());
		const auto start = std::chrono::steady_clock::now();
		RenderEffectSystem::BeginAllocationCount();
		uint32_t simulated = 0;
		uint32_t paused = 0;

		manager->BeginUpdate();

		for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			auto context = scene->GetSceneContext();
			const auto& entities = context->component->FindEntitiesWithComponent<EffectComponent>();

			for(auto entity : entities){
				auto* comp = context->component->GetComponent<EffectComponent>(entity);
				if(!comp) continue;

				const auto* transform = context->component->GetComponent<TransformComponent>(entity);
				EffekseerFloat3 center{0.0f, 0.0f, 0.0f};
				float radius = 0.0f;
				if(transform){
					center = {transform->position.x, transform->position.y, transform->position.z};
					const float scale = (std::max)({std::abs(transform->scale.x), std::abs(transform->scale.y), std::abs(transform->scale.z)});
					radius = comp->CullRadius > 0.0f ? comp->CullRadius * scale : 0.0f;
				}

				// 位置は更新の前に置く（同じFrameの更新で反映される）。再生中は発生元だけを動かすので、出た粒はその場に残る
				// （軌跡や煙）。時間の進まない編集画面では、Entityを動かすと全体が付いてくるようBase Matrixに入れる。
				if(comp->Playing && transform && manager->Exists(comp->m_Handle)){
					if(advance && comp->m_WorldHandle != comp->m_Handle){
						Effekseer::Matrix43 identity;
						identity.Indentity();
						manager->SetBaseMatrix(comp->m_Handle, identity);
						comp->m_WorldHandle = comp->m_Handle;
					}
					if(comp->m_WorldHandle == comp->m_Handle) manager->SetMatrix(comp->m_Handle, MakeBaseMatrix(*transform));
					else manager->SetBaseMatrix(comp->m_Handle, MakeBaseMatrix(*transform));
				}

				// 画面外（直近に描いたどのViewにも入らない）なら止める。
				const bool visible = !comp->PauseWhenOffscreen || effects->IsVisible(center, radius);
				const bool simulate = visible;   // Edit Modeでも見えているものだけ dt=0 で反映
				comp->Tick(context, manager, advance ? dt : 0.0f, simulate);
				if(comp->Playing){
					if(simulate) ++simulated;
					else ++paused;
					if(manager->Exists(comp->m_Handle)){
						m_instances.push_back({comp->m_Handle, comp->m_EffectData.get(), center, radius});
					}
				}
			}
		}

		manager->EndUpdate();
		effects->PublishInstances(m_instances);
		diagnostics::SetPerfCounter("effekseer.updateAllocs", static_cast<double>(RenderEffectSystem::EndAllocationCount()));
		diagnostics::SetPerfCounter("effekseer.updateAllocBytes", static_cast<double>(RenderEffectSystem::LastAllocationBytes()));

		diagnostics::SetPerfCounter("effekseer.cpuUpdateMs",
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		diagnostics::SetPerfCounter("effekseer.instances", manager->GetTotalInstanceCount());
		diagnostics::SetPerfCounter("effekseer.simulatedHandles", simulated);
		diagnostics::SetPerfCounter("effekseer.pausedHandles", paused);
	}

	static Effekseer::Matrix43 MakeBaseMatrix(const TransformComponent& transform){
		const auto& pos = transform.position;
		const auto& scale = transform.scale;
		const auto rotQuat = transform.GetRotation();

		Effekseer::Matrix43 matRot;
		matRot.Indentity();

		DirectX::XMVECTOR q = DirectX::XMLoadFloat4(&rotQuat);
		DirectX::XMMATRIX rotMat = DirectX::XMMatrixRotationQuaternion(q);

		DirectX::XMFLOAT4X4 rotF;
		DirectX::XMStoreFloat4x4(&rotF, rotMat);

		for(int i = 0; i < 3; ++i){
			for(int j = 0; j < 3; ++j){
				matRot.Value[i][j] = rotF.m[i][j];
			}
		}

		Effekseer::Matrix43 mat;
		mat.SetSRT(
			Effekseer::Vector3D(scale.x, scale.y, scale.z),
			matRot,
			Effekseer::Vector3D(pos.x, pos.y, pos.z)
		);
		return mat;
	}

private:
	void StopAllEffects(){
		if(!m_context || !m_context->graphics || !m_context->sceneManager){
			return;
		}

		auto manager = m_context->graphics->GetEffectManager();
		if(manager == nullptr) return;
		std::lock_guard<std::recursive_mutex> lock(m_context->graphics->GetEffectSystem()->Mutex());

		for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			if(!scene) continue;
			auto context = scene->GetSceneContext();
			if(!context || !context->component) continue;

			auto entities = context->component->FindEntitiesWithComponent<EffectComponent>();
			for(auto entity : entities){
				if(auto* comp = context->component->GetComponent<EffectComponent>(entity)){
					comp->Stop(context);
					comp->m_EffectData.reset();
				}
			}
		}

		manager->StopAllEffects();
		manager->Update(0.0f);
		m_instances.clear();
		m_context->graphics->GetEffectSystem()->PublishInstances(m_instances);
	}

private:
	SceneManagerContext* m_context = nullptr;
	AudioContext* m_audioContext = nullptr;
	std::vector<EffekseerInstanceInfo> m_instances;   // 再利用（PublishInstancesでswap）
	std::atomic<bool> m_simulatedThisFrame{false};
};
