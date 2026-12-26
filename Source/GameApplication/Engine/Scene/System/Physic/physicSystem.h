// =======================================================================
// 
// physicSystem.h
// 
// =======================================================================
#pragma once

#include "Interface/ISystem.h"
#include "Backends/PhysX/PxPhysicsAPI.h"
#include "Scene/Entity/Entity.h"
#include "System/Physic/HitInfo.h"
#include "System/Physic/PhysicsQuery.h"
#include "System/Physic/ScriptCollisionEvent.h"
#include "System/Physic/JointBreakInfo.h"
#include "System/Physic/PhysicsGizmoLines.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <vector>
#include <string>
#include <unordered_map>
#include <DirectXMath.h>
#include <d3d11.h>

struct SceneManagerContext;
struct SceneContext;
struct ColliderShape;
class ColliderComponent;
class CustomScriptComponent;
class ModelRendererComponent;
class TransformComponent;
class Vector3;
class PhysicsSimulationCallback;
class PhysicsJointComponent;
class CharacterControllerComponent;
class PhysicsCharacterHitReport;
class PhysicsCharacterQueryFilter;

//======================================================================
// Joint state snapshot (automation physics.joints, Inspector, tests)
//======================================================================
struct PhysicsJointState {
	SceneContext*    context = nullptr;
	Entity           entity{};
	uint32_t         connectedEntity = 0;   // scene entity index, 0 = world
	PhysicsJointType type = PhysicsJointType::Fixed;
	bool             created = false;       // a PxJoint exists (Playing, both bodies present)
	bool             broken = false;
	uint64_t         breakStep = 0;
	Vector3          force;                 // last constraint force (N)
	Vector3          torque;                // last constraint torque (N*m)
	Vector3          worldAnchor;           // anchor on this body (world)
	Vector3          connectedWorldAnchor;  // anchor on the connected body / world
	float            distance = 0.0f;       // |worldAnchor - connectedWorldAnchor|
	float            hingeAngle = 0.0f;     // Hinge: rad (PxRevoluteJoint::getAngle)
	float            hingeVelocity = 0.0f;  // Hinge: rad/s
};

//======================================================================
// アクターとエンティティを関連付けるユーザーデータ
//======================================================================
struct ActorEntityInfo {
	Entity        entity;
	SceneContext* context;
};

//======================================================================
// 物理レイヤー情報
//======================================================================
struct PhysicsLayer
{
	std::string name;
	uint32_t    bit;
};

constexpr uint32_t kMaxPhysicsLayers = 32;

//======================================================================
// PhysicSystem
// PhysX を用いた物理シミュレーション管理クラス
//======================================================================
class PhysicSystem: public ISystem
{
public:
	explicit PhysicSystem(SceneManagerContext* context);

	~PhysicSystem() override;

	void Initialize() override;
	void Finalize() override;

	void Start() override;
	void Stop() override;

	void FixedUpdate(float fixedDeltaTime);

	void RegisterTasks(SystemScheduleBuilder& builder) override;

	const char* GetSystemName() const override{
		return "PhysicSystem";
	}

	YAML::Node encode() override;
	bool decode(const YAML::Node& node) override;

	void SystemSetting() override;
	bool HasSystemSetting() const override { return true; }

	physx::PxPhysics* GetPhysics(){
		return g_pPhysics;
	}

	physx::PxScene* GetScene(){
		return g_pScene;
	}

	const physx::PxScene* GetScene() const{
		return g_pScene;
	}

	// 当たり判定の線。作るのは重いので、最後に読まれてから少しの間だけ作る (ゲームモードでは誰も読まない)。
	const physx::PxRenderBuffer& GetRenderBuffer(){
		m_debugLineSteps.store(30, std::memory_order_relaxed);
		return g_pScene->getRenderBuffer();
	}

	bool GetCollisionEnabled(uint32_t layerA, uint32_t layerB) const;

	//------------------------------------------------------------------
	// Scene queries (implemented in PhysicsSceneQuery.cpp)
	//
	// Thread-safety: every query takes the PhysX scene read lock and may be
	// called from any thread. Tasks that query should declare
	// ReadResource<PhysicsSceneQueryResource>() so the scheduler orders them
	// against Scene.Upload / Simulation.Fetch. A query issued while a step is
	// in flight (between Simulate and Fetch) sees the pre-step scene.
	// Directions need not be normalized; a zero direction returns no hit.
	//------------------------------------------------------------------
	PhysicsQueryHit Raycast(const Vector3& origin, const Vector3& direction,
		float maxDistance, const PhysicsQueryFilter& filter = {}) const;

	// All hits along the ray, sorted by distance. Returns the number appended.
	size_t RaycastAll(const Vector3& origin, const Vector3& direction,
		float maxDistance, std::vector<PhysicsQueryHit>& outHits,
		const PhysicsQueryFilter& filter = {}) const;

	// Closest hit of a swept sphere / box / capsule (shape cast).
	PhysicsQueryHit ShapeCast(const PhysicsQueryShape& shape, const Vector3& origin,
		const Vector3& direction, float maxDistance,
		const PhysicsQueryFilter& filter = {}) const;

	size_t ShapeCastAll(const PhysicsQueryShape& shape, const Vector3& origin,
		const Vector3& direction, float maxDistance,
		std::vector<PhysicsQueryHit>& outHits,
		const PhysicsQueryFilter& filter = {}) const;

	PhysicsQueryHit SphereCast(const Vector3& origin, float radius, const Vector3& direction,
		float maxDistance, const PhysicsQueryFilter& filter = {}) const {
		return ShapeCast(PhysicsQueryShape::Sphere(radius), origin, direction, maxDistance, filter);
	}
	PhysicsQueryHit BoxCast(const Vector3& center, const Vector3& halfExtents,
		const DirectX::XMFLOAT4& rotation, const Vector3& direction,
		float maxDistance, const PhysicsQueryFilter& filter = {}) const {
		return ShapeCast(PhysicsQueryShape::Box(halfExtents, rotation), center, direction, maxDistance, filter);
	}
	PhysicsQueryHit CapsuleCast(const Vector3& center, float radius, float halfHeight,
		const Vector3& direction, float maxDistance,
		const PhysicsQueryFilter& filter = {}) const {
		return ShapeCast(PhysicsQueryShape::Capsule(radius, halfHeight), center, direction, maxDistance, filter);
	}

	// Every collider overlapping the shape at center. Hits carry entity and
	// collider info only (point / normal / distance are zero).
	size_t Overlap(const PhysicsQueryShape& shape, const Vector3& center,
		std::vector<PhysicsQueryHit>& outHits,
		const PhysicsQueryFilter& filter = {}) const;

	bool OverlapAny(const PhysicsQueryShape& shape, const Vector3& center,
		const PhysicsQueryFilter& filter = {}) const;

	//------------------------------------------------------------------
	// Collision contact events (frame-stable buffer)
	//
	// PhysX callbacks only stage raw events during Simulation.Fetch.
	// Collision.Dispatch (Fixed domain, main thread) publishes them here and
	// then calls script OnCollision*/OnTrigger* from the same data.
	//
	// GetContactEvents():         every event published since the current
	//                             frame began (all fixed steps of this frame).
	//                             Stable for the whole Frame domain.
	// GetLastStepContactEvents(): only the most recent fixed step. Use from
	//                             Fixed-domain tasks ordered after Dispatch.
	// Declare ReadResource<PhysicsContactEventResource>() when reading.
	//------------------------------------------------------------------
	std::span<const PhysicsContactEvent> GetContactEvents() const {
		return { m_contactEvents.data(), m_contactEvents.size() };
	}
	std::span<const PhysicsContactEvent> GetLastStepContactEvents() const {
		return std::span<const PhysicsContactEvent>(m_contactEvents).subspan(
			(std::min)(m_lastStepContactBegin, m_contactEvents.size()));
	}
	uint64_t GetSimulationStep() const { return m_simulationStep; }

	// Debug aid: log every Begin/End contact event to the debug output.
	bool LogContactEvents = false;

	const std::vector<PhysicsLayer>& GetLayers() const{
		return m_layers;
	}

	uint32_t GetLayerBit(const std::string& name) const;

	void ReleaseColliderRuntime(ColliderComponent* collider);
	void ReleaseColliderShapeRuntime(ColliderComponent* collider, size_t shapeIndex);

	//------------------------------------------------------------------
	// Joints (PhysicsJoints.cpp, ISSUE-062)
	//
	// PxJoints are created in Start / Scene.Upload once both actors exist and
	// released on Stop. A PhysX break is staged inside fetchResults and
	// published by Collision.Dispatch: the component is marked broken, the
	// event is logged ("[Physics] step N Joint Break ...") and delivered to
	// CustomScriptComponent::OnJointBreak on both entities.
	//------------------------------------------------------------------
	void ReleaseJointRuntime(PhysicsJointComponent* joint);
	// Breaks published since the current frame began (same lifetime as GetContactEvents()).
	std::span<const JointBreakInfo> GetJointBreakEvents() const {
		return { m_jointBreakEvents.data(), m_jointBreakEvents.size() };
	}
	void QueryJointStates(std::vector<PhysicsJointState>& out) const;

	//------------------------------------------------------------------
	// Character controllers (PhysicsCharacterController.cpp, ISSUE-062)
	// Call from the main thread outside the in-flight step (script
	// OnFixedUpdate / OnUpdate). Returns PhysicsCharacterCollisionFlags.
	//------------------------------------------------------------------
	uint8_t MoveCharacter(CharacterControllerComponent& character, const Vector3& displacement, float dt);
	void TeleportCharacter(CharacterControllerComponent& character, const Vector3& position);
	bool ResizeCharacter(CharacterControllerComponent& character, float height);
	void ReleaseCharacterRuntime(CharacterControllerComponent* character);

	//------------------------------------------------------------------
	// Static meshes that are not ColliderComponents (generated terrain).
	// CookStaticMesh may run on any thread; the other two belong to the main
	// thread outside the in-flight step. Hits report `entity`.
	//------------------------------------------------------------------
	physx::PxTriangleMesh* CookStaticMesh(const std::vector<float>& vertices, const std::vector<uint32_t>& indices) const;
	physx::PxRigidStatic* AddStaticMesh(physx::PxTriangleMesh* mesh, const Vector3& position, Entity entity, SceneContext* context, uint32_t layerBit = 1u);
	void RemoveStaticMesh(physx::PxRigidStatic* actor);
	// 1 つの動く物を、いくつもの箱から作る (切り離されたブロックの集まり)。質量と慣性は重心の周りで渡し、pose の原点が重心になる。
	physx::PxRigidDynamic* AddBody(const std::vector<physx::PxTransform>& places, const std::vector<physx::PxVec3>& halves, const physx::PxTransform& pose, float mass, const physx::PxMat33& inertia,
		Entity entity, SceneContext* context, uint32_t layerBit = 1u);
	void RemoveBody(physx::PxRigidDynamic* actor);

	// Joint / character gizmos for PhysXDebugPass (Edit and Play mode).
	void CollectGizmoLines(std::vector<PhysicsGizmoLine>& out) const;

	float Gravity = -9.0f;

	int FindLayerIndex(uint32_t bit) const;

	void RebuildLayerBits();
	void RebuildCollisionMatrix();
	void RemoveLayer(int removeIndex);
	void AddLayer(const std::string& name);

	struct LayerSnapshot {
		std::vector<PhysicsLayer> layers;
		bool matrix[kMaxPhysicsLayers][kMaxPhysicsLayers]{};
	};

	LayerSnapshot TakeLayerSnapshot() const {
		LayerSnapshot snap;
		snap.layers = m_layers;
		for (int y = 0; y < (int)kMaxPhysicsLayers; ++y)
			for (int x = 0; x < (int)kMaxPhysicsLayers; ++x)
				snap.matrix[y][x] = m_collisionMatrix[y][x];
		return snap;
	}

	void RestoreLayerSnapshot(const LayerSnapshot& snap) {
		m_layers = snap.layers;
		for (int y = 0; y < (int)kMaxPhysicsLayers; ++y)
			for (int x = 0; x < (int)kMaxPhysicsLayers; ++x)
				m_collisionMatrix[y][x] = snap.matrix[y][x];
		RebuildLayerBits();
	}

private:
	friend class PhysicsSimulationCallback;
	friend class PhysicsCharacterHitReport;
	friend class PhysicsCharacterQueryFilter;

	struct PhysicsSceneResource {};
	struct PhysicsEventResource {};


	void PhysicsUpload();
	void PhysicsBegin(float fixedDeltaTime);
	void PhysicsFetch();
	void PhysicsDownload();
	void CollisionEventDispatch();
	bool DrainSimulation(const char* reason);

	void StageContactEvent(const PhysicsContactEvent& event);
	void PublishStagedContactEvents();
	void DispatchScriptCollisionEvents(std::span<const PhysicsContactEvent> events);
	void ClearContactEvents();
	void LogLastStepContactEvents() const;
	void MarkContactFrame();

	// Joints (PhysicsJoints.cpp)
	struct JointOwner {
		SceneContext* context = nullptr;
		Entity        entity{};
	};
	void UpdateJoints();
	void DownloadJoints();
	void ReleaseAllJoints();
	void ReleaseJointsOnActor(const physx::PxRigidActor* actor);
	void StageJointBreak(physx::PxJoint* joint);
	void PublishJointBreaks();
	bool CreateJoint(SceneContext* context, Entity entity, PhysicsJointComponent& joint);
	void ApplyJointParameters(PhysicsJointComponent& joint);
	physx::PxRigidActor* FindEntityActor(SceneContext* context, uint32_t entityIndex, Entity* outEntity = nullptr) const;
	std::unordered_map<const physx::PxJoint*, JointOwner> m_jointOwners;
	std::vector<physx::PxJoint*> m_stagedJointBreaks;   // guarded by m_collisionEventMutex
	std::vector<JointBreakInfo> m_jointBreakEvents;     // published, frame-stable (main thread)
	bool m_jointBreakFrameReset = true;

	// Character controllers (PhysicsCharacterController.cpp)
	void UpdateCharacterControllers();
	void DownloadCharacterControllers();
	void ReleaseAllCharacters();
	bool CreateCharacter(SceneContext* context, Entity entity, CharacterControllerComponent& character);
	physx::PxControllerManager* m_controllerManager = nullptr;
	std::unique_ptr<PhysicsCharacterHitReport> m_characterHitReport;
	std::unique_ptr<PhysicsCharacterQueryFilter> m_characterQueryFilter;

	SceneManagerContext* m_context = nullptr;
	PhysicSystem* m_filterOwner = nullptr;

	std::vector<PhysicsLayer> m_layers;
	bool m_collisionMatrix[kMaxPhysicsLayers][kMaxPhysicsLayers]{};

	physx::PxDefaultAllocator      g_defaultAllocator;
	physx::PxDefaultErrorCallback  g_defaultErrorCallback;

	physx::PxFoundation* g_pFoundation = nullptr;
	physx::PxPhysics* g_pPhysics = nullptr;
	physx::PxDefaultCpuDispatcher* g_pDispatcher = nullptr;
	physx::PxScene* g_pScene = nullptr;
	physx::PxPvd* g_pPvd = nullptr;

	// serialize simulate / fetch / drain so Stop or Finalize cannot issue a
	// second fetch while the Scheduler's Fetch task is still active.
	std::mutex m_simulationMutex;
	bool       UpdatingPhysics = false;
	std::atomic<bool> m_simulationInFlight{false};
	std::atomic<int> m_debugLineSteps{0};
	bool m_debugLines = false;
	std::unique_ptr<PhysicsSimulationCallback> m_simCallback;

	// [M-6修正] ActorEntityInfoの所有をPhysicSystemへ一元化する。
	// PxActor::userDataへは非所有の生ポインタだけを渡し、
	// 生new/deleteによるリーク・二重解放・例外非安全を排除する。
	std::unordered_map<const physx::PxActor*, std::unique_ptr<ActorEntityInfo>>
		m_actorEntityInfos;

	ActorEntityInfo* AttachActorEntityInfo(
		physx::PxActor& actor,
		Entity entity,
		SceneContext* context
	);
	void DetachActorEntityInfo(physx::PxActor* actor);

	// Staging written from PhysX callbacks inside fetchResults (any thread).
	std::mutex m_collisionEventMutex;
	std::vector<PhysicsContactEvent> m_stagedContactEvents;

	// Published, frame-stable buffer (main thread only).
	std::vector<PhysicsContactEvent> m_contactEvents;
	size_t   m_lastStepContactBegin = 0;
	uint64_t m_simulationStep = 0;
	std::atomic<bool> m_contactFrameMarked{true};

	// Shape -> ColliderComponent::colliders index via PxShape::userData.
	static void ConfigureShapeRuntime(physx::PxShape& shape, const ColliderShape& col, size_t index);

	physx::PxRigidDynamic* CreateDynamic(
		const physx::PxTransform& t,
		const physx::PxGeometry& geometry,
		physx::PxMaterial& material,
		physx::PxReal density = 10.0f);

	physx::PxRigidStatic* CreateStatic(
		const physx::PxTransform& t,
		const physx::PxGeometry& geometry,
		physx::PxMaterial& material);

	void UpdateCollider();

	void UpdateColliderParam(
		TransformComponent* transform,
		ColliderComponent* collider,
		size_t entity,
		size_t index);

	physx::PxShape* CreatePxShape(
		physx::PxRigidActor* actor,
		const ColliderShape& col,
		const Vector3& scale,
		physx::PxMaterial& material);

	void BuildMeshCollider(ColliderShape& col, ModelRendererComponent* modelRenderer);
	void BuildMeshShape(ColliderShape& col, ModelRendererComponent* modelRenderer, const struct TilemapComponent* map);
	void DrawLayerEditor();
};

#include "PhysicSystemTasks.inl"
