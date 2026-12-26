#include "voxelSystem.h"
#include "Voxel/VoxelSave.h"
#include "VoxelBodies.h"
#include "VoxelPlans.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <Windows.h>

#include "Backends/PhysX/PxPhysicsAPI.h"
#include "DebugTools/debugSystem.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/Component/CharacterControllerComponent.h"
#include "Scene/Component/ColliderComponent.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Component/voxelWorldComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/systemRegistry.h"
#include "Scene/System/Physic/physicSystem.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "System/Render/Features/Voxel/VoxelRenderer.h"
#include "System/Render/PostGraph/PostGraphRenderer.h"
#include "System/Render/RenderSystem/RenderPass/RenderPassContext.h"
#include "System/Render/RenderSystem/RenderQuality.h"

namespace {

// 作った地形を取っておく場所。編集中は Library、ゲームとして動く時はプレイヤーごとの場所 (ゲームのフォルダーには書けないことがある)。
std::filesystem::path CacheRoot(){
	if(GetEnvironmentVariableW(L"GE_DISABLE_VOXEL_CACHE", nullptr, 0)) return {};
	const project::ProjectLaunchOptions& options = project::LaunchOptions();
	if(!options.gameMode) return project::HasProject() ? project::ProjectRoot() / "Library" / "Voxel" : std::filesystem::path{};
	const std::filesystem::path user = options.userDataPath.empty() ? project::DefaultUserDataDirectory() : options.userDataPath;
	return user.empty() ? user : user / "Cache" / "Voxel";
}

// 生成のコードはこの実行ファイルの中にあるので、作り直されたら取っておいた物を使わない。
std::uint64_t BuildStamp(){
	wchar_t path[MAX_PATH * 4]{};
	if(!GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)))) return 0;
	std::error_code error;
	return voxel::Hash(static_cast<std::uint64_t>(std::filesystem::last_write_time(path, error).time_since_epoch().count()), static_cast<std::int64_t>(std::filesystem::file_size(path, error)), 0);
}

std::string SceneName(const SceneManagerContext* context, const SceneContext* scene){
	for(const auto& [name, active] : context->sceneManager->GetActiveScenes()) if(active && active->GetSceneContext() == scene) return active->SceneName.empty() ? name : active->SceneName;
	return "World";
}

} // namespace

VoxelWorldInstance::VoxelWorldInstance() = default;
VoxelWorldInstance::~VoxelWorldInstance() = default;

VoxelSystem::VoxelSystem(SceneManagerContext* context) : m_context(context) {}
VoxelSystem::~VoxelSystem() = default;

void VoxelSystem::Finalize(){
	for(auto& [key, world] : m_worlds) ReleaseBodies(*world);
	m_visible.clear();
	m_worlds.clear();
}

void VoxelSystem::Start(){
	m_playing = true;
	m_before.clear();
	for(auto& [key, world] : m_worlds){
		world->lifted = false;
		if(world->streamer && !world->streamer->GetWorld().AllChanges().empty()) m_before[key] = Changes(*world);
	}
}

void VoxelSystem::Stop(){
	m_playing = false;
	for(auto& [key, world] : m_worlds){
		ReleaseBodies(*world);
		if(!world->streamer) continue;
		// 遊んでいる間の変更は捨て、エディタで変えた所だけに戻す。
		const auto before = m_before.find(key);
		SetChanges(*world, before == m_before.end() ? std::string{} : before->second);
		if(world->renderer) world->renderer->props.clear();
	}
}

void VoxelSystem::RegisterTasks(SystemScheduleBuilder& builder){
	SystemAccess access;
	access
		.ReadComponent<VoxelWorldComponent>()
		.ReadComponent<ColliderComponent>()
		.ReadComponent<CharacterControllerComponent>()
		.WriteComponent<TransformComponent>()
		.WriteResource<PhysicsSceneQueryResource>();
	// Script (OnFixedUpdate) が動かすより先に、足元を用意する。
	builder.AddTask("VoxelSystem.Collision", SystemTaskDomain::Fixed, SystemPhase::Earliest, 0, std::move(access), ThreadAffinity::MainThread,
		[this](const SystemTaskContext& context){ UpdateCollision(context.deltaTime); });
}

PhysicSystem* VoxelSystem::Physics() const {
	return m_context && m_context->systemRegistry ? m_context->systemRegistry->GetSystem<PhysicSystem>() : nullptr;
}

VoxelWorldInstance* VoxelSystem::Find(SceneContext* scene){
	if(!scene || !scene->component) return nullptr;
	for(const Entity entity : scene->component->FindEntitiesWithComponent<VoxelWorldComponent>()){
		const VoxelWorldComponent* settings = scene->component->GetComponent<VoxelWorldComponent>(entity);
		if(settings && settings->enabled && !scene->component->HasComponent<DisabledComponent>(entity)) return Resolve(scene, entity, *settings);
	}
	return nullptr;
}

bool VoxelSystem::Open(SceneContext* scene, int seed, const Vector3& origin){
	VoxelWorldInstance* world = Find(scene);
	if(!world) return false;
	const Entity entity = world->entity;
	VoxelWorldComponent* settings = scene->component->GetComponent<VoxelWorldComponent>(entity);
	TransformComponent* transform = scene->component->GetComponent<TransformComponent>(entity);
	if(!settings || !transform) return false;
	if(settings->seed != seed){
		// 前の世界は、すぐに手放す (大きいので、次のと並べて持たない)。
		ReleaseBodies(*world);
		std::erase_if(m_visible, [&](const Visible& item){ return item.world == world; });
		std::erase_if(m_worlds, [&](const auto& item){ return item.second.get() == world; });
		settings->seed = seed;
	}
	settings->edits.clear();                       // 手つかずの世界なので、エディタで変えた所は出さない (遊び終えると Scene の設定に戻る)
	const auto snap = [](float value){ return std::round(value / voxel::kChunk) * voxel::kChunk; };
	transform->position = Vector3(snap(origin.x), std::round(origin.y), snap(origin.z));
	world = Resolve(scene, entity, *settings);
	if(!world) return false;
	world->streamer->ClearChanges();
	world->plans->Forget();
	world->lifted = true;
	return true;
}

bool VoxelSystem::Reload(SceneContext* scene){
	VoxelWorldInstance* old = Find(scene);
	if(!old) return false;
	const Entity entity = old->entity;
	const VoxelWorldComponent* settings = scene->component->GetComponent<VoxelWorldComponent>(entity);
	std::unique_ptr<VoxelWorldInstance> fresh = settings ? Make(*settings) : nullptr;
	if(!fresh || !fresh->streamer) return false;
	const std::string data = Changes(*old);
	const bool unsaved = old->plans->Revision() != old->savedRevision;
	fresh->lifted = old->lifted;
	fresh->edits = old->edits;
	fresh->savedRevision = unsaved ? ~std::uint64_t{0} : 0;
	ReleaseBodies(*old);
	std::erase_if(m_visible, [&](const Visible& item){ return item.world == old; });
	for(auto& [key, world] : m_worlds) if(world.get() == old){ world = std::move(fresh); break; }      // old はここで消える
	VoxelWorldInstance* world = Resolve(scene, entity, *settings);
	if(!world) return false;
	SetChanges(*world, data);
	return true;
}

void VoxelSystem::BeforeSave(SceneContext* scene){
	for(const auto& [key, world] : m_worlds){
		if(m_playing || !world->streamer || world->scene != scene || world->plans->Revision() == world->savedRevision) continue;
		std::string error;
		const std::string path = !world->edits.empty() ? world->edits : "Asset/Voxel/Edits/" + SceneName(m_context, scene) + ".voxels";
		if(!SaveEdits(scene, path, error) && m_context->debug) m_context->debug->LOG_ERROR("[Voxel] the edited blocks were not saved: " + error);
		return;
	}
}

std::string VoxelSystem::Changes(const VoxelWorldInstance& world){
	const voxel::World& land = world.streamer->GetWorld();
	return voxel::EncodeChanges(land.GetRules(), land.AllChanges(), land.AllGrown()) + world.loose->Save();
}

void VoxelSystem::SetChanges(VoxelWorldInstance& world, const std::string& data){
	world.plans->Forget();
	if(data.empty()){ world.streamer->ClearChanges(); return; }
	voxel::SavedChanges saved = voxel::DecodeChanges(world.streamer->GetWorld().GetRules(), data);
	world.streamer->SetChanges(std::move(saved.changes));
	world.streamer->SetGrown(std::move(saved.grown));
	world.loose->Load(saved.rest);
}

void VoxelSystem::LoadEdits(VoxelWorldInstance& world, const std::string& path) const {
	world.edits = path;
	std::string data;
	if(!path.empty()){
		std::ifstream file(project::ResolveAssetFsPath(path), std::ios::binary);
		std::stringstream stream;
		if(file) stream << file.rdbuf();
		data = stream.str();
		if(data.empty() && m_context->debug) m_context->debug->LOG_ERROR("[Voxel] cannot read " + path);
	}
	SetChanges(world, data);
	world.savedRevision = world.plans->Revision();
}

bool VoxelSystem::SaveEdits(SceneContext* scene, const std::string& path, std::string& error){
	VoxelWorldInstance* world = Find(scene);
	if(!world || !project::HasProject()){ error = "no project is open"; return false; }
	if(m_playing){ error = "stop playing first"; return false; }
	if(!path.starts_with("Asset/") || path.find("..") != std::string::npos || !path.ends_with(".voxels")){ error = "the path must be Asset/... .voxels"; return false; }
	const std::filesystem::path full = project::ProjectRoot() / project::PathFromEngineString(path);
	std::filesystem::path fresh = full;
	fresh += ".new";
	std::error_code failed;
	std::filesystem::create_directories(full.parent_path(), failed);
	{
		std::ofstream file(fresh, std::ios::binary | std::ios::trunc);
		file << Changes(*world);
		if(!file.flush()){ error = "cannot write the file"; return false; }
	}
	std::filesystem::rename(fresh, full, failed);
	if(failed){ error = "cannot write the file"; std::filesystem::remove(fresh, failed); return false; }
	world->edits = path;
	world->savedRevision = world->plans->Revision();
	if(VoxelWorldComponent* settings = scene->component->GetComponent<VoxelWorldComponent>(world->entity)) settings->edits = path;
	return true;
}

std::unique_ptr<VoxelWorldInstance> VoxelSystem::Make(const VoxelWorldComponent& settings){
	auto world = std::make_unique<VoxelWorldInstance>();
	{
		std::string all;
		voxel::Rules rules = voxel::RulesLoader::Load(settings.worldPath, [&all](const std::string& path, std::string& text){
			if(voxel::RulesLoader::IsFolder(path)){
				if(project::HasProject()) voxel::RulesLoader::ListFolder(project::ProjectRoot(), path, text);
				voxel::RulesLoader::ListFolder(project::EngineRoot(), path, text);
				return true;
			}
			std::ifstream file(project::ResolveAssetFsPath(path), std::ios::binary);
			if(!file) return false;
			std::stringstream stream;
			stream << file.rdbuf();
			text = stream.str();
			all += path + '\0' + text + '\0';
			return true;
		});
		if(settings.seed) rules.terrain.seed = static_cast<std::uint64_t>(static_cast<std::uint32_t>(settings.seed));
		const bool usable = rules.stone != voxel::kAir && !rules.biomes.empty();
		if(m_context->debug) for(const std::string& error : rules.errors) m_context->debug->LOG_ERROR("[Voxel] " + error);
		if(usable){
			std::unique_ptr<voxel::TerrainCache> cache;
			if(const std::filesystem::path root = CacheRoot(); !root.empty()){
				const std::string name = voxel::TerrainCache::KeyOf(all, rules.terrain.seed, BuildStamp());
				voxel::TerrainCache::Prune(root, name);
				cache = std::make_unique<voxel::TerrainCache>(root / name);
			}
			world->streamer = std::make_unique<voxel::Streamer>(std::move(rules), 0, std::move(cache));
			world->renderer = std::make_unique<VoxelRenderer>(m_context, world->streamer->GetWorld().GetRules());
			world->loose = std::make_unique<VoxelBodies>(*world);
			world->plans = std::make_unique<VoxelPlans>(*world);
			world->streamer->SetCook([this](const std::vector<float>& vertices, const std::vector<std::uint32_t>& indices) -> std::shared_ptr<void> {
				PhysicSystem* physics = Physics();
				physx::PxTriangleMesh* mesh = physics ? physics->CookStaticMesh(vertices, indices) : nullptr;
				return mesh ? std::shared_ptr<void>(mesh, [](void* shape){ static_cast<physx::PxTriangleMesh*>(shape)->release(); }) : nullptr;
			});
		}
	}
	return world;
}

VoxelWorldInstance* VoxelSystem::Resolve(SceneContext* scene, Entity entity, const VoxelWorldComponent& settings){
	std::unique_ptr<VoxelWorldInstance>& world = m_worlds[settings.worldPath + "|" + std::to_string(settings.seed)];
	const bool made = !world;
	if(made) world = Make(settings);
	world->lastUsed = m_frame;
	if(!world->streamer) return nullptr;
	if(world->edits != settings.edits) LoadEdits(*world, settings.edits);
	if(made && !m_playing) if(const auto before = m_before.find(settings.worldPath + "|" + std::to_string(settings.seed)); before != m_before.end()){      // 遊んでいる間に別の世界を開いていた
		SetChanges(*world, before->second);
		world->savedRevision = ~std::uint64_t{0};
		m_before.erase(before);
	}
	world->scene = scene;
	world->entity = entity;
	if(const TransformComponent* transform = scene->component->GetComponent<TransformComponent>(entity)){
		const int x = static_cast<int>(std::lround(transform->position.x / voxel::kChunk)) * voxel::kChunk, y = static_cast<int>(std::lround(transform->position.y)),
			z = static_cast<int>(std::lround(transform->position.z / voxel::kChunk)) * voxel::kChunk;
		if(x != world->originX || y != world->originY || z != world->originZ){
			ReleaseBodies(*world);
			world->originX = x;
			world->originY = y;
			world->originZ = z;
			world->renderer->OriginChanged();
		}
	}
	return world.get();
}

std::vector<VoxelSystem::Visible> VoxelSystem::Prepare(const RenderPassContext& view, int viewId, std::uint64_t frame){
	m_frame = (std::max)(m_frame, frame);
	std::vector<Visible> visible;
	if(!m_context || !m_context->sceneManager) return visible;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
		if(!context || !context->component) continue;
		ComponentRegistry& components = *context->component;
		for(const Entity entity : components.FindEntitiesWithComponent<VoxelWorldComponent>()){
			const VoxelWorldComponent* settings = components.GetComponent<VoxelWorldComponent>(entity);
			if(!settings || !settings->enabled || components.HasComponent<DisabledComponent>(entity) || components.HasComponent<HiddenComponent>(entity)) continue;
			VoxelWorldInstance* world = Resolve(context, entity, *settings);
			if(!world || !world->renderer->EnsureResources()) continue;
			if(world->driftFrame != frame){
				// 風は向きも強さも変わるので、流れた距離を足していく。雲は、上空の風で少し速い。
				const float now = PostGraphRenderer::Instance().Time(), dt = std::clamp(now - world->driftTime, 0.0f, 0.1f), direction = settings->windDirection * 0.01745329f;
				world->driftFrame = frame;
				world->driftTime = now;
				VoxelWorldComponent* moving = components.GetComponent<VoxelWorldComponent>(entity);
				const float toward[2]{std::sin(direction), std::cos(direction)};
				for(int n = 0; n < 2; ++n){
					moving->drift[n] += toward[n] * settings->wind * 6.0f * dt;
					moving->cloudDrift[n] += toward[n] * (2.0f + settings->wind * 4.0f) * dt;
				}
			}
			const float scale = render::CurrentQuality().ambientOcclusion ? 1.0f : 0.7f;    // 低い画質では近くだけ
			voxel::StreamView stream;
			stream.x = static_cast<double>(view.CameraPosition.x) - world->originX;
			stream.y = static_cast<double>(view.CameraPosition.y) - world->originY;
			stream.z = static_cast<double>(view.CameraPosition.z) - world->originZ;
			stream.radius = std::clamp(static_cast<int>(std::ceil(settings->viewDistance * scale / voxel::kChunk)), 3, 40);
			stream.farDistance = std::clamp(settings->farDistance, 0.0f, 20000.0f);
			world->streamer->SetView(viewId, stream);
			world->views[viewId] = frame;
			for(auto it = world->views.begin(); it != world->views.end();){
				if(it->second + 240 >= frame){ ++it; continue; }
				world->streamer->RemoveView(it->first);
				it = world->views.erase(it);
			}
			// 遠くへ飛んだ直後も、何も無い絵を見せない。画面を写す少し前からは全部を、それまでは近くができる位だけを待つ。
			const std::uint64_t shot = project::LaunchOptions().captureFrame;
			const bool capture = shot > 0 && frame + 90 >= shot;
			const bool wait = capture || !world->renderer->HasColumn(voxel::FloorDiv(static_cast<int>(std::floor(stream.x)), voxel::kChunk),
				voxel::FloorDiv(static_cast<int>(std::floor(stream.z)), voxel::kChunk));
			if(wait) world->streamer->Wait(false, capture ? 0.0 : 1.0);
			world->loose->Present();
			world->renderer->Upload(*world->streamer, world->originX, world->originY, world->originZ, wait);
			if(viewId == 0) world->renderer->UpdateRain(*world->streamer, {view.CameraPosition.x, view.CameraPosition.y, view.CameraPosition.z, 0.0f});
			visible.push_back({world, settings, context->contextID});
		}
	}
	for(auto it = m_worlds.begin(); it != m_worlds.end();){
		if(it->second->lastUsed + 600 >= m_frame){ ++it; continue; }
		ReleaseBodies(*it->second);
		std::erase_if(m_visible, [&](const Visible& item){ return item.world == it->second.get(); });
		it = m_worlds.erase(it);
	}
	m_visible = visible;
	return visible;
}

void VoxelSystem::DrawShadow(const RenderPassContext& light, bool perspective, void* deviceContext){
	for(const Visible& item : m_visible) item.world->renderer->DrawShadow(static_cast<ID3D11DeviceContext*>(deviceContext), light, *item.settings, perspective);
}

// 地面に埋まって始まったキャラクターを、地表へ上げる。
void VoxelSystem::LiftCharacters(SceneContext* scene, VoxelWorldInstance& world) const {
	ComponentRegistry& components = *scene->component;
	const auto lift = [&](Entity entity, float half){
		TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
		if(!transform) return;
		const float ground = world.streamer->SurfaceHeight(static_cast<int>(std::floor(transform->position.x)) - world.originX,
			static_cast<int>(std::floor(transform->position.z)) - world.originZ) + static_cast<float>(world.originY);
		if(transform->position.y < ground + half) transform->position.y = ground + half + 0.05f;
	};
	for(const Entity entity : components.FindEntitiesWithComponent<CharacterControllerComponent>()){
		const CharacterControllerComponent* character = components.GetComponent<CharacterControllerComponent>(entity);
		if(character) lift(entity, character->settings.height * 0.5f - character->settings.center.y);
	}
	for(const Entity entity : components.FindEntitiesWithComponent<ColliderComponent>()){
		const ColliderComponent* collider = components.GetComponent<ColliderComponent>(entity);
		if(collider && collider->isDynamic && !collider->isKinematic) lift(entity, 1.0f);
	}
}

void VoxelSystem::ReleaseBodies(VoxelWorldInstance& world){
	PhysicSystem* physics = Physics();
	for(auto& [key, body] : world.bodies) if(physics && body) physics->RemoveStaticMesh(body);
	world.bodies.clear();
	if(world.loose) world.loose->Clear(physics);
	if(world.streamer) world.streamer->RequestBodies({});
}

// 掘ったり置いたりした所の周りで、液体を 0.2 秒に 1 段広げる。
void VoxelSystem::Spread(VoxelWorldInstance& world, float dt){
	for(const auto& at : world.streamer->TakeWritten()) world.flow.Wake(at);
	world.flowWait = (std::max)(world.flowWait - dt, 0.0f);
	if(world.flow.Empty() || world.flowWait > 0.0f) return;
	world.flowWait = voxel::Flow::kStep;
	voxel::Streamer& streamer = *world.streamer;
	world.flow.Step(streamer.GetWorld().GetRules(), [&](int x, int y, int z){ return streamer.GetCell(x, y, z); }, [&](int x, int y, int z, const voxel::Cell& cell){ return streamer.SetCell(x, y, z, cell); });
	streamer.TakeWritten();                                       // Step が自分で起こしている
	for(const voxel::Flow::Met& met : world.flow.TakeMet()) if(world.loose) world.loose->Met(met.at, met.before.block, met.after.block);
}

void VoxelSystem::UpdateCollision(float dt){
	PhysicSystem* physics = Physics();
	if(!m_playing || !physics || !physics->GetScene() || !m_context->sceneManager) return;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
		VoxelWorldInstance* world = Find(context);
		if(!world) continue;
		ComponentRegistry& components = *context->component;
		const VoxelWorldComponent* settings = components.GetComponent<VoxelWorldComponent>(world->entity);
		Spread(*world, dt);
		if(!settings || !settings->collision){ ReleaseBodies(*world); continue; }
		if(!world->lifted){
			LiftCharacters(context, *world);
			world->lifted = true;
		}
		// 足元 (3 m) は待ってでもそろえ、その先 (20 m) は先回りして作っておく。
		std::set<voxel::CubeKey> wanted, urgent;
		const auto around = [&](const Vector3& position, float reach, std::set<voxel::CubeKey>& into){
			const auto cell = [](float value, int origin){ return voxel::FloorDiv(static_cast<int>(std::floor(value)) - origin, voxel::kChunk); };
			const float tall = (std::min)(reach, 12.0f);
			for(int z = cell(position.z - reach, world->originZ); z <= cell(position.z + reach, world->originZ); ++z) for(int x = cell(position.x - reach, world->originX); x <= cell(position.x + reach, world->originX); ++x){
				for(int y = cell(position.y - tall, world->originY); y <= cell(position.y + tall, world->originY); ++y) into.insert({x, y, z});
			}
		};
		const auto mover = [&](Entity entity){
			const TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
			if(!transform || components.HasComponent<DisabledComponent>(entity)) return;
			around(transform->position, 20.0f, wanted);
			around(transform->position, 3.0f, urgent);
		};
		for(const Entity entity : components.FindEntitiesWithComponent<CharacterControllerComponent>()) mover(entity);
		for(const Entity entity : components.FindEntitiesWithComponent<ColliderComponent>()){
			const ColliderComponent* collider = components.GetComponent<ColliderComponent>(entity);
			if(collider && collider->isDynamic && !collider->isKinematic) mover(entity);
		}
		world->loose->Wanted(wanted);
		// 行き来で作り直さないように、少し離れるまでは残す。
		for(const auto& [key, body] : world->bodies){
			if(wanted.contains(key)) continue;
			bool close = false;
			for(int n = 0; n < 27 && !close; ++n) close = wanted.contains({key.x + n % 3 - 1, key.y + n / 3 % 3 - 1, key.z + n / 9 - 1});
			if(close) wanted.insert(key);
		}
		world->streamer->RequestBodies(wanted);
		if(std::any_of(urgent.begin(), urgent.end(), [&](const auto& key){ return !world->bodies.contains(key); })) world->streamer->Wait(true);
		const std::set<voxel::CubeKey> ready = world->streamer->BodiesReady();      // 取り出すより先に調べる
		for(const voxel::BodyResult& result : world->streamer->TakeBodies()){
			world->loose->GroundChanged(result.key);
			physx::PxRigidStatic*& body = world->bodies[result.key];
			if(body) physics->RemoveStaticMesh(body);
			body = nullptr;
			if(result.shape) body = physics->AddStaticMesh(static_cast<physx::PxTriangleMesh*>(result.shape.get()), Vector3(static_cast<float>(result.key.x * voxel::kChunk + world->originX),
				static_cast<float>(result.key.y * voxel::kChunk + world->originY), static_cast<float>(result.key.z * voxel::kChunk + world->originZ)), world->entity, context);
		}
		for(auto it = world->bodies.begin(); it != world->bodies.end();){
			if(wanted.contains(it->first)){ ++it; continue; }
			if(it->second) physics->RemoveStaticMesh(it->second);
			it = world->bodies.erase(it);
		}
		world->loose->Step(*physics, dt, ready);
	}
}
