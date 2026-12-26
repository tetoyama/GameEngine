// =======================================================================
//
// NetSession.h
//
// 部屋。1 人が開き (Host)、他の人が入る (Client)。Client どうしは直接話さず、Host を通す。
//
//   Session session;
//   session.Host(OpenUdp(kPort), { .gameId = "MyGame", .name = "Alice" });
//   session.Join(OpenUdp(0), address, { .gameId = "MyGame", .name = "Bob" });
//   毎 Frame: session.Update(now); while(auto event = session.Poll()) ...
//
// 入る手順: 参加の願い → 合図 (相手の住所が本物か確かめる) → 返事 → 番号を渡す。
// 合言葉はそのまま流さず、合図と混ぜた印だけを送る。中身の暗号化はしていない。
//
// 小包を運ぶ物は Transport で差し替えられる (UDP、試験用の偽の回線、将来の Steam や WebRTC)。
// Engine にも OS にも依存しない (Tests/NetSmokeTest.cpp)。UDP は NetUdp.cpp。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "NetConnection.h"

namespace net {

inline constexpr uint16_t kDefaultPort = 27960;
inline constexpr uint32_t kProtocol = 0x31454E47;             // "GNE1"。形を変えたら上げる
inline constexpr uint32_t kHostPeer = 1;                      // Host の番号。Client は 2 から
inline constexpr int kMaxPlayers = 64;

struct Address {
	uint32_t ip = 0;                                          // a.b.c.d の a が一番上
	uint16_t port = 0;
	bool operator==(const Address&) const = default;
	explicit operator bool() const { return ip != 0; }
};
std::string ToText(const Address& address);

class ITransport {
public:
	virtual ~ITransport() = default;
	virtual bool Send(const Address& to, std::span<const uint8_t> packet) = 0;
	// 届いている物を 1 つ取り出す。無ければ 0。
	virtual size_t Receive(Address& from, std::span<uint8_t> buffer) = 0;
	virtual uint16_t Port() const = 0;
};

enum class Role : uint8_t { Offline, Joining, Client, Host };

struct Settings {
	std::string gameId;                                       // 違うゲームや版の部屋には入れない
	std::string name = "Player";
	std::string password;
	std::string room;                                         // 部屋の名前 (Host)。空なら name
	int maxPlayers = 8;                                       // Host も数える
	bool visible = true;                                      // 同じ LAN から探せる (Host)
};
struct Peer {
	uint32_t id = 0;
	std::string name;
	float ping = 0.0f;                                        // 往復の時間 (秒)。自分は 0
	float loss = 0.0f;
};
struct Event {
	enum class Kind : uint8_t { Joined, Left, Connected, Closed, Message } kind = Kind::Message;
	uint32_t peer = 0;                                        // Joined / Left / Message: 誰か
	Channel channel = Channel::Reliable;
	Bytes data;                                               // Message
	std::string text;                                         // Joined / Left: 名前。Closed: 理由
};
struct Room {
	Address address;
	std::string name;
	int players = 0, maxPlayers = 0;
	bool locked = false;                                      // 合言葉が要る
};

class Session {
public:
	Session();
	~Session();

	bool Host(std::unique_ptr<ITransport> transport, Settings settings, double now);
	bool Join(std::unique_ptr<ITransport> transport, const Address& address, Settings settings, double now);
	void Leave();
	void Update(double now);
	std::optional<Event> Poll();

	net::Role Role() const { return m_role; }
	bool Connected() const { return m_role == net::Role::Host || m_role == net::Role::Client; }
	uint32_t Self() const { return m_self; }                  // 入る前は 0
	const std::vector<Peer>& Peers() const { return m_peers; }        // 自分も含む
	const Peer* Find(uint32_t id) const;
	uint16_t Port() const { return m_transport ? m_transport->Port() : 0; }
	double HostTime(double now) const { return now + m_clockOffset; } // 全員で共通の時計 (秒)

	// Client が送れる相手は Host だけ。
	bool Send(uint32_t peer, Channel channel, std::span<const uint8_t> message);
	void SendAll(Channel channel, std::span<const uint8_t> message, uint32_t except = 0);
	void Kick(uint32_t peer, const std::string& reason);

private:
	struct Remote {
		Address address;
		uint64_t salt = 0, token = 0;
		uint32_t peer = 0;
		std::string name;
		Connection connection;
	};
	void Close(const std::string& reason);
	void Drop(size_t index, const std::string& reason, bool tell);
	void SendRaw(const Address& to, const Writer& packet);
	void SendControl(Remote& remote, const Writer& message);
	void SendPeers();
	void HostPacket(double now, const Address& from, Reader& packet, uint8_t type);
	void ClientPacket(double now, const Address& from, Reader& packet, uint8_t type);
	bool Data(double now, Remote& remote, Reader& packet);
	void Control(double now, Remote& remote, Reader& message);
	uint64_t Cookie(const Address& from, uint64_t salt) const;
	uint64_t PasswordProof(uint64_t cookie) const;
	Remote* FindRemote(uint32_t peer);

	std::unique_ptr<ITransport> m_transport;
	Settings m_settings;
	net::Role m_role = net::Role::Offline;
	uint32_t m_self = 0, m_nextPeer = kHostPeer + 1;
	uint64_t m_secret[2]{};
	std::vector<std::unique_ptr<Remote>> m_remotes;           // Client では Host 1 人
	std::vector<Peer> m_peers;
	std::deque<Event> m_events;

	// Joining
	uint64_t m_cookie = 0;
	double m_started = 0.0, m_lastTry = 0.0;

	double m_clockOffset = 0.0, m_lastClock = -1.0e9, m_lastPeers = 0.0;
	bool m_clockKnown = false;
};

// 同じ LAN の部屋を探す。Update を続けて呼ぶと Rooms が増える。
class RoomFinder {
public:
	RoomFinder(std::unique_ptr<ITransport> transport, std::string gameId, std::vector<Address> ask);
	void Update(double now);
	const std::vector<Room>& Rooms() const { return m_rooms; }

private:
	std::unique_ptr<ITransport> m_transport;
	std::string m_gameId;
	std::vector<Address> m_ask;
	std::vector<Room> m_rooms;
	double m_lastAsk = -1.0e9;
};

// ---- UDP (NetUdp.cpp) ----

struct UdpOptions {
	bool localOnly = false;                                   // この PC の中だけ (試験用。ファイアウォールの確認も出ない)
	bool broadcast = false;                                   // LAN 全体への問い合わせを送れる
	int lag = 0;                                              // 試験用: 届いた物をこの半分 (ミリ秒) だけ遅らせ、揺らし、2 % を捨てる
};
std::unique_ptr<ITransport> OpenUdp(uint16_t port, const UdpOptions& options = {}, std::string* error = nullptr);
// 「192.168.0.5」「192.168.0.5:27960」「example.com:27960」。名前を引くと待つことがある。
std::optional<Address> ResolveAddress(const std::string& text, uint16_t defaultPort = kDefaultPort);
// この PC の LAN での住所 (相手に伝える用)。
std::vector<Address> LocalAddresses();

} // namespace net
