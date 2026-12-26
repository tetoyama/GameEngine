// =======================================================================
//
// NetworkSystem.h
//
// マルチプレイ。部屋 (net::Session) を持ち、NetworkComponent の付いた Entity を全員の所で同じ姿にする。
//
//   ・Host が決める: どの Scene を遊ぶか、何を出し、何を消し、誰が何を動かすか。
//   ・動かす人が、動いている間だけ位置を送る。Host はそれを他の人へ回す。
//   ・Scene に最初から置いてある物は、どの人の所でも Entity の番号順に並べて同じ番号にする。
//     並びが違う (版が違う) 人は入れない。
//   ・後から出す物は Host が Prefab から出し、番号を付けて知らせる。途中から来た人にも、今の全部を送る。
//
// Scene の切り替えでも部屋は残る。再生を止めると抜ける。main thread だけで動く。
// Script からの入口は Net/NetScriptAPI.h。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Interface/ISystem.h"
#include "Net/NetPose.h"
#include "Net/NetSession.h"
#include "Scene/Entity/Entity.h"
#include "Scene/Reference/EntityRef.h"

struct SceneContext;
struct SceneManagerContext;
struct NetworkComponent;
struct NetworkRoomComponent;
class AnimatorComponent;
struct ScriptNetAPI;

class NetworkSystem : public ISystem {
public:
	explicit NetworkSystem(SceneManagerContext* context);
	~NetworkSystem() override;
	const char* GetSystemName() const override { return "NetworkSystem"; }
	void RegisterTasks(SystemScheduleBuilder& builder) override;
	void Start() override;
	void Stop() override;
	void Finalize() override;

	static const ScriptNetAPI* ScriptTable();

private:
	friend struct NetScriptTable;
	enum class Message : uint8_t { Scene = 1, Ready, Spawn, Despawn, Owner, State, Trigger, User, Value };
	struct Spawned { std::string prefab; uint32_t owner = 0; net::Pose pose; };
	struct Mail { uint64_t sequence; uint32_t from; std::string name, data; double time; };

	bool Host(const std::string& name, const std::string& room, const std::string& password, uint32_t maxPlayers);
	bool Join(const std::string& address, const std::string& name, const std::string& password);
	void Leave();
	void Search(bool on);
	uint32_t Spawn(const std::string& prefab, const net::Pose& pose, uint32_t owner);
	bool Despawn(uint32_t id);
	bool SetOwner(uint32_t id, uint32_t peer);
	bool SendUser(const std::string& name, std::string_view data, uint32_t to, bool reliable);
	bool SetValue(const std::string& key, std::string_view data);

	void Receive(float dt);
	void Send();
	void StopWatch();                     // 再生が止まったら部屋を抜ける
	void Begin();
	void NumberSceneEntities();
	void SpawnPlayer(uint32_t peer);
	void OnEvent(const net::Event& event);
	void OnMessage(uint32_t from, net::Channel channel, const net::Bytes& data);
	void OnScene(net::Reader& in);
	void OnReady(uint32_t peer, net::Reader& in);
	void OnState(uint32_t from, net::Channel channel, net::Reader& in);
	void OnTrigger(uint32_t from, net::Reader& in);
	void OnUser(uint32_t from, net::Channel channel, net::Reader& in);
	void ClientReady();
	void BackToAlone();
	void Create(uint32_t id, const Spawned& spawned);
	void Remove(uint32_t id);
	void FindRemoved();
	void ApplyOwner(uint32_t id, uint32_t owner);
	void Setup(NetworkComponent& component, Entity entity, SceneContext* scene);
	void ShowRemote();
	void Tell(net::Channel channel, const net::Writer& message, uint32_t except = 0);   // 今の Scene を遊んでいる全員へ
	void Post(uint32_t from, std::string name, std::string data);

	bool Hosting() const { return !m_session || m_session->Role() == net::Role::Host; }   // 1 人の時も
	uint32_t Self() const { return m_session && m_session->Self() ? m_session->Self() : net::kHostPeer; }
	bool Mine(const NetworkComponent& component) const;
	NetworkComponent* Find(uint32_t id, SceneContext** scene = nullptr, Entity* entity = nullptr) const;
	NetworkRoomComponent* RoomSettings(SceneContext** scene = nullptr) const;
	SceneContext* MainScene() const;
	std::string ScenePath() const;
	double Now() const;
	double Clock() const;
	void Log(const std::string& text) const;
	void Problem(const std::string& text);

	SceneManagerContext* m_context;
	std::unique_ptr<net::Session> m_session;
	std::unique_ptr<net::RoomFinder> m_finder;
	std::vector<std::string> m_roomAddresses;
	std::vector<net::Address> m_localAddresses;
	std::string m_problem;
	std::future<std::optional<net::Address>> m_resolving;
	net::Settings m_joinSettings;
	std::vector<std::future<std::optional<net::Address>>> m_abandoned;      // 住所を調べている途中でやめた物

	bool m_running = false, m_begin = false, m_launched = false;
	uint32_t m_epoch = 0;                 // Host: Scene を始めるたびに増える。Client: 今付いて行っている番号
	std::string m_hostScene;
	bool m_followed = false;              // Client: 一度でも Host の Scene に入った
	bool m_ready = false;                 // Client: Host へ準備ができたと伝えた
	uint64_t m_sceneHash = 0;
	std::unordered_set<uint32_t> m_readyPeers;                              // Host
	std::unordered_map<uint32_t, uint32_t> m_players;                       // Host: 人 → Player の番号
	std::map<uint32_t, EntityRef> m_entities;
	std::map<uint32_t, Spawned> m_spawned;
	std::unordered_set<uint32_t> m_gone;                                    // 消えた物 (Scene に置いてあった物と、出す途中の物)
	uint32_t m_nextSpawn = 0, m_spawnTurn = 0;
	std::map<std::string, std::string> m_values;
	std::deque<Mail> m_mail;
	uint64_t m_mailSequence = 0;
	double m_mailTime = 0.0;
};
