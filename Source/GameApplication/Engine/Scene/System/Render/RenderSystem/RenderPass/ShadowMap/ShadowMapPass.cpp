// =======================================================================
// 
// ShadowMapPass.cpp
// 
// =======================================================================
#include "ShadowMapPass.h"
#include "../../RenderQuality.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "sceneManager.h"
#include "../RenderPassContext.h"
#include "../../renderPhase.h"

#include "scene.h"
#include "System/Render/RenderSystem/Renderable/IRenderable.h"
#include "System/Render/RenderSystem/RenderTarget/renderTarget.h"
#include "Component/transformComponent.h"
#include "Registry/componentRegistry.h"
#include "Resources/Data/pixelShaderData.h"
#include "Resources/Data/vertexShaderData.h"

#include "Shader/commonDefine.h"

#include "Graphics/graphicsContext.h"
#include "Graphics/RHI/RHIService.h"
#include "Registry/systemRegistry.h"
#include "System/Render/Culling/ShadowRenderPacketCullingView.h"
#include "System/Render/Lighting/ClusteredLightGrid.h"
#include "System/Render/Lighting/LightGpuSubmissionPolicy.h"
#include "System/Render/Lighting/LocalLightShadowProjection.h"
#include "System/Render/Lighting/PointShadowFaceLayout.h"
#include "System/Render/RenderSystem/Renderable/Model/RenderableModel.h"
#include "System/Render/StaticBatch/StaticBatchShadowSubmission.h"
#include <Component/LightComponent.h>
#include <Component/cameraComponent.h>
#include <Component/environmentMapComponent.h>
#include <Component/materialComponent.h>
#include "System/Render/MaterialGraph/MaterialGraphRuntime.h"
#include "System/Voxel/voxelSystem.h"
#include <System/Render/RenderSystem/Renderable/Terrain/RenderableTerrain.h>
#include <System/Render/RenderSystem/Renderable/Wave/RenderableWave.h>
#include <System/Render/RenderSystem/Renderable/Particle/RenderableParticle.h>
#include <System/Render/RenderSystem/Renderable/BillBoard/RenderableBillBoard.h>

void ShadowMapPass::Initialize(RenderSystem* renderSystem, SceneManagerContext* context) {
	m_renderSystem = renderSystem;
	m_context = context;

	D3D11_SAMPLER_DESC desc = {};
	desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
	desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	desc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;

	context->graphics->GetDevice()->CreateSamplerState(&desc, &shadowSampler);

	// Shadow AtlasはFrame Graph経路ではTransient Pool（Player / Editor共有）から毎Frame割り当てる。
	// Legacy経路（--legacy-frame）だけが自前Atlasを遅延生成する（EnsureOwnedShadowTarget）。
	shadowRenderTarget = nullptr;

	renderables.clear();
	renderables.push_back(renderSystem->GetRenderable<RenderableModel>());
	renderables.push_back(renderSystem->GetRenderable<RenderableTerrain>());
	//renderables.push_back(renderSystem->GetRenderable<RenderableWave>());
	//renderables.push_back(renderSystem->GetRenderable<RenderableParticle>());
	renderables.push_back(renderSystem->GetRenderable<RenderableBillBoard>());

	m_RenderablePixelShader = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\shadowPS.cso");
	m_RenderableVertexShader = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\commonVS.cso");

	D3D11_RASTERIZER_DESC rsDesc = {};
	rsDesc.FillMode = D3D11_FILL_SOLID;
	rsDesc.CullMode = D3D11_CULL_NONE;     // 髪や布のような 1 枚の面も、裏から照らされた時に影を落とす
	rsDesc.MultisampleEnable = FALSE;

	// Directional / CSMは従来どおりDepth Clampを許可する。
	// ライト空間Near面より手前のCasterを保持するために必要となる。
	rsDesc.DepthClipEnable = FALSE;
	HRESULT hr = context->graphics->GetDevice()->CreateRasterizerState(
		&rsDesc,
		&depthClampRS
	);
	assert(SUCCEEDED(hr));

	// Point / SpotはPerspective ProjectionなのでDepth Clipを有効化する。
	// Near/Far外の形状を深度端へクランプすると、面方向依存の偽Shadowになり得る。
	rsDesc.DepthClipEnable = TRUE;
	hr = context->graphics->GetDevice()->CreateRasterizerState(
		&rsDesc,
		&perspectiveShadowRS
	);
	assert(SUCCEEDED(hr));
}

void ShadowMapPass::Finalize() {
	m_RenderablePixelShader.reset();
	m_RenderableVertexShader.reset();

	if(shadowSampler){
		shadowSampler->Release();
		shadowSampler = nullptr;
	}

	if(depthClampRS){
		depthClampRS->Release();
		depthClampRS = nullptr;
	}

	if(perspectiveShadowRS){
		perspectiveShadowRS->Release();
		perspectiveShadowRS = nullptr;
	}

	m_ownedShadowTarget.reset();
	shadowRenderTarget = nullptr;
}

RenderTarget* ShadowMapPass::EnsureOwnedShadowTarget(){
	if(!m_ownedShadowTarget && m_context && m_context->graphics){
		m_ownedShadowTarget = std::make_unique<RenderTarget>(
			Vector2(SHADOWMAP_SIZE, SHADOWMAP_SIZE),
			m_context->graphics,
			RenderTargetType::RENDERTARGET_TYPE_DEPTH
		);
	}
	return m_ownedShadowTarget.get();
}

void ShadowMapPass::Execute(const RenderPassContext& ctx){
	using namespace DirectX;

	ID3D11DeviceContext* deviceContext = m_context->graphics->GetDeviceContext();
	GraphicsContext* graphicsContext = m_context->renderer->GetGraphicsContext();

	if(!shadowRenderTarget){
		shadowRenderTarget = EnsureOwnedShadowTarget();
		if(!shadowRenderTarget) return;
	}

	ID3D11ShaderResourceView* nullSRV[1] = {nullptr};
	deviceContext->PSSetShaderResources(TextureSlot_ShadowMap, 1, nullSRV);
	deviceContext->PSSetShader(m_RenderablePixelShader->m_PixelShader.Get(), NULL, 0);
	deviceContext->PSSetSamplers(1, 1, &shadowSampler);

	// ======== RenderTarget 切り替え ========
	if(shadowRenderTarget->type == RenderTargetType::RENDERTARGET_TYPE_DEPTH){
		deviceContext->ClearDepthStencilView(
			shadowRenderTarget->dsv.Get(),
			D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
			1.0f,
			0
		);
		deviceContext->OMSetRenderTargets(0, nullptr, shadowRenderTarget->dsv.Get());
	}else{
		float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		deviceContext->ClearRenderTargetView(shadowRenderTarget->rtv.Get(), color);
		deviceContext->ClearDepthStencilView(
			shadowRenderTarget->dsv.Get(),
			D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
			1.0f,
			0
		);
		deviceContext->OMSetRenderTargets(
			1,
			shadowRenderTarget->rtv.GetAddressOf(),
			shadowRenderTarget->dsv.Get()
		);
	}

	RenderPassContext newContext = ctx;
	newContext.passPhase = RenderPhase::PHASE_SHADOW;
	newContext.screenSize = shadowRenderTarget->size;

	// ======== メインカメラ取得 ========
	Vector3 mainCamPos = Vector3(
		ctx.CameraPosition.x,
		ctx.CameraPosition.y,
		ctx.CameraPosition.z
	);

	// ======== Light取得 / Shadow Entry展開 ========
	LightBuffer light{};
	int lightCount = 0;
	int shadowCount = 0;

	bool hasCsmLight = false;
	bool foundLight = false;

	// [ClusteredLighting] ClusteredLighting Render FeatureがこのView・このFrameで動く場合だけ
	// (Frame Graph構築時に requested を立てる)、影なし・Ambient 0のPoint / Spotを
	// CbPerFrame(LIGHT_MAX_COUNT)ではなくClustered Light Buffer(CLUSTER_LIGHT_MAX_COUNT)へ送る。
	// 影付き・Ambient付き局所Light、Directional / CSMは従来どおりCbPerFrameで評価する。
	// --legacy-frame / Feature無効 / Mode Off では従来と同じPackingになる。
	ClusteredLightViewFrame* clusterFrame = m_renderSystem
		? &m_renderSystem->GetClusteredLightViewFrame(ctx.cullingViewKind)
		: nullptr;
	const bool clusteredLighting = clusterFrame && clusterFrame->requested &&
		ClusteredLightGrid::IsClusteringMode(
			m_renderSystem->GetClusteredLightingSettings().mode
		);
	if(clusterFrame){
		clusterFrame->requested = false;
		clusterFrame->active = clusteredLighting;
		clusterFrame->lights.clear();
		clusterFrame->droppedLights = 0;
	}
	if(!clusteredLighting){
		// 前FrameのClustered Lighting用b4が残っているとMaterialがCluster経路を選ぶため外す。
		ID3D11Buffer* nullClusterCB = nullptr;
		deviceContext->PSSetConstantBuffers(ClusterSlot_ConstantBuffer, 1, &nullClusterCB);
	}
	auto pushClusterLight = [&](const LIGHT& source, int shadowEntry, int shadowSpan){
		if(clusterFrame->lights.size() >= static_cast<std::size_t>(CLUSTER_LIGHT_MAX_COUNT)){
			++clusterFrame->droppedLights;
			return;
		}
		clusterFrame->lights.push_back(
			ClusteredLightGrid::MakeClusterLight(source, shadowEntry, shadowSpan)
		);
	};

	const auto& activeScenes = m_context->sceneManager->GetActiveScenes();
	const int maxLayer = (int)RenderLayer::MaxRenderLayer;

	for(const auto& [name, scene] : activeScenes){
		if(!clusteredLighting && lightCount >= LIGHT_MAX_COUNT){
			break;
		}

		auto sctx = scene->GetSceneContext();
		const auto& lightEntities =
			sctx->component->FindEntitiesWithComponent<LightComponent>();
		if(lightEntities.empty()){
			continue;
		}

		for(Entity ent : lightEntities){
			if(!clusteredLighting && lightCount >= LIGHT_MAX_COUNT){
				break;
			}

			LightComponent* lightcomp =
				sctx->component->GetComponent<LightComponent>(ent);
			if(!lightcomp) continue;
			if(!LightGpuSubmissionPolicy::ShouldSubmitLighting(lightcomp->light)){
				continue;
			}

			TransformComponent* transform =
				sctx->component->GetComponent<TransformComponent>(ent);
			if(!transform) continue;

			LIGHT& lightData = lightcomp->light;
			lightData.Position = DirectX::XMFLOAT4(
				transform->position.x,
				transform->position.y,
				transform->position.z,
				0.0f
			);
			lightData.Direction = DirectX::XMFLOAT4(
				transform->front().x,
				transform->front().y,
				transform->front().z,
				0.0f
			);
			lightData.Dummy = 0;

			// Point / SpotのRangeとShadow Farは同じ契約を使用する。
			// 不正値はComponentとGPU Entryの双方で安全な値へ正規化する。
			if(lightData.LightType == LIGHT_TYPE_POINT ||
			   lightData.LightType == LIGHT_TYPE_SPOT){
				lightData.Param.x =
					LocalLightShadowProjection::ResolveFarPlane(lightData.Param.x);
			}

			const bool clusterLight = clusteredLighting &&
				ClusteredLightGrid::IsClusterEligible(lightData);

			// Lightの照明参加とShadow生成を分離する。
			// CastShadowがOFFでも、単一Logical LightとしてLightingへ送る。
			if(!LightGpuSubmissionPolicy::ShouldExpandShadowEntries(lightData)){
				if(clusterLight){
					pushClusterLight(
						LightGpuSubmissionPolicy::MakeUnshadowedLogicalEntry(lightData),
						-1,
						0
					);
					foundLight = true;
					continue;
				}
				if(lightCount >= LIGHT_MAX_COUNT){
					continue;
				}
				light.Lights[lightCount] =
					LightGpuSubmissionPolicy::MakeUnshadowedLogicalEntry(lightData);
				lightCount++;
				foundLight = true;
				continue;
			}

			if(lightCount >= LIGHT_MAX_COUNT){
				continue;
			}

			if(lightData.LightType == LIGHT_TYPE_DIRECTIONAL_CSM ||
			   lightData.LightType == LIGHT_TYPE_DIRECTIONAL){
				lightcomp->dirty = true;
			}

			// ======== Directional Shadow ========
			if(lightData.LightType == LIGHT_TYPE_DIRECTIONAL){
				float shadowSize = lightData.Param.x / 10.0f;
				if(shadowSize <= 50.0f){
					shadowSize = 50.0f;
				}

				XMVECTOR camPos = mainCamPos.ToXMVECTOR();
				XMVECTOR ld = transform->front().ToXMVECTOR();
				XMVECTOR center = camPos;
				float dist = shadowSize;

				XMVECTOR eyev = center - ld * dist;
				XMVECTOR upv = XMVectorSet(0, 1, 0, 0);

				XMMATRIX lightView = XMMatrixLookAtLH(eyev, center, upv);
				XMMATRIX lightProj = XMMatrixOrthographicLH(
					shadowSize,
					shadowSize,
					0.1f,
					dist * 2.0f
				);

				XMFLOAT3 lightCamPos;
				XMStoreFloat3(&lightCamPos, eyev);

				newContext.CameraPosition = XMFLOAT4(
					lightCamPos.x,
					lightCamPos.y,
					lightCamPos.z,
					0
				);
				newContext.viewMatrix = lightView;
				newContext.projectionMatrix = lightProj;
				lightData.Position = newContext.CameraPosition;

				XMStoreFloat4x4(
					&lightData.LightView,
					XMMatrixTranspose(newContext.viewMatrix)
				);
				XMStoreFloat4x4(
					&lightData.LightProjection,
					XMMatrixTranspose(newContext.projectionMatrix)
				);

				light.Lights[lightCount] = lightData;
				lightCount++;
				shadowCount++;
				foundLight = true;
				continue;
			}

			// ======== CSM ========
			if(lightData.LightType == LIGHT_TYPE_DIRECTIONAL_CSM &&
			   !hasCsmLight &&
			   ctx.cameraData.cameraComponent &&
			   ctx.cameraData.cameraComponent->FarClip >
				ctx.cameraData.cameraComponent->NearClip){

				XMVECTOR lightDir =
					XMVector3Normalize(transform->front().ToXMVECTOR());

				const float cameraNear =
					ctx.cameraData.cameraComponent->NearClip;
				const float cameraFar =
					ctx.cameraData.cameraComponent->FarClip;
				const float fov = ctx.cameraData.cameraComponent->FOV;
				const float aspect = (ctx.screenSize.y > 0.0f)
					? (ctx.screenSize.x / ctx.screenSize.y)
					: 1.0f;
				const float tanHalfFovV = tanf(fov * 0.5f);
				const float tanHalfFovH = tanHalfFovV * aspect;
				const bool orthographic = ctx.cameraData.cameraComponent->Orthographic;
				const float orthographicHalf = ctx.cameraData.cameraComponent->OrthographicSize;

				const XMMATRIX invCameraView =
					XMMatrixInverse(nullptr, ctx.viewMatrix);

				CsmDirectionalLightSettings csmSettings = lightcomp->csm;
				csmSettings.Normalize();
				const int requestedCascadeCount = (std::min)(csmSettings.cascadeCount, render::CurrentQuality().maxCascades);
				const float csmNear = (std::max)(cameraNear, 0.1f);
				const float csmFar = csmSettings.ResolveShadowFar(
					csmNear,
					cameraFar
				);

				float splitDepths[DIRECTIONAL_CSM_CASCADE_COUNT] = {};
				for(int c = 0; c < requestedCascadeCount; ++c){
					if(csmSettings.splitMode == CsmSplitMode::Manual){
						const float ratio =
							csmSettings.ResolveManualSplitRatio(
								c,
								requestedCascadeCount
							);
						splitDepths[c] = csmNear +
							(csmFar - csmNear) * ratio;
					}else{
						const float p = static_cast<float>(c + 1) /
							static_cast<float>(requestedCascadeCount);
						const float logSplit = csmNear *
							powf(csmFar / csmNear, p);
						const float uniformSplit = csmNear +
							(csmFar - csmNear) * p;
						splitDepths[c] =
							csmSettings.splitLambda * logSplit +
							(1.0f - csmSettings.splitLambda) * uniformSplit;
					}
				}
				splitDepths[requestedCascadeCount - 1] = csmFar;

				float prevSplit = csmNear;
				const int firstCascadeSlot = lightCount;
				int cascadeCount = 0;

				for(int c = 0;
					c < requestedCascadeCount && lightCount < LIGHT_MAX_COUNT;
					++c){

					const float splitNear = prevSplit;
					const float splitFar = splitDepths[c];
					prevSplit = splitFar;

					// 半径と中心はカメラから見た座標で決める。原点から遠くても、向きを変えても、大きさが揺れない。
					XMVECTOR corners[8];
					int idx = 0;
					for(int zi = 0; zi < 2; ++zi){
						const float z = zi == 0 ? splitNear : splitFar;
						const float hx = orthographic ? orthographicHalf * aspect : tanHalfFovH * z;
						const float hy = orthographic ? orthographicHalf : tanHalfFovV * z;

						for(int sx = -1; sx <= 1; sx += 2){
							for(int sy = -1; sy <= 1; sy += 2){
								corners[idx++] = XMVectorSet(
									sx * hx,
									sy * hy,
									z,
									1.0f
								);
							}
						}
					}

					XMVECTOR center = XMVectorZero();
					for(const XMVECTOR& corner : corners){
						center += corner;
					}
					center /= 8.0f;

					float radius = 0.0f;
					for(const XMVECTOR& corner : corners){
						const float distance = XMVectorGetX(
							XMVector3Length(corner - center)
						);
						radius = (std::max)(radius, distance);
					}
					radius = ceilf(radius * 16.0f) / 16.0f;

					const float cascadeDepthRadius = radius;
					const float cascadeXyScale = csmSettings.ResolveXyScale(
						c,
						requestedCascadeCount
					);
					const float cascadeXyRadius = (std::max)(
						radius * cascadeXyScale,
						0.001f
					);

					center = XMVector3TransformCoord(XMVectorSetW(center, 1.0f), invCameraView);
					XMVECTOR upv = XMVectorSet(0, 1, 0, 0);
					if(fabsf(XMVectorGetX(XMVector3Dot(upv, lightDir))) > 0.95f){
						upv = XMVectorSet(0, 0, 1, 0);
					}

					// 影の画素の升目を世界に固定する (動いても影の縁がちらつかない)。1/1024 は、どの大きさのタイルでも画素の整数倍。
					const XMMATRIX lightRotation = XMMatrixLookToLH(XMVectorZero(), lightDir, upv);
					const float snap = cascadeXyRadius * 2.0f / 1024.0f;
					const XMVECTOR inLight = XMVector3TransformNormal(center, lightRotation);
					const XMVECTOR snapped = XMVectorSelect(inLight, XMVectorScale(XMVectorRound(XMVectorScale(inLight, 1.0f / snap)), snap), g_XMSelect1100);
					center = XMVector3TransformNormal(snapped, XMMatrixTranspose(lightRotation));

					const XMVECTOR eyev =
						center - lightDir * cascadeDepthRadius;
					const XMMATRIX lightView =
						XMMatrixLookToLH(eyev, lightDir, upv);
					const XMMATRIX lightProj = XMMatrixOrthographicLH(
						cascadeXyRadius * 2.0f,
						cascadeXyRadius * 2.0f,
						0.0f,
						cascadeDepthRadius * 2.0f
					);

					LIGHT cascadeLight = lightData;
					cascadeLight.Dummy = c + 1;
					cascadeLight.Position.w = 0.0f;

					if(c > 0){
						cascadeLight.Diffuse = XMFLOAT4(0, 0, 0, 0);
						cascadeLight.Ambient = XMFLOAT4(0, 0, 0, 0);
					}

					XMFLOAT3 lightCamPos;
					XMStoreFloat3(&lightCamPos, eyev);
					cascadeLight.Position = XMFLOAT4(
						lightCamPos.x,
						lightCamPos.y,
						lightCamPos.z,
						0.0f
					);

					XMStoreFloat4x4(
						&cascadeLight.LightView,
						XMMatrixTranspose(lightView)
					);
					XMStoreFloat4x4(
						&cascadeLight.LightProjection,
						XMMatrixTranspose(lightProj)
					);

					light.Lights[lightCount] = cascadeLight;
					++lightCount;
					++shadowCount;
					++cascadeCount;
				}

				if(cascadeCount > 0){
					light.Lights[firstCascadeSlot].Position.w =
						static_cast<float>(cascadeCount);
				}

				hasCsmLight = true;
				foundLight = true;
				continue;
			}

			// ======== Spot Shadow ========
			if(lightData.LightType == LIGHT_TYPE_SPOT && lightData.CastShadow){
				XMVECTOR eye = transform->position.ToXMVECTOR();
				XMVECTOR dir = transform->front().ToXMVECTOR();
				XMVECTOR at = eye + dir;

				XMVECTOR up = XMVectorSet(0, 1, 0, 0);
				if(fabsf(XMVectorGetX(XMVector3Dot(up, dir))) > 0.95f){
					up = XMVectorSet(0, 0, 1, 0);
				}

				float outer = lightData.Param.z;
				if(outer <= 0.01f){
					outer = 0.01f;
				}
				float fov = XMConvertToRadians(outer) * 2.0f;

				const float nearZ = LocalLightShadowProjection::NearPlane;
				const float farZ =
					LocalLightShadowProjection::ResolveFarPlane(lightData.Param.x);

				XMMATRIX lightView = XMMatrixLookAtLH(eye, at, up);
				XMMATRIX lightProj = XMMatrixPerspectiveFovLH(
					fov,
					1.0f,
					nearZ,
					farZ
				);

				XMStoreFloat4x4(
					&lightData.LightView,
					XMMatrixTranspose(lightView)
				);
				XMStoreFloat4x4(
					&lightData.LightProjection,
					XMMatrixTranspose(lightProj)
				);

				light.Lights[lightCount] = lightData;
				lightCount++;
				shadowCount++;
				foundLight = true;
				continue;
			}

			// ======== Point Shadow ========
			if(lightData.LightType == LIGHT_TYPE_POINT && lightData.CastShadow){
				XMVECTOR eye = transform->position.ToXMVECTOR();

				const float nearZ = LocalLightShadowProjection::NearPlane;
				const float farZ =
					LocalLightShadowProjection::ResolvePointShadowFarPlane(lightData.Param.x);

				// 90度ちょうどでは主軸切替境界と投影端が一致する。
				// 小さな重なりを持たせ、浮動小数誤差による面抜けを防ぐ。
				XMMATRIX lightProj = XMMatrixPerspectiveFovLH(
					PointShadowFaceLayout::ProjectionFovRadians(),
					1.0f,
					nearZ,
					farZ
				);

				int firstPointFaceSlot = lightCount;
				int addedPointFaces = 0;
				const auto& pointFaces = PointShadowFaceLayout::Faces();

				for(int face = 0;
					face < PointShadowFaceLayout::FaceCount;
					face++){

					if(lightCount >= LIGHT_MAX_COUNT){
						break;
					}

					const PointShadowFaceLayout::FaceBasis& basis =
						pointFaces[face];
					XMVECTOR faceDirection = XMLoadFloat3(&basis.direction);
					XMVECTOR faceUp = XMLoadFloat3(&basis.up);
					XMVECTOR at = eye + faceDirection;

					XMMATRIX lightView = XMMatrixLookAtLH(
						eye,
						at,
						faceUp
					);

					LIGHT faceLight = lightData;
					faceLight.Dummy = -(face + 1);
					faceLight.Position.w = 0.0f;

					if(face > 0){
						faceLight.Diffuse = XMFLOAT4(0, 0, 0, 0);
						faceLight.Ambient = XMFLOAT4(0, 0, 0, 0);
					}

					XMStoreFloat4x4(
						&faceLight.LightView,
						XMMatrixTranspose(lightView)
					);
					XMStoreFloat4x4(
						&faceLight.LightProjection,
						XMMatrixTranspose(lightProj)
					);

					light.Lights[lightCount] = faceLight;
					light.Lights[lightCount].Enable = true;

					lightCount++;
					shadowCount++;
					addedPointFaces++;
				}

				if(addedPointFaces > 0){
					light.Lights[firstPointFaceSlot].Position.w =
						(float)addedPointFaces;
				}

				foundLight = true;
				continue;
			}

			// ここへ来るのは影を作れなかった光 (2 つ目以降の CSM など)。行列が無いので、影なしの光として渡す。
			light.Lights[lightCount] = LightGpuSubmissionPolicy::MakeUnshadowedLogicalEntry(lightData);
			lightCount++;
			foundLight = true;
		}
	}

	light.ActiveLightCount = lightCount;
	light.ShadowAtlasCount = shadowCount;
	graphicsContext->SetLight(&light);

	if(!foundLight){
		deviceContext->RSSetState(nullptr);
		deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		return;
	}

	if(shadowCount == 0){
		deviceContext->RSSetState(nullptr);
		deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		return;
	}

	int ATLAS_GRID = (int)std::sqrt((float)shadowCount);
	if(ATLAS_GRID * ATLAS_GRID < shadowCount){
		ATLAS_GRID++;
	}
	const int ATLAS_SIZE = (int)shadowRenderTarget->size.x;
	const int TILE_SIZE = (ATLAS_GRID > 0)
		? (ATLAS_SIZE / ATLAS_GRID)
		: ATLAS_SIZE;
	int shadowNum = 0;

	SystemRegistry* systemRegistry =
		m_context->sceneManager->GetSystemRegistry();
	StaticBatchUploadSystem* staticBatchUploadSystem = systemRegistry
		? systemRegistry->GetSystem<StaticBatchUploadSystem>()
		: nullptr;
	RHI::RenderHardwareInterfaceService* rhiService =
		m_context->graphics->GetRHIService();
	RHI::IRHIDevice* rhiDevice = rhiService
		? rhiService->GetDevice()
		: nullptr;
	const bool canSubmitStaticShadow =
		staticBatchUploadSystem && rhiDevice &&
		rhiDevice->GetBackendType() == RHI::BackendType::Direct3D11;

	for(int i = 0; i < lightCount; i++){
		if(!light.Lights[i].Enable || !light.Lights[i].CastShadow){
			continue;
		}

		int gx = shadowNum % ATLAS_GRID;
		int gy = shadowNum / ATLAS_GRID;
		int tileX = gx * TILE_SIZE;
		int tileY = gy * TILE_SIZE;

		const LIGHT& currentLight = light.Lights[i];
		const bool perspectiveShadow =
			currentLight.LightType == LIGHT_TYPE_POINT ||
			currentLight.LightType == LIGHT_TYPE_SPOT;
		ID3D11RasterizerState* activeShadowRS = perspectiveShadow
			? perspectiveShadowRS
			: depthClampRS;
		deviceContext->RSSetState(activeShadowRS);
		// 前の分割で Voxel などが自分の頂点シェーダーを使った後なので、光ごとに設定し直す。
		deviceContext->VSSetShader(m_RenderableVertexShader->m_VertexShader.Get(), nullptr, 0);
		deviceContext->IASetInputLayout(m_RenderableVertexShader->m_VertexLayout.Get());

		newContext.CameraPosition = currentLight.Position;
		newContext.viewMatrix = DirectX::XMMatrixTranspose(
			XMLoadFloat4x4(&currentLight.LightView)
		);
		newContext.projectionMatrix = DirectX::XMMatrixTranspose(
			XMLoadFloat4x4(&currentLight.LightProjection)
		);

		graphicsContext->SetPerCameraConstants(
			newContext.CameraPosition,
			newContext.viewMatrix,
			newContext.projectionMatrix
		);

		D3D11_VIEWPORT vp = {};
		vp.TopLeftX = (float)tileX;
		vp.TopLeftY = (float)tileY;
		vp.Width = (float)TILE_SIZE;
		vp.Height = (float)TILE_SIZE;
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;
		deviceContext->RSSetViewports(1, &vp);

		const RenderPacketFrameBuffer& packetBuffer =
			m_renderSystem->GetRenderPacketBuffer();
		RenderPacketCullingView shadowCullingView =
			ShadowRenderPacketCullingView::Build(
				newContext,
				ctx.cullingViewKind,
				ctx.cullingViewInstanceID,
				static_cast<std::uint32_t>(shadowNum),
				perspectiveShadow
			);
		// ISSUE-064: Shadow Caster の LOD は主 View (ctx) の選択に合わせる (影と見た目の Level を揃える)。
		shadowCullingView.lod = LodRuntime::MakeView(ctx.CameraPosition, ctx.projectionMatrix);
		if(packetBuffer.IsReady()){
			m_renderSystem->PrepareRenderPacketView(shadowCullingView);
		}

		StaticBatchPacketReplacementSet replacements;
		if(packetBuffer.IsReady() && canSubmitStaticShadow){
			(void)StaticBatchShadowSubmission::Submit(
				*rhiDevice,
				*graphicsContext,
				packetBuffer,
				*staticBatchUploadSystem,
				m_renderSystem->GetCullingVisibility(),
				shadowCullingView,
				newContext.renderLayerVisibility,
				static_cast<std::size_t>(maxLayer),
				replacements
			);

			deviceContext->PSSetShader(
				m_RenderablePixelShader->m_PixelShader.Get(),
				nullptr,
				0
			);
			deviceContext->PSSetSamplers(1, 1, &shadowSampler);
			deviceContext->RSSetState(activeShadowRS);
		}

		if(packetBuffer.IsReady()){
			const std::span<const RenderPacket> packets = packetBuffer.Packets();
			for(std::size_t packetIndex = 0;
				packetIndex < packets.size();
				++packetIndex){
				if(replacements.Contains(packetIndex)) continue;
				const RenderPacket& packet = packets[packetIndex];
				if(!HasRenderPacketPass(
					packet.passMask,
					RenderPacketPassMask::Shadow
				)){
					continue;
				}
				if(!m_renderSystem->ShouldRenderPacket(
					shadowCullingView,
					packet
				)){
					continue;
				}

				const int layerIndex = static_cast<int>(packet.layer);
				if(static_cast<unsigned>(layerIndex) >=
					static_cast<unsigned>(maxLayer)){
					continue;
				}
				if(!newContext.renderLayerVisibility[layerIndex]) continue;
				IRenderable* renderable =
					m_renderSystem->GetRenderableForPacketKind(packet.kind);
				if(!renderable) continue;

				// 透かしや頂点の位置を変える材質グラフだけ、影の形にも効かせる。
				const bool graphShader = packet.bindings.material && packet.bindings.material->graph.changesShape &&
					MaterialGraphRuntime::Instance().Bind(*graphicsContext, packet.bindings.material->graph, materialgraphbase::Shadow);
				renderable->Execute(newContext, packet);
				if(graphShader){
					MaterialGraphRuntime::Instance().Unbind(*deviceContext);
					deviceContext->PSSetShader(m_RenderablePixelShader->m_PixelShader.Get(), nullptr, 0);
				}
			}
		}

		if(VoxelSystem* voxels = systemRegistry ? systemRegistry->GetSystem<VoxelSystem>() : nullptr;
			voxels && newContext.renderLayerVisibility[RenderLayer::Opaque3D]){
			voxels->DrawShadow(newContext, perspectiveShadow, deviceContext);
			deviceContext->PSSetShader(m_RenderablePixelShader->m_PixelShader.Get(), nullptr, 0);
			deviceContext->PSSetSamplers(1, 1, &shadowSampler);
		}

		shadowNum++;
	}

	deviceContext->RSSetState(nullptr);
	deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
}
