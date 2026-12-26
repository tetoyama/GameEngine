// =======================================================================
// 
// renderSystem.cpp
// 
// =======================================================================
#include "renderSystem.h"
#include "buildSetting.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <shellapi.h>
#include <queue>
#include <thread>
#include <fstream>
#include <functional>
#include <future>
#include <set>
#include <unordered_map>

#include <DirectXMath.h>

#include "Backends/DirectX11/DirectXTex.h"
#include "Backends/ImGui/ImGui.h"
#include "Backends/ImGui/imgui_internal.h"
#include "Backends/ImGui/ImGuizmo.h"
#include "Backends/myVector3.h"

#include "Backends/Assimp/material.h"
#include "Backends/Assimp/scene.h"
#include "Backends/Assimp/cimport.h"
#include "Backends/Assimp/postprocess.h"
#include "Backends/Assimp/matrix4x4.h"

#include "Backends/myMath.h"

#include "DebugTools/debugSystem.h"
#include "Diagnostics/StartupTimeline.h"
#include "Assets/AssetHotReloadService.h"

#include "Resources/Data/modelData.h"

#include "Registry/entityRegistry.h"
#include "Registry/systemRegistry.h"
#include "Registry/componentRegistry.h"

#include "Graphics/graphicsContext.h"
#include "Graphics/mainRenderer.h"

#include "Resources/resourceService.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/textureData.h"

#include "Scene.h"
#include "SceneManager.h"

#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"

#include "System/Physic/physicSystem.h"

#include "System/Render/RenderSystem/renderLayer.h"
#include "System/Render/RenderSystem/RenderPacket/RenderPacketTransformDX11.h"

#include "Component/RenderLayerComponent.h"
#include "Component/transformComponent.h"
#include "System/Render/Lod/LodRuntime.h"
#include "System/Render/Bake/LightingBaker.h"
#include "System/Render/Bake/ProbeLightingRuntime.h"
#include "Component/CameraComponent.h"
#include <Component/modelRendererComponent.h>
#include <Component/materialComponent.h>
#include <Component/meshRendererComponent.h>
#include <Component/BillBoardRendererComponent.h>
#include <Component/2DspriteRendererComponent.h>
#include <Component/terrainComponent.h>
#include <Component/tilemapComponent.h>
#include <Component/waveComponent.h>
#include <Component/particleComponent.h>
#include <Component/EffectComponent.h>
#include <Component/LightComponent.h>
#include <Component/textureComponent.h>
#include <Component/environmentMapComponent.h>

#include "CameraEntityData.h"
#include "renderPhase.h"
#include "RenderTarget/renderTarget.h"
#include "Renderable/Mesh/RenderableMesh.h"
#include "Renderable/Model/RenderableModel.h"
#include "Renderable/BillBoard/RenderableBillBoard.h"
#include "Renderable/Sprite/RenderableSprite.h"
#include "Renderable/Particle/RenderableParticle.h"
#include "Renderable/Terrain/RenderableTerrain.h"
#include "RenderPass/IRenderPass.h"

#include "RenderPass/GBuffer/GBufferPass.h"
#include "RenderPass/ShadowMap/ShadowMapPass.h"
#include "RenderPass/LightingPass/LightingPass.h"
#include "RenderPass/PlayerView/PlayerPass.h"
#include "RenderPass/PlayerView/PlayerViewRefreshPolicy.h"
#include "RenderPass/EditorView/EditorPass.h"
#include "Renderable/Wave/RenderableWave.h"
#include <Editor/UI/ViewWindow.h>

#include "Service/Config/configSystem.h"
#include "Service/Config/appConfig.h"
#include "Backends/ImGuiFunc.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"

void RenderSystem::Initialize(){
	m_context->debug->LOG_DEBUG("RenderSystemを初期化中...");

	lazyTimer = 0.0f;

	m_renderables.clear();
	m_renderables.push_back(std::make_shared<RenderableModel>());
	m_renderables.push_back(std::make_shared<RenderableMesh>());
	m_renderables.push_back(std::make_shared<RenderableBillBoard>());
	m_renderables.push_back(std::make_shared<RenderableSprite>());
	m_renderables.push_back(std::make_shared<RenderableParticle>());
	m_renderables.push_back(std::make_shared<RenderableTerrain>());
	m_renderables.push_back(std::make_shared<RenderableWave>());

	for(auto renderable : m_renderables){
		renderable->Initialize(m_context);
	}

	m_frameGraphRuntime.Initialize(this, m_context);

	m_PlayerPass = new PlayerPass();
	m_PlayerPass->Initialize(this, m_context);


	m_EditorPass = new EditorPass();
	m_EditorPass->Initialize(this, m_context);

	// Editor が無い (ゲームモード): Player View をバックバッファへ直接描く。
	showPlayer = &m_standaloneView;
	showEditor = &m_standaloneView;
#ifdef _EDITOR
	if(m_context->editor){
	showPlayer = &m_context->editor->GetUI<MenuBar>()->showPlayerView;
	showEditor = &m_context->editor->GetUI<MenuBar>()->showEditorView;

	PlayButtonTexture = m_context->resource->Load<TextureData> ("Asset/Texture/UI/Control/Play.png");
	PauseButtonTexture = m_context->resource->Load<TextureData>("Asset/Texture/UI/Control/Pause.png");
	StopButtonTexture = m_context->resource->Load<TextureData> ("Asset/Texture/UI/Control/Stop.png");
	StepButtonTexture = m_context->resource->Load<TextureData> ("Asset/Texture/UI/Control/Step.png");
	}
#endif // _EDITOR

	auto m_FullScreenVS = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\PostEffectVS.cso");
	auto m_FullScreenPS = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\PostEffectPS.cso");

#ifdef _EDITOR
	//ReCompilePixelShaders();
#endif // _EDITOR

	copyShader = new PostEffectShader();
	copyShader->m_VS = m_FullScreenVS->m_VertexShader; // フルスクリーンVS
	copyShader->m_PS = m_FullScreenPS->m_PixelShader; // 単純に SRV → out を返す PS
	copyShader->m_InputLayout = m_FullScreenVS->m_VertexLayout;
}

void RenderSystem::Finalize(){

	if(copyShader){
		delete copyShader;
		copyShader = nullptr;
	}

	m_EditorPass->Finalize();
	delete m_EditorPass;
	m_EditorPass = nullptr;

	m_PlayerPass->Finalize();
	delete m_PlayerPass;
	m_PlayerPass = nullptr;

	m_frameGraphRuntime.Finalize();
	// ISSUE-064: Device より先に Probe の GPU 資源を捨てる。
	ProbeLightingRuntime::Instance().Release();
	SceneLookRuntime::Instance().Release();
	PostGraphRenderer::Instance().Release();
	MaterialGraphRuntime::Instance().Release();
	LodRuntime::Reset();

	for(auto renderable : m_renderables){
		renderable->Finalize();
	}
	m_renderables.clear();

	m_context->debug->LOG_DEBUG("RenderSystemの終了処理が完了しました。");
}

void RenderSystem::Update(float deltaTime) {
	SceneLookRuntime::Instance().Advance(deltaTime);
	PostGraphRenderer::Instance().Advance(deltaTime);
	
	// コンポーネントを持つエンティティの検索
	for (auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) {
		auto context = scene->GetSceneContext();
		const auto& modelEntities = context->component->FindEntitiesWithComponent<ModelRendererComponent>();
		if (modelEntities.empty()) {
			continue;
		} else {
			for (Entity entity : modelEntities) {
				auto* modelRenderer = context->component->GetComponent<ModelRendererComponent>(entity);
				// Animator (ISSUE-060) が動かしている間は Clip 内時刻を Animator が決める。
				if(!modelRenderer->animatorDriven) modelRenderer->animationTime += deltaTime * 60.0f;
			}
		}
	}
}

// Step 17-C: 旧EditorUpdate(Main Thread一体処理)は撤去済み。
// Pose評価はRenderSystem.Animation.Pose.Calculate(AnyWorker)、
// D3D11 UploadはRenderSystem.Animation.Upload(MainThread)が担う
// (RenderSystemAnimationTasks.inl)。

std::shared_ptr<TextureData> RenderSystem::GetEnvironmentMap() const {
	if(m_PlayerPass && m_PlayerPass->lightingPass)
		return m_PlayerPass->lightingPass->m_EnvironmentMap;
	return nullptr;
}

ID3D11SamplerState* RenderSystem::GetEnvMapSampler() const {
	if(m_PlayerPass && m_PlayerPass->lightingPass)
		return m_PlayerPass->lightingPass->m_EnvMapSampler;
	return nullptr;
}


void RenderSystem::UpdateSkyBoxEnvironmentMap() {
	if(!m_PlayerPass || !m_PlayerPass->lightingPass){
		return;
	}

	// EnvironmentMapComponent を持つエンティティの TextureComponent を環境マップとして設定する
	std::shared_ptr<TextureData> envTexture;
	bool found = false;
	for(auto& [sceneName, scene] : m_context->sceneManager->GetActiveScenes()){
		if(found) break;
		auto ctx = scene->GetSceneContext();
		auto entities = ctx->component->FindEntitiesWithComponent<EnvironmentMapComponent>();
		for(Entity ent : entities){
			auto* envComp = ctx->component->GetComponent<EnvironmentMapComponent>(ent);
			if(!envComp || !envComp->enabled) continue;

			auto* texComp = ctx->component->GetComponent<TextureComponent>(ent);
			if(texComp && texComp->m_TextureData){
				envTexture = texComp->m_TextureData;
			}
			found = true;
			break;
		}
	}

	// PlayerPass と EditorPass の両方に同期
	if(m_PlayerPass->lightingPass->m_EnvironmentMap != envTexture){
		m_PlayerPass->lightingPass->m_EnvironmentMap = envTexture;
	}
	if(m_EditorPass && m_EditorPass->lightingPass){
		if(m_EditorPass->lightingPass->m_EnvironmentMap != envTexture){
			m_EditorPass->lightingPass->m_EnvironmentMap = envTexture;
		}
	}
}


namespace {
// ゲーム画面を描いた所を入力へ伝える。window が無ければ Main Window の全体。
void ShowPlayerViewToInput(InputService* input, const ImVec2& from, const ImVec2& to, ImGuiWindow* window){
	if(!input) return;
	const ImGuiViewport* main = ImGui::GetMainViewport();
	const ImGuiWindow* hovered = ImGui::GetCurrentContext()->HoveredWindow;
	const bool covered = hovered && (!window || hovered->RootWindow != window->RootWindow);
	const RECT rect{std::lround(from.x - main->Pos.x), std::lround(from.y - main->Pos.y), std::lround(to.x - main->Pos.x), std::lround(to.y - main->Pos.y)};
	input->ShowPlayerView(rect, window && window->Viewport ? static_cast<HWND>(window->Viewport->PlatformHandle) : nullptr, covered);
}
}

void RenderSystem::Draw(){

	// スカイスフィアの環境マップを自動更新
	UpdateSkyBoxEnvironmentMap();

	// ISSUE-064: LOD 表、Bake 要求、Bake 済み Probe 資産を描画前に同期する。
	if(m_context->sceneManager){
		LodRuntime::Synchronize(*m_context->sceneManager);
		// 空・環境光・画作り。Bake も使うため先に同期する。Editor View も Main Camera の画作りで表示する。
		SceneLookRuntime::Instance().Synchronize(
			*m_context,
			FindCameraEntity().cameraComponent,
			m_frameGraphRuntime.UseFrameGraph()
		);
		PostGraphRenderer::Instance().Synchronize(*m_context, FindCameraEntity().cameraComponent, m_frameGraphRuntime.UseFrameGraph());
		MaterialGraphRuntime::Instance().Update(*m_context);
		LightingBaker::ProcessPending(m_PlayerPass, *m_context, playerRenderLayerVisible);
		ProbeLightingRuntime::Instance().Synchronize(
			*m_context->sceneManager,
			m_context->graphics->GetDevice(),
			m_context->graphics->GetDeviceContext()
		);
	}

	if(showEditor && *showEditor){
		if(m_context->sceneManager->State == SceneManagerState::Playing){
			if(lazyTimer >= 0.1f){
				lazyTimer = 0.0f;
				EditorView();
			}
		} else{
			EditorView();
		}
	}
	if(showPlayer && *showPlayer){
		PlayerView();
	} else if(showPlayer && !*showPlayer && ((m_context->sceneManager->State == SceneManagerState::Playing) || !(showEditor && *showEditor))){

		const Vector2 fullScreenSize(
			static_cast<float>(m_context->renderer->GetGraphicsContext()->m_width),
			static_cast<float>(m_context->renderer->GetGraphicsContext()->m_height)
		);
		m_context->PlayerScreenSize = fullScreenSize;
		const ImVec2 origin = ImGui::GetMainViewport()->Pos;
		ShowPlayerViewToInput(m_context->input, origin, ImVec2(origin.x + fullScreenSize.x, origin.y + fullScreenSize.y), nullptr);

		// Scene の切り替え中などカメラが無い Frame は黒で消す。
		const CameraEntityData fullScreenCamera = FindCameraEntity();
		if(!fullScreenCamera.cameraComponent){
			const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			m_context->graphics->ResetViewport();
			m_context->graphics->GetDeviceContext()->ClearRenderTargetView(*m_context->graphics->GetpRenderTargetView(), black);
			m_context->graphics->GetDeviceContext()->OMSetRenderTargets(1, m_context->graphics->GetpRenderTargetView(), m_context->graphics->GetDepthStencilView());
			m_frameGraphRuntime.EndFrame(&m_context->renderer->GetGpuPassTimingProfiler());
			return;
		}

		RenderPassContext renderPassContext(
			RenderPhase::PHASE_GBUFFER,
			playerRenderLayerVisible,
			fullScreenCamera,
			fullScreenSize
		);
		m_PlayerPass->Execute(renderPassContext);
		if (!m_PlayerPass->result) {
			return;
		}

		float clearColor[4] = { 1.0f,1.0f,1.0f,1.0f };
		m_context->graphics->ResetViewport();
		m_context->graphics->Clear(clearColor);
		m_context->graphics->GetDeviceContext()->OMSetRenderTargets(1, m_context->graphics->GetpRenderTargetView(), m_context->graphics->GetDepthStencilView());
		m_context->graphics->DrawQuad(copyShader, m_PlayerPass->result);
	}
	m_context->graphics->ResetViewport();
	m_context->graphics->GetDeviceContext()->OMSetRenderTargets(1, m_context->graphics->GetpRenderTargetView(), m_context->graphics->GetDepthStencilView());
	m_frameGraphRuntime.EndFrame(&m_context->renderer->GetGpuPassTimingProfiler());
}



IRenderable* RenderSystem::GetRenderableForPacketKind(RenderPacketKind kind){
	switch(kind){
		case RenderPacketKind::Model:
			return GetRenderable<RenderableModel>();
		case RenderPacketKind::Mesh:
			return GetRenderable<RenderableMesh>();
		case RenderPacketKind::Sprite:
			return GetRenderable<RenderableSprite>();
		case RenderPacketKind::Billboard:
			return GetRenderable<RenderableBillBoard>();
		case RenderPacketKind::Particle:
			return GetRenderable<RenderableParticle>();
		case RenderPacketKind::Terrain:
			return GetRenderable<RenderableTerrain>();
		case RenderPacketKind::Wave:
			return GetRenderable<RenderableWave>();
		case RenderPacketKind::Effect:
			return nullptr;   // Effekseer は Render Feature（Features/Effekseer）が描く
		default:
			return nullptr;
	}
}

void RenderSystem::BuildRenderPackets(){
	std::array<RenderPacketWorkerBuffer, 1> workerBuffers{
		RenderPacketWorkerBuffer(0)
	};
	RenderPacketWorkerBuffer& worker = workerBuffers[0];
	uint64_t stableSequence = 0;

	struct SceneEntry {
		uint32_t contextID = 0;
		std::string name;
		SceneContext* context = nullptr;
	};

	std::vector<SceneEntry> scenes;
	for(const auto& [sceneName, scene] : m_context->sceneManager->GetActiveScenes()){
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component || context->contextID == 0) continue;
		scenes.push_back({context->contextID, sceneName, context});
	}
	std::sort(
		scenes.begin(),
		scenes.end(),
		[](const SceneEntry& lhs, const SceneEntry& rhs){
			if(lhs.contextID != rhs.contextID) return lhs.contextID < rhs.contextID;
			return lhs.name < rhs.name;
		}
	);

	for(const SceneEntry& sceneEntry : scenes){
		ComponentRegistry* components = sceneEntry.context->component;
		auto entities = components->FindEntitiesWithComponent<TransformComponent>();
		std::sort(
			entities.begin(),
			entities.end(),
			[](Entity lhs, Entity rhs){
				return lhs.GetPackedValue() < rhs.GetPackedValue();
			}
		);

		worker.Reserve(worker.Packets().size() + entities.size());
		for(Entity entity : entities){
			TransformComponent* transform =
				components->GetComponent<TransformComponent>(entity);
			if(!transform) continue;

			const RenderLayerComponent* layerComponent =
				components->GetComponent<RenderLayerComponent>(entity);
			const OrderInLayerComponent* orderComponent =
				components->GetComponent<OrderInLayerComponent>(entity);
			MaterialComponent* materialComponent =
				components->GetComponent<MaterialComponent>(entity);
			TextureComponent* textureComponent =
				components->GetComponent<TextureComponent>(entity);
			ModelRendererComponent* modelRenderer =
				components->GetComponent<ModelRendererComponent>(entity);
			MeshRendererComponent* meshRenderer =
				components->GetComponent<MeshRendererComponent>(entity);
			SpriteRendererComponent* spriteRenderer =
				components->GetComponent<SpriteRendererComponent>(entity);
			BillBoardRendererComponent* billboardRenderer =
				components->GetComponent<BillBoardRendererComponent>(entity);
			ParticleComponent* particle =
				components->GetComponent<ParticleComponent>(entity);
			TerrainComponent* terrain =
				components->GetComponent<TerrainComponent>(entity);
			TilemapComponent* tilemap =
				components->GetComponent<TilemapComponent>(entity);
			WaveComponent* wave =
				components->GetComponent<WaveComponent>(entity);
			EffectComponent* effect =
				components->GetComponent<EffectComponent>(entity);
			const bool isEnvironmentMap =
				components->GetComponent<EnvironmentMapComponent>(entity) != nullptr;

			const RenderLayer layer = layerComponent
				? layerComponent->layer
				: RenderLayer::Opaque3D;
			const int32_t orderInLayer = orderComponent
				? orderComponent->order
				: 0;
			const uint32_t materialKey = materialComponent
				? static_cast<uint32_t>((std::max)(0, materialComponent->ShaderID))
				: 0u;

			RenderPacketTransformSnapshot snapshot;
			snapshot.position[0] = transform->position.x;
			snapshot.position[1] = transform->position.y;
			snapshot.position[2] = transform->position.z;
			const Vector3 worldPosition = transform->GetWorldPosition(components);
			snapshot.worldPosition[0] = worldPosition.x;
			snapshot.worldPosition[1] = worldPosition.y;
			snapshot.worldPosition[2] = worldPosition.z;
			const DirectX::XMFLOAT4& rotation = transform->GetRotation();
			snapshot.rotation[0] = rotation.x;
			snapshot.rotation[1] = rotation.y;
			snapshot.rotation[2] = rotation.z;
			snapshot.rotation[3] = rotation.w;
			snapshot.scale[0] = transform->scale.x;
			snapshot.scale[1] = transform->scale.y;
			snapshot.scale[2] = transform->scale.z;
			StoreRenderPacketMatrix(
				snapshot.worldMatrix,
				transform->CalculateWorldMatrix(transform, components)
			);
			if(transform->parent){
				if(TransformComponent* parentTransform =
					components->GetComponent<TransformComponent>(transform->parent)){
					StoreRenderPacketMatrix(
						snapshot.parentWorldMatrix,
						parentTransform->CalculateWorldMatrix(parentTransform, components)
					);
					snapshot.hasParentWorld = true;
				}
			}

			auto appendPacket = [&](RenderPacketKind kind){
				RenderPacket packet;
				packet.sceneContextID = sceneEntry.contextID;
				packet.entity = entity;
				packet.kind = kind;
				const RenderLayer effectiveLayer = ResolveRenderPacketLayer(layer, kind);
				packet.layer = effectiveLayer;
				packet.passMask = ResolveRenderPacketPasses(effectiveLayer, kind);
				if(isEnvironmentMap){
					packet.passMask = RemoveRenderPacketPass(
						packet.passMask,
						RenderPacketPassMask::Shadow
					);
				}
				packet.materialKey = materialKey;
				packet.orderInLayer = orderInLayer;
				packet.sortKey = MakeRenderPacketSortKey(
					effectiveLayer,
					kind,
					materialKey,
					orderInLayer
				);
				packet.stableSequence = stableSequence++;
				packet.transform = snapshot;
				packet.bindings.sceneContext = sceneEntry.context;
				packet.bindings.transform = transform;
				packet.bindings.material = materialComponent;
				packet.bindings.texture = textureComponent;
				packet.bindings.modelRenderer = modelRenderer;
				packet.bindings.meshRenderer = meshRenderer;
				packet.bindings.spriteRenderer = spriteRenderer;
				packet.bindings.billboardRenderer = billboardRenderer;
				packet.bindings.particle = particle;
				packet.bindings.terrain = terrain;
				packet.bindings.tilemap = tilemap;
				packet.bindings.wave = wave;
				packet.bindings.effect = effect;
				worker.Add(std::move(packet));
			};

			if(modelRenderer){
				appendPacket(RenderPacketKind::Model);
			}
			if(meshRenderer){
				appendPacket(RenderPacketKind::Mesh);
			}
			if(spriteRenderer){
				appendPacket(RenderPacketKind::Sprite);
			}
			if(billboardRenderer){
				appendPacket(RenderPacketKind::Billboard);
			}
			if(particle){
				appendPacket(RenderPacketKind::Particle);
			}
			if(terrain || tilemap){
				appendPacket(RenderPacketKind::Terrain);
			}
			if(wave){
				appendPacket(RenderPacketKind::Wave);
			}
			// Effekseer は Render Packet にしない（Features/Effekseer が View ごとにまとめて描く）。
		}
	}

	m_renderPacketBuffer.BeginFrame(++m_renderPacketGeneration);
	m_renderPacketBuffer.Merge(workerBuffers);
}

void RenderSystem::SubmitRenderPackets(){
	m_lastSubmittedPacketGeneration = m_renderPacketBuffer.Generation();
	Draw();
}

void RenderSystem::RegisterTasks(SystemScheduleBuilder& builder){

	using RenderUpdateQuery = ECSQuery::ComponentQueryView<
		ECSQuery::Read<TransformComponent>,
		ECSQuery::Write<ModelRendererComponent>
	>;

	builder.AddQueryTask<RenderUpdateQuery>(
		"RenderSystem.AnimationTime.Commit",
		SystemTaskDomain::Frame,
		SystemPhase::Late,
		0,
		StructuralAccess::None,
		ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext& context){
			Update(context.deltaTime);
		}
	);

	// Step 17-C: Animation二段Task（Pose.Calculate: AnyWorker /
	// Upload: MainThread）を直接登録する。
	// 旧LegacyExclusive一体Taskと`MigrateRegisteredTasks`互換Hookは撤去済み。
	RenderSystemAnimationTaskRegistrar::Register(*this, builder);

	SystemAccess packetBuildAccess;
	packetBuildAccess
		.ReadComponent<TransformComponent>()
		.ReadComponent<RenderLayerComponent>()
		.ReadComponent<OrderInLayerComponent>()
		.ReadComponent<MaterialComponent>()
		.ReadComponent<TextureComponent>()
		.ReadComponent<ModelRendererComponent>()
		.ReadComponent<MeshRendererComponent>()
		.ReadComponent<SpriteRendererComponent>()
		.ReadComponent<BillBoardRendererComponent>()
		.ReadComponent<ParticleComponent>()
		.ReadComponent<TerrainComponent>()
		.ReadComponent<TilemapComponent>()
		.ReadComponent<WaveComponent>()
		.ReadComponent<EffectComponent>()
		.ReadComponent<EnvironmentMapComponent>()
		.ReadResource<SceneManager>()
		.WriteResource<RenderPacketFrameBuffer>();

	builder.AddTask(
		"RenderSystem.Packet.Build",
		SystemTaskDomain::Render,
		SystemPhase::Early,
		0,
		std::move(packetBuildAccess),
		ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext&){
			BuildRenderPackets();
		}
	);

	SystemAccess submitAccess = SystemAccess::LegacyExclusive();
	submitAccess.ReadResource<RenderPacketFrameBuffer>();
	builder.AddTask(
		"RenderSystem.Command.Submit",
		SystemTaskDomain::Render,
		SystemPhase::Late,
		0,
		std::move(submitAccess),
		ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){
			SubmitRenderPackets();
		}
	);
}

bool RenderSystem::decode(const YAML::Node& node){
	if(node["ShaderPath"])
		ShaderPath = node["ShaderPath"].as<std::string>();

	if(node["ShaderMaterial"]){
		ShaderMaterials.clear();
		YAML::Node materialsNode = node["ShaderMaterial"];
		for(auto material : materialsNode){
			ShaderMaterial shaderMaterial;
			shaderMaterial.filePath = material.first.as<std::string>();
			shaderMaterial.entryPoint = material.second.as<std::string>();
			ShaderMaterials.push_back(shaderMaterial);
		}
	}

	if(const YAML::Node clustered = node["ClusteredLighting"]; clustered && clustered.IsMap()){
		ClusteredLightingSettings settings{};
		try{
			if(clustered["Mode"]){
				settings.mode = ClusteredLightingModeName::Parse(
					clustered["Mode"].as<std::string>()
				);
			}
			if(clustered["ShowHeatmap"]) settings.showHeatmap = clustered["ShowHeatmap"].as<bool>();
			if(clustered["HeatmapMaxLights"]){
				settings.heatmapMaxLights = clustered["HeatmapMaxLights"].as<std::uint32_t>();
			}
			if(clustered["Validate"]) settings.validate = clustered["Validate"].as<bool>();
			if(clustered["LogStats"]) settings.logStats = clustered["LogStats"].as<bool>();
		} catch(const YAML::Exception&){
			settings = ClusteredLightingSettings{};
		}
		settings.Normalize();
		m_clusteredLightingSettings = settings;
	}

	// 検証用の起動引数 (--clustered-lighting 等) は実行時だけ上書きし、EngineConfigへは書き戻さない。
	m_clusteredLightingPersisted = m_clusteredLightingSettings;
	{
		std::vector<std::string> args;
		int argc = 0;
		if(LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)){
			for(int i = 0; i < argc; ++i){
				// 対象の引数はASCIIのみ。非ASCIIの引数はASCII部分だけ残す。
				std::string arg;
				for(const wchar_t* c = argv[i]; *c; ++c){
					if(*c < 0x80) arg.push_back(static_cast<char>(*c));
				}
				args.push_back(std::move(arg));
			}
			LocalFree(argv);
		}
		m_clusteredLightingOverridden =
			ApplyClusteredLightingLaunchOverrides(m_clusteredLightingSettings, args);
	}

	// 登録済みマテリアルごとに専用PSを生成・ロードする
	// (DeferredPSList / ForwardPSList / ForwardPSDebug を構築)
	// 対話起動の Editor では裏でコンパイルし、終わるまで前回の .cso で描く。検証と書き出したゲームは待つ。
	// 検証で裏の経路を通すには --hot-reload on を付ける。
	const bool background = m_context->editor && AssetHotReloadService::Active() && AssetHotReloadService::EnabledAtLaunch();
	LogShaderRecompileReport(ReCompilePixelShaders(
		background ? ShaderRecompileMode::Background : ShaderRecompileMode::Blocking), "config");
	
	return true;
}

YAML::Node RenderSystem::encode(){

	YAML::Node node;
	node["ShaderPath"] = ShaderPath;

	YAML::Node materialsNode;
	for(const auto& material : ShaderMaterials){
		materialsNode[material.filePath] = material.entryPoint;
	}

	node["ShaderMaterial"] = materialsNode;

	const ClusteredLightingSettings& saved = m_clusteredLightingOverridden
		? m_clusteredLightingPersisted
		: m_clusteredLightingSettings;
	YAML::Node clustered;
	clustered["Mode"] = std::string(ClusteredLightingModeName::ToString(saved.mode));
	clustered["ShowHeatmap"] = saved.showHeatmap;
	clustered["HeatmapMaxLights"] = saved.heatmapMaxLights;
	clustered["Validate"] = saved.validate;
	clustered["LogStats"] = saved.logStats;
	node["ClusteredLighting"] = clustered;

	return node;
}

void RenderSystem::DrawShadowAtlasDebugImage(ShadowMapPass* shadowPass, const char* viewName, float width){
	// Frame Graph経路ではAtlasはTransient（View間でPool共有）。最後にこのViewが使った物理資源を表示する。
	ID3D11ShaderResourceView* srv = shadowPass && shadowPass->shadowRenderTarget
		? shadowPass->shadowRenderTarget->srv.Get()
		: m_frameGraphRuntime.DebugTexture(std::string(viewName) + "/ShadowAtlas");
	if(!srv){
		ImGui::TextDisabled("Shadow atlas not rendered yet.");
		return;
	}
	ImGui::Image(srv, ImVec2(width, width));
	if(!shadowPass || !shadowPass->shadowRenderTarget){
		ImGui::TextDisabled("Frame Graph transient: the atlas memory is shared by views (shows the last writer).");
	}
}

void RenderSystem::SystemSetting() {

	float width = ImGui::GetContentRegionAvail().x;

	// EnvironmentMap settings (スカイスフィアから自動取得)
	if(ImGui::TreeNode("EnvironmentMap")){
		std::shared_ptr<TextureData> envTex = m_PlayerPass ? m_PlayerPass->lightingPass->m_EnvironmentMap : nullptr;
		if(envTex && envTex->pTexture){
			ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Using environment map texture:");
			ImGui::TextWrapped("%s", envTex->FilePath.c_str());
			float previewWidth = ImGui::GetContentRegionAvail().x;
			ImGui::Image(
				(ImTextureID)envTex->pTexture.Get(),
				ImVec2(previewWidth, previewWidth * 0.5f)
			);
		} else {
			ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1.0f), "No environment map source found in scene.");
			ImGui::TextDisabled("Add EnvironmentMapComponent + TextureComponent to an entity.");
		}
		ImGui::TreePop();
	}
	ImGui::Separator();

	// ISSUE-052: Transform変更検知と描画Packet / Boundsの差分更新。
	// 描画が古いまま残る (取りこぼし) と疑うときは Full rebuild に切り替えて比べる。
	if(ImGui::TreeNode("Change Tracking")){
		int mode = static_cast<int>(ChangeTracking::GetMode());
		const char* modes[] = {"Incremental", "Full rebuild (every frame)", "Verify (compare both)"};
		if(ImGui::Combo("Mode##ChangeTracking", &mode, modes, 3)){
			ChangeTracking::SetMode(static_cast<ChangeTracking::Mode>(mode));
		}
		ImGui::Text("Verify mismatches: %llu",
			static_cast<unsigned long long>(ChangeTracking::MismatchCount()));
		ImGui::TextDisabled("Launch: --render-change-tracking on|off|verify");
		ImGui::TreePop();
	}
	ImGui::Separator();

	// Player View のアンチエイリアス (EngineConfig.yaml: Graphics.TemporalAA, Features/TemporalAA)。
	if(m_context && m_context->config && ImGui::TreeNode("Anti-Aliasing")){
		EngineTemporalAAConfig& taa = m_context->config->engineConfig.graphics.temporalAA;
		int mode = taa.enabled ? 1 : 0;
		const char* modes[] = {"None", "TAA"};
		if(ImGui::Combo("Mode", &mode, modes, 2)){
			taa.enabled = mode == 1;
		}
		ImGui::BeginDisabled(!taa.enabled);
		ImGui::SliderFloat("Feedback", &taa.feedback, TemporalAAFeedbackMin, TemporalAAFeedbackMax, "%.3f");
		ImGui::SliderFloat("Sharpness", &taa.sharpness, 0.0f, TemporalAASharpnessMax, "%.2f");
		ImGui::EndDisabled();
		taa = ClampTemporalAAConfig(taa);
		ImGui::TextDisabled("Player View only (frame graph path). Saved to EngineConfig.yaml on exit.");
		ImGui::TreePop();
	}
	ImGui::Separator();

	if (ImGui::TreeNode("RenderDebug")) {
		if (ImGui::TreeNode("Editor View")) {
			width = ImGui::GetContentRegionAvail().x;
			ImGui::Image(
				m_EditorPass->result,
				ImVec2(width, m_EditorPass->lightingPass->pRenderTarget->size.y / m_EditorPass->lightingPass->pRenderTarget->size.x * width)
			);

			ImGui::Text("ShadowMap Render Target");
			DrawShadowAtlasDebugImage(m_EditorPass->shadowMapPass, "Editor", width);
			ImGui::TreePop();
		}
		ImGui::Separator();
		if (ImGui::TreeNode("Player View")) {
			width = ImGui::GetContentRegionAvail().x;

			ImGui::Image(
				m_PlayerPass->result,
				ImVec2(width, m_PlayerPass->playerRenderTarget->size.y / m_PlayerPass->playerRenderTarget->size.x * width)
			);

			ImGui::Text("ShadowMap Render Target");
			DrawShadowAtlasDebugImage(m_PlayerPass->shadowMapPass.get(), "Player", width);
			ImGui::TreePop();
		}
		ImGui::Separator();
		if (ImGui::TreeNode("GBuffer Render Targets")) {
			width = ImGui::GetContentRegionAvail().x;

			for (auto RT : m_PlayerPass->gBufferPass->pRenderTargets) {
				if (RT->type == RenderTargetType::RENDERTARGET_TYPE_COLOR_NO_DSV && RT->srv) {
					ImGui::Image(
						RT->srv.Get(),
						ImVec2(width, m_PlayerPass->playerRenderTarget->size.y / m_PlayerPass->playerRenderTarget->size.x * width)
					);
				}
			}
			ImGui::TreePop();
		}
		ImGui::TreePop();
	}
	if(ImGui::TreeNode("Render Graph")){
		m_frameGraphRuntime.DrawDebugUI(&m_context->renderer->GetGpuPassTimingProfiler());
		ImGui::TreePop();
	}
	if(ImGui::TreeNode("ShaderMaterials")){

		APPCONFIG& config = m_context->config->appConfig;
		const float childHeight = 300.0f;
		const float childChildHeight = 200.0f;

		// Safety checks
		if(ShaderMaterials.empty()){
			ImGui::TextDisabled("No shader materials configured.");
			if(ImGui::Button("Add Material")){
				ShaderMaterial def;
				def.filePath = "NewShader.hlsli";
				def.entryPoint = "ShadeMaterial_New";
				ShaderMaterials.push_back(def);
			}
			return;
		}

		static int selectedIndex = 0;

		//------------------------------------
		// 2カラム Table レイアウト
		//------------------------------------
		if(ImGui::BeginTable("MaterialTable", 2,
							 ImGuiTableFlags_Resizable |
							 ImGuiTableFlags_BordersInnerV |
							 ImGuiTableFlags_SizingStretchProp)){
			// 左：固定幅
			ImGui::TableSetupColumn("List", ImGuiTableColumnFlags_WidthFixed, 260.0f);
			// 右：残り全部
			ImGui::TableSetupColumn("Editor", ImGuiTableColumnFlags_WidthStretch);

			ImGui::TableNextRow();

			//====================================
			// 左ペイン：Material List
			//====================================
			ImGui::TableSetColumnIndex(0);
			ImGui::BeginChild("MaterialList", ImVec2(0, childHeight), true);
			ImGui::BeginChild("Materials", ImVec2(0, childChildHeight), true);

			for(int i = 0; i < (int)ShaderMaterials.size(); ++i){
				const auto& mat = ShaderMaterials[i];
				char label[256];
				snprintf(label, sizeof(label), "%02d: %s", i, mat.filePath.c_str());
				if(ImGui::Selectable(label, selectedIndex == i)){
					selectedIndex = i;
				}
			}
			ImGui::EndChild();
			ImGui::Separator();

			if(ImGui::Button("Add")){
				ShaderMaterial def;
				def.filePath = "NewShader.hlsli";
				def.entryPoint = "ShadeMaterial_New";
				ShaderMaterials.push_back(def);
				selectedIndex = (int)ShaderMaterials.size() - 1;
			}
			ImGui::SameLine();
			if(ImGui::Button("Remove") &&
			   selectedIndex >= 0 &&
			   selectedIndex < (int)ShaderMaterials.size()){
				ShaderMaterials.erase(
					ShaderMaterials.begin() + selectedIndex);
				selectedIndex = std::clamp(
					selectedIndex - 1, 0,
					(int)ShaderMaterials.size() - 1);
			}
			ImGui::SameLine();

			if(ImGui::Button("Duplicate") &&
			   selectedIndex >= 0 &&
			   selectedIndex < (int)ShaderMaterials.size()){
				ShaderMaterials.push_back(
					ShaderMaterials[selectedIndex]);
			}

			ImGui::Separator();

			if(ImGui::Button("Up") && selectedIndex > 0){
				std::swap(ShaderMaterials[selectedIndex],
						  ShaderMaterials[selectedIndex - 1]);
				--selectedIndex;
			}
			ImGui::SameLine();
			if(ImGui::Button("Down") &&
			   selectedIndex + 1 < (int)ShaderMaterials.size()){
				std::swap(ShaderMaterials[selectedIndex],
						  ShaderMaterials[selectedIndex + 1]);
				++selectedIndex;
			}

			ImGui::EndChild();

			//====================================
			// 右ペイン：Editor
			//====================================
			ImGui::TableSetColumnIndex(1);
			ImGui::BeginChild("MaterialEditor", ImVec2(0, childHeight), true);

			if(selectedIndex >= 0 &&
			   selectedIndex < (int)ShaderMaterials.size()){
				auto& mat = ShaderMaterials[selectedIndex];

				ImGui::Text("Index: %d", selectedIndex);
				ImGui::Separator();

				// File Path
				ImGui::UndoInputText("File Path",   &mat.filePath,   512);

				// Entry Point
				ImGui::UndoInputText("Entry Point", &mat.entryPoint, 128);

				ImGui::Separator();

				if(ImGui::Button("Save Config")){
					m_context->config->SaveApplicationConfig(APPLICATION_CONFIG_PATH);
				}
				ImGui::SameLine();
				if(ImGui::Button("Recompile")){
					LogShaderRecompileReport(ReCompilePixelShaders(ShaderRecompileMode::Background), "Recompile button");
				}
			} else{
				ImGui::TextDisabled("No selection");
			}

			ImGui::EndChild();

			ImGui::EndTable();
		}
		ImGui::TreePop();
	}
}

void RenderSystem::DrawRenderLayerToggleUI() {

	ImGui::SameLine();

	std::string previewText;
	for (int i = 0; i < (int)RenderLayer::MaxRenderLayer; ++i) {
		if (editorRenderLayerVisible[i]) {
			if (!previewText.empty()) previewText += ", ";
			previewText += GetRenderLayerName(static_cast<RenderLayer>(i));
		}
	}
	if (previewText.empty()) previewText = "None";

	if (ImGui::BeginCombo("##Visible Layers", previewText.c_str())) {
		for (int i = 0; i < (int)RenderLayer::MaxRenderLayer; ++i) {
			ImGui::Selectable(
				GetRenderLayerName(static_cast<RenderLayer>(i)),
				&editorRenderLayerVisible[i],
				ImGuiSelectableFlags_DontClosePopups
			);
		}
		ImGui::EndCombo();
	}
}

const CameraEntityData RenderSystem::FindCameraEntity() {

	CameraEntityData cameraData{};
	for (auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) {
		auto context = scene->GetSceneContext();
		// カメラを取得
		auto entities = context->component->FindEntitiesWithComponent<CameraComponent>();
		if (entities.empty()) {
			continue;
		}
		cameraData.ref = EntityRef(entities[0], context);
		cameraData.cameraComponent = context->component->GetComponent<CameraComponent>(cameraData.ref.GetEntityID());
		cameraData.transformComponent = context->component->GetComponent<TransformComponent>(cameraData.ref.GetEntityID());
		return cameraData;
	}
	return cameraData;
}

void RenderSystem::ControlButton(){

	if(!PlayButtonTexture.get()->pTexture){
		return;
	}

	ImTextureRef Play;
	Play._TexID = (ImTextureID)PlayButtonTexture.get()->pTexture.Get();
	ImTextureRef Pause;
	Pause._TexID = (ImTextureID)PauseButtonTexture.get()->pTexture.Get();
	ImTextureRef Stop;
	Stop._TexID = (ImTextureID)StopButtonTexture.get()->pTexture.Get();
	ImTextureRef Step;
	Step._TexID = (ImTextureID)StepButtonTexture.get()->pTexture.Get();

	ImVec4 DefaultButtonColor = ImVec4(1.0f, 1.0f, 1.0f, 0.8f);
	ImVec4 StopButtonColor = ImVec4(1.0f, 1.0f, 1.0f, 0.8f);
	if(m_context->sceneManager->State == SceneManagerState::Stopped){
		StopButtonColor = ImVec4(0.5f, 0.5f, 0.5f, 1.0f);
	}
	ImGui::BeginDisabled(m_context->sceneManager->State == SceneManagerState::Stopped);

	if(ImGui::ImageButton("Stop", Stop, ImVec2(20, 20),ImVec2(0,0),ImVec2(1,1),ImVec4(0,0,0,0), StopButtonColor)){
		if(m_context->sceneManager->State != SceneManagerState::Stopped){

			m_context->sceneManager->State = SceneManagerState::Stopped; // シーンの状態をエディタに戻す
			ImGui::SetWindowFocus("Editor View");
		}
	}
	ImGui::EndDisabled();

	ImGui::SameLine();

	// ツールバー内容
	if(m_context->sceneManager->State == SceneManagerState::Playing){
		if(ImGui::ImageButton("Pause", Pause, ImVec2(20, 20), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), DefaultButtonColor)){
			m_context->sceneManager->State = SceneManagerState::Paused; // シーンの状態を 一時停止に変更
		}
	} else{
		if(ImGui::ImageButton("Play", Play, ImVec2(20, 20), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), DefaultButtonColor)){
			m_context->sceneManager->State = SceneManagerState::Playing; // シーンの状態を再生中に変更
			ImGui::SetWindowFocus("Play View");
		}
	}
	ImGui::SameLine();
	if(ImGui::ImageButton("Step", Step, ImVec2(20, 20), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), DefaultButtonColor)){
		m_context->sceneManager->State = SceneManagerState::Step; // シーンの状態を ステップに変更
	}
}

void RenderSystem::PlayerView(){

	auto restoreMainRenderTarget = [this](){
		m_context->graphics->GetDeviceContext()->OMSetRenderTargets(
			1,
			m_context->graphics->GetpRenderTargetView(),
			m_context->graphics->GetDepthStencilView()
		);
	};

	// 検証用 --player-view-realtime: Dock裏Tabでも描画させる（ImGui Tab選択のみ）。
	const bool realtimePlayerView = m_frameGraphRuntime.PlayerViewRealtime();
	if(realtimePlayerView) ImGui::SetNextWindowFocus();
	if(!ImGui::Begin("Play View", showPlayer, MImGui::StartupWindowFlags())){
		ImGui::End();
		restoreMainRenderTarget();
		return;
	}

	ControlButton();
	ImGui::Separator();

	const CameraEntityData cameraData = FindCameraEntity();
	if(!cameraData.cameraComponent){
		ImGui::Text("No Camera Component found.");
		ImGui::End();
		restoreMainRenderTarget();
		return;
	}

	const ImVec2 avail = ImGui::GetContentRegionAvail();
	if(avail.x <= 0.0f || avail.y <= 0.0f){
		ImGui::End();
		restoreMainRenderTarget();
		return;
	}

	const Vector2 playerSize = realtimePlayerView
		? Vector2(
			static_cast<float>(m_frameGraphRuntime.PlayerViewRealtimeWidth()),
			static_cast<float>(m_frameGraphRuntime.PlayerViewRealtimeHeight()))
		: Vector2(avail.x, avail.y);
	m_context->PlayerScreenSize = playerSize;

	RenderPassContext renderPassContext(
		RenderPhase::PHASE_GBUFFER,
		playerRenderLayerVisible,
		cameraData,
		playerSize
	);

	const SceneManagerState state = m_context->sceneManager->State;
	const bool throttledState = !realtimePlayerView && (
		state == SceneManagerState::Stopped ||
		state == SceneManagerState::Paused);
	const bool shouldRender = PlayerViewRefreshPolicy::ShouldRender(
		throttledState,
		lazyTimer,
		m_PlayerPass->result != nullptr
	);

	if(shouldRender){
		if(throttledState) lazyTimer = 0.0f;
		m_PlayerPass->Execute(renderPassContext);
	}

	if(m_PlayerPass->result){
		ImGui::Image((ImTextureRef)m_PlayerPass->result, avail);
		ShowPlayerViewToInput(m_context->input, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetCurrentWindow());
	}else{
		ImGui::TextDisabled("Player render output is not available.");
	}
	ImGui::End();
	restoreMainRenderTarget();
}

void RenderSystem::LogShaderRecompileReport(const ShaderRecompileReport& report, const char* trigger){
	DebugLogService* debug = m_context ? m_context->debug : nullptr;
	if(!debug) return;
	if(report.started > 0 && report.pending){
		debug->Info(std::string("Material shaders (") + trigger + "): compiling " + std::to_string(report.started) +
			" in the background", "RenderSystem");
	}
	// コンパイルエラーは Editor の Console へ。直前の Shader を使い続けていることも書く。
	for(const std::string& error : report.errors){
		debug->Log(LogLevel::Error, std::string("Material shader compile failed (") + trigger +
			"), keeping the previous shader: " + error, "RenderSystem", __FILE__, __LINE__);
	}
	if(report.compiled > 0 || report.failed > 0){
		debug->Info(std::string("Material shaders (") + trigger + "): compiled " + std::to_string(report.compiled) +
			", failed " + std::to_string(report.failed), "RenderSystem");
	}
}

// Material Shader の生成とコンパイル。
//
//   1. 必要な Permutation (Material ごとの Deferred / Forward + Debug 2 種) を並べ、依存ファイルの内容ハッシュで
//      ShaderCompileCache.yaml と比べる
//   2. 作り直すものを ShaderCompileBatch で並列にコンパイルする
//        Blocking:   終わるまで待つ (非対話起動・書き出したゲーム。描画結果を変えないため)
//        Background: 始めたら戻る。それまでの Shader で描画を続け、終わったら PollBackgroundShaders が
//                    もう一度ここを通して差し替える
//   3. .cso と Cache を書き、Shader を差し替える
//
// コンパイル結果は依存ファイルのハッシュを含む key で引く。コンパイル中にソースが変わったら key が合わず、
// もう一度コンパイルする。
RenderSystem::ShaderRecompileReport RenderSystem::ReCompilePixelShaders(ShaderRecompileMode mode){
	namespace fs = std::filesystem;
	using ShaderPtr = std::shared_ptr<PixelShaderData>;
	using Deps = std::vector<std::pair<std::string, long long>>;
	constexpr const char* kShaderModel = "ps_5_0";
	ShaderRecompileReport report;

	// 起動計測 (ISSUE-095): 再コンパイルした Permutation 数。0 なら Cache が効いた Warm 起動。
	struct StartupShaderStats {
		diagnostics::startup::Scope scope{ "render.materialShaders" };
		double compiled = 0.0;
		double permutations = 0.0;
		~StartupShaderStats(){
			diagnostics::startup::AddValue("shader.material.compiled", compiled);
			diagnostics::startup::AddValue("shader.material.permutations", permutations);
		}
	} startupShaderStats;
	startupShaderStats.permutations = static_cast<double>(ShaderMaterials.size() * 2 + 2); // Deferred / Forward + Debug 2 種

	// Material Shaderの生成元 (Source/Shader) と生成先 (AutoGen) はEngine同梱。
	const fs::path shaderDir =
		project::PathFromEngineString(project::EngineAssetPath(ShaderPath));
	fs::create_directories(shaderDir);

	const fs::path shaderRoot = shaderDir.parent_path().empty() ? shaderDir : shaderDir.parent_path();
	const fs::path cachePath = shaderDir / "ShaderCompileCache.yaml";

	// 依存ファイルの stamp はファイル内容のハッシュ (FNV-1a 64bit) とする。
	// 更新時刻はgit checkout / worktree作成で変わるため、時刻を使うと
	// コミット済みキャッシュが常に外れて起動のたびに全Shaderを再コンパイルしていた。
	// ISSUE-096: 共通 Header は Permutation ごとに同じファイルを読むので 1 回の呼び出しの中で覚えておく。
	std::unordered_map<std::wstring, long long> stampMemo;
	std::unordered_map<std::wstring, std::vector<fs::path>> includeMemo;
	auto hashFile = [](const fs::path& p) -> long long{
		std::ifstream file(p, std::ios::binary);
		if(!file){
			return -1;
		}
		unsigned long long hash = 1469598103934665603ull;
		char buffer[64 * 1024];
		while(file.read(buffer, sizeof(buffer)) || file.gcount() > 0){
			const std::streamsize count = file.gcount();
			for(std::streamsize i = 0; i < count; ++i){
				hash ^= static_cast<unsigned char>(buffer[i]);
				hash *= 1099511628211ull;
			}
		}
		return static_cast<long long>(hash);
		};
	auto getStamp = [&](const fs::path& p) -> long long{
		const std::wstring key = p.lexically_normal().wstring();
		if(auto found = stampMemo.find(key); found != stampMemo.end()) return found->second;
		const long long stamp = hashFile(p);
		stampMemo.emplace(key, stamp);
		return stamp;
		};

	// キャッシュに記録するパスは Engine Root からの相対パスにする。
	// 絶対パスだとworktree / インストール先ごとにキャッシュが一致しなくなる。
	const fs::path engineRoot =
		project::PathFromEngineString(project::EngineAssetPath(".")).lexically_normal();
	auto cacheKey = [&engineRoot](const fs::path& p) -> std::string{
		if(!engineRoot.empty() && p.is_absolute()){
			const fs::path relative = p.lexically_relative(engineRoot);
			if(!relative.empty() && relative.native().rfind(L"..", 0) != 0){
				return relative.generic_string();
			}
		}
		return p.generic_string();
		};

	auto makeDeps = [&](const fs::path& materialPath, bool forward, bool includeMaterialCount){
		Deps deps;
		// #include をたどって、読み込むファイルをすべて数える (条件付きの物も含む)。
		std::set<std::wstring> seen;
		std::function<void(const fs::path&)> addFile = [&](const fs::path& file){
			const fs::path p = file.lexically_normal();
			if(!seen.insert(p.wstring()).second) return;
			deps.emplace_back(cacheKey(p), getStamp(p));
			auto found = includeMemo.find(p.wstring());
			if(found == includeMemo.end()){
				std::vector<fs::path> children;
				std::ifstream text(p);
				for(std::string line; std::getline(text, line);){
					const std::size_t start = line.find_first_not_of(" \t");
					if(start == std::string::npos || line.compare(start, 8, "#include") != 0) continue;
					const std::size_t open = line.find('"', start), close = open == std::string::npos ? open : line.find('"', open + 1);
					if(close != std::string::npos) children.push_back(p.parent_path() / line.substr(open + 1, close - open - 1));
				}
				found = includeMemo.emplace(p.wstring(), std::move(children)).first;
			}
			for(const fs::path& child : found->second) addFile(child);
		};
		addFile(shaderRoot / "common.hlsl");
		addFile(shaderRoot / "Material/MaterialDefine.hlsli");
		addFile(shaderRoot / "Material/MaterialFunc.hlsli");
		addFile(shaderRoot / "Material" / (forward ? "FowardFunc.hlsli" : "DeferredFunc.hlsli"));
		if(!materialPath.empty()) addFile(shaderRoot / "Material" / materialPath);
		if(includeMaterialCount){
			deps.emplace_back("__materialCount__", static_cast<long long>(ShaderMaterials.size()));
		}
		return deps;
		};

	// ---- 生成するソース ----
	auto includes = [](bool forward, bool material){
		std::string text =
			"#include \"../commonDefine.h\"\n"
			"#include \"../common.hlsl\"\n";
		if(material){
			text += "#include \"../Material/MaterialDefine.hlsli\"\n";
			text += forward ? "#include \"../Material/FowardFunc.hlsli\"\n" : "#include \"../Material/DeferredFunc.hlsli\"\n";
			text += "#include \"../Material/MaterialFunc.hlsli\"\n";
		}
		return text;
		};
	auto deferredSource = [&](const std::string& materialPath, const std::string& entryPoint, size_t index){
		return includes(false, true) +
			"#include \"../Material/" + materialPath + "\"\n"
			"\n"
			"float4 main(PS_IN In) : SV_Target\n"
			"{\n"
			"    if (GetMaterialID(In) != " + std::to_string(index) + "u)\n"
			"    {\n"
			"        discard;\n"
			"    }\n"
			"\n"
			"    MaterialInput input = GetMaterialInput(In);\n"
			"    return " + entryPoint + "(input);\n"
			"}\n";
		};
	auto forwardSource = [&](const std::string& materialPath, const std::string& entryPoint){
		return includes(true, true) +
			"#include \"../Material/" + materialPath + "\"\n"
			"\n"
			"float4 main(PS_IN In) : SV_Target\n"
			"{\n"
			"    MaterialInput input = GetMaterialInput(In);\n"
			"    float4 Result = " + entryPoint + "(input);\n"
			"\n"
			"    if (Result.a <= ALPHA_CLIP_THRESHOLD)\n"
			"    {\n"
			"        discard;\n"
			"    }\n"
			"\n"
			"    float4 fog = EvaluateSceneFog(EnvSampler, input.worldPos, CameraPosition.xyz);\n"
			"    Result.rgb = lerp(Result.rgb, fog.rgb, fog.a);\n"
			"    return Result;\n"
			"}\n";
		};
	auto deferredDebugSource = [&](){
		return includes(false, true) +
			"\n"
			"float4 main(PS_IN In) : SV_Target\n"
			"{\n"
			"    if (GetMaterialID(In) < " + std::to_string(ShaderMaterials.size()) + "u)\n"
			"    {\n"
			"        discard;\n"
			"    }\n"
			"    return float4(1, 0, 1, 1);\n"
			"}\n";
		};
	auto forwardDebugSource = [&](){
		return includes(true, false) +
			"\n"
			"float4 main(PS_IN In) : SV_Target\n"
			"{\n"
			"    return float4(1, 0, 1, 1);\n"
			"}\n";
		};

	// ---- 1. 必要な Permutation ----
	struct Permutation {
		std::string name;        // 生成するファイルの名前 (拡張子なし)
		fs::path hlsl;
		fs::path cso;
		std::string entryPoint;  // Debug は空
		std::string material;
		std::string source;
		Deps deps;
		std::string key;         // コンパイル結果を引く key (名前 + 依存のハッシュ)
		YAML::Node cached;
		ShaderPtr previous;
		ShaderPtr shader;
		bool reuse = false;
		bool failed = false;
	};

	YAML::Node cacheRoot;
	try{
		if(fs::exists(cachePath)) cacheRoot = YAML::LoadFile(cachePath.string());
	} catch(const std::exception&){
		cacheRoot = YAML::Node();
	}
	// 途中で切れた Cache などで Map でなければ、無いものとして扱う。
	if(!cacheRoot.IsMap()) cacheRoot = YAML::Node(YAML::NodeType::Map);
	const YAML::Node& cache = cacheRoot;

	const size_t materialCount = ShaderMaterials.size();
	std::vector<Permutation> permutations;
	permutations.reserve(materialCount * 2 + 2); // Deferred[n], Forward[n], DeferredDebug, ForwardDebug

	auto addPermutation = [&](std::string name, std::string material, std::string entryPoint, std::string source,
		Deps deps, YAML::Node cached, ShaderPtr previous){
		Permutation item;
		item.name = std::move(name);
		item.hlsl = shaderDir / (item.name + ".hlsl");
		item.cso = shaderDir / (item.name + ".cso");
		item.material = std::move(material);
		item.entryPoint = std::move(entryPoint);
		item.source = std::move(source);
		item.deps = std::move(deps);
		item.key = item.name + "|" + item.entryPoint;
		for(const auto& [path, stamp] : item.deps) item.key += "|" + path + "=" + std::to_string(stamp);
		item.cached.reset(cached);
		item.previous = std::move(previous);
		permutations.push_back(std::move(item));
		};
	auto cachedAt = [&](const char* section, size_t index) -> YAML::Node{
		const YAML::Node sequence = cache[section];
		if(sequence && sequence.IsSequence() && index < sequence.size()) return sequence[index];
		return YAML::Node();
		};
	auto cachedMap = [&](const char* section) -> YAML::Node{
		const YAML::Node node = cache[section];
		return node ? node : YAML::Node();
		};

	for(size_t i = 0; i < materialCount; ++i){
		const ShaderMaterial& mat = ShaderMaterials[i];
		const std::string material = fs::path(mat.filePath).generic_string();
		addPermutation("DeferredRenderingPS_" + std::to_string(i), material, mat.entryPoint,
			deferredSource(material, mat.entryPoint, i), makeDeps(fs::path(mat.filePath), false, false),
			cachedAt("Deferred", i), i < DeferredPSList.size() ? DeferredPSList[i] : ShaderPtr{});
	}
	for(size_t i = 0; i < materialCount; ++i){
		const ShaderMaterial& mat = ShaderMaterials[i];
		const std::string material = fs::path(mat.filePath).generic_string();
		addPermutation("ForwardRenderingPS_" + std::to_string(i), material, mat.entryPoint,
			forwardSource(material, mat.entryPoint), makeDeps(fs::path(mat.filePath), true, false),
			cachedAt("Forward", i), i < ForwardPSList.size() ? ForwardPSList[i] : ShaderPtr{});
	}
	addPermutation("DeferredRenderingPS_Debug", "", "", deferredDebugSource(), makeDeps(fs::path(), false, true),
		cachedMap("DeferredDebug"), DeferredPSList.size() > materialCount ? DeferredPSList.back() : ShaderPtr{});
	addPermutation("ForwardRenderingPS_Debug", "", "", forwardDebugSource(), makeDeps(fs::path(), true, false),
		cachedMap("ForwardDebug"), ForwardPSDebug);

	auto cacheMatches = [&](const Permutation& item) -> bool{
		const YAML::Node& entry = item.cached;
		std::error_code ec;
		if(!entry || !entry.IsMap() || !fs::exists(item.cso, ec)) return false;
		try{
			auto equals = [&](const char* name, const std::string& value){
				return entry[name] && entry[name].as<std::string>() == value;
				};
			if(!equals("hlsl", cacheKey(item.hlsl)) || !equals("cso", cacheKey(item.cso)) ||
				!equals("entryPoint", item.entryPoint) || !equals("material", item.material) ||
				!equals("shaderModel", kShaderModel)) return false;
			const YAML::Node deps = entry["deps"];
			if(!deps || !deps.IsSequence() || deps.size() != item.deps.size()) return false;
			for(size_t i = 0; i < item.deps.size(); ++i){
				const YAML::Node dep = deps[i];
				if(!dep["path"] || !dep["stamp"] || dep["path"].as<std::string>() != item.deps[i].first ||
					dep["stamp"].as<long long>() != item.deps[i].second) return false;
			}
			return true;
		} catch(const std::exception&){
			return false;
		}
		};
	for(Permutation& item : permutations) item.reuse = cacheMatches(item);

	// ISSUE-096: 起動時 (まだ 1 つも Pixel Shader を持っていない) は既存の .cso を並列に読み込んで
	// Pixel Shader を作っておく (Driver の Shader 変換が 1 個あたり数 ms かかる)。下の通常経路の
	// Load は Resource Cache に当たる。.cso が古くて作り直す場合は Reload で入れ替わる。
	auto exists = [](const fs::path& path){
		std::error_code ec;
		return fs::is_regular_file(path, ec);
		};
	if(DeferredPSList.empty() && ForwardPSList.empty() && !ForwardPSDebug){
		ResourceService* resourceService = m_context->resource;
		std::vector<std::future<void>> preloads;
		preloads.reserve(permutations.size());
		for(const Permutation& item : permutations){
			if(!exists(item.cso)) continue;
			try{
				preloads.push_back(std::async(std::launch::async, [resourceService, key = item.cso.string()](){
					resourceService->Load<PixelShaderData>(key);
				}));
			} catch(const std::exception&){
				break; // スレッドを作れなければ通常経路で 1 つずつ読む
			}
		}
		for(std::future<void>& preload : preloads) preload.wait();
	}

	auto assignLists = [&](){
		DeferredPSList.clear();
		ForwardPSList.clear();
		for(size_t i = 0; i < materialCount; ++i) DeferredPSList.push_back(permutations[i].shader);
		for(size_t i = 0; i < materialCount; ++i) ForwardPSList.push_back(permutations[materialCount + i].shader);
		if(permutations[materialCount * 2].shader) DeferredPSList.push_back(permutations[materialCount * 2].shader);
		ForwardPSDebug = permutations[materialCount * 2 + 1].shader;
		};
	// 新しい Shader が無いときに使うもの: 今の Shader、無ければディスクにある前回の .cso。
	auto fallback = [&](const Permutation& item) -> ShaderPtr{
		if(item.previous) return item.previous;
		return exists(item.cso) ? m_context->resource->Load<PixelShaderData>(item.cso.string()) : ShaderPtr{};
		};

	// ---- 2. コンパイル ----
	auto collectResults = [&](){
		for(graphics::ShaderCompileResult& result : m_shaderBuild.TakeResults()){
			std::string key = result.key;
			m_shaderResults.insert_or_assign(std::move(key), std::move(result));
		}
		};
	if(m_shaderBuild.Active() && (mode == ShaderRecompileMode::Blocking || m_shaderBuild.Done())) collectResults();

	if(!m_shaderBuild.Active()){
		std::vector<graphics::ShaderCompileRequest> requests;
		for(const Permutation& item : permutations){
			if(item.reuse || m_shaderResults.contains(item.key)) continue;
			std::ofstream ofs(item.hlsl, std::ios::trunc);
			ofs << item.source;
			ofs.close();
			if(!ofs){
				graphics::ShaderCompileResult result;
				result.key = item.key;
				result.error = "Failed to write " + item.hlsl.string();
				m_shaderResults.insert_or_assign(item.key, std::move(result));
				continue;
			}
			graphics::ShaderCompileRequest request;
			request.key = item.key;
			request.source = item.hlsl;
			request.target = kShaderModel;
			request.flags = D3DCOMPILE_ENABLE_STRICTNESS;
			// 生成した .cso は Debug と Release、書き出したゲームが共有するので、Debug でも最適化して同じものを作る。
			requests.push_back(std::move(request));
		}
		if(!requests.empty()){
			startupShaderStats.compiled = static_cast<double>(requests.size());
			report.started = requests.size();
			m_shaderBuild.Start(std::move(requests), mode == ShaderRecompileMode::Background);
			if(mode == ShaderRecompileMode::Blocking) collectResults();
		}
	}
	if(m_shaderBuild.Active()){
		// 裏でコンパイル中。終わるまで今の Shader のまま描く。
		report.pending = true;
		for(Permutation& item : permutations) item.shader = fallback(item);
		assignLists();
		return report;
	}

	// ---- 3. 差し替え ----
	bool cacheDirty = true;
	try{
		cacheDirty = !(cache["Version"] && cache["Version"].as<int>() == 2 &&
			cache["Deferred"] && cache["Deferred"].IsSequence() && cache["Deferred"].size() == materialCount &&
			cache["Forward"] && cache["Forward"].IsSequence() && cache["Forward"].size() == materialCount);
	} catch(const std::exception&){
		cacheDirty = true;
	}

	for(Permutation& item : permutations){
		const std::string csoKey = item.cso.string();
		if(item.reuse){
			item.shader = item.previous ? item.previous : m_context->resource->Load<PixelShaderData>(csoKey);
			continue;
		}
		cacheDirty = true;
		std::string error;
		const auto found = m_shaderResults.find(item.key);
		if(found == m_shaderResults.end()){
			error = "no compile result";
		} else if(!found->second.ok){
			error = found->second.error;
		} else{
			std::ofstream ofs(item.cso, std::ios::binary | std::ios::trunc);
			ofs.write(found->second.bytecode.data(), static_cast<std::streamsize>(found->second.bytecode.size()));
			ofs.close();
			if(!ofs) error = "Failed to write " + csoKey;
		}
		if(error.empty()){
			++report.compiled;
			// 使用中でも読み直して中身を入れ替える (ISSUE-054)。Cache に無ければ通常の Load。
			item.shader = m_context->resource->Reload<PixelShaderData>(csoKey);
			if(!item.shader) error = "load failed";
		}
		if(!error.empty()){
			OutputDebugStringA((item.name + " compile failed\n" + error + "\n").c_str());
			++report.failed;
			report.errors.push_back(item.name + (item.material.empty() ? std::string() : " (" + item.material + ")") + ": " + error);
			item.failed = true;
			item.shader = fallback(item);
		}
	}
	// 失敗した結果も残さない: 次に呼ばれたらコンパイルし直してエラーを出す (ISSUE-054)。
	m_shaderResults.clear();
	assignLists();

	if(!cacheDirty){
		return report; // ISSUE-096: 全部 Cache どおりなら書き直さない (Debug の YAML 出力が重い)
	}

	auto makeEntry = [&](const Permutation& item) -> YAML::Node{
		YAML::Node entry(YAML::NodeType::Map);
		if(item.failed || !item.shader){
			// 添字で引く Sequence なので、失敗した位置にも Map を置いて位置を保つ。
			entry["failed"] = true;
			return entry;
		}
		entry["hlsl"] = cacheKey(item.hlsl);
		entry["cso"] = cacheKey(item.cso);
		entry["entryPoint"] = item.entryPoint;
		entry["material"] = item.material;
		entry["shaderModel"] = std::string(kShaderModel);
		YAML::Node deps(YAML::NodeType::Sequence);
		for(const auto& [path, stamp] : item.deps){
			YAML::Node dep;
			dep["path"] = path;
			dep["stamp"] = stamp;
			deps.push_back(dep);
		}
		entry["deps"] = deps;
		return entry;
		};
	YAML::Node newCache;
	newCache["DeferredDebug"] = makeEntry(permutations[materialCount * 2]);
	newCache["ForwardDebug"] = makeEntry(permutations[materialCount * 2 + 1]);
	newCache["Version"] = 2;
	YAML::Node deferredSeq(YAML::NodeType::Sequence);
	YAML::Node forwardSeq(YAML::NodeType::Sequence);
	for(size_t i = 0; i < materialCount; ++i) deferredSeq.push_back(makeEntry(permutations[i]));
	for(size_t i = 0; i < materialCount; ++i) forwardSeq.push_back(makeEntry(permutations[materialCount + i]));
	newCache["Deferred"] = deferredSeq;
	newCache["Forward"] = forwardSeq;

	try{
		YAML::Emitter emitter;
		emitter << newCache;

		std::ofstream ofs(cachePath, std::ios::trunc);
		if(ofs){
			ofs << emitter.c_str();
		}
	} catch(const std::exception& e){
		OutputDebugStringA((std::string("ShaderCompileCache.yaml write failed: ") + e.what() + "\n").c_str());
	}
	return report;
}

bool RenderSystem::PollBackgroundShaders(ShaderRecompileReport& report){
	if(!m_shaderBuild.Done()) return false;
	report = ReCompilePixelShaders(ShaderRecompileMode::Background);
	return !report.pending; // コンパイル中にソースが変わっていたら、変わった分をもう一度始めている
}

void RenderSystem::EditorView(){

	GraphicsContext* graphicsContext = m_context->graphics;
	ID3D11DeviceContext* deviceContext = graphicsContext->GetDeviceContext();

	ViewWindow* viewWindow = m_context->editor->GetUI<ViewWindow>();

	TransformComponent editorCameraTransform;
	editorCameraTransform.position = viewWindow->m_EditorCameraPosition;
	editorCameraTransform.SetRotationEuler(viewWindow->m_editorCameraRotation);

	CameraComponent editorCamera;
	editorCamera.FOV = DirectX::XM_PIDIV4;
	editorCamera.NearClip = 0.01f;
	editorCamera.FarClip = 1000.0f;
	editorCamera.isLock = false;
	editorCamera.viewMatrix = DirectX::XMMatrixLookAtLH(
		editorCameraTransform.position.ToXMVECTOR(),
		(editorCameraTransform.position + editorCameraTransform.front()).ToXMVECTOR(),
		{ 0.0f, 1.0f, 0.0f }
	);
	CameraEntityData cameraData;
	cameraData.cameraComponent = &editorCamera;
	cameraData.transformComponent = &editorCameraTransform;

	RenderPassContext renderPassContext(
		RenderPhase::PHASE_GBUFFER,
		editorRenderLayerVisible,
		cameraData,
		m_context->EditorScreenSize
	);
	m_EditorPass->Execute(renderPassContext);
}
