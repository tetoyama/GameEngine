#include "NetworkSystem.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

#include "DebugTools/debugSystem.h"
#include "Net/NetScriptAPI.h"
#include "Project/ProjectAssetPaths.h"
#include "Project/ProjectPaths.h"
#include "Scene/Command/EntityCommandBuffer.h"
#include "Scene/Component/AnimatorComponent.h"
#include "Scene/Component/ColliderComponent.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/networkComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"

using net::Channel;

namespace {

constexpr uint32_t kFirstSpawn = 0x10000;      // これより小さい番号は、Scene に置いてある物
constexpr size_t kPacket = 1000;               // 抜けてもよい知らせの大きさ
constexpr size_t kMaxMail = 4096, kMaxName = 64, kMaxValue = 64 * 1024, kMaxPath = 260;
constexpr double kMailLife = 2.0;
constexpr uint8_t kHasPose = 1, kHasAnimator = 2, kRest = 4;

NetworkSystem* g_network = nullptr;

// 相手から来た Path は、この Project の Asset の下だけを開く。
bool SafeAsset(const std::string& path, std::string_view extension){
	if(path.rfind("Asset/", 0) != 0 || path.size() > kMaxPath || path.find("..") != std::string::npos || path.find_first_of(":\\") != std::string::npos) return false;
	if(path.size() < extension.size() || path.compare(path.size() - extension.size(), extension.size(), extension) != 0) return false;
	std::error_code error;
	return std::filesystem::is_regular_file(project::PathFromEngineString(path), error);
}
net::Pose PoseOf(const TransformComponent& transform){
	const auto& q = transform.GetRotation();
	return { { transform.position.x, transform.position.y, transform.position.z }, { q.x, q.y, q.z, q.w } };
}
void Place(TransformComponent& transform, const net::Pose& pose){
	transform.position = Vector3(pose.position[0], pose.position[1], pose.position[2]);
	transform.SetRotation({ pose.rotation[0], pose.rotation[1], pose.rotation[2], pose.rotation[3] });
}
AnimatorComponent* AnimatorOf(SceneContext* scene, Entity entity){
	AnimatorComponent* animator = scene->component->GetComponent<AnimatorComponent>(entity);
	return animator && animator->IsReady() ? animator : nullptr;
}
// Trigger は知らせで送るので、値には入れない。
bool IsValue(const AnimatorComponent& animator, size_t index){
	const auto& parameters = animator.GetRuntime().Asset().parameters;
	return index < parameters.size() && parameters[index].type != animator::ParameterType::Trigger;
}
net::Writer Begin(uint8_t message){ net::Writer out; out.U8(message); return out; }

} // namespace

NetworkSystem::NetworkSystem(SceneManagerContext* context) : m_context(context), m_nextSpawn(kFirstSpawn) { g_network = this; }
NetworkSystem::~NetworkSystem(){ if(g_network == this) g_network = nullptr; }

void NetworkSystem::RegisterTasks(SystemScheduleBuilder& builder){
	// 物を出したり動かしたりするので、他の System と並べて動かさない。
	builder.AddTask("NetworkSystem.Frame.Receive", SystemTaskDomain::Frame, SystemPhase::Early, 0, SystemAccess::LegacyExclusive(), ThreadAffinity::MainThread,
		[this](const SystemTaskContext& context){ Receive(context.deltaTime); });
	builder.AddTask("NetworkSystem.Frame.Send", SystemTaskDomain::Frame, SystemPhase::Late, 0, SystemAccess::LegacyExclusive(), ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){ Send(); });
	builder.AddTask("NetworkSystem.Editor.Watch", SystemTaskDomain::Editor, SystemPhase::Early, 0, SystemAccess::LegacyExclusive(), ThreadAffinity::MainThread,
		[this](const SystemTaskContext&){ StopWatch(); });
}

double NetworkSystem::Now() const { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
double NetworkSystem::Clock() const { return m_session ? m_session->HostTime(Now()) : Now(); }
void NetworkSystem::Log(const std::string& text) const { if(m_context->debug) m_context->debug->LOG_INFO("[net] " + text); }
void NetworkSystem::Problem(const std::string& text){
	m_problem = text;
	if(m_context->debug) m_context->debug->LOG_WARNING("[net] " + text);
}

SceneContext* NetworkSystem::MainScene() const {
	Scene* found = nullptr;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) if(scene && !scene->isDestroy && (!found || scene->SceneName < found->SceneName)) found = scene.get();
	return found ? found->GetSceneContext() : nullptr;
}
std::string NetworkSystem::ScenePath() const {
	const Scene* found = nullptr;
	for(const auto& [name, scene] : m_context->sceneManager->GetActiveScenes()) if(scene && !scene->isDestroy && (!found || scene->SceneName < found->SceneName)) found = scene.get();
	if(!found) return {};
	// Editor では絶対パスのことがある。どの PC でも同じ "Asset/..." にする。
	std::error_code error;
	const std::filesystem::path relative = std::filesystem::relative(project::PathFromEngineString(found->ScenePath), project::ProjectRoot(), error);
	std::string path = error || relative.empty() ? found->ScenePath : project::PathToUtf8(relative);
	std::replace(path.begin(), path.end(), '\\', '/');
	return path;
}

NetworkComponent* NetworkSystem::Find(uint32_t id, SceneContext** scene, Entity* entity) const {
	const auto found = m_entities.find(id);
	if(found == m_entities.end() || !found->second.IsValid()) return nullptr;
	SceneContext* context = found->second.GetScene();
	if(scene) *scene = context;
	if(entity) *entity = found->second.GetEntityID();
	return context->component->GetComponent<NetworkComponent>(found->second.GetEntityID());
}
NetworkRoomComponent* NetworkSystem::RoomSettings(SceneContext** scene) const {
	SceneContext* context = MainScene();
	if(scene) *scene = context;
	if(!context) return nullptr;
	for(const Entity entity : context->component->FindEntitiesWithComponent<NetworkRoomComponent>()) return context->component->GetComponent<NetworkRoomComponent>(entity);
	return nullptr;
}
bool NetworkSystem::Mine(const NetworkComponent& component) const { return (component.owner ? component.owner : net::kHostPeer) == Self(); }

// ---- 始まりと終わり ----

void NetworkSystem::Start(){
	m_running = m_begin = true;
	m_ready = false;
	m_readyPeers.clear();
	m_players.clear();
	m_entities.clear();
	m_spawned.clear();
	m_gone.clear();
	m_nextSpawn = kFirstSpawn;
	m_spawnTurn = 0;
	NumberSceneEntities();
	if(Hosting()) ++m_epoch;
}
void NetworkSystem::Stop(){
	m_running = m_ready = false;
	m_readyPeers.clear();
	m_entities.clear();
	m_spawned.clear();
}
void NetworkSystem::Finalize(){ Leave(); m_finder.reset(); }
void NetworkSystem::StopWatch(){
	if(m_context->sceneManager->State != SceneManagerState::Stopped) return;
	if(m_session || m_resolving.valid()) Leave();
	m_finder.reset();
	m_values.clear();
	m_mail.clear();
	m_problem.clear();
}

void NetworkSystem::NumberSceneEntities(){
	SceneContext* scene = MainScene();
	net::Writer names;
	names.Text(ScenePath());
	if(scene){
		std::vector<Entity> entities;
		for(const Entity entity : scene->component->FindEntitiesWithComponent<NetworkComponent>()) entities.push_back(entity);
		std::sort(entities.begin(), entities.end(), [](Entity a, Entity b){ return a.GetIndex() < b.GetIndex(); });
		uint32_t id = 0;
		for(const Entity entity : entities){
			NetworkComponent* component = scene->component->GetComponent<NetworkComponent>(entity);
			component->id = ++id;
			component->owner = 0;
			m_entities[id] = EntityRef(entity, scene);
			Setup(*component, entity, scene);
			const NameComponent* name = scene->component->GetComponent<NameComponent>(entity);
			names.Text(name ? name->name : std::string());
		}
	}
	m_sceneHash = net::KeyedHash(1, 2, names.data);
}

// 自分が動かすか、届いた姿をなぞるかを切り替える。
void NetworkSystem::Setup(NetworkComponent& component, Entity entity, SceneContext* scene){
	const bool remote = !Mine(component);
	if(ColliderComponent* collider = scene->component->GetComponent<ColliderComponent>(entity); collider && collider->isDynamic && component.syncTransform){
		if(remote && !collider->isKinematic) collider->isKinematic = component.madeKinematic = collider->needsUpdate = true;
		else if(!remote && component.madeKinematic){
			collider->isKinematic = component.madeKinematic = false;
			collider->needsUpdate = true;
		}
	}
	TransformComponent* transform = scene->component->GetComponent<TransformComponent>(entity);
	if(!remote && component.remote && transform && !component.poses.Empty() && component.syncTransform) Place(*transform, component.poses.Newest());
	component.remote = remote;
	component.poses.Clear();
	component.cues.clear();
	if(transform) component.sent = PoseOf(*transform);
	component.resting = true;
	if(AnimatorComponent* animator = scene->component->GetComponent<AnimatorComponent>(entity)){
		animator->recordTriggers = !remote && component.syncAnimator && m_session != nullptr;
		animator->recordedTriggers.clear();
	}
}

void NetworkSystem::Begin(){
	m_begin = false;
	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	if(!m_launched && (launch.netHost || !launch.netJoin.empty())){
		m_launched = true;
		const std::string name = launch.netName.empty() ? "Player" : launch.netName;
		if(launch.netHost) Host(name, {}, {}, 0);
		else Join(launch.netJoin, name, {});
	}
	if(m_session && m_session->Role() == net::Role::Client){
		if(ScenePath() == m_hostScene) ClientReady();
		return;
	}
	if(m_session && m_session->Role() == net::Role::Host){
		net::Writer out = ::Begin(static_cast<uint8_t>(Message::Scene));
		out.U32(m_epoch);
		out.Text(ScenePath());
		m_session->SendAll(Channel::Reliable, out.data);
	}
	const NetworkRoomComponent* room = RoomSettings();
	const bool joining = m_resolving.valid() || (m_session && m_session->Role() == net::Role::Joining);
	if(room && !joining && (room->playAlone || m_session)) SpawnPlayer(net::kHostPeer);
}

// ---- 部屋 ----

bool NetworkSystem::Host(const std::string& name, const std::string& room, const std::string& password, uint32_t maxPlayers){
	Leave();
	m_problem.clear();
	const NetworkRoomComponent* settings = RoomSettings();
	const project::ProjectLaunchOptions& launch = project::LaunchOptions();
	std::string error;
	auto transport = net::OpenUdp(static_cast<uint16_t>(settings ? settings->port : net::kDefaultPort), { .localOnly = launch.netLocal, .lag = launch.netLag }, &error);
	if(!transport){ Problem("Could not open the room: " + error); return false; }
	auto session = std::make_unique<net::Session>();
	net::Settings options{ .gameId = project::ActiveManifest().name, .name = name.substr(0, kMaxName), .password = password, .room = room.substr(0, kMaxName) };
	options.maxPlayers = std::clamp(maxPlayers ? static_cast<int>(maxPlayers) : settings ? settings->maxPlayers : 8, 2, net::kMaxPlayers);
	if(!session->Host(std::move(transport), options, Now())){ Problem("Could not open the room."); return false; }
	m_session = std::move(session);
	m_values.clear();
	m_localAddresses.clear();
	for(const auto& [id, reference] : m_entities){
		SceneContext* scene = nullptr;
		Entity entity;
		if(NetworkComponent* component = Find(id, &scene, &entity)) Setup(*component, entity, scene);
	}
	if(!m_begin && m_running && !m_players.contains(net::kHostPeer)) SpawnPlayer(net::kHostPeer);
	Log("hosting on port " + std::to_string(m_session->Port()));
	return true;
}

bool NetworkSystem::Join(const std::string& address, const std::string& name, const std::string& password){
	Leave();
	m_problem.clear();
	if(address.empty()){ Problem("Enter the address of the host."); return false; }
	m_joinSettings = { .gameId = project::ActiveManifest().name, .name = name.substr(0, kMaxName), .password = password };
	const NetworkRoomComponent* settings = RoomSettings();
	const uint16_t port = static_cast<uint16_t>(settings ? settings->port : net::kDefaultPort);
	// 名前から住所を引くと数秒待つことがあるので、裏で調べる。
	m_resolving = std::async(std::launch::async, [address, port]{ return net::ResolveAddress(address, port); });
	Log("joining " + address);
	return true;
}

void NetworkSystem::Leave(){
	if(m_resolving.valid()) m_abandoned.push_back(std::move(m_resolving));
	if(!m_session) return;
	const bool client = m_session->Role() != net::Role::Host;
	m_session->Leave();
	m_session.reset();
	Log("left the room");
	if(client) BackToAlone();
	else if(m_running){
		std::vector<uint32_t> others;
		for(const auto& [peer, id] : m_players) if(peer != net::kHostPeer) others.push_back(peer);
		for(const uint32_t peer : others){ Remove(m_players[peer]); m_players.erase(peer); }
		m_readyPeers.clear();
		// 1 人では遊ばない Scene なら、自分の Player も片付ける。
		const NetworkRoomComponent* room = RoomSettings();
		if(const auto own = m_players.find(net::kHostPeer); own != m_players.end() && room && !room->playAlone){ Remove(own->second); m_players.erase(own); }
		std::vector<uint32_t> ids;
		for(const auto& [id, reference] : m_entities) ids.push_back(id);
		for(const uint32_t id : ids) ApplyOwner(id, 0);
	}
}

// Host がいなくなった Client。借りていた物を片付けて、1 人の状態に戻す。
void NetworkSystem::BackToAlone(){
	m_ready = m_followed = false;
	m_hostScene.clear();
	m_values.clear();
	if(!m_running) return;
	std::vector<uint32_t> ids;
	for(const auto& [id, spawned] : m_spawned) ids.push_back(id);
	for(const uint32_t id : ids) Remove(id);
	ids.clear();
	for(const auto& [id, reference] : m_entities) ids.push_back(id);
	for(const uint32_t id : ids) ApplyOwner(id, 0);
	m_nextSpawn = (std::max)(m_nextSpawn, m_gone.empty() ? kFirstSpawn : *std::max_element(m_gone.begin(), m_gone.end()) + 1);
	m_players.clear();
	const NetworkRoomComponent* room = RoomSettings();
	if(room && room->playAlone) SpawnPlayer(net::kHostPeer);
}

void NetworkSystem::Search(bool on){
	m_finder.reset();
	m_roomAddresses.clear();
	if(!on) return;
	const NetworkRoomComponent* settings = RoomSettings();
	const uint16_t port = static_cast<uint16_t>(settings ? settings->port : net::kDefaultPort);
	const bool local = project::LaunchOptions().netLocal;
	std::string error;
	auto transport = net::OpenUdp(0, { .localOnly = local, .broadcast = !local }, &error);
	if(!transport){ Problem("Could not search for rooms: " + error); return; }
	std::vector<net::Address> ask{ { 0x7F000001u, port } };
	if(!local) ask.push_back({ 0xFFFFFFFFu, port });
	m_finder = std::make_unique<net::RoomFinder>(std::move(transport), project::ActiveManifest().name, std::move(ask));
}

// ---- 毎 Frame ----

void NetworkSystem::Receive(float dt){
	if(!m_running) return;
	m_mailTime += (std::min)(static_cast<double>(dt), 0.1);
	while(!m_mail.empty() && (m_mail.size() > kMaxMail || m_mail.front().time < m_mailTime - kMailLife)) m_mail.pop_front();
	std::erase_if(m_abandoned, [](auto& task){ return task.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });

	if(m_begin) Begin();
	if(m_resolving.valid() && m_resolving.wait_for(std::chrono::seconds(0)) == std::future_status::ready){
		const std::optional<net::Address> address = m_resolving.get();
		std::string error;
		auto transport = address ? net::OpenUdp(0, { .localOnly = project::LaunchOptions().netLocal, .lag = project::LaunchOptions().netLag }, &error) : nullptr;
		auto session = std::make_unique<net::Session>();
		if(!address) Problem("The address was not found.");
		else if(!transport) Problem("Could not connect: " + error);
		else if(session->Join(std::move(transport), *address, m_joinSettings, Now())) m_session = std::move(session);
	}
	if(m_finder) m_finder->Update(Now());
	if(!m_session) return;
	m_session->Update(Now());
	while(m_session){
		const std::optional<net::Event> event = m_session->Poll();
		if(!event) break;
		OnEvent(*event);
	}
	if(m_session) ShowRemote();
}

void NetworkSystem::OnEvent(const net::Event& event){
	switch(event.kind){
	case net::Event::Kind::Connected:
		Log("joined as player " + std::to_string(m_session->Self()));
		m_values.clear();
		m_followed = m_ready = false;
		break;
	case net::Event::Kind::Closed: {
		const std::string reason = event.text;
		m_session.reset();
		BackToAlone();
		Problem(reason);
		Post(0, "#closed", reason);
		break;
	}
	case net::Event::Kind::Joined:
		Post(event.peer, "#joined", std::to_string(event.peer));
		if(m_session->Role() == net::Role::Host){
			Log(event.text + " joined as player " + std::to_string(event.peer));
			net::Writer out = ::Begin(static_cast<uint8_t>(Message::Scene));
			out.U32(m_epoch);
			out.Text(ScenePath());
			m_session->Send(event.peer, Channel::Reliable, out.data);
		}
		break;
	case net::Event::Kind::Left:
		Post(event.peer, "#left", std::to_string(event.peer));
		if(m_session->Role() == net::Role::Host){
			Log(event.text + " left");
			m_readyPeers.erase(event.peer);
			std::vector<uint32_t> ids;
			for(const auto& [id, reference] : m_entities) ids.push_back(id);
			const auto player = m_players.find(event.peer);
			if(player != m_players.end()){ Despawn(player->second); m_players.erase(event.peer); }
			for(const uint32_t id : ids) if(const NetworkComponent* component = Find(id); component && component->owner == event.peer) SetOwner(id, 0);
		}
		break;
	case net::Event::Kind::Message: OnMessage(event.peer, event.channel, event.data); break;
	}
}

void NetworkSystem::OnMessage(uint32_t from, Channel channel, const net::Bytes& data){
	net::Reader in(data);
	const Message kind = static_cast<Message>(in.U8());
	const bool host = m_session->Role() == net::Role::Host;
	if(kind == Message::User){ OnUser(from, channel, in); return; }
	if(kind == Message::State){ OnState(from, channel, in); return; }
	if(kind == Message::Trigger){ OnTrigger(from, in); return; }
	if(host){
		if(kind == Message::Ready) OnReady(from, in);
		return;
	}
	if(kind == Message::Scene){ OnScene(in); return; }
	if(kind == Message::Value){
		const std::string key = in.Text(kMaxName);
		const std::string value = in.Text(kMaxValue);
		if(in.Ok()) m_values[key] = value;
		return;
	}
	if(in.U32() != m_epoch || !m_ready) return;           // 前の Scene の知らせ
	const uint32_t id = in.Var();
	if(kind == Message::Spawn){
		Spawned spawned;
		spawned.owner = in.Var();
		spawned.prefab = in.Text(kMaxPath);
		spawned.pose = net::ReadPose(in);
		if(!in.Ok() || id < kFirstSpawn || m_spawned.contains(id)) return;
		if(!SafeAsset(spawned.prefab, ".prefab")){ Problem("The host uses a prefab that this game does not have: " + spawned.prefab); return; }
		Create(id, spawned);
	} else if(kind == Message::Despawn && in.Ok()) Remove(id);
	else if(kind == Message::Owner){
		const uint32_t owner = in.Var();
		if(in.Ok()) ApplyOwner(id, owner);
	}
}

// ---- Scene をそろえる ----

void NetworkSystem::OnScene(net::Reader& in){
	const uint32_t epoch = in.U32();
	const std::string path = in.Text(kMaxPath);
	if(!in.Ok()) return;
	const bool again = m_followed;
	m_epoch = epoch;
	m_hostScene = path;
	m_ready = false;
	m_followed = true;
	// 入ったばかりで、もう同じ Scene にいるなら、読み直さずにそのまま混ざる。
	if(!again && path == ScenePath()){
		std::vector<uint32_t> ids;
		for(const auto& [id, spawned] : m_spawned) ids.push_back(id);
		for(const uint32_t id : ids) Remove(id);
		m_players.clear();
		m_gone.clear();
		ClientReady();
		return;
	}
	if(!SafeAsset(path, ".scene")){
		Leave();
		Problem("The host plays a scene that this game does not have: " + path);
		Post(0, "#closed", m_problem);
		return;
	}
	Log("following the host to " + path);
	m_context->sceneManager->LoadSceneInBackground(path);
}

void NetworkSystem::ClientReady(){
	m_ready = true;
	for(const auto& [id, reference] : m_entities){
		SceneContext* scene = nullptr;
		Entity entity;
		if(NetworkComponent* component = Find(id, &scene, &entity)){ component->owner = 0; Setup(*component, entity, scene); }
	}
	net::Writer out = ::Begin(static_cast<uint8_t>(Message::Ready));
	out.U32(m_epoch);
	out.U64(m_sceneHash);
	m_session->Send(net::kHostPeer, Channel::Reliable, out.data);
}

void NetworkSystem::OnReady(uint32_t peer, net::Reader& in){
	const uint32_t epoch = in.U32();
	const uint64_t hash = in.U64();
	if(!in.Ok() || epoch != m_epoch || m_readyPeers.contains(peer)) return;
	if(hash != m_sceneHash){ m_session->Kick(peer, "The host has a different version of the game."); return; }

	// 今の全部を渡す。
	for(const auto& [key, value] : m_values){
		net::Writer out = ::Begin(static_cast<uint8_t>(Message::Value));
		out.Text(key);
		out.Text(value);
		m_session->Send(peer, Channel::Reliable, out.data);
	}
	const auto tell = [&](Message kind, uint32_t id, auto&& fill){
		net::Writer out = ::Begin(static_cast<uint8_t>(kind));
		out.U32(m_epoch);
		out.Var(id);
		fill(out);
		m_session->Send(peer, Channel::Reliable, out.data);
	};
	for(const uint32_t id : m_gone) if(id < kFirstSpawn) tell(Message::Despawn, id, [](net::Writer&){});
	for(const auto& [id, spawned] : m_spawned){
		net::Pose pose = spawned.pose;
		SceneContext* scene = nullptr;
		Entity entity;
		if(Find(id, &scene, &entity)) if(const auto* transform = scene->component->GetComponent<TransformComponent>(entity)) pose = PoseOf(*transform);
		tell(Message::Spawn, id, [&](net::Writer& out){ out.Var(spawned.owner); out.Text(spawned.prefab); net::Write(out, pose); });
	}
	// 位置は、この後に届く本物より必ず古い時刻で送る。
	net::Writer state;
	const auto begin = [&]{ state = ::Begin(static_cast<uint8_t>(Message::State)); state.U32(m_epoch); state.F64(Clock() - 1.0); };
	begin();
	const size_t empty = state.data.size();
	for(const auto& [id, reference] : m_entities){
		SceneContext* scene = nullptr;
		Entity entity;
		const NetworkComponent* component = Find(id, &scene, &entity);
		if(!component) continue;
		if(id < kFirstSpawn && component->owner) tell(Message::Owner, id, [&](net::Writer& out){ out.Var(component->owner); });
		const auto* transform = scene->component->GetComponent<TransformComponent>(entity);
		const AnimatorComponent* animator = component->syncAnimator ? AnimatorOf(scene, entity) : nullptr;
		state.Var(id);
		state.U8(static_cast<uint8_t>((component->syncTransform && transform ? kHasPose : 0) | (animator ? kHasAnimator : 0)));
		if(component->syncTransform && transform) net::Write(state, PoseOf(*transform));
		if(animator){
			const std::vector<float>& values = animator->GetRuntime().ParameterValues();
			const size_t count = (std::min)(values.size(), size_t(255));
			state.U8(static_cast<uint8_t>(count));
			for(size_t i = 0; i < count; ++i) state.F32(IsValue(*animator, i) ? values[i] : 0.0f);
		}
		if(state.data.size() > 16000){ m_session->Send(peer, Channel::Reliable, state.data); begin(); }
	}
	if(state.data.size() > empty) m_session->Send(peer, Channel::Reliable, state.data);
	m_readyPeers.insert(peer);
	Log("player " + std::to_string(peer) + " is ready (" + std::to_string(m_entities.size()) + " entities)");
	SpawnPlayer(peer);
}

// ---- 出す、消す、渡す ----

void NetworkSystem::SpawnPlayer(uint32_t peer){
	SceneContext* scene = nullptr;
	const NetworkRoomComponent* room = RoomSettings(&scene);
	if(!room || room->playerPrefab.empty() || m_players.contains(peer)) return;
	std::vector<Entity> places;
	if(!room->spawnPoint.empty()) for(const Entity entity : scene->component->FindEntitiesWithComponent<NameComponent>()){
		if(scene->component->GetComponent<NameComponent>(entity)->name.rfind(room->spawnPoint, 0) == 0 && scene->component->GetComponent<TransformComponent>(entity)) places.push_back(entity);
	}
	std::sort(places.begin(), places.end(), [](Entity a, Entity b){ return a.GetIndex() < b.GetIndex(); });
	net::Pose pose;
	if(!places.empty()) pose = PoseOf(*scene->component->GetComponent<TransformComponent>(places[m_spawnTurn++ % places.size()]));
	if(const uint32_t id = Spawn(room->playerPrefab, pose, peer)) m_players[peer] = id;
}

uint32_t NetworkSystem::Spawn(const std::string& prefab, const net::Pose& pose, uint32_t owner){
	if(!Hosting() || !m_running) return 0;
	if(!SafeAsset(prefab, ".prefab")){ Problem("Spawn: the prefab does not exist: " + prefab); return 0; }
	const uint32_t id = m_nextSpawn++;
	const Spawned spawned{ prefab, owner == net::kHostPeer ? 0 : owner, pose };
	Create(id, spawned);
	net::Writer out = ::Begin(static_cast<uint8_t>(Message::Spawn));
	out.U32(m_epoch);
	out.Var(id);
	out.Var(spawned.owner);
	out.Text(prefab);
	net::Write(out, pose);
	Tell(Channel::Reliable, out);
	return id;
}

void NetworkSystem::Create(uint32_t id, const Spawned& spawned){
	SceneContext* context = MainScene();
	if(!context || !context->commands) return;
	m_spawned[id] = spawned;
	m_gone.erase(id);
	const uint32_t epoch = m_epoch;
	context->commands->InstantiatePrefab(spawned.prefab, [this, id, epoch](EntityRef root){
		SceneContext* scene = root.GetScene();
		const Entity entity = root.GetEntityID();
		const auto found = m_spawned.find(id);
		if(!m_running || epoch != m_epoch || found == m_spawned.end()){          // 出る前に消された
			scene->commands->DestroyEntity(entity);
			return;
		}
		if(!scene->component->GetComponent<NetworkComponent>(entity)) scene->component->AddComponent<NetworkComponent>(entity);
		NetworkComponent* component = scene->component->GetComponent<NetworkComponent>(entity);
		if(!component) return;
		if(auto* transform = scene->component->GetComponent<TransformComponent>(entity)) Place(*transform, found->second.pose);
		component->id = id;
		component->owner = found->second.owner;
		m_entities[id] = root;
		// ここで Script はまだ始まっていないので、OnStart から IsMine が使える。

		Setup(*component, entity, scene);
	});
}

void NetworkSystem::Remove(uint32_t id){
	const auto found = m_entities.find(id);
	if(found != m_entities.end()){
		if(found->second.IsValid()) found->second.GetScene()->commands->DestroyEntity(found->second.GetEntityID());
		m_entities.erase(found);
	}
	m_spawned.erase(id);
	m_gone.insert(id);
}

bool NetworkSystem::Despawn(uint32_t id){
	if(!Hosting() || (!m_entities.contains(id) && !m_spawned.contains(id))) return false;
	Remove(id);
	net::Writer out = ::Begin(static_cast<uint8_t>(Message::Despawn));
	out.U32(m_epoch);
	out.Var(id);
	Tell(Channel::Reliable, out);
	return true;
}

// Script が普通に Entity を消した時も、Host ならみんなの所から消す。
void NetworkSystem::FindRemoved(){
	std::vector<uint32_t> removed;
	for(const auto& [id, reference] : m_entities) if(!reference.IsValid()) removed.push_back(id);
	for(const uint32_t id : removed){
		if(Hosting()) Despawn(id);
		else m_entities.erase(id);
	}
}

void NetworkSystem::ApplyOwner(uint32_t id, uint32_t owner){
	if(const auto spawned = m_spawned.find(id); spawned != m_spawned.end()) spawned->second.owner = owner;
	SceneContext* scene = nullptr;
	Entity entity;
	NetworkComponent* component = Find(id, &scene, &entity);
	if(!component) return;
	component->owner = owner;
	Setup(*component, entity, scene);
}

bool NetworkSystem::SetOwner(uint32_t id, uint32_t peer){
	if(!Hosting() || !Find(id)) return false;
	if(peer == net::kHostPeer) peer = 0;
	if(peer && (!m_session || !m_session->Find(peer))) return false;
	ApplyOwner(id, peer);
	net::Writer out = ::Begin(static_cast<uint8_t>(Message::Owner));
	out.U32(m_epoch);
	out.Var(id);
	out.Var(peer);
	Tell(Channel::Reliable, out);
	return true;
}

// ---- 動きを送る ----

void NetworkSystem::Tell(Channel channel, const net::Writer& message, uint32_t except){
	if(!m_session) return;
	if(m_session->Role() == net::Role::Host){ for(const uint32_t peer : m_readyPeers) if(peer != except) m_session->Send(peer, channel, message.data); }
	else if(m_ready) m_session->Send(net::kHostPeer, channel, message.data);
}

void NetworkSystem::Send(){
	if(!m_running) return;
	FindRemoved();
	if(!m_session || !m_session->Connected()) return;
	const bool listeners = m_session->Role() == net::Role::Host ? !m_readyPeers.empty() : m_ready;
	const double now = Now(), clock = Clock();
	net::Writer moving, rest;
	const auto begin = [&](net::Writer& out){ out = ::Begin(static_cast<uint8_t>(Message::State)); out.U32(m_epoch); out.F64(clock); };
	begin(moving);
	begin(rest);
	const size_t empty = moving.data.size();
	for(const auto& [id, reference] : m_entities){
		SceneContext* scene = nullptr;
		Entity entity;
		NetworkComponent* component = Find(id, &scene, &entity);
		if(!component || component->remote) continue;
		AnimatorComponent* animator = component->syncAnimator ? AnimatorOf(scene, entity) : nullptr;
		if(animator){
			animator->recordTriggers = true;
			for(const std::string& trigger : animator->recordedTriggers){
				net::Writer out = ::Begin(static_cast<uint8_t>(Message::Trigger));
				out.U32(m_epoch);
				out.F64(clock);
				out.Var(id);
				out.Text(trigger);
				if(listeners) Tell(Channel::Reliable, out);
			}
			animator->recordedTriggers.clear();
		}
		if(!listeners || now - component->lastSend < 1.0 / std::clamp(component->rate, 1.0f, 60.0f)) continue;
		const auto* transform = component->syncTransform ? scene->component->GetComponent<TransformComponent>(entity) : nullptr;
		const net::Pose pose = transform ? PoseOf(*transform) : component->sent;
		std::vector<float> values;
		if(animator){
			values = animator->GetRuntime().ParameterValues();
			if(values.size() > 255) values.resize(255);
			for(size_t i = 0; i < values.size(); ++i) if(!IsValue(*animator, i)) values[i] = 0.0f;
		}
		const bool moved = net::Distance(pose, component->sent) > 0.002f || net::Turn(pose, component->sent) > 0.004f;
		bool changed = values.size() != component->sentAnimator.size();
		for(size_t i = 0; !changed && i < values.size(); ++i) changed = std::fabs(values[i] - component->sentAnimator[i]) > 0.002f;
		// 止まったら、最後の姿を 1 回だけ確実に届けて黙る。
		if(!moved && !changed && component->resting) continue;
		const bool resting = !moved && !changed;
		net::Writer& out = resting ? rest : moving;
		out.Var(id);
		out.U8(static_cast<uint8_t>((transform ? kHasPose : 0) | (values.empty() ? 0 : kHasAnimator) | (resting ? kRest : 0)));
		if(transform) net::Write(out, pose);
		if(!values.empty()){ out.U8(static_cast<uint8_t>(values.size())); for(const float value : values) out.F32(value); }
		component->sent = pose;
		component->sentAnimator = std::move(values);
		component->resting = resting;
		component->lastSend = now;
		if(moving.data.size() > kPacket - 200){ Tell(moving.data.size() > kPacket ? Channel::Reliable : Channel::Unreliable, moving); begin(moving); }
		if(rest.data.size() > 16000){ Tell(Channel::Reliable, rest); begin(rest); }
	}
	if(moving.data.size() > empty) Tell(moving.data.size() > kPacket ? Channel::Reliable : Channel::Unreliable, moving);
	if(rest.data.size() > empty) Tell(Channel::Reliable, rest);
}

void NetworkSystem::OnState(uint32_t from, Channel channel, net::Reader& in){
	const bool host = m_session->Role() == net::Role::Host;
	const uint32_t epoch = in.U32();
	const double time = in.F64();
	if(!in.Ok() || epoch != m_epoch || (host ? !m_readyPeers.contains(from) : !m_ready)) return;
	if(time > Clock() + 1.0) return;                     // 未来の時刻は信じない
	net::Writer relay = ::Begin(static_cast<uint8_t>(Message::State));
	relay.U32(epoch);
	relay.F64(time);
	const size_t empty = relay.data.size();
	while(in.Ok() && !in.Done()){
		const uint32_t id = in.Var();
		const uint8_t flags = in.U8();
		net::Pose pose;
		if(flags & kHasPose) pose = net::ReadPose(in);
		std::vector<float> values;
		if(flags & kHasAnimator){ values.resize(in.U8()); for(float& value : values) value = in.F32(); }
		if(!in.Ok()) break;
		NetworkComponent* component = Find(id);
		if(!component){
			// まだ出ていない物への最初の姿。出す場所を新しくしておく。
			if(const auto waiting = m_spawned.find(id); !host && waiting != m_spawned.end() && (flags & kHasPose)) waiting->second.pose = pose;
			continue;
		}
		if(host ? component->owner != from : !component->remote) continue;       // 自分の物でない物は動かせない
		if(host){
			relay.Var(id);
			relay.U8(flags);
			if(flags & kHasPose) net::Write(relay, pose);
			if(flags & kHasAnimator){ relay.U8(static_cast<uint8_t>(values.size())); for(const float value : values) relay.F32(value); }
		}
		if(flags & kHasPose){
			const bool jump = !component->poses.Empty() && net::Distance(component->poses.Newest(), pose) > component->snapDistance;
			component->poses.Add(time, pose, jump);
			component->poses.Settle((flags & kRest) != 0);
		}
		if((flags & kHasAnimator) && component->cues.size() < 256) component->cues.push_back({ time, std::move(values), {} });
	}
	if(host && relay.data.size() > empty) Tell(channel, relay, from);
}

void NetworkSystem::OnTrigger(uint32_t from, net::Reader& in){
	const bool host = m_session->Role() == net::Role::Host;
	const uint32_t epoch = in.U32();
	const double time = in.F64();
	const uint32_t id = in.Var();
	const std::string trigger = in.Text(kMaxName);
	NetworkComponent* component = in.Ok() && epoch == m_epoch ? Find(id) : nullptr;
	if(!component || time > Clock() + 1.0 || (host ? component->owner != from : !component->remote)) return;
	if(component->cues.size() < 256) component->cues.push_back({ time, {}, trigger });
	if(!host) return;
	net::Writer relay = ::Begin(static_cast<uint8_t>(Message::Trigger));
	relay.U32(epoch);
	relay.F64(time);
	relay.Var(id);
	relay.Text(trigger);
	Tell(Channel::Reliable, relay, from);
}

// 他の人の物を、少し前の時刻の姿で見せる。
void NetworkSystem::ShowRemote(){
	const double clock = Clock();
	for(const auto& [id, reference] : m_entities){
		SceneContext* scene = nullptr;
		Entity entity;
		NetworkComponent* component = Find(id, &scene, &entity);
		if(!component || !component->remote) continue;
		const double shown = clock - component->poses.Delay();
		net::Pose pose;
		if(component->syncTransform && component->poses.Sample(shown, pose)) if(auto* transform = scene->component->GetComponent<TransformComponent>(entity)) Place(*transform, pose);
		if(component->cues.empty()) continue;
		AnimatorComponent* animator = AnimatorOf(scene, entity);
		if(!animator) continue;
		std::erase_if(component->cues, [&](const NetworkComponent::Cue& cue){
			if(cue.time > shown) return false;
			if(!cue.trigger.empty()) animator->GetRuntime().SetTrigger(cue.trigger);
			for(size_t i = 0; i < cue.values.size(); ++i) if(IsValue(*animator, i)) animator->GetRuntime().SetParameterValue(i, cue.values[i]);
			return true;
		});
	}
}

// ---- 知らせと値 ----

void NetworkSystem::Post(uint32_t from, std::string name, std::string data){ m_mail.push_back({ ++m_mailSequence, from, std::move(name), std::move(data), m_mailTime }); }

bool NetworkSystem::SendUser(const std::string& name, std::string_view data, uint32_t to, bool reliable){
	if(name.empty() || name[0] == '#' || name.size() > kMaxName || data.size() > (reliable ? size_t(1) << 20 : size_t(1000))) return false;
	const bool alone = !m_session || !m_session->Connected();
	if(to == NetTo::All || to == Self()) Post(Self(), name, std::string(data));
	if(to == Self() && to != NetTo::All) return true;
	if(alone) return to == NetTo::All;
	net::Writer out = ::Begin(static_cast<uint8_t>(Message::User));
	out.Var(to);
	out.Var(Self());
	out.Text(name);
	out.Text(data);
	const Channel channel = reliable ? Channel::Reliable : Channel::Unreliable;
	if(m_session->Role() == net::Role::Client) return m_session->Send(net::kHostPeer, channel, out.data);
	if(to != NetTo::All) return m_session->Send(to, channel, out.data);
	m_session->SendAll(channel, out.data);
	return true;
}

void NetworkSystem::OnUser(uint32_t from, Channel channel, net::Reader& in){
	const uint32_t to = in.Var();
	uint32_t writer = in.Var();
	std::string name = in.Text(kMaxName);
	std::string data = in.Text(size_t(1) << 20);
	if(!in.Ok() || name.empty() || name[0] == '#') return;
	if(m_session->Role() == net::Role::Host){
		writer = from;                                   // 名乗りは信じない
		net::Writer out = ::Begin(static_cast<uint8_t>(Message::User));
		out.Var(to);
		out.Var(writer);
		out.Text(name);
		out.Text(data);
		if(to == NetTo::All) m_session->SendAll(channel, out.data, from);
		else if(to != net::kHostPeer){ m_session->Send(to, channel, out.data); return; }
	}
	Post(writer, std::move(name), std::move(data));
}

bool NetworkSystem::SetValue(const std::string& key, std::string_view data){
	if(!Hosting() || key.empty() || key.size() > kMaxName || data.size() > kMaxValue) return false;
	const auto found = m_values.find(key);
	if(found != m_values.end() && found->second == data) return true;
	m_values[key] = std::string(data);
	net::Writer out = ::Begin(static_cast<uint8_t>(Message::Value));
	out.Text(key);
	out.Text(data);
	Tell(Channel::Reliable, out);
	return true;
}

// ---- Script の入口 ----

struct NetScriptTable {
	static const char* Text(const char* text){ return text ? text : ""; }
	static uint8_t Host(SceneContext*, const char* name, const char* room, const char* password, uint32_t maxPlayers){ return g_network && g_network->Host(Text(name), Text(room), Text(password), maxPlayers); }
	static uint8_t Join(SceneContext*, const char* address, const char* name, const char* password){ return g_network && g_network->Join(Text(address), Text(name), Text(password)); }
	static void Leave(SceneContext*){ if(g_network) g_network->Leave(); }
	static uint32_t State(uint32_t* self, const char** problem){
		if(!g_network) return 0;
		if(self) *self = g_network->Self();
		if(problem) *problem = g_network->m_problem.c_str();
		if(g_network->m_resolving.valid()) return static_cast<uint32_t>(NetState::Joining);
		return g_network->m_session ? static_cast<uint32_t>(g_network->m_session->Role()) : 0;
	}
	static uint8_t Peer(uint32_t index, ScriptNetPeer* out){
		if(!g_network || !g_network->m_session || !out || index >= g_network->m_session->Peers().size()) return 0;
		const net::Peer& peer = g_network->m_session->Peers()[index];
		*out = { peer.id, peer.name.c_str(), peer.ping, peer.loss };
		return 1;
	}
	static void Kick(uint32_t peer, const char* reason){ if(g_network && g_network->m_session && g_network->m_session->Role() == net::Role::Host) g_network->m_session->Kick(peer, Text(reason)); }
	static void Search(uint8_t on){ if(g_network) g_network->Search(on != 0); }
	static uint8_t Room(uint32_t index, ScriptNetRoom* out){
		if(!g_network || !g_network->m_finder || !out || index >= g_network->m_finder->Rooms().size()) return 0;
		const net::Room& room = g_network->m_finder->Rooms()[index];
		auto& addresses = g_network->m_roomAddresses;
		if(addresses.size() < g_network->m_finder->Rooms().size()) addresses.resize(g_network->m_finder->Rooms().size());
		addresses[index] = net::ToText(room.address);
		*out = { addresses[index].c_str(), room.name.c_str(), room.players, room.maxPlayers, static_cast<uint8_t>(room.locked ? 1 : 0) };
		return 1;
	}
	static size_t Address(uint32_t index, char* buffer, size_t capacity){
		if(!g_network || !buffer || capacity == 0) return 0;
		auto& addresses = g_network->m_localAddresses;
		if(addresses.empty()) addresses = net::LocalAddresses();
		if(index >= addresses.size()) return 0;
		net::Address address = addresses[index];
		const uint16_t port = g_network->m_session ? g_network->m_session->Port() : net::kDefaultPort;
		address.port = port;
		std::string text = net::ToText(address);
		if(port == net::kDefaultPort) text.resize(text.find(':') == std::string::npos ? text.size() : text.find(':'));
		const size_t size = (std::min)(text.size(), capacity - 1);
		std::copy_n(text.data(), size, buffer);
		buffer[size] = '\0';
		return size;
	}
	static double Time(){ return g_network ? g_network->Clock() : 0.0; }

	static NetworkComponent* Component(SceneContext* scene, Entity entity){
		return scene && scene->entity && scene->component && scene->entity->IsAlive(entity) ? scene->component->GetComponent<NetworkComponent>(entity) : nullptr;
	}
	static uint32_t Owner(SceneContext* scene, Entity entity){
		if(!g_network) return net::kHostPeer;
		const NetworkComponent* component = Component(scene, entity);
		return !component || !component->id ? g_network->Self() : component->owner ? component->owner : net::kHostPeer;
	}
	static uint8_t SetOwner(SceneContext* scene, Entity entity, uint32_t peer){ return g_network && g_network->SetOwner(IdOf(scene, entity), peer); }
	static uint32_t IdOf(SceneContext* scene, Entity entity){ const NetworkComponent* component = Component(scene, entity); return component ? component->id : 0; }
	static uint8_t EntityOf(SceneContext*, uint32_t id, Entity* out){ return g_network && out && g_network->Find(id, nullptr, out) ? 1 : 0; }
	static uint32_t Spawn(SceneContext*, const char* prefab, const Vector3* position, float yaw, uint32_t owner){
		if(!g_network || !prefab || !position) return 0;
		return g_network->Spawn(prefab, { { position->x, position->y, position->z }, { 0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f) } }, owner);
	}
	static uint8_t Despawn(SceneContext* scene, Entity entity){ const uint32_t id = IdOf(scene, entity); return g_network && id && g_network->Despawn(id); }

	static uint8_t Player(uint32_t peer, Entity* out){
		if(!g_network || !out) return 0;
		const NetworkRoomComponent* room = g_network->RoomSettings();
		if(!room) return 0;
		for(const auto& [id, spawned] : g_network->m_spawned){
			if((spawned.owner ? spawned.owner : net::kHostPeer) == peer && spawned.prefab == room->playerPrefab && g_network->Find(id, nullptr, out)) return 1;
		}
		return 0;
	}

	static uint8_t Send(const char* name, const char* data, size_t size, uint32_t to, uint8_t reliable){ return g_network && name && g_network->SendUser(name, std::string_view(data ? data : "", data ? size : 0), to, reliable != 0); }
	static uint8_t Receive(const char* name, uint64_t* cursor, ScriptNetMessage* out){
		if(!g_network || !name || !cursor || !out) return 0;
		for(const auto& mail : g_network->m_mail){
			if(mail.sequence <= *cursor || mail.name != name) continue;
			*cursor = mail.sequence;
			*out = { mail.sequence, mail.from, mail.data.data(), mail.data.size() };
			return 1;
		}
		return 0;
	}
	static uint8_t SetValue(const char* key, const char* data, size_t size){ return g_network && key && g_network->SetValue(key, std::string_view(data ? data : "", data ? size : 0)); }
	static const char* Value(const char* key, size_t* size){
		if(!g_network || !key) return nullptr;
		const auto found = g_network->m_values.find(key);
		if(found == g_network->m_values.end()) return nullptr;
		if(size) *size = found->second.size();
		return found->second.c_str();
	}
};

const ScriptNetAPI* NetworkSystem::ScriptTable(){
	using T = NetScriptTable;
	static const ScriptNetAPI table{ sizeof(ScriptNetAPI), &T::Host, &T::Join, &T::Leave, &T::State, &T::Peer, &T::Kick, &T::Search, &T::Room, &T::Address, &T::Time,
		&T::Owner, &T::SetOwner, &T::IdOf, &T::EntityOf, &T::Spawn, &T::Despawn, &T::Player, &T::Send, &T::Receive, &T::SetValue, &T::Value };
	return &table;
}
const ScriptNetAPI* ScriptNetAPI::Table(){ return NetworkSystem::ScriptTable(); }
