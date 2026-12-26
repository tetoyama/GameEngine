// 通信の土台 (Net/)。遅れ・抜け・重複・順番の入れ替わりのある偽の回線と、この PC の中だけの本物の UDP で調べる。
#include <cassert>
#include <chrono>
#include <cstdio>
#include <map>
#include <cmath>
#include <random>
#include <set>
#include <thread>

#include "../Source/GameApplication/Engine/Net/NetPose.h"
#include "../Source/GameApplication/Engine/Net/NetSession.cpp"
#include "../Source/GameApplication/Engine/Net/NetUdp.cpp"

using namespace net;

namespace {

struct Wire {
	struct Item { double at; Address from; Bytes bytes; };
	std::map<uint32_t, std::vector<Item>> boxes;
	std::mt19937 random{ 7 };
	double now = 0.0, delay = 0.05, jitter = 0.0, loss = 0.0, repeat = 0.0;
	size_t sent = 0;
	double Chance(){ return std::uniform_real_distribution<double>(0.0, 1.0)(random); }
};
class FakeTransport final : public ITransport {
public:
	FakeTransport(Wire& wire, uint32_t ip) : m_wire(wire), m_self{ ip, 1000 } {}
	bool Send(const Address& to, std::span<const uint8_t> packet) override {
		assert(packet.size() <= kMaxPacket);
		m_wire.sent += packet.size();
		const int copies = m_wire.Chance() < m_wire.repeat ? 2 : 1;
		for(int i = 0; i < copies; ++i) if(m_wire.Chance() >= m_wire.loss)
			m_wire.boxes[to.ip].push_back({ m_wire.now + m_wire.delay + m_wire.Chance() * m_wire.jitter, m_self, Bytes(packet.begin(), packet.end()) });
		return true;
	}
	size_t Receive(Address& from, std::span<uint8_t> buffer) override {
		auto& box = m_wire.boxes[m_self.ip];
		for(size_t i = 0; i < box.size(); ++i){
			if(box[i].at > m_wire.now) continue;
			from = box[i].from;
			const size_t size = box[i].bytes.size();
			std::copy(box[i].bytes.begin(), box[i].bytes.end(), buffer.begin());
			box.erase(box.begin() + i);
			return size;
		}
		return 0;
	}
	uint16_t Port() const override { return m_self.port; }
private:
	Wire& m_wire;
	Address m_self;
};

struct Player {
	Session session;
	std::vector<Event> events;
	void Step(double now){ session.Update(now); while(auto event = session.Poll()) events.push_back(std::move(*event)); }
	const Event* Last(Event::Kind kind) const { for(auto it = events.rbegin(); it != events.rend(); ++it) if(it->kind == kind) return &*it; return nullptr; }
	int Count(Event::Kind kind) const { return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const Event& e){ return e.kind == kind; })); }
};

void Run(Wire& wire, std::initializer_list<Player*> players, double seconds){
	for(const double end = wire.now + seconds; wire.now < end; wire.now += 1.0 / 60.0) for(Player* player : players) player->Step(wire.now);
}
Settings Named(const char* name, const char* password = "", const char* game = "test"){
	Settings settings;
	settings.gameId = game;
	settings.name = name;
	settings.password = password;
	return settings;
}
Bytes Number(uint32_t value, size_t padding = 0){ Writer w; w.U32(value); w.data.resize(4 + padding, static_cast<uint8_t>(value)); return w.data; }

} // namespace

int main(){
	// 姿勢: 向きを縮めても戻る。抜けと揺れのある小包から、行き過ぎない滑らかな動きを作る。
	{
		std::mt19937 random(7);
		const auto roll = [&]{ return static_cast<float>(random() / 2147483648.0 - 1.0); };
		for(int i = 0; i < 2000; ++i){
			Pose pose, back;
			float length = 0.0f;
			for(float& v : pose.rotation){ v = roll(); length += v * v; }
			for(float& v : pose.rotation) v /= std::sqrt(length);
			for(float& v : pose.position) v = roll() * 500.0f;
			Writer w;
			Write(w, pose);
			assert(w.data.size() == 16);
			Reader r(w.data);
			back = ReadPose(r);
			assert(r.Ok() && r.Done() && Distance(pose, back) == 0.0f && Turn(pose, back) < 0.006f);
		}
		PoseBuffer buffer;
		Pose out;
		assert(buffer.Empty() && !buffer.Sample(0.0, out));
		// 秒速 5 m。20 回 / 秒のうち 1 割が抜け、届く時刻も揺れる。
		std::vector<std::pair<double, double>> arrivals;      // 届く時刻、送った時刻
		for(int i = 0; i < 200; ++i) if(random() % 10 != 0) arrivals.push_back({ i * 0.05 + 0.03 + (roll() + 1.0) * 0.02, i * 0.05 });
		size_t next = 0;
		float worst = 0.0f, last = 0.0f;
		for(double now = 0.0; now < 9.9; now += 1.0 / 60.0){
			while(next < arrivals.size() && arrivals[next].first <= now){ Pose p; p.position[0] = static_cast<float>(arrivals[next].second * 5.0); buffer.Add(arrivals[next].second, p); ++next; }
			if(!buffer.Sample(now - buffer.Delay(), out)) continue;
			if(now > 1.0){ worst = (std::max)(worst, std::fabs(out.position[0] - last - 5.0f / 60.0f)); assert(out.position[0] <= now * 5.0 + 0.01); }
			last = out.position[0];
		}
		assert(worst < 0.09f);                                 // 1 コマの進みの乱れ (m)
		// 瞬間移動は途中を通らず、遅れて来た古い物は捨てる。
		buffer.Clear();
		Pose p;
		buffer.Add(1.0, p);
		p.position[0] = 100.0f;
		buffer.Add(1.1, p, true);
		assert(buffer.Sample(1.09, out) && out.position[0] == 0.0f && buffer.Sample(1.1, out) && out.position[0] == 100.0f);
		buffer.Add(1.05, Pose{});
		assert(buffer.Newest().position[0] == 100.0f);
	}
	// 読み書き。足りない・大きすぎる・NaN は失敗になる。
	{
		Writer w;
		w.U16(0xABCD); w.Var(300); w.Var(0xFFFFFFFF); w.F32(-1.5f); w.Text("こんにちは"); w.F64(1.0e10);
		Reader r(w.data);
		assert(r.U16() == 0xABCD && r.Var() == 300 && r.Var() == 0xFFFFFFFF && r.F32() == -1.5f && r.Text(64) == "こんにちは" && r.F64() == 1.0e10 && r.Ok() && r.Done());
		r.U8();
		assert(!r.Ok());
		Writer bad;
		bad.F32(NAN);
		Reader nan(bad.data);
		assert(nan.F32() == 0.0f && !nan.Ok());
		Writer text;
		text.Text("123456");
		Reader limited(text.data);
		limited.Text(3);
		assert(!limited.Ok());
	}
	{
		// SipHash-2-4 の公開されている見本の値
		uint8_t bytes[15];
		for(uint8_t i = 0; i < 15; ++i) bytes[i] = i;
		assert(KeyedHash(0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull, bytes) == 0xa129ca6149be45e5ull);
	}

	const Address hostAddress{ 1, 1000 };
	// ひどい回線 (抜け 20 %、重複、入れ替わり) でも、Reliable は全部、順番どおり、1 回ずつ。
	{
		Wire wire;
		wire.jitter = 0.08;
		wire.loss = 0.2;
		wire.repeat = 0.1;
		Player host, a, b;
		assert(host.session.Host(std::make_unique<FakeTransport>(wire, 1), Named("Host"), 0.0));
		assert(a.session.Join(std::make_unique<FakeTransport>(wire, 2), hostAddress, Named("Alice"), 0.0));
		assert(b.session.Join(std::make_unique<FakeTransport>(wire, 3), hostAddress, Named("Bob"), 0.0));
		Run(wire, { &host, &a, &b }, 6.0);
		assert(a.session.Role() == Role::Client && b.session.Role() == Role::Client);
		assert(host.session.Peers().size() == 3 && a.session.Peers().size() == 3 && b.session.Peers().size() == 3);
		assert(host.Count(Event::Kind::Joined) == 2 && a.session.Self() != b.session.Self());
		// 共通の時計
		assert(std::fabs(a.session.HostTime(wire.now) - host.session.HostTime(wire.now)) < 0.05);

		// 番号が一周する数を送る。
		constexpr uint32_t kMany = 70000;
		uint32_t next = 0;
		host.events.clear();
		a.events.clear();
		for(int step = 0; step < 60 * 600 && host.Count(Event::Kind::Message) < static_cast<int>(kMany); ++step){
			for(int i = 0; i < 40 && next < kMany; ++i, ++next) assert(a.session.Send(kHostPeer, Channel::Reliable, Number(next)));
			wire.now += 1.0 / 60.0;
			for(Player* player : { &host, &a, &b }) player->Step(wire.now);
			if(step % 600 == 599 && host.Count(Event::Kind::Message) == 0) break;
		}
		uint32_t expected = 0;
		for(const Event& event : host.events) if(event.kind == Event::Kind::Message){
			assert(event.peer == a.session.Self() && event.channel == Channel::Reliable && Reader(event.data).U32() == expected);
			++expected;
		}
		std::printf("reliable: %u of %u after %.1f s\n", expected, kMany, wire.now);
		assert(expected == kMany);

		// 大きな物 (生成の一覧など) は分けて届く。Unreliable は抜けるが、重複はしない。
		a.events.clear();
		const Bytes big = Number(77, 300000);
		assert(host.session.Send(a.session.Self(), Channel::Reliable, big));
		assert(!host.session.Send(a.session.Self(), Channel::Unreliable, Number(1, kMaxUnreliable)));
		assert(!host.session.Send(99, Channel::Reliable, big));
		for(uint32_t i = 0; i < 600; ++i){
			host.session.Send(a.session.Self(), Channel::Unreliable, Number(i));
			Run(wire, { &host, &a, &b }, 1.0 / 60.0);
		}
		Run(wire, { &host, &a, &b }, 5.0);
		std::set<uint32_t> seen;
		bool bigSeen = false;
		int loose = 0;
		for(const Event& event : a.events) if(event.kind == Event::Kind::Message){
			if(event.channel == Channel::Reliable){ assert(event.data == big && !bigSeen); bigSeen = true; }
			else{ ++loose; assert(seen.insert(Reader(event.data).U32()).second); }
		}
		std::printf("unreliable: %d of 600, ping %.0f ms, loss %.0f %%\n", loose, a.session.Find(b.session.Self())->ping * 1000.0f, a.session.Find(b.session.Self())->loss * 100.0f);
		assert(bigSeen && loose > 400 && loose < 540);

		// 抜ける人と、終わる部屋。
		b.session.Leave();
		Run(wire, { &host, &a, &b }, 3.0);
		assert(host.session.Peers().size() == 2 && a.Last(Event::Kind::Left) && a.Last(Event::Kind::Left)->text == "Bob");
		host.session.Leave();
		Run(wire, { &host, &a }, 11.0);
		assert(a.session.Role() == Role::Offline && a.Last(Event::Kind::Closed));
	}
	// 断られる場合: 合言葉、違うゲーム、満員、居ない相手。黙って消えた相手は時間切れ。
	{
		Wire wire;
		Player host, good, wrong, other, late, nobody;
		Settings settings = Named("Host", "sesame");
		settings.maxPlayers = 2;
		host.session.Host(std::make_unique<FakeTransport>(wire, 1), settings, 0.0);
		wrong.session.Join(std::make_unique<FakeTransport>(wire, 2), hostAddress, Named("Wrong", "guess"), 0.0);
		other.session.Join(std::make_unique<FakeTransport>(wire, 3), hostAddress, Named("Other", "sesame", "another"), 0.0);
		good.session.Join(std::make_unique<FakeTransport>(wire, 4), hostAddress, Named("G\x01ood", "sesame"), 0.0);
		Run(wire, { &host, &wrong, &other, &good }, 1.0);
		assert(wrong.Last(Event::Kind::Closed)->text == "The password is wrong." && other.Last(Event::Kind::Closed)->text.find("another game") != std::string::npos);
		assert(good.session.Role() == Role::Client && good.session.Find(good.session.Self())->name == "Good");
		late.session.Join(std::make_unique<FakeTransport>(wire, 5), hostAddress, Named("Late", "sesame"), wire.now);
		nobody.session.Join(std::make_unique<FakeTransport>(wire, 6), { 50, 1 }, Named("Nobody"), wire.now);
		Run(wire, { &host, &good, &late, &nobody }, 11.0);
		assert(late.Last(Event::Kind::Closed)->text == "The room is full." && nobody.Last(Event::Kind::Closed)->text.find("No answer") != std::string::npos);
		// 何も送らなくても、つながったまま。小包は少ない。
		const size_t before = wire.sent;
		Run(wire, { &host, &good }, 20.0);
		assert(good.session.Role() == Role::Client);
		std::printf("idle: %.0f bytes/s\n", static_cast<double>(wire.sent - before) / 20.0);
		assert(wire.sent - before < 20 * 3000);
		Run(wire, { &host }, 21.0);
		assert(host.session.Peers().size() == 1);
	}
	// でたらめな小包や、途中を書き換えた小包で落ちない。よそからの偽の小包で切れない。
	{
		Wire wire;
		wire.delay = 0.0;
		Player host, a;
		host.session.Host(std::make_unique<FakeTransport>(wire, 1), Named("Host"), 0.0);
		a.session.Join(std::make_unique<FakeTransport>(wire, 2), hostAddress, Named("Alice"), 0.0);
		Run(wire, { &host, &a }, 1.0);
		FakeTransport stranger(wire, 9);
		for(int i = 0; i < 20000; ++i){
			Writer w;
			if(i % 4) w.U32(kProtocol);
			if(i % 3) w.U8(static_cast<uint8_t>(wire.random() % 11));
			for(uint32_t n = wire.random() % 600; n > 0; --n) w.U8(static_cast<uint8_t>(wire.random()));
			stranger.Send(hostAddress, w.data);
			stranger.Send({ 2, 1000 }, w.data);
			if(i % 50 == 0) Run(wire, { &host, &a }, 1.0 / 60.0);
		}
		Run(wire, { &host, &a }, 1.0);
		assert(a.session.Role() == Role::Client && host.session.Peers().size() == 2);
		// 本人の小包を壊す: 切られることはあっても、落ちない。
		for(int round = 0; round < 300; ++round){
			if(a.session.Role() != Role::Client) a.session.Join(std::make_unique<FakeTransport>(wire, 2), hostAddress, Named("Alice"), wire.now);
			a.session.Send(kHostPeer, Channel::Reliable, Number(round, wire.random() % 3000));
			a.Step(wire.now);
			for(auto& item : wire.boxes[1]) if(item.bytes.size() > 20 && wire.Chance() < 0.3) item.bytes[13 + wire.random() % (item.bytes.size() - 13)] = static_cast<uint8_t>(wire.random());
			Run(wire, { &host, &a }, 0.1);
		}
	}
	// 本物の UDP (この PC の中だけ)
	{
		std::string error;
		Player host, a;
		auto hostSocket = OpenUdp(0, { .localOnly = true }, &error);
		assert(hostSocket);
		const uint16_t port = hostSocket->Port();
		assert(!OpenUdp(port, { .localOnly = true }, &error) && !error.empty());
		const auto address = ResolveAddress("127.0.0.1:" + std::to_string(port));
		assert(address && ToText(*address) == "127.0.0.1:" + std::to_string(port));
		assert(!ResolveAddress("") && !ResolveAddress("1.2.3.4:x") && !ResolveAddress("1.2.3.4:99999") && ResolveAddress(" 10.0.0.1 ")->port == kDefaultPort);
		const auto start = std::chrono::steady_clock::now();
		const auto now = [&]{ return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
		host.session.Host(std::move(hostSocket), Named("Host", "x"), now());
		a.session.Join(OpenUdp(0, { .localOnly = true }), *address, Named("Alice", "x"), now());
		RoomFinder finder(OpenUdp(0, { .localOnly = true }), "test", { *address });
		const Bytes big = Number(5, 200000);
		bool sent = false;
		while(now() < 5.0 && !(host.Last(Event::Kind::Message) && !finder.Rooms().empty())){
			host.Step(now());
			a.Step(now());
			finder.Update(now());
			if(!sent && a.session.Role() == Role::Client) sent = a.session.Send(kHostPeer, Channel::Reliable, big);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		assert(host.Last(Event::Kind::Message) && host.Last(Event::Kind::Message)->data == big);
		assert(finder.Rooms().size() == 1 && finder.Rooms()[0].locked && finder.Rooms()[0].players >= 1);
		std::printf("udp: %zu bytes in %.2f s\n", big.size(), now());
	}
	std::puts("NetSmokeTest passed");
	return 0;
}
