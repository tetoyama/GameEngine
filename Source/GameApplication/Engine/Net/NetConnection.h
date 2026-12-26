// =======================================================================
//
// NetConnection.h
//
// 相手 1 人との通信。順番も到着も保証しない小包 (UDP など) の上に、2 種類の送り方を作る。
//
//   Reliable   : 必ず、送った順に届く。大きさは 4 MB まで (小包に分けて送る)。出来事、会話、Entity の生成など
//   Unreliable : 届かないことがある。待たせないので速い。1 個 1100 バイトまで。位置など、次がすぐ来る物
//
// 届いた小包の番号を互いに知らせ、来なかった分だけ送り直す。混んでいる時は送る量を減らす。
// 時刻は呼ぶ側が渡す (秒)。Engine にも OS にも依存しない (Tests/NetSmokeTest.cpp)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <deque>
#include <map>

#include "NetBytes.h"

namespace net {

enum class Channel : uint8_t { Unreliable, Reliable };

inline constexpr size_t kMaxPacket = 1200;                    // どの回線でも分割されない大きさ
inline constexpr size_t kMaxUnreliable = 1100;
inline constexpr size_t kMaxReliable = 4u << 20;

inline bool Newer(uint16_t a, uint16_t b){ return a != b && static_cast<uint16_t>(a - b) < 0x8000; }

class Connection {
public:
	// 送れなければ false (大きすぎる、溜まりすぎ)。
	bool Send(Channel channel, std::span<const uint8_t> message){
		if(channel == Channel::Unreliable){
			if(message.size() > kMaxUnreliable) return false;
			// 回線が詰まっていれば古い方を捨てる。
			if(m_unreliable.size() >= 512) m_unreliable.pop_front();
			m_unreliable.emplace_back(message.begin(), message.end());
			return true;
		}
		if(message.size() > kMaxReliable || m_queuedBytes + message.size() > kMaxReliable * 4) return false;
		size_t at = 0;
		do{
			const size_t size = (std::min)(kPiece, message.size() - at);
			m_queue.push_back({ Bytes(message.begin() + at, message.begin() + at + size), at + size == message.size() });
			at += size;
		} while(at < message.size());
		m_queuedBytes += message.size();
		return true;
	}

	// 送る物があれば、小包の中身を作って send(bytes) へ渡す。毎 Frame 呼ぶ。
	template<typename SendPacket>
	void Flush(double now, SendPacket&& send){
		m_budget = (std::min)(m_budget + (now - m_lastFlush) * m_rate, m_rate * 0.25 + kMaxPacket);
		m_lastFlush = now;
		// 番号の窓に入る分だけ、列から出す。
		while(!m_queue.empty() && m_pending.size() < kWindow && static_cast<uint16_t>(m_nextPiece - OldestPending()) < kWindow){
			m_queuedBytes -= m_queue.front().data.size();
			m_pending.emplace(Extend(m_nextPiece), Pending{ std::move(m_queue.front()), -1.0 });
			m_queue.pop_front();
			++m_nextPiece;
		}
		const double resend = (std::max)(m_rtt * 1.5, 0.03) + 0.03;
		auto piece = m_pending.begin();
		for(int packets = 0; packets < 64 && m_budget > 0.0; ++packets){
			Writer packet;
			packet.U16(m_nextPacket);
			packet.U16(m_newestReceived);
			packet.U32(m_receivedBits);
			const size_t header = packet.data.size();
			Sent sent;
			for(; piece != m_pending.end(); ++piece){
				Pending& pending = piece->second;
				if(pending.sentAt >= 0.0 && now - pending.sentAt < resend) continue;
				if(packet.data.size() + pending.piece.data.size() + 8 > kMaxPacket - kOuter) break;
				packet.U8(pending.piece.last ? 2 : 1);
				packet.U16(static_cast<uint16_t>(piece->first));
				packet.Block(pending.piece.data);
				pending.sentAt = now;
				sent.pieces.push_back(piece->first);
			}
			while(!m_unreliable.empty() && packet.data.size() + m_unreliable.front().size() + 4 <= kMaxPacket - kOuter){
				packet.U8(0);
				packet.Block(m_unreliable.front());
				m_unreliable.pop_front();
			}
			// 送る物が無くても、受け取った知らせはすぐ、生きている印は時々送る。
			const bool empty = packet.data.size() == header;
			if(empty && !(m_ackWanted && now - m_lastSend >= 0.02) && now - m_lastSend < 0.25) break;
			sent.at = now;
			sent.bytes = packet.data.size();
			sent.alive = true;
			Sent& slot = m_sent[m_nextPacket % m_sent.size()];
			if(slot.alive) Lost();
			slot = std::move(sent);
			++m_nextPacket;
			m_budget -= static_cast<double>(packet.data.size() + 28);
			m_lastSend = now;
			m_ackWanted = false;
			send(std::span<const uint8_t>(packet.data));
			if(empty || (piece == m_pending.end() && m_unreliable.empty())) break;
		}
		Adapt(now);
	}

	// 受け取った小包の中身を読み、できあがった伝言を deliver(channel, bytes) へ渡す。壊れていれば false。
	template<typename Deliver>
	bool Receive(double now, std::span<const uint8_t> bytes, Deliver&& deliver){
		Reader packet(bytes);
		const uint16_t number = packet.U16(), ack = packet.U16();
		const uint32_t ackBits = packet.U32();
		if(!packet.Ok()) return false;
		// 同じ小包が 2 回来たら捨てる。古すぎる物も。
		if(m_anyReceived){
			if(Newer(number, m_newestReceived)){
				const uint16_t step = static_cast<uint16_t>(number - m_newestReceived);
				m_receivedBits = step > 32 ? 0 : static_cast<uint32_t>((static_cast<uint64_t>(m_receivedBits) << step) | (1ull << (step - 1)));
				m_newestReceived = number;
			} else{
				const uint16_t back = static_cast<uint16_t>(m_newestReceived - number);
				if(back == 0 || back > 32 || (m_receivedBits >> (back - 1) & 1u)) return true;
				m_receivedBits |= 1u << (back - 1);
			}
		} else{
			m_anyReceived = true;
			m_newestReceived = number;
		}
		m_lastReceive = now;
		Acknowledge(now, ack);
		for(int i = 0; i < 32; ++i) if(ackBits >> i & 1u) Acknowledge(now, static_cast<uint16_t>(ack - 1 - i));

		while(!packet.Done()){
			const uint8_t kind = packet.U8();
			if(kind == 0){
				const auto message = packet.Block(kMaxUnreliable);
				if(!packet.Ok()) return false;
				deliver(Channel::Unreliable, message);
				m_ackWanted = true;
				continue;
			}
			if(kind > 2) return false;
			const uint16_t index = packet.U16();
			const auto data = packet.Block(kPiece);
			if(!packet.Ok()) return false;
			m_ackWanted = true;
			const uint16_t ahead = static_cast<uint16_t>(index - m_expected);
			if(ahead >= kWindow) continue;          // もう渡した物の送り直しか、窓の外
			m_waiting.try_emplace(index, Piece{ Bytes(data.begin(), data.end()), kind == 2 });
			for(auto next = m_waiting.find(m_expected); next != m_waiting.end(); next = m_waiting.find(m_expected)){
				if(m_assembly.size() + next->second.data.size() > kMaxReliable) return false;
				m_assembly.insert(m_assembly.end(), next->second.data.begin(), next->second.data.end());
				const bool last = next->second.last;
				m_waiting.erase(next);
				++m_expected;
				if(last){
					const Bytes message = std::move(m_assembly);
					m_assembly.clear();
					deliver(Channel::Reliable, std::span<const uint8_t>(message));
				}
			}
		}
		return true;
	}

	void Begin(double now){ m_lastFlush = m_lastReceive = m_lastAdapt = now; m_lastSend = now - 1.0; }
	double LastReceive() const { return m_lastReceive; }
	double Rtt() const { return m_rtt; }                    // 往復の時間 (秒)
	float Loss() const { return m_loss; }                   // 届かなかった割合 (0..1)
	bool Idle() const { return m_queue.empty() && m_pending.empty(); }   // Reliable が全部届いた

private:
	static constexpr size_t kPiece = 1000;
	static constexpr size_t kOuter = 16;                    // Session が付ける見出し
	static constexpr uint16_t kWindow = 512;

	struct Piece { Bytes data; bool last = false; };
	struct Pending { Piece piece; double sentAt = -1.0; };
	struct Sent { double at = 0.0; size_t bytes = 0; bool alive = false; std::vector<uint32_t> pieces; };

	// 16 bit の番号は一周する。並べる時は、今の番号に近い 32 bit へ広げる。
	uint32_t Extend(uint16_t piece){
		if(piece < m_extendLast) ++m_extendHigh;
		m_extendLast = piece;
		return (m_extendHigh << 16) | piece;
	}
	uint16_t OldestPending() const { return m_pending.empty() ? m_nextPiece : static_cast<uint16_t>(m_pending.begin()->first); }

	void Acknowledge(double now, uint16_t number){
		// 送っていない番号は無視する。
		if(static_cast<uint16_t>(m_nextPacket - 1 - number) >= m_sent.size()) return;
		Sent& sent = m_sent[number % m_sent.size()];
		if(!sent.alive) return;
		sent.alive = false;
		const double sample = (std::max)(now - sent.at, 0.0);
		m_rtt = m_measured ? m_rtt + (sample - m_rtt) * 0.1 : sample;
		m_measured = true;
		++m_delivered;
		for(const uint32_t piece : sent.pieces) m_pending.erase(piece);
		sent.pieces.clear();
	}
	void Lost(){ ++m_missing; }
	void Adapt(double now){
		if(now - m_lastAdapt < 0.5) return;
		m_lastAdapt = now;
		// 返事が来るはずの時間を過ぎた物を、失くしたと数える。
		const double late = m_rtt * 2.0 + 0.2;
		for(Sent& sent : m_sent) if(sent.alive && now - sent.at > late){ sent.alive = false; sent.pieces.clear(); Lost(); }
		const uint32_t total = m_delivered + m_missing;
		if(total >= 8){
			const float loss = static_cast<float>(m_missing) / total;
			m_loss += (loss - m_loss) * 0.3f;
			if(loss > 0.15f) m_rate = (std::max)(m_rate * 0.7, 32.0 * 1024.0);
			else if(loss < 0.05f) m_rate = (std::min)(m_rate * 1.15, 2.0 * 1024.0 * 1024.0);
			m_delivered = m_missing = 0;
		}
	}

	// 送る側
	std::deque<Piece> m_queue;
	std::map<uint32_t, Pending> m_pending;
	std::deque<Bytes> m_unreliable;
	std::array<Sent, 1024> m_sent;
	size_t m_queuedBytes = 0;
	uint16_t m_nextPacket = 1, m_nextPiece = 0, m_extendLast = 0;
	uint32_t m_extendHigh = 1;
	double m_lastFlush = 0.0, m_lastSend = 0.0, m_lastAdapt = 0.0;
	double m_rate = 256.0 * 1024.0, m_budget = 16.0 * 1024.0;      // バイト/秒
	double m_rtt = 0.1;
	bool m_measured = false, m_ackWanted = false;
	uint32_t m_delivered = 0, m_missing = 0;
	float m_loss = 0.0f;

	// 受ける側
	std::map<uint16_t, Piece> m_waiting;
	Bytes m_assembly;
	uint16_t m_expected = 0, m_newestReceived = 0;
	uint32_t m_receivedBits = 0;
	bool m_anyReceived = false;
	double m_lastReceive = 0.0;
};

} // namespace net
