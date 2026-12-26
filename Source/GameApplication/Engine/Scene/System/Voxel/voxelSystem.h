// =======================================================================
//
// voxelSystem.h
//
// VoxelWorldComponent の世界を持ち、別スレッドの生成 (Voxel/VoxelStreamer.h) を GPU と物理へつなぐ。
//
//   見た目     : VoxelFeature と ShadowMapPass が Prepare / Renderer を呼ぶ (描く時に見る場所が決まるため)
//   当たり判定 : "VoxelSystem.Collision" (Fixed / Earliest)。動く物の足元の立方体が、その歩で必ずそろっているようにする
//
// 世界は World の YAML と種ごとに 1 つ作り、Scene を読み直しても (遊び始める / 終える) 使い回す。
//
// =======================================================================
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Interface/ISystem.h"
#include "Backends/myVector3.h"
#include "Scene/Entity/Entity.h"
#include "Voxel/VoxelFlow.h"
#include "Voxel/VoxelStreamer.h"

class PhysicSystem;
class VoxelBodies;
class VoxelPlans;
class VoxelRenderer;
struct RenderPassContext;
struct SceneContext;
struct SceneManagerContext;
struct VoxelWorldComponent;
namespace physx { class PxRigidStatic; class PxTriangleMesh; }

struct VoxelWorldInstance {
	std::unique_ptr<voxel::Streamer> streamer;
	std::unique_ptr<VoxelRenderer> renderer;
	int originX = 0, originY = 0, originZ = 0;          // 世界の座標 0 の、Scene での位置
	SceneContext* scene = nullptr;                      // 今使っている Scene (無ければ nullptr)
	Entity entity{};
	std::unique_ptr<VoxelBodies> loose;                 // 切り離されて動く物 (倒れた木など)
	std::unique_ptr<VoxelPlans> plans;                  // 構造物の書き出しと、手で置く分
	std::uint64_t lastUsed = 0, driftFrame = 0;
	float driftTime = 0.0f;
	std::map<voxel::CubeKey, physx::PxRigidStatic*> bodies;
	std::map<int, std::uint64_t> views;                 // 見る場所の番号 → 最後に使った Frame
	voxel::Flow flow;                                   // 広がる途中の水
	float flowWait = 0.0f;
	bool lifted = false;                                // 埋まったキャラクターを上げたか
	std::string edits;                                  // 読み込んである、変更のファイル (VoxelWorldComponent::edits)
	std::uint64_t savedRevision = 0;                    // その時の plans->Revision()
	VoxelWorldInstance();
	~VoxelWorldInstance();
};

class VoxelSystem final : public ISystem {
public:
	explicit VoxelSystem(SceneManagerContext* context);
	~VoxelSystem() override;

	const char* GetSystemName() const override { return "VoxelSystem"; }
	void Finalize() override;
	void Start() override;
	void Stop() override;
	void RegisterTasks(SystemScheduleBuilder& builder) override;
	void BeforeSave(SceneContext* scene) override;      // エディタで変えた所を、Scene と一緒に書く

	// その Scene の世界。無ければ nullptr。初めて使う時に作る。
	VoxelWorldInstance* Find(SceneContext* scene);
	// その Scene の世界を、種 seed の手つかずの世界に替える。origin は世界の座標 0 の位置。
	bool Open(SceneContext* scene, int seed, const Vector3& origin);
	// 規則 (YAML) を読み直し、同じ種の世界を作り直す。変えた所と動く物は残る。読めない規則だったら false で、前のまま。
	bool Reload(SceneContext* scene);
	// 今の変更を、Project の中の path (Asset/...) に書き、その Scene の世界が始めから読むようにする。
	bool SaveEdits(SceneContext* scene, const std::string& path, std::string& error);
	// 描く世界と設定。見る場所を伝え、できた物を GPU へ送る。最初の 1 回と画面の写しを撮る起動では、全部できるまで待つ。
	struct Visible { VoxelWorldInstance* world; const VoxelWorldComponent* settings; std::uint32_t contextID; };
	std::vector<Visible> Prepare(const RenderPassContext& view, int viewId, std::uint64_t frame);
	// 影。Prepare の後に呼ぶ。
	void DrawShadow(const RenderPassContext& light, bool perspective, void* deviceContext);

private:
	VoxelWorldInstance* Resolve(SceneContext* scene, Entity entity, const VoxelWorldComponent& settings);
	std::unique_ptr<VoxelWorldInstance> Make(const VoxelWorldComponent& settings);
	static std::string Changes(const VoxelWorldInstance& world);              // 変えた所と動く物
	static void SetChanges(VoxelWorldInstance& world, const std::string& data);
	void LoadEdits(VoxelWorldInstance& world, const std::string& path) const;
	void UpdateCollision(float dt);
	static void Spread(VoxelWorldInstance& world, float dt);
	void LiftCharacters(SceneContext* scene, VoxelWorldInstance& world) const;
	void ReleaseBodies(VoxelWorldInstance& world);
	PhysicSystem* Physics() const;

	SceneManagerContext* m_context = nullptr;
	std::map<std::string, std::unique_ptr<VoxelWorldInstance>> m_worlds;
	std::vector<Visible> m_visible;                     // 直近の Prepare の結果 (影が使う)
	std::map<std::string, std::string> m_before;        // 遊び始めた時の変更。遊び終えたら、ここへ戻る
	std::uint64_t m_frame = 0;
	bool m_playing = false;
};
