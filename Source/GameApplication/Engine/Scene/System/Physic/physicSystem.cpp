// =======================================================================
// 
// physicSystem.cpp
// 
// =======================================================================
#include "physicSystem.h"
#include "System/Render/Animation/AnimationPoseEvaluator.h"
#include "PhysicsBackendConversion.h"
#include "PhysicsCharacterCallbacks.h"
#include <mutex>
#include <Scene/scene.h>
#include <Scene/sceneManager.h>
#include <Scene/Component/ColliderComponent.h>
#include <Scene/Component/transformComponent.h>
#include <Scene/Component/modelRendererComponent.h>
#include <Scene/Component/terrainComponent.h>
#include <Scene/Component/tilemapComponent.h>
#include <Scene/Component/CustomScriptComponent.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
#include "Service/DebugTools/DebugSystem.h"

#include "Backends/ImGuiFunc.h"
#include "Editor/Command/CommandManager.h"
#include "Editor/Command/PropertyChangeCommand.h"

#pragma comment(lib, "PhysX_64.lib")
#pragma comment(lib, "PhysXCommon_64.lib")
#pragma comment(lib, "PhysXCooking_64.lib")
#pragma comment(lib, "PhysXExtensions_static_64.lib")
#pragma comment(lib, "PhysXCharacterKinematic_static_64.lib")
#pragma comment(lib, "PhysXFoundation_64.lib")
#pragma comment(lib, "PhysXPvdSDK_static_64.lib")
#pragma comment(lib, "PhysXTask_static_64.lib")
#pragma comment(lib, "SceneQuery_static_64.lib")
#pragma comment(lib, "SimulationController_static_64.lib")

physx::PxFilterFlags PhysicsFilterShader(
	physx::PxFilterObjectAttributes attr0, physx::PxFilterData data0,
	physx::PxFilterObjectAttributes attr1, physx::PxFilterData data1,
	physx::PxPairFlags& pairFlags,
	const void* constantBlock,
	physx::PxU32 constantBlockSize) {
	if(!constantBlock || constantBlockSize != sizeof(PhysicSystem*)){
		return physx::PxFilterFlag::eSUPPRESS;
	}
	PhysicSystem* owner = *static_cast<PhysicSystem* const*>(constantBlock);
	if(!owner) return physx::PxFilterFlag::eSUPPRESS;
	const int layerA = owner->FindLayerIndex(data0.word0);
	const int layerB = owner->FindLayerIndex(data1.word0);
	if(layerA < 0 || layerB < 0 || !owner->GetCollisionEnabled(layerA, layerB)){
		return physx::PxFilterFlag::eSUPPRESS;
	}
	// The scene keeps kinematic-static pairs (staticKineFilteringMode = eKEEP) only so a
	// character controller capsule can enter static triggers. Every other kinematic-static
	// pair stays suppressed, as with PhysX's default mode.
	const bool kinematic0 = physx::PxFilterObjectIsKinematic(attr0);
	const bool kinematic1 = physx::PxFilterObjectIsKinematic(attr1);
	const bool static0 = physx::PxGetFilterObjectType(attr0) == physx::PxFilterObjectType::eRIGID_STATIC;
	const bool static1 = physx::PxGetFilterObjectType(attr1) == physx::PxFilterObjectType::eRIGID_STATIC;
	if((kinematic0 && static1) || (kinematic1 && static0)){
		const bool character = (kinematic0 && data0.word1 == kCharacterFilterWord1) ||
			(kinematic1 && data1.word1 == kCharacterFilterWord1);
		const bool trigger = physx::PxFilterObjectIsTrigger(attr0) || physx::PxFilterObjectIsTrigger(attr1);
		if(!character || !trigger) return physx::PxFilterFlag::eSUPPRESS;
	}
	if(physx::PxFilterObjectIsTrigger(attr0) || physx::PxFilterObjectIsTrigger(attr1)){
		pairFlags = physx::PxPairFlag::eTRIGGER_DEFAULT;
		return physx::PxFilterFlag::eDEFAULT;
	}
	pairFlags = physx::PxPairFlag::eCONTACT_DEFAULT |
		physx::PxPairFlag::eDETECT_DISCRETE_CONTACT |
		physx::PxPairFlag::eNOTIFY_TOUCH_FOUND |
		physx::PxPairFlag::eNOTIFY_TOUCH_PERSISTS |
		physx::PxPairFlag::eNOTIFY_TOUCH_LOST |
		physx::PxPairFlag::eNOTIFY_CONTACT_POINTS;
	return physx::PxFilterFlag::eDEFAULT;
}

// PhysX シミュレーションイベントコールバック
//
// fetchResults の内部 (Simulation.Fetch タスクのスレッド) で呼ばれる。
// ここでは ECS / Script へ一切触れず、PhysX のデータを PhysicsContactEvent へ
// 変換して PhysicSystem のステージングへ積むだけにする。Script への配送は
// Collision.Dispatch (メインスレッド) がフレーム安定バッファから行う。
class PhysicsSimulationCallback : public physx::PxSimulationEventCallback {
public:
	explicit PhysicsSimulationCallback(PhysicSystem& owner)
		: m_owner(owner){}

	// Stop/Finalize 前に false にセットすることでコールバックを無効化する
	bool m_active = true;

	void onContact(const physx::PxContactPairHeader& pairHeader,
				   const physx::PxContactPair* pairs,
				   physx::PxU32 nbPairs) override
	{
		using namespace PhysicsBackend;
		if (!m_active) return;
		// 削除されたアクターへのアクセスを防ぐ
		if (pairHeader.flags & (physx::PxContactPairHeaderFlag::eREMOVED_ACTOR_0 |
								physx::PxContactPairHeaderFlag::eREMOVED_ACTOR_1))
			return;
		const physx::PxActor* actorA = pairHeader.actors[0];
		const physx::PxActor* actorB = pairHeader.actors[1];
		if (!GetActorEntityInfo(actorA) || !GetActorEntityInfo(actorB)) return;

		const EntityRef refA = MakeEntityRef(actorA);
		const EntityRef refB = MakeEntityRef(actorB);

		physx::PxContactPairPoint points[kPhysicsMaxContactPoints * 4];
		for (physx::PxU32 i = 0; i < nbPairs; ++i) {
			const physx::PxContactPair& pair = pairs[i];
			// 削除されたシェイプへのアクセスを防ぐ
			if (pair.flags & (physx::PxContactPairFlag::eREMOVED_SHAPE_0 |
							  physx::PxContactPairFlag::eREMOVED_SHAPE_1))
				continue;

			PhysicsContactEvent event;
			event.isTrigger = false;
			event.entityA = refA;
			event.entityB = refB;
			event.colliderA = MakeColliderInfo(pair.shapes[0], actorA);
			event.colliderB = MakeColliderInfo(pair.shapes[1], actorB);

			// 接触点 (TOUCH_LOST では通常 0 件)。normal / impulse は B -> A 向き。
			const physx::PxU32 extracted = pair.contactCount > 0
				? pair.extractContacts(points, static_cast<physx::PxU32>(std::size(points)))
				: 0u;
			event.contactCount = pair.contactCount;
			physx::PxVec3 normalSum(0.0f);
			physx::PxVec3 impulseSum(0.0f);
			for (physx::PxU32 c = 0; c < extracted; ++c) {
				normalSum += points[c].normal;
				impulseSum += points[c].impulse;
				if (event.pointCount < kPhysicsMaxContactPoints) {
					PhysicsContactPoint& out = event.points[event.pointCount++];
					out.point = FromPx(points[c].position);
					out.normal = FromPx(points[c].normal);
					out.impulse = FromPx(points[c].impulse);
					out.separation = points[c].separation;
				}
			}
			if (normalSum.magnitudeSquared() > 1.0e-12f) normalSum.normalize();
			event.normal = FromPx(normalSum);
			event.totalImpulse = FromPx(impulseSum);

			if (pair.events & physx::PxPairFlag::eNOTIFY_TOUCH_FOUND) {
				event.phase = PhysicsContactPhase::Begin;
				m_owner.StageContactEvent(event);
			}
			if (pair.events & physx::PxPairFlag::eNOTIFY_TOUCH_PERSISTS) {
				event.phase = PhysicsContactPhase::Stay;
				m_owner.StageContactEvent(event);
			}
			if (pair.events & physx::PxPairFlag::eNOTIFY_TOUCH_LOST) {
				event.phase = PhysicsContactPhase::End;
				m_owner.StageContactEvent(event);
			}
		}
	}

	void onTrigger(physx::PxTriggerPair* pairs, physx::PxU32 count) override {
		using namespace PhysicsBackend;
		if (!m_active) return;
		for (physx::PxU32 i = 0; i < count; ++i) {
			const physx::PxTriggerPair& pair = pairs[i];
			if (pair.flags & (physx::PxTriggerPairFlag::eREMOVED_SHAPE_TRIGGER |
							  physx::PxTriggerPairFlag::eREMOVED_SHAPE_OTHER))
				continue;
			if (!GetActorEntityInfo(pair.triggerActor) || !GetActorEntityInfo(pair.otherActor))
				continue;

			// entityA = trigger 側, entityB = 侵入した側
			PhysicsContactEvent event;
			event.isTrigger = true;
			event.entityA = MakeEntityRef(pair.triggerActor);
			event.entityB = MakeEntityRef(pair.otherActor);
			event.colliderA = MakeColliderInfo(pair.triggerShape, pair.triggerActor);
			event.colliderB = MakeColliderInfo(pair.otherShape, pair.otherActor);

			if (pair.status & physx::PxPairFlag::eNOTIFY_TOUCH_FOUND) {
				event.phase = PhysicsContactPhase::Begin;
				m_owner.StageContactEvent(event);
			} else if (pair.status & physx::PxPairFlag::eNOTIFY_TOUCH_LOST) {
				event.phase = PhysicsContactPhase::End;
				m_owner.StageContactEvent(event);
			}
		}
	}

	// Joint breaks (ISSUE-062): only stage the PxJoint here; Collision.Dispatch
	// marks the component, logs and calls OnJointBreak on the main thread.
	void onConstraintBreak(physx::PxConstraintInfo* constraints, physx::PxU32 count) override {
		if (!m_active) return;
		for (physx::PxU32 i = 0; i < count; ++i) {
			if (constraints[i].type != physx::PxConstraintExtIDs::eJOINT || !constraints[i].externalReference) continue;
			m_owner.StageJointBreak(static_cast<physx::PxJoint*>(constraints[i].externalReference));
		}
	}
	void onWake(physx::PxActor**, physx::PxU32) override {}
	void onSleep(physx::PxActor**, physx::PxU32) override {}
	void onAdvance(const physx::PxRigidBody* const*, const physx::PxTransform*, physx::PxU32) override {}

private:
	PhysicSystem& m_owner;
};

PhysicSystem::PhysicSystem(SceneManagerContext* context)
	: m_context(context),
	  m_filterOwner(this){}

PhysicSystem::~PhysicSystem() = default;

physx::PxRigidDynamic* PhysicSystem::CreateDynamic(const physx::PxTransform& t, const physx::PxGeometry& geometry, physx::PxMaterial& material, physx::PxReal density){
	physx::PxRigidDynamic* rigid_dynamic = PxCreateDynamic(*g_pPhysics, t, geometry, material, density);
	g_pScene->addActor(*rigid_dynamic);
	return rigid_dynamic;
}

physx::PxRigidStatic* PhysicSystem::CreateStatic(const physx::PxTransform& t, const physx::PxGeometry& geometry, physx::PxMaterial& material){
	physx::PxRigidStatic* rigid_static = PxCreateStatic(*g_pPhysics, t, geometry, material);
	g_pScene->addActor(*rigid_static);
	return rigid_static;
}

// PX_MIN_HEIGHTFIELD_Y_SCALE  = (0.0001f / PxReal(0xFFFF)) — PxReal not in scope here
static constexpr float kMinHeightFieldYScale  = 0.0001f / 65535.0f;
// PX_MIN_HEIGHTFIELD_XZ_SCALE = 1e-8f
static constexpr float kMinHeightFieldXZScale = 1e-8f;

// =============================================================
// TerrainComponent の HeightMap から PxHeightField を構築
// row → X軸, column → Z軸 に対応 (PxHeightFieldDesc の仕様通り)
// =============================================================
static void BuildTerrainHeightField(ColliderShape& col, TerrainComponent* terrain) {
	if (!terrain) return;

	// 古い HeightField を解放
	if (col.pxHeightField) {
		col.pxHeightField->release();
		col.pxHeightField = nullptr;
	}

	int gridSize = terrain->Scale;
	physx::PxU32 nbRows = (physx::PxU32)(gridSize + 1);  // row → X 軸
	physx::PxU32 nbCols = (physx::PxU32)(gridSize + 1);  // col → Z 軸

	const auto& hm = terrain->HeightMap;
	if ((physx::PxU32)hm.size() < nbRows * nbCols) return;

	// PxI16 サンプルに変換 (100 倍でスケーリング、CreatePxShape 側で 1/100 を heightScale に使用)
	std::vector<physx::PxHeightFieldSample> samples((size_t)nbRows * nbCols);
	for (physx::PxU32 r = 0; r < nbRows; ++r) {       // r = x
		for (physx::PxU32 c = 0; c < nbCols; ++c) {   // c = z
			// terrain の HeightMap インデックス: x + (gridSize - z) * (gridSize + 1)
			int hmIdx = (int)r + (gridSize - (int)c) * (gridSize + 1);
			float h = (hmIdx >= 0 && hmIdx < (int)hm.size()) ? hm[hmIdx] : 0.0f;
			samples[r * nbCols + c].height = (physx::PxI16)std::clamp(std::round(h * 100.0f), -32768.0f, 32767.0f);
			samples[r * nbCols + c].materialIndex0 = 0;
			samples[r * nbCols + c].materialIndex1 = 0;
		}
	}

	physx::PxHeightFieldDesc hfDesc;
	hfDesc.format       = physx::PxHeightFieldFormat::eS16_TM;
	hfDesc.nbRows       = nbRows;
	hfDesc.nbColumns    = nbCols;
	hfDesc.samples.data   = samples.data();
	hfDesc.samples.stride = sizeof(physx::PxHeightFieldSample);

	col.pxHeightField = PxCreateHeightField(hfDesc);
	if (!col.pxHeightField) {
		OutputDebugStringA("BuildTerrainHeightField: PxCreateHeightField failed\n");
	}
}


// タイルマップの外周を、奥行きのある壁にする。面は両側から当たるので、向きは問わない。
static void BuildTilemapCollider(physx::PxPhysics& physics, ColliderShape& col, const TilemapComponent& map) {
	if (col.pxTriangleMesh) {
		col.pxTriangleMesh->release();
		col.pxTriangleMesh = nullptr;
	}
	std::vector<physx::PxVec3> vertices;
	std::vector<physx::PxU32> indices;
	const float half = map.colliderDepth * 0.5f;
	for (const tilemap::Edge& edge : tilemap::SolidEdges(map.columns, map.rows, [&map](int c, int r) { return map.IsSolid(c, r); })) {
		const physx::PxU32 base = static_cast<physx::PxU32>(vertices.size());
		for (const float z : {-half, half}) {
			vertices.push_back(physx::PxVec3(edge.x0 * map.tileSize, edge.y0 * map.tileSize, z));
			vertices.push_back(physx::PxVec3(edge.x1 * map.tileSize, edge.y1 * map.tileSize, z));
		}
		// 表を外側 (nx, ny) へ向ける。
		const bool flip = edge.nx > 0 || edge.ny < 0;
		for (const physx::PxU32 i : flip ? std::initializer_list<physx::PxU32>{0, 1, 2, 2, 1, 3} : std::initializer_list<physx::PxU32>{0, 2, 1, 1, 2, 3}) indices.push_back(base + i);
	}
	if (indices.empty()) return;
	physx::PxTriangleMeshDesc desc;
	desc.points.count = static_cast<physx::PxU32>(vertices.size());
	desc.points.stride = sizeof(physx::PxVec3);
	desc.points.data = vertices.data();
	desc.triangles.count = static_cast<physx::PxU32>(indices.size() / 3);
	desc.triangles.stride = sizeof(physx::PxU32) * 3;
	desc.triangles.data = indices.data();
	col.pxTriangleMesh = PxCreateTriangleMesh(physx::PxCookingParams(physics.getTolerancesScale()), desc, physics.getPhysicsInsertionCallback());
}

// Mesh の形: タイルマップがあればその外周、無ければモデルの面。
void PhysicSystem::BuildMeshShape(ColliderShape& col, ModelRendererComponent* modelRenderer, const TilemapComponent* map) {
	if (map) BuildTilemapCollider(*g_pPhysics, col, *map);
	else BuildMeshCollider(col, modelRenderer);
}

void PhysicSystem::BuildMeshCollider(ColliderShape& col, ModelRendererComponent* modelRenderer) {
	if (!modelRenderer || !modelRenderer->model || !modelRenderer->model->AiScene) return;

	// 古いメッシュを解放
	if (col.pxTriangleMesh) {
		col.pxTriangleMesh->release();
		col.pxTriangleMesh = nullptr;
	}
	if (col.pxConvexMesh) {
		col.pxConvexMesh->release();
		col.pxConvexMesh = nullptr;
	}

	const aiScene* scene = modelRenderer->model->AiScene;

	// 全メッシュの頂点・インデックスを収集
	std::vector<physx::PxVec3> vertices;
	std::vector<physx::PxU32>  indices;

	for (unsigned int m = 0; m < scene->mNumMeshes; ++m) {
		const aiMesh* mesh = scene->mMeshes[m];
		physx::PxU32 baseIndex = static_cast<physx::PxU32>(vertices.size());

		for (unsigned int v = 0; v < mesh->mNumVertices; ++v) {
			const aiVector3D& p = mesh->mVertices[v];
			vertices.push_back(physx::PxVec3(p.x, p.y, p.z));
		}
		for (unsigned int f = 0; f < mesh->mNumFaces; ++f) {
			const aiFace& face = mesh->mFaces[f];
			if (face.mNumIndices != 3) continue;
			indices.push_back(baseIndex + face.mIndices[0]);
			indices.push_back(baseIndex + face.mIndices[1]);
			indices.push_back(baseIndex + face.mIndices[2]);
		}
	}

	if (vertices.empty() || indices.empty()) return;

	physx::PxCookingParams params(g_pPhysics->getTolerancesScale());

	// Triangle mesh (used for static actors)
	physx::PxTriangleMeshDesc meshDesc;
	meshDesc.points.count  = (physx::PxU32)vertices.size();
	meshDesc.points.stride = sizeof(physx::PxVec3);
	meshDesc.points.data   = vertices.data();

	meshDesc.triangles.count  = (physx::PxU32)(indices.size() / 3);
	meshDesc.triangles.stride = sizeof(physx::PxU32) * 3;
	meshDesc.triangles.data   = indices.data();

	col.pxTriangleMesh = PxCreateTriangleMesh(
		params,
		meshDesc,
		g_pPhysics->getPhysicsInsertionCallback()
	);

	if (!col.pxTriangleMesh) {
		OutputDebugStringA("BuildMeshCollider: PxCreateTriangleMesh failed\n");
	}

	// Convex mesh (used for dynamic actors — convex hulls support non-kinematic PxRigidDynamic)
	// eCOMPUTE_CONVEX tells PhysX to compute the convex hull from the supplied vertices.
	physx::PxConvexMeshDesc convexDesc;
	convexDesc.points.count  = (physx::PxU32)vertices.size();
	convexDesc.points.stride = sizeof(physx::PxVec3);
	convexDesc.points.data   = vertices.data();
	convexDesc.flags         = physx::PxConvexFlag::eCOMPUTE_CONVEX;

	col.pxConvexMesh = PxCreateConvexMesh(
		params,
		convexDesc,
		g_pPhysics->getPhysicsInsertionCallback()
	);

	if (!col.pxConvexMesh) {
		OutputDebugStringA("BuildMeshCollider: PxCreateConvexMesh failed\n");
	}
}


physx::PxShape* PhysicSystem::CreatePxShape(
	physx::PxRigidActor* actor,
	const ColliderShape& col,
	const Vector3& scale,
	physx::PxMaterial& material){
	if(!actor) return nullptr;

	physx::PxShape* shape = nullptr;

	switch(col.type){
		case ColliderType::Box:
			shape = physx::PxRigidActorExt::createExclusiveShape(
				*actor,
				physx::PxBoxGeometry(
					col.size.x * 0.5f * scale.x,
					col.size.y * 0.5f * scale.y,
					col.size.z * 0.5f * scale.z),
				material
			);
			break;

		case ColliderType::Sphere:
		{
			float r = col.radius * (std::max)({scale.x, scale.y, scale.z});
			shape = physx::PxRigidActorExt::createExclusiveShape(
				*actor,
				physx::PxSphereGeometry(r),
				material
			);
			break;
		}

		case ColliderType::Capsule:
		{
			float rxz = (std::max)(scale.x, scale.z);
			float ry = scale.y;
			shape = physx::PxRigidActorExt::createExclusiveShape(
				*actor,
				physx::PxCapsuleGeometry(col.radius * rxz, col.height * 0.5f * ry),
				material
			);
			break;
		}

		case ColliderType::Mesh:
			if (actor->getType() == physx::PxActorType::eRIGID_DYNAMIC) {
				// Dynamic actors require a convex mesh — triangle meshes are not supported as
				// eSIMULATION_SHAPE on non-kinematic PxRigidDynamic. A convex hull allows
				// gravity and forces to apply normally.
				if (col.pxConvexMesh) {
					physx::PxConvexMeshGeometry geom(
						col.pxConvexMesh,
						physx::PxMeshScale(physx::PxVec3(scale.x, scale.y, scale.z))
					);
					shape = physx::PxRigidActorExt::createExclusiveShape(*actor, geom, material);
				}
			} else {
				// Static actors support the full triangle mesh for exact collision.
				if (col.pxTriangleMesh) {
					physx::PxTriangleMeshGeometry geom(
						col.pxTriangleMesh,
						physx::PxMeshScale(physx::PxVec3(scale.x, scale.y, scale.z)),
						physx::PxMeshGeometryFlags(physx::PxMeshGeometryFlag::eDOUBLE_SIDED)
					);
					shape = physx::PxRigidActorExt::createExclusiveShape(*actor, geom, material);
				}
			}
			break;

		case ColliderType::HeightMap:
		{
			if (col.pxHeightField) {
				// Heightfield shapes cannot be used as eSIMULATION_SHAPE on a non-kinematic
				// PxRigidDynamic. Promote the actor to kinematic before attaching.
				if (actor->getType() == physx::PxActorType::eRIGID_DYNAMIC) {
					static_cast<physx::PxRigidDynamic*>(actor)->setRigidBodyFlag(
						physx::PxRigidBodyFlag::eKINEMATIC, true);
				}
				physx::PxU32 nbRows    = col.pxHeightField->getNbRows();
				physx::PxU32 nbCols    = col.pxHeightField->getNbColumns();
				int gridSize = (int)nbRows - 1;
				if (gridSize > 0) {
					// heightScale: PxI16 サンプルは float * 100 で作成したので 1/100 * scale.y を使用
					float heightScale = (std::max)(scale.y / 100.0f, kMinHeightFieldYScale);
					// rowScale: row → X軸, gridSize セル分が scale.x 世界単位に対応
					float rowScale = (std::max)(scale.x / (float)gridSize, kMinHeightFieldXZScale);
					// colScale: col → Z軸, gridSize セル分が scale.z 世界単位に対応
					float colScaleVal = (std::max)(scale.z / (float)gridSize, kMinHeightFieldXZScale);

					physx::PxHeightFieldGeometry hfGeom(
						col.pxHeightField,
						physx::PxMeshGeometryFlags(physx::PxMeshGeometryFlag::eDOUBLE_SIDED),
						heightScale, rowScale, colScaleVal
					);
					shape = physx::PxRigidActorExt::createExclusiveShape(*actor, hfGeom, material);
				}
			}
			break;
		}
	}

	// =============================================================
	//  回転オフセットの反映（オイラー角 → PxQuat）
	// =============================================================
	if(shape){
		physx::PxVec3 offset(
			col.offset.x * scale.x,
			col.offset.y * scale.y,
			col.offset.z * scale.z
		);

		// HeightMap は原点がコーナーにあるため、地形メッシュ中心に合わせるオフセットを加算
		if (col.type == ColliderType::HeightMap) {
			offset.x -= 0.5f * scale.x;
			offset.z -= 0.5f * scale.z;
		}

		// オイラー角をラジアンに変換
		const float DegToRad = physx::PxPi / 180.0f;
		physx::PxVec3 eulerRad(
			col.rotationOffset.x * DegToRad,
			col.rotationOffset.y * DegToRad,
			col.rotationOffset.z * DegToRad
		);

		// XYZ順でクォータニオンを合成
		physx::PxQuat qx(eulerRad.x, physx::PxVec3(1, 0, 0));
		physx::PxQuat qy(eulerRad.y, physx::PxVec3(0, 1, 0));
		physx::PxQuat qz(eulerRad.z, physx::PxVec3(0, 0, 1));

		// 回転順序：Z→Y→X（一般的な右手座標系向け）
		physx::PxQuat rot = qz * qy * qx;

		// オフセット＋回転をローカルポーズとして設定
		shape->setLocalPose(physx::PxTransform(offset, rot));
	}

	return shape;
}

// =============================================================
// Collider の更新（PhysXへの反映）
// =============================================================
void PhysicSystem::UpdateColliderParam(TransformComponent* transform, ColliderComponent* collider, size_t entity, size_t index){
	OutputDebugStringA("PhysicSystem::UpdateColliderParam\n");

	if(!collider) return;
	if(index >= collider->colliders.size()) return;

	ColliderShape& col = collider->colliders[index];
	physx::PxRigidActor* actor = collider->isDynamic ?
		static_cast<physx::PxRigidActor*>(collider->pRigidbodyDynamic) :
		static_cast<physx::PxRigidActor*>(collider->pRigidbodyStatic);

	if(!actor) return;

	g_pScene->lockWrite();

	// 1) 古い shape を安全に detach
	if(col.pxShape){
		actor->detachShape(*col.pxShape);
		col.pxShape = nullptr;
	}

	// 2) 古い material 解放
	if(col.pxMaterial){
		col.pxMaterial->release();
		col.pxMaterial = nullptr;
	}

	// 3) 新しい material 作成
	physx::PxMaterial* material = g_pPhysics->createMaterial(
		col.staticFriction, col.dynamicFriction, col.restitution
	);
	col.pxMaterial = material;

	// 4) Transform スケール取得
	Vector3 scale = transform ? transform->scale : Vector3{1.0f, 1.0f, 1.0f};

	// 5) 新しい shape 作成
	physx::PxShape* newShape = CreatePxShape(actor, col, scale, *material);
	col.pxShape = newShape;

	// 6) レイヤー / トリガー / シェイプ番号設定
	if (newShape) {
		ConfigureShapeRuntime(*newShape, col, index);
	}


	// 7) 回転ロック設定
	if(collider->isDynamic){
		physx::PxRigidDynamic* dyn = static_cast<physx::PxRigidDynamic*>(actor);
		physx::PxRigidDynamicLockFlags lockFlags;
		if(col.lockRotX) lockFlags |= physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_X;
		if(col.lockRotY) lockFlags |= physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Y;
		if(col.lockRotZ) lockFlags |= physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Z;
		dyn->setRigidDynamicLockFlags(lockFlags);
	}

	g_pScene->unlockWrite();
}



void PhysicSystem::Initialize(){
	// --- デフォルトレイヤー ---
	m_layers.clear();
	m_layers.push_back({ "Default",  1u << 0 });
	m_layers.push_back({ "Player",   1u << 1 });
	m_layers.push_back({ "Enemy",    1u << 2 });
	m_layers.push_back({ "Environment", 1u << 3 });

	for (uint32_t i = 0; i < kMaxPhysicsLayers; ++i) {
		for (uint32_t j = 0; j < kMaxPhysicsLayers; ++j) {
			m_collisionMatrix[i][j] = true; // デフォルトは全衝突
		}
	}

	UpdatingPhysics = false;
	m_simulationInFlight.store(false, std::memory_order_release);
	g_pFoundation = PxCreateFoundation(PX_PHYSICS_VERSION, g_defaultAllocator, g_defaultErrorCallback);
	if(!g_pFoundation){
		OutputDebugStringA("PhysicSystem::Initialize failed to create Foundation\n");
		return;
	}

	g_pPvd = physx::PxCreatePvd(*g_pFoundation);
	if(g_pPvd){
		physx::PxPvdTransport* transport =
			physx::PxDefaultPvdSocketTransportCreate("127.0.0.1", 5425, 10);
		if(transport){
			g_pPvd->connect(*transport, physx::PxPvdInstrumentationFlag::eALL);
		}
	}

	g_pPhysics = PxCreatePhysics(
		PX_PHYSICS_VERSION,
		*g_pFoundation,
		physx::PxTolerancesScale(),
		true,
		g_pPvd
	);
	if(!g_pPhysics){
		OutputDebugStringA("PhysicSystem::Initialize failed to create Physics\n");
		return;
	}
	PxInitExtensions(*g_pPhysics, g_pPvd);

	g_pDispatcher = physx::PxDefaultCpuDispatcherCreate(8);
	physx::PxSceneDesc scene_desc(g_pPhysics->getTolerancesScale());
	scene_desc.gravity = physx::PxVec3(0, Gravity, 0);
	scene_desc.filterShader = PhysicsFilterShader;
	scene_desc.filterShaderData = &m_filterOwner;
	scene_desc.filterShaderDataSize = sizeof(m_filterOwner);
	scene_desc.cpuDispatcher = g_pDispatcher;
	// See PhysicsFilterShader: needed for character controllers entering static triggers.
	scene_desc.staticKineFilteringMode = physx::PxPairFilteringMode::eKEEP;
	m_simCallback = std::make_unique<PhysicsSimulationCallback>(*this);
	scene_desc.simulationEventCallback = m_simCallback.get();

	g_pScene = g_pPhysics->createScene(scene_desc);
	if(g_pScene){

		if(physx::PxPvdSceneClient* pvd_client = g_pScene->getScenePvdClient()){
			pvd_client->setScenePvdFlag(physx::PxPvdSceneFlag::eTRANSMIT_CONSTRAINTS, true);
			pvd_client->setScenePvdFlag(physx::PxPvdSceneFlag::eTRANSMIT_CONTACTS, true);
			pvd_client->setScenePvdFlag(physx::PxPvdSceneFlag::eTRANSMIT_SCENEQUERIES, true);
		}

		// Character controllers (ISSUE-062). One manager per PxScene.
		m_controllerManager = PxCreateControllerManager(*g_pScene);
		m_characterHitReport = std::make_unique<PhysicsCharacterHitReport>(*this);
		m_characterQueryFilter = std::make_unique<PhysicsCharacterQueryFilter>(*this);
	}
}

void PhysicSystem::Finalize(){
	OutputDebugStringA("PhysicSystem::Finalize\n");
	if(m_simCallback) m_simCallback->m_active = false;
	DrainSimulation("Finalize");
	ClearContactEvents();
	// Joints reference actors and controllers own kinematic actors: release both first.
	ReleaseAllJoints();
	ReleaseAllCharacters();

	if(m_context && m_context->sceneManager){
		for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			(void)name;
			if(!scene) continue;
			SceneContext* context = scene->GetSceneContext();
			if(!context || !context->component) continue;
			const auto colliderEntities =
				context->component->FindEntitiesWithComponent<ColliderComponent>();
			for(Entity entity : colliderEntities){
				ColliderComponent* collider =
					context->component->GetComponent<ColliderComponent>(entity);
				ReleaseColliderRuntime(collider);
			}
		}
	}
	m_actorEntityInfos.clear();

	if(m_controllerManager){
		m_controllerManager->release();
		m_controllerManager = nullptr;
	}

	if(g_pScene){
		OutputDebugStringA(("Finalize Release Scene: " + std::to_string((uintptr_t)g_pScene) + "\n").c_str());
		g_pScene->release();
		g_pScene = nullptr;
	}
	if(g_pDispatcher){
		OutputDebugStringA(("Finalize Release Dispatcher: " + std::to_string((uintptr_t)g_pDispatcher) + "\n").c_str());
		g_pDispatcher->release();
		g_pDispatcher = nullptr;
	}
	if(g_pPhysics){
		PxCloseExtensions();
		OutputDebugStringA(("Finalize Release Physics: " + std::to_string((uintptr_t)g_pPhysics) + "\n").c_str());
		g_pPhysics->release();
		g_pPhysics = nullptr;
	}

	// NVIDIA snippets retain the transport pointer, release PxPvd first,
	// then release the transport. Manual disconnect is unnecessary.
	physx::PxPvdTransport* transport = g_pPvd ? g_pPvd->getTransport() : nullptr;
	if(g_pPvd){
		OutputDebugStringA(("Finalize Release PVD: " + std::to_string((uintptr_t)g_pPvd) + "\n").c_str());
		g_pPvd->release();
		g_pPvd = nullptr;
	}
	if(transport){
		OutputDebugStringA(("Finalize Release PVD Transport: " + std::to_string((uintptr_t)transport) + "\n").c_str());
		transport->release();
	}

	if(g_pFoundation){
		OutputDebugStringA(("Finalize Release Foundation: " + std::to_string((uintptr_t)g_pFoundation) + "\n").c_str());
		g_pFoundation->release();
		g_pFoundation = nullptr;
	}

	m_simCallback.reset();
	m_simulationInFlight.store(false, std::memory_order_release);
}

physx::PxTriangleMesh* PhysicSystem::CookStaticMesh(const std::vector<float>& vertices, const std::vector<uint32_t>& indices) const {
	if(!g_pPhysics || vertices.empty() || indices.empty()) return nullptr;
	physx::PxTriangleMeshDesc desc;
	desc.points.count = static_cast<physx::PxU32>(vertices.size() / 3);
	desc.points.stride = sizeof(float) * 3;
	desc.points.data = vertices.data();
	desc.triangles.count = static_cast<physx::PxU32>(indices.size() / 3);
	desc.triangles.stride = sizeof(physx::PxU32) * 3;
	desc.triangles.data = indices.data();
	return PxCreateTriangleMesh(physx::PxCookingParams(g_pPhysics->getTolerancesScale()), desc, g_pPhysics->getPhysicsInsertionCallback());
}

physx::PxRigidStatic* PhysicSystem::AddStaticMesh(physx::PxTriangleMesh* mesh, const Vector3& position, Entity entity, SceneContext* context, uint32_t layerBit){
	if(!g_pScene || !g_pPhysics || !mesh) return nullptr;
	physx::PxRigidStatic* actor = g_pPhysics->createRigidStatic(physx::PxTransform(physx::PxVec3(position.x, position.y, position.z)));
	physx::PxMaterial* material = g_pPhysics->createMaterial(0.6f, 0.6f, 0.0f);
	if(physx::PxShape* shape = physx::PxRigidActorExt::createExclusiveShape(*actor, physx::PxTriangleMeshGeometry(mesh), *material)){
		physx::PxFilterData filter;
		filter.word0 = layerBit;
		shape->setSimulationFilterData(filter);
		shape->setQueryFilterData(filter);
	}
	material->release();   // 形が参照を持つ
	AttachActorEntityInfo(*actor, entity, context);
	physx::PxSceneWriteLock lock(*g_pScene);
	g_pScene->addActor(*actor);
	return actor;
}

physx::PxRigidDynamic* PhysicSystem::AddBody(const std::vector<physx::PxTransform>& places, const std::vector<physx::PxVec3>& halves, const physx::PxTransform& pose, float mass, const physx::PxMat33& inertia,
	Entity entity, SceneContext* context, uint32_t layerBit){
	if(!g_pScene || !g_pPhysics || places.empty() || places.size() != halves.size() || !(mass > 0.0f)) return nullptr;
	physx::PxRigidDynamic* actor = g_pPhysics->createRigidDynamic(pose);
	physx::PxMaterial* material = g_pPhysics->createMaterial(0.7f, 0.65f, 0.0f);
	physx::PxFilterData filter;
	filter.word0 = layerBit;
	for(std::size_t n = 0; n < places.size(); ++n) if(physx::PxShape* shape = physx::PxRigidActorExt::createExclusiveShape(*actor, physx::PxBoxGeometry(halves[n]), *material)){
		shape->setLocalPose(places[n]);
		shape->setSimulationFilterData(filter);
		shape->setQueryFilterData(filter);
	}
	material->release();   // 形が参照を持つ
	physx::PxQuat turn;
	const physx::PxVec3 moments = physx::PxMassProperties::getMassSpaceInertia(inertia, turn);
	actor->setMass(mass);
	actor->setCMassLocalPose(physx::PxTransform(turn));
	actor->setMassSpaceInertiaTensor(moments.maximum(physx::PxVec3(mass * 0.01f)));
	AttachActorEntityInfo(*actor, entity, context);
	physx::PxSceneWriteLock lock(*g_pScene);
	g_pScene->addActor(*actor);
	return actor;
}

void PhysicSystem::RemoveBody(physx::PxRigidDynamic* actor){
	if(!g_pScene || !actor) return;
	DetachActorEntityInfo(actor);
	physx::PxSceneWriteLock lock(*g_pScene);
	actor->release();
}

void PhysicSystem::RemoveStaticMesh(physx::PxRigidStatic* actor){
	if(!g_pScene || !actor) return;
	DetachActorEntityInfo(actor);
	physx::PxSceneWriteLock lock(*g_pScene);
	actor->release();
}

//======================================================================
// ActorEntityInfo ownership (Review M-6)
//======================================================================
ActorEntityInfo* PhysicSystem::AttachActorEntityInfo(
	physx::PxActor& actor,
	Entity entity,
	SceneContext* context
){
	auto info = std::make_unique<ActorEntityInfo>(ActorEntityInfo{ entity, context });
	ActorEntityInfo* raw = info.get();
	actor.userData = raw;
	m_actorEntityInfos[&actor] = std::move(info);
	return raw;
}

void PhysicSystem::DetachActorEntityInfo(physx::PxActor* actor){
	if(!actor) return;
	actor->userData = nullptr;
	m_actorEntityInfos.erase(actor);
}

void PhysicSystem::Stop(){
	// Stop中に完了したSimulationからScriptイベントを追加しない。
	if(m_simCallback) m_simCallback->m_active = false;
	DrainSimulation("Stop");
	ClearContactEvents();
	ReleaseAllJoints();
	ReleaseAllCharacters();

	if(m_context && m_context->sceneManager){
		for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
			(void)name;
			if(!scene) continue;
			SceneContext* context = scene->GetSceneContext();
			if(!context || !context->component) continue;
			const auto colliderEntities =
				context->component->FindEntitiesWithComponent<ColliderComponent>();
			for(Entity entity : colliderEntities){
				ColliderComponent* collider =
					context->component->GetComponent<ColliderComponent>(entity);
				ReleaseColliderRuntime(collider);
			}
		}
	}
	m_actorEntityInfos.clear();
	m_simulationInFlight.store(false, std::memory_order_release);
}

YAML::Node PhysicSystem::encode() {
	YAML::Node node;
	for (auto& layer : m_layers) {
		YAML::Node l;
		l["name"] = layer.name;
		l["bit"] = layer.bit;
		node["layers"].push_back(l);
	}

	const int count = static_cast<int>(m_layers.size());

	for (int y = 0; y < count; ++y) {
		for (int x = 0; x < count; ++x) {
			node["collision"][y][x] = m_collisionMatrix[y][x];
		}
	}

	if (LogContactEvents) node["LogContactEvents"] = true;
	return node;
}

bool PhysicSystem::decode(const YAML::Node& node) {
	// 検証用: EngineConfig の PhysicSystem.LogContactEvents で Begin/End をログへ出す (UIのチェックボックスと同じ)。
	if (node["LogContactEvents"]) LogContactEvents = node["LogContactEvents"].as<bool>();
	if (!node["layers"]) return true;

	m_layers.clear();
	for (auto& l : node["layers"]) {
		PhysicsLayer layer;
		layer.name = l["name"].as<std::string>();
		layer.bit = l["bit"].as<uint32_t>();
		m_layers.push_back(layer);
	}
	return true;
}

void PhysicSystem::SystemSetting(){

	if(ImGui::TreeNode("Contact Events")){
		ImGui::Checkbox("Log contact events (Begin/End)", &LogContactEvents);
		ImGui::Text("Step %llu: %zu events this step / %zu this frame",
			static_cast<unsigned long long>(m_simulationStep),
			GetLastStepContactEvents().size(),
			GetContactEvents().size());
		ImGui::TreePop();
	}

	DrawLayerEditor();

	const int count = static_cast<int>(m_layers.size());
	if(count == 0)
		return;

	if(ImGui::TreeNode("Layer Collision Matrix")){



		const int columnCount = count + 1;

		ImVec2 tableSize = ImVec2(0.0f, 400.0f);

		if(ImGui::BeginTable("CollisionMatrixTable",
							 columnCount,
							 ImGuiTableFlags_Borders |
							 ImGuiTableFlags_RowBg |
							 ImGuiTableFlags_SizingFixedFit |
							 ImGuiTableFlags_ScrollX |
							 ImGuiTableFlags_ScrollY
							 //ImGuiTableFlags_ScrollFreezeTopRow
							 ,
							 tableSize)){
			// 列定義
			ImGui::TableSetupColumn("Layer",
									ImGuiTableColumnFlags_WidthFixed,
									120.0f);

			for(int i = 0; i < count; ++i){
				ImGui::TableSetupColumn("##col",
										ImGuiTableColumnFlags_WidthFixed,
										40.0f);
			}

			// ヘッダ行（高さ固定）
			ImGui::TableNextRow(ImGuiTableRowFlags_None, 80.0f);

			ImGui::TableSetColumnIndex(0);
			ImGui::Text("Layer");

			for(int i = 0; i < count; ++i){
				ImGui::TableSetColumnIndex(i + 1);
				ImGui::DrawVerticalText(m_layers[i].name.c_str());
			}

			// 本体
			for(int y = 0; y < count; ++y){
				ImGui::TableNextRow();

				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%s", m_layers[y].name.c_str());

				for(int x = 0; x < count; ++x){
					ImGui::TableSetColumnIndex(x + 1);

					ImGui::PushID(y * 1000 + x);

					bool v = m_collisionMatrix[y][x];
					bool oldV = v;

					ImGui::Checkbox("##chk", &v);
					if(ImGui::IsItemDeactivatedAfterEdit()){
						if(v != oldV){
							m_collisionMatrix[y][x] = v;
							m_collisionMatrix[x][y] = v;
							if(auto* mgr = ImGui::GetCommandManager()){
								// 対称セル（y,x と x,y）を同時に変更するためセッター形式を使う
								// 既に値は適用済みなので Push（Execute を呼ばない）で積む
								auto* mat = &m_collisionMatrix;
								int capturedY = y, capturedX = x;
								mgr->Push(std::make_unique<PropertyChangeCommandWithSetter<bool>>(
									[mat, capturedY, capturedX](const bool& val){
										(*mat)[capturedY][capturedX] = val;
										(*mat)[capturedX][capturedY] = val;
									},
									oldV, v, "衝突レイヤー設定"
								));
							}
						}
					}

					ImGui::PopID();
				}
			}

			ImGui::EndTable();
		}
		ImGui::TreePop();
	}
}

bool PhysicSystem::GetCollisionEnabled(uint32_t a, uint32_t b) const {
	return m_collisionMatrix[a][b];
}


void PhysicSystem::ConfigureShapeRuntime(physx::PxShape& shape, const ColliderShape& col, size_t index) {
	physx::PxFilterData fd;
	fd.word0 = col.collisionLayer;
	shape.setSimulationFilterData(fd);
	shape.setQueryFilterData(fd);
	// シーンクエリ / 接触イベントが ColliderComponent::colliders の番号を返せるようにする
	shape.userData = PhysicsBackend::EncodeShapeIndex(index);

	// SIMULATION と TRIGGER を同時に立てると PhysX がエラーにするため、
	// 先に外すフラグから設定する。
	if (col.isTrigger) {
		shape.setFlag(physx::PxShapeFlag::eSIMULATION_SHAPE, false);
		shape.setFlag(physx::PxShapeFlag::eTRIGGER_SHAPE, true);
	} else {
		shape.setFlag(physx::PxShapeFlag::eTRIGGER_SHAPE, false);
		shape.setFlag(physx::PxShapeFlag::eSIMULATION_SHAPE, true);
	}
}

// Contact event debug log (PhysicSystem settings > "Log contact events").
// Begin / End only; Stay would flood the console every fixed step.
void PhysicSystem::LogLastStepContactEvents() const {
	for (const PhysicsContactEvent& event : GetLastStepContactEvents()) {
		if (event.phase == PhysicsContactPhase::Stay) continue;
		const Vector3& j = event.totalImpulse;
		char line[256];
		std::snprintf(line, sizeof(line),
			"[Physics] step %llu %s %s A=%u B=%u points=%u n=(%.2f,%.2f,%.2f) |J|=%.3f",
			static_cast<unsigned long long>(event.step),
			event.isTrigger ? "Trigger" : "Contact",
			event.phase == PhysicsContactPhase::Begin ? "Begin" : "End",
			event.entityA.GetEntityID().GetIndex(),
			event.entityB.GetEntityID().GetIndex(),
			event.contactCount,
			event.normal.x, event.normal.y, event.normal.z,
			std::sqrt(j.x * j.x + j.y * j.y + j.z * j.z));
		OutputDebugStringA(line);
		OutputDebugStringA("\n");
		if (m_context && m_context->debug) {
			m_context->debug->LOG_INFO(line);
		}
	}
}

uint32_t PhysicSystem::GetLayerBit(const std::string& name) const {
	for (const auto& layer : m_layers) {
		if (layer.name == name)
			return layer.bit;
	}
	return 0;
}

int PhysicSystem::FindLayerIndex(uint32_t bit) const{
	if(bit == 0){
		return 0;
	}

	for(int i = 0; i < m_layers.size(); ++i){
		if(m_layers[i].bit == bit)
			return i;
	}
	return -1;
}

// bit再構築
void PhysicSystem::RebuildLayerBits(){
	for(int i = 0; i < (int)m_layers.size(); ++i){
		m_layers[i].bit = (1u << i);
	}
}

// マトリクス再構築
void PhysicSystem::RebuildCollisionMatrix(){
	const int count = (int)m_layers.size();

	// 一旦バックアップ
	bool old[kMaxPhysicsLayers][kMaxPhysicsLayers]{};

	for(int y = 0; y < kMaxPhysicsLayers; ++y)
		for(int x = 0; x < kMaxPhysicsLayers; ++x)
			old[y][x] = m_collisionMatrix[y][x];

	// 全初期化
	for(int y = 0; y < kMaxPhysicsLayers; ++y)
		for(int x = 0; x < kMaxPhysicsLayers; ++x)
			m_collisionMatrix[y][x] = false;

	// 有効範囲だけ復元
	for(int y = 0; y < count; ++y){
		for(int x = 0; x < count; ++x){
			m_collisionMatrix[y][x] = old[y][x];
		}
	}
}

void PhysicSystem::RemoveLayer(int removeIndex){
	const int count = (int)m_layers.size();
	if(removeIndex < 0 || removeIndex >= count)
		return;

	// レイヤー削除
	m_layers.erase(m_layers.begin() + removeIndex);

	// 行シフト
	for(int y = removeIndex; y < count - 1; ++y){
		for(int x = 0; x < count; ++x){
			m_collisionMatrix[y][x] = m_collisionMatrix[y + 1][x];
		}
	}

	// 列シフト
	for(int x = removeIndex; x < count - 1; ++x){
		for(int y = 0; y < count - 1; ++y){
			m_collisionMatrix[y][x] = m_collisionMatrix[y][x + 1];
		}
	}

	// 末尾クリア
	for(int i = 0; i < kMaxPhysicsLayers; ++i){
		m_collisionMatrix[count - 1][i] = false;
		m_collisionMatrix[i][count - 1] = false;
	}

	RebuildLayerBits();
}
void PhysicSystem::AddLayer(const std::string& name){
	if((int)m_layers.size() >= kMaxPhysicsLayers)
		return;

	PhysicsLayer layer;
	layer.name = name;
	layer.bit = 0;

	m_layers.push_back(layer);

	int newIndex = (int)m_layers.size() - 1;

	// 新規レイヤーは全衝突ONにする例
	for(int i = 0; i <= newIndex; ++i){
		m_collisionMatrix[newIndex][i] = true;
		m_collisionMatrix[i][newIndex] = true;
	}

	RebuildLayerBits();
}
void PhysicSystem::Start(){
	DrainSimulation("Start");
	m_simulationInFlight.store(false, std::memory_order_release);

	// コールバックを有効化する（Stop 後の再起動にも対応）
	if (m_simCallback) m_simCallback->m_active = true;

	if(!m_context || !m_context->sceneManager) return;
	for (auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) {
		(void)name;
		if(!scene) continue;
		auto context = scene->GetSceneContext();
		if(!context || !context->component) continue;
		const auto& colliderEntity = context->component->FindEntitiesWithComponent<ColliderComponent>();
		if (colliderEntity.empty()) continue;
		for (Entity entity : colliderEntity) {
			auto Collider = context->component->GetComponent<ColliderComponent>(entity);
			if(Collider) Collider->needsUpdate = true;
		}
	}
	UpdateCollider();
	// Create joints / controllers before the first script FixedUpdate so Move()
	// and OnJointBreak work from the first step.
	UpdateJoints();
	UpdateCharacterControllers();
}

void PhysicSystem::UpdateCollider() {
	for (auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) {
		auto context = scene->GetSceneContext();
		const auto& colliderEntity = context->component->FindEntitiesWithComponent<ColliderComponent>();
		if (colliderEntity.empty()) continue;

		for (Entity entity : colliderEntity) {
			auto Collider = context->component->GetComponent<ColliderComponent>(entity);
			auto Transform = context->component->GetComponent<TransformComponent>(entity);
			if (!Transform) continue;

			physx::PxVec3 pos(Transform->position.x, Transform->position.y, Transform->position.z);
			DirectX::XMVECTOR dxQuat = DirectX::XMQuaternionRotationRollPitchYaw(
				Transform->GetRotationEuler().x,
				Transform->GetRotationEuler().y,
				Transform->GetRotationEuler().z
			);
			physx::PxQuat quatRot;
			XMStoreFloat4(reinterpret_cast<DirectX::XMFLOAT4*>(&quatRot), dxQuat);
			physx::PxTransform pxTransform(pos, quatRot);

			if (Collider->isDynamic) {

				if (Collider->pRigidbodyStatic) {
					DetachActorEntityInfo(Collider->pRigidbodyStatic);
					Collider->pRigidbodyStatic->release();
					Collider->pRigidbodyStatic = nullptr;
				}

				if (Collider->pRigidbodyDynamic) {
					continue;
				}

				Collider->pRigidbodyDynamic = g_pPhysics->createRigidDynamic(pxTransform);
				AttachActorEntityInfo(*Collider->pRigidbodyDynamic, entity, context);
				g_pScene->addActor(*Collider->pRigidbodyDynamic);

				size_t shapeIndex = 0;
				for (auto& col : Collider->colliders) {
					// 既存の scale を使う
					Vector3 scale = Transform->scale;

					// HeightMap タイプは PxHeightField を先に構築
					if (col.type == ColliderType::HeightMap) {
						auto* terrain = context->component->GetComponent<TerrainComponent>(entity);
						BuildTerrainHeightField(col, terrain);
					}
					// Mesh タイプは ModelRendererComponent からトライアングルメッシュを構築
					if (col.type == ColliderType::Mesh) {
						auto* mr = context->component->GetComponent<ModelRendererComponent>(entity);
						BuildMeshShape(col, mr, context->component->GetComponent<TilemapComponent>(entity));
					}

					// マテリアル作成して保存
					physx::PxMaterial* material = g_pPhysics->createMaterial(col.staticFriction, col.dynamicFriction, col.restitution);
					col.pxMaterial = material;

					// CreatePxShape は actor に attach して PxShape* を返す実装を想定
					physx::PxShape* shape = CreatePxShape(Collider->pRigidbodyDynamic /*またはStatic*/, col, scale, *material);
					col.pxShape = shape;

					if (shape) {
						ConfigureShapeRuntime(*shape, col, shapeIndex);
					}
					++shapeIndex;
				}
			} else {

				if (Collider->pRigidbodyDynamic) {
					DetachActorEntityInfo(Collider->pRigidbodyDynamic);
					Collider->pRigidbodyDynamic->release();
					Collider->pRigidbodyDynamic = nullptr;
				}

				if (Collider->pRigidbodyStatic) {
					continue;
				}

				Collider->pRigidbodyStatic = g_pPhysics->createRigidStatic(pxTransform);
				AttachActorEntityInfo(*Collider->pRigidbodyStatic, entity, context);
				g_pScene->addActor(*Collider->pRigidbodyStatic);

				size_t shapeIndex = 0;
				for (auto& col : Collider->colliders) {
					// 既存の scale を使う
					Vector3 scale = Transform->scale;

					// HeightMap タイプは PxHeightField を先に構築
					if (col.type == ColliderType::HeightMap) {
						auto* terrain = context->component->GetComponent<TerrainComponent>(entity);
						BuildTerrainHeightField(col, terrain);
					}
					// Mesh タイプは ModelRendererComponent からトライアングルメッシュを構築
					if (col.type == ColliderType::Mesh) {
						auto* mr = context->component->GetComponent<ModelRendererComponent>(entity);
						BuildMeshShape(col, mr, context->component->GetComponent<TilemapComponent>(entity));
					}

					// マテリアル作成して保存
					physx::PxMaterial* material = g_pPhysics->createMaterial(col.staticFriction, col.dynamicFriction, col.restitution);
					col.pxMaterial = material;

					// CreatePxShape は actor に attach して PxShape* を返す実装を想定
					physx::PxShape* shape = CreatePxShape(Collider->pRigidbodyStatic /*またはStatic*/, col, scale, *material);
					col.pxShape = shape;

					if (shape) {
						ConfigureShapeRuntime(*shape, col, shapeIndex);
					}
					++shapeIndex;
				}
			}
		}


		for (Entity entity : colliderEntity) {
			auto Collider = context->component->GetComponent<ColliderComponent>(entity);

			auto Transform = context->component->GetComponent<TransformComponent>(entity);
			if (!Transform) continue;

			if (Collider->needsUpdate) {
				// 形より先に決める。HeightMap と Mesh は Shape を作る時に必要なら自分で Kinematic にする。
				if (Collider->pRigidbodyDynamic) Collider->pRigidbodyDynamic->setRigidBodyFlag(physx::PxRigidBodyFlag::eKINEMATIC, Collider->isKinematic);
				for (size_t i = 0; i < Collider->colliders.size(); ++i) {
					// HeightMap タイプは再構築前に PxHeightField を更新
					if (Collider->colliders[i].type == ColliderType::HeightMap) {
						auto* terrain = context->component->GetComponent<TerrainComponent>(entity);
						BuildTerrainHeightField(Collider->colliders[i], terrain);
					}
					// Mesh タイプは ModelRendererComponent からトライアングルメッシュを再構築
					if (Collider->colliders[i].type == ColliderType::Mesh) {
						auto* mr = context->component->GetComponent<ModelRendererComponent>(entity);
						BuildMeshShape(Collider->colliders[i], mr, context->component->GetComponent<TilemapComponent>(entity));
					}
					UpdateColliderParam(Transform, Collider, entity, i);
				}
				Collider->needsUpdate = false;
			}

			physx::PxVec3 pos(Transform->position.x, Transform->position.y, Transform->position.z);
			DirectX::XMVECTOR dxQuat = Transform->rotationVector();
			DirectX::XMFLOAT4 qf;
			DirectX::XMStoreFloat4(&qf, dxQuat);
			physx::PxQuat quatRot(qf.x, qf.y, qf.z, qf.w);
			physx::PxTransform pxTransform(pos, quatRot);

			if (Collider->pRigidbodyDynamic) {
				// 目標として渡すと、そこまでの速さで動いたことになり、触れた物を押したり載せて運んだりする。
				if (Collider->isKinematic && Collider->pRigidbodyDynamic->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)) Collider->pRigidbodyDynamic->setKinematicTarget(pxTransform);
				else Collider->pRigidbodyDynamic->setGlobalPose(pxTransform);
			}
			// 書くたびに PhysX が当たり判定の木を組み直すので、動いた時だけ書く。
			if (Collider->pRigidbodyStatic && !(Collider->pRigidbodyStatic->getGlobalPose() == pxTransform.getNormalized())) Collider->pRigidbodyStatic->setGlobalPose(pxTransform);

			// ボーン名が指定されているコライダシェイプのローカルポーズをボーンのワールド変換から更新
			auto* ModelRenderer = context->component->GetComponent<ModelRendererComponent>(entity);
			if (ModelRenderer && ModelRenderer->model) {
				bool hasBoneShape = false;
				for (const auto& col : Collider->colliders) {
					if (!col.boneName.empty() && col.pxShape) { hasBoneShape = true; break; }
				}
				if (hasBoneShape) {
					g_pScene->lockWrite();
					for (auto& col : Collider->colliders) {
						if (col.boneName.empty() || !col.pxShape) continue;

						// WorldMatrix はモデル空間（ルート補正済み、スケール未適用）のボーン変換
						aiMatrix4x4 boneModelMat;
						if (!AnimationPoseEvaluator::BoneTransform(*ModelRenderer->model, ModelRenderer->evaluatedBones, col.boneName, boneModelMat)) continue;

						// ボーンのモデル空間変換を位置とクォータニオンに分解
						aiVector3D boneScale, bonePos;
						aiQuaternion boneRot;
						boneModelMat.Decompose(boneScale, boneRot, bonePos);

						// エンティティのスケールをボーン位置に乗算して描画と一致させる
						// （GPU はワールド行列に含まれるスケールを適用するが PhysX アクターは T×R のみ保持）
						const Vector3& entityScale = Transform->scale;
						physx::PxTransform boneWorldPose(
							physx::PxVec3(bonePos.x * entityScale.x, bonePos.y * entityScale.y, bonePos.z * entityScale.z),
							physx::PxQuat(boneRot.x, boneRot.y, boneRot.z, boneRot.w)
						);

						// ユーザー定義のローカルオフセット（ボーンローカル空間、同様にスケール適用）
						physx::PxVec3 userOffset(col.offset.x * entityScale.x, col.offset.y * entityScale.y, col.offset.z * entityScale.z);
						const float DegToRad = physx::PxPi / 180.0f;
						physx::PxQuat qx(col.rotationOffset.x * DegToRad, physx::PxVec3(1, 0, 0));
						physx::PxQuat qy(col.rotationOffset.y * DegToRad, physx::PxVec3(0, 1, 0));
						physx::PxQuat qz(col.rotationOffset.z * DegToRad, physx::PxVec3(0, 0, 1));
						physx::PxTransform localOffsetPose(userOffset, qz * qy * qx);

						// bone.WorldMatrix はモデル空間（アクターローカル空間）なので、
						// そのままシェイプローカルポーズとして使用する（エンティティ変換の逆行列は不要）
						physx::PxTransform shapeLocalPose = boneWorldPose.transform(localOffsetPose);

						col.pxShape->setLocalPose(shapeLocalPose);
					}
					g_pScene->unlockWrite();
				}
			}

			if (Collider->autoMass) {
				if (Collider->pRigidbodyDynamic) {
					Collider->Mass = Collider->pRigidbodyDynamic->getMass();
				}

			} else {
				if (Collider->pRigidbodyDynamic) {
					physx::PxRigidBodyExt::setMassAndUpdateInertia(*Collider->pRigidbodyDynamic, Collider->Mass);
				}
			}
		}
	}
}


void PhysicSystem::FixedUpdate(float deltaTime) {
	// Legacy direct-call path uses the same state machine and lock contract as
	// the Scheduler tasks. Do not maintain a second simulate/fetch implementation.
	PhysicsUpload();
	PhysicsBegin(deltaTime);
	PhysicsFetch();
	PhysicsDownload();
	CollisionEventDispatch();
}

void PhysicSystem::DrawLayerEditor(){

	if(ImGui::TreeNode("Physics Layers")){

		// 追加ボタン
		if((int)m_layers.size() < kMaxPhysicsLayers){
			if(ImGui::Button("Add")){
				// スナップショットを取ってからレイヤーを追加しコマンドを積む
				auto before = TakeLayerSnapshot();
				PhysicsLayer layer;
				layer.name = "NewLayer";
				layer.bit = 0;
				m_layers.push_back(layer);
				RebuildLayerBits();
				RebuildCollisionMatrix();
				auto after = TakeLayerSnapshot();

				if(auto* mgr = ImGui::GetCommandManager()){
					mgr->Push(std::make_unique<PropertyChangeCommandWithSetter<LayerSnapshot>>(
						[this](const LayerSnapshot& snap){ RestoreLayerSnapshot(snap); },
						before, after, "物理レイヤーを追加"
					));
				}
			}
		} else{
			ImGui::TextDisabled("Max 32 layers reached");
		}

		ImGui::Spacing();

		// -------------------------
		// 一覧テーブル
		// -------------------------
		if(ImGui::BeginTable("LayerEditorTable", 3,
							 ImGuiTableFlags_Borders |
							 ImGuiTableFlags_RowBg |
							 ImGuiTableFlags_SizingFixedFit)){
			ImGui::TableSetupColumn("Index", ImGuiTableColumnFlags_WidthFixed, 50.0f);
			ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);

			ImGui::TableHeadersRow();

			int deleteIndex = -1;
			for(int i = 0; i < (int)m_layers.size(); ++i){
				ImGui::PushID(i);
				ImGui::TableNextRow();

				// Index
				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%d", i);

				// Name
				ImGui::TableSetColumnIndex(1);

				// UndoInputText でレイヤー名変更をUndo対応
				ImGui::UndoInputText("##name", &m_layers[i].name, 64);

				// Bit
				ImGui::TableSetColumnIndex(2);

				if(ImGui::SmallButton("Delete")){
					deleteIndex = i;
				}

				ImGui::PopID();
			}

			ImGui::EndTable();

			// テーブル外で削除処理（スナップショット方式）
			if(deleteIndex >= 0){
				auto before = TakeLayerSnapshot();
				RemoveLayer(deleteIndex);
				auto after = TakeLayerSnapshot();

				if(auto* mgr = ImGui::GetCommandManager()){
					mgr->Push(std::make_unique<PropertyChangeCommandWithSetter<LayerSnapshot>>(
						[this](const LayerSnapshot& snap){ RestoreLayerSnapshot(snap); },
						before, after, "物理レイヤーを削除"
					));
				}
			}
		}

		ImGui::TreePop();
	}
}
