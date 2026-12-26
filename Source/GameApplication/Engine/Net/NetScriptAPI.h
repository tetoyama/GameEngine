// =======================================================================
//
// NetScriptAPI.h
//
// Script DLL からマルチプレイを使う API Table ("engine.net")。Script からは下の NetAPI を使う:
//
//   #include "Net/NetScriptAPI.h"
//   const NetAPI net(GetModuleTable<ScriptNetAPI>(), ref);
//   net.Host("Alice");  /  net.Join("192.168.0.5", "Bob");      // 部屋を開く / 入る
//   if(!net.IsMine()) return;                                   // 自分が動かす物だけ動かす
//   net.Send("hit", "3", NetTo::Host);                          // 知らせを送る
//   while(const auto m = net.Receive("hit", m_cursor)) ...      // 受け取る (m_cursor は Script が持つ uint64_t)
//   net.SetValue("score", "12");  net.Value("score");           // 全員が読める値 (決めるのは Host)
//
// 部屋に入っていない時は自分が Host と同じ扱いになり、同じ Script が 1 人でも動く。
// main thread から呼ぶ (OnStart / OnUpdate / OnFixedUpdate)。
// 拡張は末尾への追加だけ。追加したら kTableVersion を上げる。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Backends/myVector3.h"
#include "Scene/Entity/Entity.h"
#include "Scene/Reference/EntityRef.h"
#include "Scene/scene.h"

enum class NetState : uint32_t { Offline, Joining, Client, Host };

struct ScriptNetPeer { uint32_t id = 0; const char* name = ""; float ping = 0.0f, loss = 0.0f; };
struct ScriptNetRoom { const char* address = ""; const char* name = ""; int32_t players = 0, maxPlayers = 0; uint8_t locked = 0; };
struct ScriptNetMessage { uint64_t sequence = 0; uint32_t from = 0; const char* data = ""; size_t size = 0; };

struct ScriptNetAPI {
	uint32_t structSize;
	uint8_t (*host)(SceneContext* scene, const char* name, const char* room, const char* password, uint32_t maxPlayers);
	uint8_t (*join)(SceneContext* scene, const char* address, const char* name, const char* password);
	void (*leave)(SceneContext* scene);
	uint32_t (*state)(uint32_t* self, const char** problem);
	uint8_t (*peer)(uint32_t index, ScriptNetPeer* out);
	void (*kick)(uint32_t peer, const char* reason);
	void (*search)(uint8_t on);
	uint8_t (*room)(uint32_t index, ScriptNetRoom* out);
	size_t (*address)(uint32_t index, char* buffer, size_t capacity);
	double (*time)();

	uint32_t (*owner)(SceneContext* scene, Entity entity);          // 実際の番号 (Host は 1)
	uint8_t (*setOwner)(SceneContext* scene, Entity entity, uint32_t peer);
	uint32_t (*idOf)(SceneContext* scene, Entity entity);
	uint8_t (*entityOf)(SceneContext* scene, uint32_t id, Entity* out);
	uint32_t (*spawn)(SceneContext* scene, const char* prefab, const Vector3* position, float yaw, uint32_t owner);
	uint8_t (*despawn)(SceneContext* scene, Entity entity);
	uint8_t (*player)(uint32_t peer, Entity* out);

	uint8_t (*send)(const char* name, const char* data, size_t size, uint32_t to, uint8_t reliable);
	uint8_t (*receive)(const char* name, uint64_t* cursor, ScriptNetMessage* out);
	uint8_t (*setValue)(const char* key, const char* data, size_t size);
	const char* (*value)(const char* key, size_t* size);

	static constexpr const char* kTableId = "engine.net";
	static constexpr uint32_t kTableVersion = 1;
	static const ScriptNetAPI* Table();   // Engine 側だけ
};

struct NetTo {
	static constexpr uint32_t All = 0;            // 自分も含む全員
	static constexpr uint32_t Host = 1;
};

class NetAPI {
public:
	NetAPI(const ScriptNetAPI* table, const EntityRef& self) : m(table), m_scene(self.GetScene()), m_self(self.GetEntityID()) {}
	explicit operator bool() const { return m != nullptr; }

	// ---- 部屋 ----
	bool Host(const std::string& name, const std::string& room = {}, const std::string& password = {}, uint32_t maxPlayers = 0) const {
		return m && m->host(m_scene, name.c_str(), room.c_str(), password.c_str(), maxPlayers);
	}
	// address: "192.168.0.5" か "example.com:27960"。入れたかどうかは、しばらく後の State と Problem で分かる。
	bool Join(const std::string& address, const std::string& name, const std::string& password = {}) const {
		return m && m->join(m_scene, address.c_str(), name.c_str(), password.c_str());
	}
	void Leave() const { if(m) m->leave(m_scene); }
	NetState State() const { return m ? static_cast<NetState>(m->state(nullptr, nullptr)) : NetState::Offline; }
	// 最後に入れなかった / 切れた理由。無ければ空。
	std::string Problem() const { const char* text = ""; if(m) m->state(nullptr, &text); return text; }
	uint32_t Self() const { uint32_t self = 1; if(m) m->state(&self, nullptr); return self; }
	bool IsHost() const { const NetState state = State(); return state == NetState::Host || state == NetState::Offline; }   // 1 人の時も true
	struct Peer { uint32_t id; std::string name; float ping, loss; };     // ping は秒
	std::vector<Peer> Peers() const {
		std::vector<Peer> out;
		ScriptNetPeer peer;
		for(uint32_t i = 0; m && m->peer(i, &peer); ++i) out.push_back({ peer.id, peer.name, peer.ping, peer.loss });
		return out;
	}
	void Kick(uint32_t peer, const std::string& reason) const { if(m) m->kick(peer, reason.c_str()); }
	// 同じ LAN の部屋。Search(true) の間、Rooms が増えていく。
	void Search(bool on) const { if(m) m->search(on ? 1 : 0); }
	struct Room { std::string address, name; int players, maxPlayers; bool locked; };
	std::vector<Room> Rooms() const {
		std::vector<Room> out;
		ScriptNetRoom room;
		for(uint32_t i = 0; m && m->room(i, &room); ++i) out.push_back({ room.address, room.name, room.players, room.maxPlayers, room.locked != 0 });
		return out;
	}
	// 相手に伝える、この PC の住所。
	std::vector<std::string> Addresses() const {
		std::vector<std::string> out;
		char text[64];
		for(uint32_t i = 0; m && m->address(i, text, sizeof(text)); ++i) out.push_back(text);
		return out;
	}
	double Time() const { return m ? m->time() : 0.0; }                  // 全員で共通の時計 (秒)

	// ---- Entity ----
	// NetworkComponent の無い Entity は、いつでも自分の物。
	uint32_t Owner(Entity entity) const { return m ? m->owner(m_scene, entity) : 1; }
	uint32_t Owner() const { return Owner(m_self); }
	bool IsMine(Entity entity) const { return !m || m->owner(m_scene, entity) == Self(); }
	bool IsMine() const { return IsMine(m_self); }
	bool SetOwner(Entity entity, uint32_t peer) const { return m && m->setOwner(m_scene, entity, peer); }      // Host だけ
	// その人の Player (NetworkRoomComponent が出した物)。まだ無ければ 0。
	Entity Player(uint32_t peer) const { Entity entity{}; if(m) m->player(peer, &entity); return entity; }
	// 通信で Entity を指す番号。0 = NetworkComponent が無い。
	uint32_t IdOf(Entity entity) const { return m ? m->idOf(m_scene, entity) : 0; }
	Entity EntityOf(uint32_t id) const { Entity entity{}; if(m) m->entityOf(m_scene, id, &entity); return entity; }
	// 全員の所に Prefab を出す (Host だけ)。根に NetworkComponent が要る。返す番号の Entity は次の Frame から使える。
	uint32_t Spawn(const std::string& prefab, const Vector3& position, float yaw = 0.0f, uint32_t owner = NetTo::Host) const {
		return m ? m->spawn(m_scene, prefab.c_str(), &position, yaw, owner) : 0;
	}
	bool Despawn(Entity entity) const { return m && m->despawn(m_scene, entity); }   // Host だけ

	// ---- 知らせと値 ----
	// to: NetTo::All / NetTo::Host / 人の番号。reliable = false は抜けてもよい物 (1000 バイトまで)。
	bool Send(const char* name, std::string_view data = {}, uint32_t to = NetTo::All, bool reliable = true) const {
		return m && m->send(name, data.data(), data.size(), to, reliable ? 1 : 0);
	}
	struct Message { uint32_t from; std::string data; };
	// cursor より後の知らせを 1 つ。2 秒より古い物は消える。
	// "#joined" / "#left" (data = 番号) と "#closed" (data = 理由) は Engine が出す。
	std::optional<Message> Receive(const char* name, uint64_t& cursor) const {
		ScriptNetMessage message;
		if(!m || !m->receive(name, &cursor, &message)) return std::nullopt;
		return Message{ message.from, std::string(message.data, message.size) };
	}
	bool SetValue(const char* key, std::string_view data) const { return m && m->setValue(key, data.data(), data.size()); }   // Host だけ
	std::string Value(const char* key, std::string_view fallback = {}) const {
		size_t size = 0;
		const char* data = m ? m->value(key, &size) : nullptr;
		return data ? std::string(data, size) : std::string(fallback);
	}

private:
	const ScriptNetAPI* m;
	SceneContext* m_scene;
	Entity m_self;
};
