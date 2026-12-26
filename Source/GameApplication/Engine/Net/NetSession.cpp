// =======================================================================
//
// NetSession.cpp
//
// =======================================================================
#include "NetSession.h"

#include <random>

namespace net {
namespace {

enum class Packet : uint8_t { Hello = 1, Challenge, Answer, Accept, Reject, Data, Bye, Find, Found };
enum class ControlKind : uint8_t { Peers = 1, Clock, ClockReply };

constexpr double kTimeout = 10.0, kRetry = 0.25, kClockEvery = 1.0;
constexpr double kLost = 20.0;                                // 入った後。Scene の読み込みで黙る間は待つ
constexpr size_t kNameLimit = 64, kReasonLimit = 200, kGameIdLimit = 128;
// 願いを大きく、答えを小さくする。住所を偽って、他人へ大きな返事を送りつける道具にされないように。
constexpr size_t kHelloSize = 400;

uint64_t Random(){
	std::random_device source;      // MSVC では OS の暗号用の乱数
	return static_cast<uint64_t>(source()) << 32 | source();
}

Writer Begin(Packet type){
	Writer packet;
	packet.U32(kProtocol);
	packet.U8(static_cast<uint8_t>(type));
	return packet;
}

// 表示に使うので、制御文字は除く。
std::string Clean(std::string text, const char* fallback){
	std::erase_if(text, [](char c){ return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
	if(text.size() > kNameLimit){
		size_t end = kNameLimit;
		while(end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;      // UTF-8 の途中で切らない
		text.resize(end);
	}
	return text.empty() ? fallback : text;
}

} // namespace

std::string ToText(const Address& address){
	std::string text;
	for(int shift = 24; shift >= 0; shift -= 8) text += std::to_string(address.ip >> shift & 0xFF) + (shift ? "." : "");
	return text + ":" + std::to_string(address.port);
}

Session::Session() = default;
Session::~Session(){ Leave(); }

bool Session::Host(std::unique_ptr<ITransport> transport, Settings settings, double now){
	Leave();
	if(!transport) return false;
	m_events.clear();
	m_transport = std::move(transport);
	m_settings = std::move(settings);
	m_settings.name = Clean(m_settings.name, "Player");
	m_settings.room = Clean(m_settings.room, m_settings.name.c_str());
	m_settings.maxPlayers = std::clamp(m_settings.maxPlayers, 1, kMaxPlayers);
	m_secret[0] = Random();
	m_secret[1] = Random();
	m_role = net::Role::Host;
	m_self = kHostPeer;
	m_nextPeer = kHostPeer + 1;
	m_clockOffset = -now;
	m_lastPeers = now;
	m_peers = { { kHostPeer, m_settings.name } };
	m_events.push_back({ Event::Kind::Connected, kHostPeer });
	return true;
}

bool Session::Join(std::unique_ptr<ITransport> transport, const Address& address, Settings settings, double now){
	Leave();
	if(!transport || !address) return false;
	m_events.clear();
	m_transport = std::move(transport);
	m_settings = std::move(settings);
	m_settings.name = Clean(m_settings.name, "Player");
	m_role = net::Role::Joining;
	m_cookie = 0;
	m_started = now;
	m_lastTry = -1.0e9;
	m_clockKnown = false;
	m_lastClock = -1.0e9;
	auto host = std::make_unique<Remote>();
	host->address = address;
	host->salt = Random();
	host->peer = kHostPeer;
	m_remotes.push_back(std::move(host));
	return true;
}

void Session::Leave(){
	if(m_transport){
		for(const auto& remote : m_remotes){
			if(!remote->token) continue;
			Writer bye = Begin(Packet::Bye);
			bye.U64(remote->token);
			bye.Text(m_role == net::Role::Host ? "The host closed the room." : "");
			for(int i = 0; i < 3; ++i) SendRaw(remote->address, bye);      // 届いたか確かめられないので、多めに
		}
	}
	m_transport.reset();
	m_remotes.clear();
	m_peers.clear();
	m_role = net::Role::Offline;
	m_self = 0;
	m_clockOffset = 0.0;
}

// 相手や回線の都合で終わった。
void Session::Close(const std::string& reason){
	for(const auto& remote : m_remotes) remote->token = 0;      // 別れの挨拶は要らない
	Leave();
	m_events.push_back({ Event::Kind::Closed, 0, Channel::Reliable, {}, reason });
}

std::optional<Event> Session::Poll(){
	if(m_events.empty()) return std::nullopt;
	Event event = std::move(m_events.front());
	m_events.pop_front();
	return event;
}

const Peer* Session::Find(uint32_t id) const {
	for(const Peer& peer : m_peers) if(peer.id == id) return &peer;
	return nullptr;
}
Session::Remote* Session::FindRemote(uint32_t peer){
	for(const auto& remote : m_remotes) if(remote->peer == peer) return remote.get();
	return nullptr;
}

void Session::SendRaw(const Address& to, const Writer& packet){ m_transport->Send(to, packet.data); }

bool Session::Send(uint32_t peer, Channel channel, std::span<const uint8_t> message){
	if(!Connected()) return false;
	Remote* remote = FindRemote(peer);
	if(!remote) return false;
	Writer packet;
	packet.data.reserve(message.size() + 1);
	packet.U8(1);
	packet.Raw(message);
	return remote->connection.Send(channel, packet.data);
}
void Session::SendAll(Channel channel, std::span<const uint8_t> message, uint32_t except){
	for(const auto& remote : m_remotes) if(remote->peer != except) Send(remote->peer, channel, message);
}
void Session::SendControl(Remote& remote, const Writer& message){
	Writer packet;
	packet.U8(0);
	packet.Raw(message.data);
	remote.connection.Send(Channel::Reliable, packet.data);
}

void Session::Kick(uint32_t peer, const std::string& reason){
	if(m_role != net::Role::Host) return;
	for(size_t i = 0; i < m_remotes.size(); ++i) if(m_remotes[i]->peer == peer){ Drop(i, reason, true); return; }
}

void Session::Drop(size_t index, const std::string& reason, bool tell){
	const std::unique_ptr<Remote> remote = std::move(m_remotes[index]);
	m_remotes.erase(m_remotes.begin() + static_cast<std::ptrdiff_t>(index));
	if(tell){
		Writer bye = Begin(Packet::Bye);
		bye.U64(remote->token);
		bye.Text(std::string_view(reason).substr(0, kReasonLimit));
		for(int i = 0; i < 3; ++i) SendRaw(remote->address, bye);
	}
	std::erase_if(m_peers, [&](const Peer& peer){ return peer.id == remote->peer; });
	m_events.push_back({ Event::Kind::Left, remote->peer, Channel::Reliable, {}, remote->name });
	SendPeers();
}

void Session::SendPeers(){
	Writer message;
	message.U8(static_cast<uint8_t>(ControlKind::Peers));
	message.Var(static_cast<uint32_t>(m_peers.size()));
	for(const Peer& peer : m_peers){
		message.Var(peer.id);
		message.Text(peer.name);
		message.F32(peer.ping);
		message.F32(peer.loss);
	}
	for(const auto& remote : m_remotes) SendControl(*remote, message);
}

uint64_t Session::Cookie(const Address& from, uint64_t salt) const {
	Writer bytes;
	bytes.U32(from.ip);
	bytes.U16(from.port);
	bytes.U64(salt);
	return KeyedHash(m_secret[0], m_secret[1], bytes.data) | 1;
}
uint64_t Session::PasswordProof(uint64_t cookie) const {
	Writer bytes;
	bytes.Text(m_settings.password);
	return KeyedHash(cookie, ~cookie, bytes.data);
}

void Session::Update(double now){
	if(!m_transport) return;
	uint8_t buffer[2048];
	Address from;
	for(int i = 0; i < 4096 && m_transport; ++i){
		const size_t size = m_transport->Receive(from, buffer);
		if(size == 0) break;
		Reader packet({ buffer, size });
		if(packet.U32() != kProtocol) continue;
		const uint8_t type = packet.U8();
		if(!packet.Ok()) continue;
		if(m_role == net::Role::Host) HostPacket(now, from, packet, type);
		else ClientPacket(now, from, packet, type);
	}
	if(!m_transport) return;

	if(m_role == net::Role::Joining){
		if(now - m_started > kTimeout){ Close(m_cookie ? "The host stopped answering." : "No answer from the host."); return; }
		if(now - m_lastTry < kRetry) return;
		m_lastTry = now;
		Remote& host = *m_remotes.front();
		Writer packet = Begin(m_cookie ? Packet::Answer : Packet::Hello);
		packet.U64(host.salt);
		packet.Text(m_settings.gameId);
		if(m_cookie){
			packet.U64(m_cookie);
			packet.U64(PasswordProof(m_cookie));
			packet.Text(m_settings.name);
		} else if(packet.data.size() < kHelloSize) packet.data.resize(kHelloSize, 0);
		SendRaw(host.address, packet);
		return;
	}

	for(size_t i = 0; i < m_remotes.size();){
		Remote& remote = *m_remotes[i];
		if(now - remote.connection.LastReceive() > kLost){
			if(m_role == net::Role::Client){ Close("The connection was lost."); return; }
			Drop(i, "The connection was lost.", true);
			continue;
		}
		++i;
	}
	if(m_role == net::Role::Host && now - m_lastPeers > 2.0){
		m_lastPeers = now;
		for(Peer& peer : m_peers) if(const Remote* remote = FindRemote(peer.id)){
			peer.ping = static_cast<float>(remote->connection.Rtt());
			peer.loss = remote->connection.Loss();
		}
		if(!m_remotes.empty()) SendPeers();
	}
	if(m_role == net::Role::Client && now - m_lastClock > (m_clockKnown ? kClockEvery : 0.1)){
		m_lastClock = now;
		Writer packet;
		packet.U8(0);
		packet.U8(static_cast<uint8_t>(ControlKind::Clock));
		packet.F64(now);
		m_remotes.front()->connection.Send(Channel::Unreliable, packet.data);
	}
	for(const auto& remote : m_remotes){
		remote->connection.Flush(now, [&](std::span<const uint8_t> bytes){
			Writer packet = Begin(Packet::Data);
			packet.U64(remote->token);
			packet.Raw(bytes);
			SendRaw(remote->address, packet);
		});
	}
}

bool Session::Data(double now, Remote& remote, Reader& packet){
	return remote.connection.Receive(now, packet.Raw(packet.Left()), [&](Channel channel, std::span<const uint8_t> bytes){
		Reader message(bytes);
		const uint8_t kind = message.U8();
		if(!message.Ok()) return;
		if(kind == 0){ Control(now, remote, message); return; }
		const auto body = message.Raw(message.Left());
		m_events.push_back({ Event::Kind::Message, remote.peer, channel, Bytes(body.begin(), body.end()) });
	});
}

void Session::Control(double now, Remote& remote, Reader& message){
	const auto kind = static_cast<ControlKind>(message.U8());
	if(kind == ControlKind::Clock && m_role == net::Role::Host){
		const double sent = message.F64();
		if(!message.Ok()) return;
		Writer packet;
		packet.U8(0);
		packet.U8(static_cast<uint8_t>(ControlKind::ClockReply));
		packet.F64(sent);
		packet.F64(HostTime(now));
		remote.connection.Send(Channel::Unreliable, packet.data);
	} else if(kind == ControlKind::ClockReply && m_role == net::Role::Client){
		const double sent = message.F64(), host = message.F64();
		if(!message.Ok() || sent > now || now - sent > 2.0) return;
		const double offset = host + (now - sent) * 0.5 - now;
		// 少しずつ合わせる。大きくずれていたら、すぐに。
		if(!m_clockKnown || std::fabs(offset - m_clockOffset) > 0.25) m_clockOffset = offset;
		else m_clockOffset += (offset - m_clockOffset) * 0.1;
		m_clockKnown = true;
	} else if(kind == ControlKind::Peers && m_role == net::Role::Client){
		const uint32_t count = message.Var();
		if(!message.Ok() || count > kMaxPlayers) return;
		std::vector<Peer> peers;
		for(uint32_t i = 0; i < count; ++i){
			Peer peer;
			peer.id = message.Var();
			peer.name = Clean(message.Text(kNameLimit), "Player");
			peer.ping = message.F32();
			peer.loss = message.F32();
			if(!message.Ok()) return;
			peers.push_back(std::move(peer));
		}
		const std::vector<Peer> before = std::exchange(m_peers, std::move(peers));
		const auto has = [](const std::vector<Peer>& list, uint32_t id){ return std::any_of(list.begin(), list.end(), [&](const Peer& peer){ return peer.id == id; }); };
		for(const Peer& peer : before) if(!has(m_peers, peer.id)) m_events.push_back({ Event::Kind::Left, peer.id, Channel::Reliable, {}, peer.name });
		for(const Peer& peer : m_peers) if(peer.id != m_self && !has(before, peer.id)) m_events.push_back({ Event::Kind::Joined, peer.id, Channel::Reliable, {}, peer.name });
	}
}

void Session::HostPacket(double now, const Address& from, Reader& packet, uint8_t type){
	const auto reject = [&](uint64_t salt, const char* reason){
		Writer answer = Begin(Packet::Reject);
		answer.U64(salt);
		answer.Text(reason);
		SendRaw(from, answer);
	};
	switch(static_cast<Packet>(type)){
	case Packet::Find: {
		if(!m_settings.visible || packet.Left() + 5 < kHelloSize) return;
		const uint64_t salt = packet.U64();
		if(packet.Text(kGameIdLimit) != m_settings.gameId || !packet.Ok()) return;
		Writer answer = Begin(Packet::Found);
		answer.U64(salt);
		answer.Text(m_settings.room);
		answer.Var(static_cast<uint32_t>(m_peers.size()));
		answer.Var(static_cast<uint32_t>(m_settings.maxPlayers));
		answer.U8(m_settings.password.empty() ? 0 : 1);
		SendRaw(from, answer);
		return;
	}
	case Packet::Hello: {
		if(packet.Left() + 5 < kHelloSize) return;
		const uint64_t salt = packet.U64();
		const std::string game = packet.Text(kGameIdLimit);
		if(!packet.Ok()) return;
		if(game != m_settings.gameId){ reject(salt, "That room is for another game or version."); return; }
		Writer answer = Begin(Packet::Challenge);
		answer.U64(salt);
		answer.U64(Cookie(from, salt));      // 何も覚えずに返す。嘘の願いを大量に送られても困らない
		SendRaw(from, answer);
		return;
	}
	case Packet::Answer: {
		const uint64_t salt = packet.U64();
		const std::string game = packet.Text(kGameIdLimit);
		const uint64_t cookie = packet.U64(), proof = packet.U64();
		const std::string name = Clean(packet.Text(kNameLimit), "Player");
		if(!packet.Ok() || cookie != Cookie(from, salt)) return;
		const auto accept = [&](const Remote& remote){
			Writer answer = Begin(Packet::Accept);
			answer.U64(remote.salt);
			answer.U64(remote.token);
			answer.U32(remote.peer);
			answer.F64(HostTime(now));      // 入った瞬間から時計が合うように
			SendRaw(from, answer);
		};
		for(const auto& remote : m_remotes) if(remote->address == from && remote->salt == salt){ accept(*remote); return; }      // 前の返事が届かなかった
		if(game != m_settings.gameId){ reject(salt, "That room is for another game or version."); return; }
		if(!m_settings.password.empty() && proof != PasswordProof(cookie)){ reject(salt, "The password is wrong."); return; }
		if(static_cast<int>(m_peers.size()) >= m_settings.maxPlayers){ reject(salt, "The room is full."); return; }
		auto remote = std::make_unique<Remote>();
		remote->address = from;
		remote->salt = salt;
		remote->token = Random() | 1;
		remote->peer = m_nextPeer++;
		remote->name = name;
		remote->connection.Begin(now);
		accept(*remote);
		m_peers.push_back({ remote->peer, name });
		m_events.push_back({ Event::Kind::Joined, remote->peer, Channel::Reliable, {}, name });
		m_remotes.push_back(std::move(remote));
		SendPeers();
		return;
	}
	case Packet::Data:
	case Packet::Bye: {
		const uint64_t token = packet.U64();
		if(!packet.Ok()) return;
		for(size_t i = 0; i < m_remotes.size(); ++i){
			if(m_remotes[i]->token != token || !(m_remotes[i]->address == from)) continue;
			if(static_cast<Packet>(type) == Packet::Bye) Drop(i, "", false);
			else if(!Data(now, *m_remotes[i], packet)) Drop(i, "The data was not understood.", true);
			return;
		}
		return;
	}
	default: return;
	}
}

void Session::ClientPacket(double now, const Address& from, Reader& packet, uint8_t type){
	if(m_remotes.empty()) return;
	Remote& host = *m_remotes.front();
	if(!(from == host.address)) return;
	if(m_role == net::Role::Joining){
		if(packet.U64() != host.salt) return;
		if(static_cast<Packet>(type) == Packet::Challenge){
			const uint64_t cookie = packet.U64();
			if(!packet.Ok() || m_cookie) return;
			m_cookie = cookie;
			m_lastTry = -1.0e9;
		} else if(static_cast<Packet>(type) == Packet::Reject){
			const std::string reason = packet.Text(kReasonLimit);
			Close(packet.Ok() ? reason : "The host refused.");
		} else if(static_cast<Packet>(type) == Packet::Accept && m_cookie){
			const uint64_t token = packet.U64();
			const uint32_t peer = packet.U32();
			const double hostTime = packet.F64();
			if(!packet.Ok() || !token || peer <= kHostPeer || !std::isfinite(hostTime)) return;
			m_clockOffset = hostTime - now;
			host.token = token;
			host.connection.Begin(now);
			m_self = peer;
			m_role = net::Role::Client;
			m_events.push_back({ Event::Kind::Connected, peer });
		}
		return;
	}
	if(packet.U64() != host.token || !packet.Ok()) return;
	if(static_cast<Packet>(type) == Packet::Data){
		if(!Data(now, host, packet)) Close("The data from the host was not understood.");
	} else if(static_cast<Packet>(type) == Packet::Bye){
		const std::string reason = packet.Text(kReasonLimit);
		Close(packet.Ok() && !reason.empty() ? reason : "The host closed the room.");
	}
}

// ---- 部屋探し ----

RoomFinder::RoomFinder(std::unique_ptr<ITransport> transport, std::string gameId, std::vector<Address> ask)
	: m_transport(std::move(transport)), m_gameId(std::move(gameId)), m_ask(std::move(ask)) {}

void RoomFinder::Update(double now){
	if(!m_transport) return;
	if(now - m_lastAsk > 1.0){
		m_lastAsk = now;
		Writer packet = Begin(Packet::Find);
		packet.U64(0);
		packet.Text(m_gameId);
		if(packet.data.size() < kHelloSize) packet.data.resize(kHelloSize, 0);
		for(const Address& address : m_ask) m_transport->Send(address, packet.data);
	}
	uint8_t buffer[2048];
	Address from;
	for(int i = 0; i < 256; ++i){
		const size_t size = m_transport->Receive(from, buffer);
		if(size == 0) break;
		Reader packet({ buffer, size });
		if(packet.U32() != kProtocol || static_cast<Packet>(packet.U8()) != Packet::Found) continue;
		packet.U64();
		Room room;
		room.address = from;
		room.name = Clean(packet.Text(kNameLimit), "Room");
		room.players = static_cast<int>((std::min)(packet.Var(), 9999u));
		room.maxPlayers = static_cast<int>((std::min)(packet.Var(), 9999u));
		room.locked = packet.U8() != 0;
		if(!packet.Ok()) continue;
		const auto known = std::find_if(m_rooms.begin(), m_rooms.end(), [&](const Room& other){ return other.address == from; });
		if(known != m_rooms.end()) *known = room;
		else if(m_rooms.size() < 100) m_rooms.push_back(room);
	}
}

} // namespace net
