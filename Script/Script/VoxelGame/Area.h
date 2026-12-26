// まとめて掘る・置く範囲を決める。世界は「その場所のブロック」を返す関数として受け取る。
#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace craft {

using Place = std::array<int, 3>;
struct Around { Place at; int step = 0; };          // step: 始めから何歩目か。この順に少しずつ壊す

// つながった同じ仲間 (斜めも) を、近い順に limit 個まで。
template<typename Same>
std::vector<Around> Vein(const Place& start, int limit, Same&& same){
	std::vector<Around> found{{start, 0}};
	std::set<Place> seen{start};
	for(std::size_t head = 0; head < found.size(); ++head){
		const Around now = found[head];
		for(int n = 0; n < 27 && static_cast<int>(found.size()) < limit; ++n){
			const Place next{now.at[0] + n % 3 - 1, now.at[1] + n / 3 % 3 - 1, now.at[2] + n / 9 - 1};
			if(seen.contains(next) || !same(next)) continue;
			seen.insert(next);
			found.push_back({next, now.step + 1});
		}
	}
	return found;
}

// 面の続きへ一層。face: 押した面の向き。base: 同じ平面で、その面の後ろにあるべきブロックか。open: 置けるマスか。
template<typename Base, typename Open>
std::vector<Place> Layer(const Place& first, const Place& face, int limit, int reach, Base&& base, Open&& open){
	std::vector<Place> found, queue{first};
	std::set<Place> seen{first};
	for(std::size_t head = 0; head < queue.size() && static_cast<int>(found.size()) < limit; ++head){
		const Place now = queue[head];
		if(!open(now) || !base(Place{now[0] - face[0], now[1] - face[1], now[2] - face[2]})) continue;
		found.push_back(now);
		for(int axis = 0; axis < 3; ++axis) if(!face[static_cast<std::size_t>(axis)]) for(const int step : {-1, 1}){
			Place next = now;
			next[static_cast<std::size_t>(axis)] += step;
			if(std::abs(next[static_cast<std::size_t>(axis)] - first[static_cast<std::size_t>(axis)]) <= reach && seen.insert(next).second) queue.push_back(next);
		}
	}
	return found;
}

// 何も無い方を見て置く時の相手: 視線が通るマスのうち、隣に支えのある最初の空きマス。橋を架けられる。
template<typename Solid>
std::optional<Place> Bridge(const std::array<float, 3>& eye, const std::array<float, 3>& direction, float from, float reach, Solid&& solid){
	std::optional<Place> last;
	for(float t = from; t <= reach; t += 0.05f){
		const Place at{static_cast<int>(std::floor(eye[0] + direction[0] * t)), static_cast<int>(std::floor(eye[1] + direction[1] * t)), static_cast<int>(std::floor(eye[2] + direction[2] * t))};
		if(last && *last == at) continue;
		last = at;
		if(solid(at)) return std::nullopt;
		for(int n = 0; n < 6; ++n){
			if(n == 2) continue;                 // 真下にだけ支えのあるマスは、普通に地面を見て置く所
			Place next = at;
			next[static_cast<std::size_t>(n / 2)] += n % 2 ? 1 : -1;
			if(solid(next)) return at;
		}
	}
	return std::nullopt;
}

// ブロックの明かりの届き方 (0..15)。中心のまわりだけを調べる。emit: 出す明るさ、open: 光が通るか。
class LightField {
public:
	template<typename Emit, typename Open>
	void Build(const Place& centre, int across, int up, Emit&& emit, Open&& open){
		m_low = {centre[0] - across, centre[1] - up, centre[2] - across};
		m_size = {across * 2 + 1, up * 2 + 1, across * 2 + 1};
		m_level.assign(static_cast<std::size_t>(m_size[0]) * static_cast<std::size_t>(m_size[1]) * static_cast<std::size_t>(m_size[2]), 0);
		std::vector<Place> queue;
		for(int y = 0; y < m_size[1]; ++y) for(int z = 0; z < m_size[2]; ++z) for(int x = 0; x < m_size[0]; ++x){
			const Place at{m_low[0] + x, m_low[1] + y, m_low[2] + z};
			if(const int level = emit(at); level > 0){ m_level[Index(at)] = static_cast<unsigned char>(level); queue.push_back(at); }
		}
		for(std::size_t head = 0; head < queue.size(); ++head){
			const Place at = queue[head];
			const int level = m_level[Index(at)];
			if(level > 1) for(int n = 0; n < 6; ++n){
				Place next = at;
				next[static_cast<std::size_t>(n / 2)] += n % 2 ? 1 : -1;
				if(!Inside(next) || m_level[Index(next)] >= level - 1 || !open(next)) continue;
				m_level[Index(next)] = static_cast<unsigned char>(level - 1);
				queue.push_back(next);
			}
		}
	}
	int At(const Place& at) const { return !m_level.empty() && Inside(at) ? m_level[Index(at)] : 0; }
private:
	bool Inside(const Place& at) const { for(std::size_t n = 0; n < 3; ++n) if(at[n] < m_low[n] || at[n] >= m_low[n] + m_size[n]) return false; return true; }
	std::size_t Index(const Place& at) const { return static_cast<std::size_t>(((at[1] - m_low[1]) * m_size[2] + at[2] - m_low[2]) * m_size[0] + at[0] - m_low[0]); }
	Place m_low{}, m_size{};
	std::vector<unsigned char> m_level;
};

// 幹を失った葉。leaves: 調べる葉の集まり、log: 幹か。幹から葉をたどって reach 歩以内に着かない葉を返す。
template<typename Log>
std::vector<Place> Loose(const std::vector<Around>& leaves, int reach, Log&& log){
	std::set<Place> left;
	for(const Around& leaf : leaves) left.insert(leaf.at);
	std::vector<Place> now;
	const auto beside = [](Place at, int n){ at[static_cast<std::size_t>(n / 2)] += n % 2 ? 1 : -1; return at; };
	for(const Around& leaf : leaves) for(int n = 0; n < 6; ++n) if(log(beside(leaf.at, n))){ now.push_back(leaf.at); left.erase(leaf.at); break; }
	for(int step = 1; step < reach && !now.empty(); ++step){
		std::vector<Place> next;
		for(const Place& at : now) for(int n = 0; n < 6; ++n) if(const Place other = beside(at, n); left.erase(other)) next.push_back(other);
		now = std::move(next);
	}
	return {left.begin(), left.end()};
}

} // namespace craft
