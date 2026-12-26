// =======================================================================
//
// VoxelMesh.h
//
// 立方体の面を作る。中と周り 26 個の立方体を読み、光を広げ、同じ見た目の面をまとめる。
//
//   opaque : 日の届く不透明な面       dark   : 日の届かない面 (近くだけ描く)
//   leaves : すきまのある葉の面と、隣の面へかぶさる縁 (Spills)
//                                          cards  : 草花と、葉のはみ出し (近くだけ描く)
//   water  : 水面                     solids : 当たり判定の三角形 (Collision)
//
// 光は 2 種類。sky = 空からの明るさ (0..15)、light = 光るブロックからの明るさ (0..15) と、その出どころ。
// 空の光は真上のどこまで遠くにある物にも遮られる。立方体だけを見て分からないその分は、SkyColumn が縦の列ごとに持つ。
//
// 丸ごとでない形 (VoxelForm.h) の面は、1 マスを 2 × 2 に分けた区画ごとに、隣のマスに覆われていない所だけを出す。
// 形も水中の草花も無い立方体は、その分の計算を通らない (Shaped = false)。
//
// =======================================================================
#pragma once

#include <memory>

#include "VoxelWorld.h"

namespace voxel {

// 1 枚の面。Shader の VoxelQuad と同じ並び。
struct Quad {
	std::uint32_t a = 0;   // x:5 y:10 z:5 face:3 (w-1):4 (h-1):4 slope:1 (水では、側面の下の縁を低い水面まで延ばす印)
	                       // 接続 (Column, Frame) のある面は 1 マスずつ出し、w と h の 8 bit に、隣の仲間を入れる (Neighbours8)。
	                       // かぶさる縁 (leaves の中の kind = Plant) も同じで、8 bit は、かぶさってくる側
	                       // 草花の w-1 は、つながりの中の根元から数えた段 + 1 (0 = つながらない)、h-1 は 下に仲間 | 上に仲間 << 1 | 垂れる << 2 | 水の中 << 3
	std::uint32_t b = 0;   // block:8 ao:8 (角ごとに 2 bit) emitter:8 kind:2 (QuadKind) と印:6 (下の kQuad...)
	                       // 草花の ao は、根元から何段目で水面を越えるか:4 (0 = そこまでに越えない) | 根元が水の中 << 4。揺れをそこで引き継ぐ
	std::uint32_t c = 0;   // sky:16 light:16 (角ごとに 4 bit)
};
enum class QuadKind : std::uint32_t { Face = 0, Plant = 1, LeafCard = 2, Water = 3, Log = 3 };      // Water は water の中、Log は opaque と dark の中だけ
// Log: 向きのある丸太の面。印の 6 bit の代わりに、0 = 年輪、1 = 縦の樹皮、2 = 横 (面の u の向き) の樹皮。
// Face: 上の縁がマスの真ん中 (草の縁をそこへ合わせる)。Plant: スラブの上に立つので半分下げる。Water: 光 (Quad::c の上半分) の代わりに、角の水面の高さ (WaterHeight) が入る。
inline constexpr std::uint32_t kQuadMark = 1u << 26;
inline constexpr std::uint32_t kQuadMiddle = 1u << 27;                          // 面がマスの境目ではなく真ん中にある
inline constexpr std::uint32_t kQuadHalfU = 1u << 28, kQuadHalfV = 1u << 29;    // 始まりを半分ずらす
inline constexpr std::uint32_t kQuadThinU = 1u << 30, kQuadThinV = 1u << 31;    // 長さを半分縮める

struct ChunkMesh {
	std::vector<Quad> opaque, dark, leaves, cards, water;
	int low = kChunk, high = 0;             // 日の当たる部分の高さの範囲
	bool Empty() const { return opaque.empty() && dark.empty() && leaves.empty() && cards.empty() && water.empty(); }
};

// 真上から差す空の明るさを、立方体の境目ごとに持つ。暗くなった所で終わる。
using SkyLevels = std::array<std::uint8_t, kChunk * kChunk>;
struct SkyColumn {
	int top = 0;                            // この立方体から上は、何も遮らない
	std::vector<SkyLevels> levels;          // [n] = 立方体 top - 1 - n の底を抜ける明るさ
	// 立方体 cy の底を抜ける明るさ。遮る物が無ければ full、真っ暗なら nullptr。
	const SkyLevels* Below(int cy) const {
		static const SkyLevels full = []{ SkyLevels all; all.fill(15); return all; }();
		if(cy >= top) return &full;
		const auto n = static_cast<std::size_t>(top - 1 - cy);
		return n < levels.size() ? &levels[n] : nullptr;
	}
	int Bottom() const { return top - static_cast<int>(levels.size()); }      // 光の届く一番下の立方体
};

// 1 ブロック下りた時の明るさ。葉や水がどれだけ厚くても 1 は残す。空の真下の面は、必ず日の影を落とす側 (opaque) に入る。
inline std::uint8_t SkyThrough(std::uint8_t level, BlockShape shape) noexcept {
	if(!level || shape == BlockShape::Cube) return 0;
	if(shape == BlockShape::Leaves) return static_cast<std::uint8_t>(level > 2 ? level - 2 : 1);
	if(shape == BlockShape::Liquid) return static_cast<std::uint8_t>(level > 1 ? level - 1 : 1);
	return level;
}

// 形と水中の草花も見る方。inside = そのマスの隙間の明るさ、返り値 = 下へ抜ける明るさ。どの形も、真上から見れば隙間が無い。
inline std::uint8_t SkyThrough(std::uint8_t level, const Rules& rules, const Cell& cell, std::uint8_t& inside) noexcept {
	const BlockShape shape = LiquidOf(cell.state) ? BlockShape::Liquid : rules.Of(cell.block).shape;
	if(!cell.Partial() || rules.Of(cell.block).shape == BlockShape::Liquid) return inside = SkyThrough(level, shape);
	inside = Octants(cell.state) >> 4 == 15 ? std::uint8_t{0} : shape == BlockShape::Liquid ? SkyThrough(level, shape) : level;
	return 0;
}

// highest: 何かがある一番上の高さ (World::Highest)。cubeAt(cy) で立方体を読む。地面が無い所では、lowest の立方体でやめる。
template<typename CubeAt>
SkyColumn MakeSkyColumn(const Rules& rules, int highest, CubeAt&& cubeAt, int lowest = INT_MIN){
	SkyColumn sky;
	sky.top = CubeOf(highest - 1) + 1;
	SkyLevels level;
	level.fill(15);
	for(int cy = sky.top - 1;; --cy){
		const std::shared_ptr<const Cube> cube = cubeAt(cy);
		bool any = false;
		for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			std::uint8_t& at = level[static_cast<std::size_t>(z * kChunk + x)];
			std::uint8_t inside = 0;
			if(cube->Shaped()) for(int y = kChunk - 1; y >= 0 && at; --y) at = SkyThrough(at, rules, cube->CellAt(x, y, z), inside);
			else for(int y = kChunk - 1; y >= 0 && at; --y) at = SkyThrough(at, rules.Of(cube->Get(x, y, z)).shape);
			any |= at != 0;
		}
		sky.levels.push_back(level);
		if(!any || cy <= lowest) return sky;
	}
}

class Mesher {
public:
	// cubes は [(y * 3 + z) * 3 + x]。真ん中 (kCentre) が作る立方体。
	using Neighbours = std::array<std::shared_ptr<const Cube>, 27>;
	using Skies = std::array<std::shared_ptr<const SkyColumn>, 9>;       // [z * 3 + x]
	static constexpr std::size_t kCentre = 13;
	static constexpr std::array<std::size_t, 6> kFacing{14, 12, 22, 4, 16, 10};     // +x -x +y -y +z -z

	Mesher(const Rules& rules) : m_rules(rules){
		for(std::size_t id = 0; id < 256; ++id){
			const Block& block = rules.Of(static_cast<BlockId>(id));
			m_shape[id] = id < rules.blocks.size() ? block.shape : BlockShape::Air;
			m_opaque[id] = m_shape[id] == BlockShape::Cube;
			m_cost[id] = m_shape[id] == BlockShape::Leaves || m_shape[id] == BlockShape::Liquid ? 2 : 1;
			m_group[id] = m_shape[id] == BlockShape::Cube || m_shape[id] == BlockShape::Cross || m_shape[id] == BlockShape::Leaves ? block.connect.group : std::uint8_t{0};
			m_spill[id] = static_cast<std::uint8_t>((std::clamp)(block.spill.rank, 0, 255));
			m_spills |= m_spill[id] != 0;
			m_connect[id] = m_group[id] ? block.connect.type : Connection::Type::None;
			m_emit[id] = static_cast<std::uint8_t>(id < rules.blocks.size() ? (std::clamp)(static_cast<int>(std::lround(block.light * 3.0f)), 0, 14) : 0);
		}
		m_shape[kSoaked] = BlockShape::Cross;
		m_cost[kSoaked] = 2;
	}

	// 面が 1 枚も無いと、中を調べずに分かるか。kCentre と kFacing だけを読む。
	bool Hidden(const Neighbours& cubes) const {
		const Cube& centre = *cubes[kCentre];
		if(!centre.Uniform()) return false;
		const BlockId block = centre.Get(0, 0, 0);
		if(m_shape[block] == BlockShape::Air) return true;
		if(m_shape[block] != BlockShape::Cube && m_shape[block] != BlockShape::Liquid) return false;
		return std::all_of(kFacing.begin(), kFacing.end(), [&](std::size_t n){
			if(!cubes[n]->Uniform()) return false;
			const BlockId next = cubes[n]->Get(0, 0, 0);
			return m_opaque[next] || (m_shape[block] == BlockShape::Liquid && next == block);
		});
	}

	// cy は作る立方体の高さ。
	ChunkMesh Build(const Neighbours& cubes, const Skies& skies, int cy){
		ChunkMesh mesh;
		Load(cubes);
		if(m_shaped){ Light<true>(skies, cy); Faces<true>(mesh); }
		else{ Light<false>(skies, cy); Faces<false>(mesh); }
		Details(mesh);
		return mesh;
	}

	// 当たり判定の三角形。頂点は立方体の角から。外側が表。kCentre と kFacing だけを読む。
	static void Collision(const Rules& rules, const Neighbours& cubes, std::vector<float>& vertices, std::vector<std::uint32_t>& indices){
		const Cube& centre = *cubes[kCentre];
		if(centre.Uniform() && !rules.Of(centre.Get(0, 0, 0)).Solid()) return;
		if(centre.Shaped() || std::any_of(kFacing.begin(), kFacing.end(), [&](std::size_t n){ return cubes[n]->Shaped(); })){
			// 半マスの格子で見る。周りの 1 マスまで先に写しておく。
			constexpr int wide = kChunk + 2;
			std::vector<std::uint8_t> filled(static_cast<std::size_t>(wide) * wide * wide, 0);
			const auto at = [](int x, int y, int z){ return static_cast<std::size_t>(((y + 1) * wide + z + 1) * wide + x + 1); };
			const auto copy = [&](std::size_t n, std::array<int, 3> from, std::array<int, 3> to){
				for(int y = from[1]; y <= to[1]; ++y) for(int z = from[2]; z <= to[2]; ++z) for(int x = from[0]; x <= to[0]; ++x){
					const Cell cell = cubes[n]->CellAt(x & 15, y & 15, z & 15);
					if(rules.Of(cell.block).Solid()) filled[at(x, y, z)] = Octants(cell.state);
				}
			};
			copy(kCentre, {0, 0, 0}, {15, 15, 15});
			for(int face = 0; face < 6; ++face){
				std::array<int, 3> from{0, 0, 0}, to{15, 15, 15};
				from[static_cast<std::size_t>(face / 2)] = to[static_cast<std::size_t>(face / 2)] = face % 2 ? -1 : 16;
				copy(kFacing[static_cast<std::size_t>(face)], from, to);
			}
			Hull<kChunk * 2>(0.5f, [&](int x, int y, int z){ return (filled[at(x >> 1, y >> 1, z >> 1)] >> ((x & 1) + (z & 1) * 2 + (y & 1) * 4) & 1) != 0; }, vertices, indices);
			return;
		}
		Hull<kChunk>(1.0f, [&](int x, int y, int z){
			return rules.Of(cubes[static_cast<std::size_t>((((y >> 4) + 1) * 3 + (z >> 4) + 1) * 3 + (x >> 4) + 1)]->Get(x & 15, y & 15, z & 15)).Solid();
		}, vertices, indices);
	}
private:
	// Size × Size × Size の格子の、外から見える面。unit = 格子 1 つの長さ (m)。
	template<int Size, typename Solid>
	static void Hull(float unit, Solid&& solid, std::vector<float>& vertices, std::vector<std::uint32_t>& indices){
		std::array<bool, Size * Size> mask;
		for(int face = 0; face < 6; ++face){
			const int axis = face / 2, u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1, step = face % 2 ? -1 : 1;
			for(int slice = 0; slice < Size; ++slice){
				bool any = false;
				for(int j = 0; j < Size; ++j) for(int i = 0; i < Size; ++i){
					int p[3];
					p[axis] = slice; p[u] = i; p[v] = j;
					bool open = solid(p[0], p[1], p[2]);
					if(open){ p[axis] += step; open = !solid(p[0], p[1], p[2]); }
					mask[static_cast<std::size_t>(j * Size + i)] = open;
					any |= open;
				}
				if(!any) continue;
				Merge(mask, false, [](bool a, bool b){ return a && b; }, [](bool){ return std::pair{true, true}; }, [&](int i, int j, int w, int h, bool){
					const auto base = static_cast<std::uint32_t>(vertices.size() / 3);
					for(int corner = 0; corner < 4; ++corner){
						float p[3];
						p[axis] = static_cast<float>(slice + (step > 0 ? 1 : 0)) * unit;
						p[u] = static_cast<float>(i + (corner & 1 ? w : 0)) * unit;
						p[v] = static_cast<float>(j + (corner & 2 ? h : 0)) * unit;
						vertices.insert(vertices.end(), p, p + 3);
					}
					// PhysX は反時計回りが表 (右手系の外積が外を向く)。
					const bool flip = (axis == 2) != (step > 0);
					for(const std::uint32_t n : flip ? std::array<std::uint32_t, 6>{0, 2, 1, 1, 2, 3} : std::array<std::uint32_t, 6>{0, 1, 2, 2, 1, 3}) indices.push_back(base + n);
				});
			}
		}
	}

	// 光は 14 ブロックまで届く。上だけは、SkyColumn の境目に合わせて立方体 1 個分読む。
	static constexpr int kPad = 14, kWide = kChunk + kPad * 2, kTall = kPad + kChunk * 2;
	// m_blocks に入れる印。本当のブロックは m_cells にある。kSoaked = 液体に浸かった草花、kShaped = 丸ごとでない形。
	static constexpr BlockId kSoaked = 254, kShaped = 255;
	const Rules& m_rules;
	std::array<BlockShape, 256> m_shape{};
	std::array<std::uint8_t, 256> m_opaque{}, m_emit{}, m_cost{}, m_group{};
	std::array<Connection::Type, 256> m_connect{};
	std::vector<BlockId> m_blocks;
	std::vector<Cell> m_cells;              // 印のあるマスだけが正しい。印の無い時は触らない
	std::vector<std::uint8_t> m_low;        // 液体の水面の低さ (0..7)。m_sloped の時だけ正しい
	bool m_sloped = false;
	std::vector<State> m_logs;              // 向きのある丸太の状態。m_logged の時だけ正しい
	bool m_logged = false;
	bool m_shaped = false, m_spills = false;       // m_spills: かぶさるブロックが 1 つでもあるか
	std::array<std::uint8_t, 256> m_spill{};        // かぶさる順。0 = しない
	std::vector<std::uint8_t> m_sky, m_light, m_emitter;
	std::vector<std::uint32_t> m_queue;

	std::size_t At(int x, int y, int z) const noexcept { return static_cast<std::size_t>(((y + kPad) * kWide + z + kPad) * kWide + x + kPad); }

	void Load(const Neighbours& cubes){
		constexpr auto size = static_cast<std::size_t>(kTall) * kWide * kWide;
		m_blocks.assign(size, kAir);
		m_sky.assign(size, 0);
		m_light.assign(size, 0);
		m_emitter.assign(size, 0);
		m_shaped = m_sloped = m_logged = false;
		for(int cy = 0; cy < 3; ++cy) for(int cz = 0; cz < 3; ++cz) for(int cx = 0; cx < 3; ++cx){
			const Cube& cube = *cubes[static_cast<std::size_t>((cy * 3 + cz) * 3 + cx)];
			if(cube.Uniform() && cube.Get(0, 0, 0) == kAir) continue;
			const int x0 = (std::max)((cx - 1) * kChunk, -kPad), x1 = (std::min)(cx * kChunk, kChunk + kPad), z0 = (std::max)((cz - 1) * kChunk, -kPad), z1 = (std::min)(cz * kChunk, kChunk + kPad);
			for(int y = (std::max)((cy - 1) * kChunk, -kPad); y < cy * kChunk; ++y) for(int z = z0; z < z1; ++z){
				BlockId* to = &m_blocks[At(x0, y, z)];
				if(const BlockId* row = cube.Row(y & 15, z & 15)) std::copy(row + (x0 & 15), row + (x0 & 15) + (x1 - x0), to);
				else std::fill(to, to + (x1 - x0), cube.Get(0, 0, 0));
				const State* states = cube.States(y & 15, z & 15);
				if(!states) continue;
				for(int x = x0; x < x1; ++x) if(const State state = states[x & 15]){
					const std::size_t at = At(x, y, z);
					if(m_shape[m_blocks[at]] == BlockShape::Liquid){
						if(!DropOf(state)) continue;
						if(!m_sloped) m_low.assign(size, 0);
						m_sloped = true;
						m_low[at] = static_cast<std::uint8_t>(DropOf(state));
						continue;
					}
					if(IsLog(state)){
						if(!m_logged) m_logs.assign(size, 0);
						m_logged = true;
						m_logs[at] = state;
						continue;
					}
					if(m_cells.empty()) m_cells.resize(size);
					m_cells[at] = {m_blocks[at], state};
					m_blocks[at] = m_cells[at].Partial() ? kShaped : kSoaked;
					m_shaped = true;
				}
			}
		}
	}

	Cell Real(std::size_t at) const { return m_blocks[at] >= kSoaked ? m_cells[at] : Cell{m_blocks[at]}; }
	// そのマスを満たす液体。無ければ kAir。
	BlockId Liquid(std::size_t at) const {
		const BlockId block = m_blocks[at];
		if(block >= kSoaked) return m_rules.LiquidIn(m_cells[at]);
		return m_shape[block] == BlockShape::Liquid ? block : kAir;
	}
	// マスの face の側が、どれだけ埋まっているか (4 つの区画)。
	std::uint8_t Cover(std::size_t at, int face) const {
		const BlockId block = m_blocks[at];
		return m_opaque[block] ? std::uint8_t{15} : block == kShaped ? SidesOf(m_cells[at].state).outer[static_cast<std::size_t>(face)] : std::uint8_t{0};
	}

	template<bool Shaped>
	void Spread(std::vector<std::uint8_t>& field, bool emitters){
		static constexpr int kFaces[6] = {0, 1, 4, 5, 2, 3};     // steps の向きの、面の番号
		const std::ptrdiff_t steps[6] = {1, -1, kWide, -kWide, kWide * kWide, -kWide * kWide};
		const std::size_t layer = kWide * kWide, size = m_blocks.size();
		for(std::size_t head = 0; head < m_queue.size(); ++head){
			const std::uint32_t at = m_queue[head];
			const std::uint8_t level = field[at];
			if(level <= 1) continue;
			const int x = static_cast<int>(at % kWide), z = static_cast<int>(at / kWide % kWide);
			for(int n = 0; n < 6; ++n){
				if((n == 0 && x == kWide - 1) || (n == 1 && x == 0) || (n == 2 && z == kWide - 1) || (n == 3 && z == 0)) continue;
				if((n == 4 && at + layer >= size) || (n == 5 && at < layer)) continue;
				const auto to = static_cast<std::uint32_t>(static_cast<std::ptrdiff_t>(at) + steps[n]);
				const BlockId block = m_blocks[to];
				if(m_opaque[block]) continue;
				int cost = m_cost[block];
				if constexpr(Shaped){
					if(block == kShaped && LiquidOf(m_cells[to].state)) cost = 2;
					if((block == kShaped || m_blocks[at] == kShaped) && (Cover(at, kFaces[n]) | Cover(to, kFaces[n] ^ 1)) == 15) continue;
				}
				if(field[to] + cost >= level || level <= cost) continue;
				field[to] = static_cast<std::uint8_t>(level - cost);
				if(emitters) m_emitter[to] = m_emitter[at];
				m_queue.push_back(to);
			}
		}
	}

	template<bool Shaped>
	void Light(const Skies& skies, int cy){
		m_queue.clear();
		const std::size_t layer = kWide * kWide;
		std::array<std::uint8_t, kWide * kWide> column;
		for(int z = -kPad; z < kChunk + kPad; ++z) for(int x = -kPad; x < kChunk + kPad; ++x){
			const SkyLevels* levels = skies[static_cast<std::size_t>(((z >> 4) + 1) * 3 + (x >> 4) + 1)]->Below(cy + 2);
			column[static_cast<std::size_t>((z + kPad) * kWide + x + kPad)] = levels ? (*levels)[static_cast<std::size_t>((z & 15) * kChunk + (x & 15))] : std::uint8_t{0};
		}
		for(int y = kTall - 1; y >= 0; --y){
			const std::size_t base = static_cast<std::size_t>(y) * layer;
			bool any = false;
			for(std::size_t n = 0; n < layer; ++n){
				std::uint8_t& level = column[n];
				if(!level) continue;
				if constexpr(Shaped) if(m_blocks[base + n] >= kSoaked){
					level = SkyThrough(level, m_rules, m_cells[base + n], m_sky[base + n]);
					any = true;
					continue;
				}
				level = SkyThrough(level, m_shape[m_blocks[base + n]]);
				m_sky[base + n] = level;
				any |= level != 0;
			}
			if(!any) break;
		}
		// 隣が暗い所だけを広げ始める。
		for(int y = 0; y < kTall; ++y) for(int z = 0; z < kWide; ++z) for(int x = 0; x < kWide; ++x){
			const std::size_t at = static_cast<std::size_t>((y * kWide + z) * kWide + x);
			const std::uint8_t level = m_sky[at];
			if(level <= 1) continue;
			const auto dim = [&](std::size_t to){ return m_sky[to] + 1 < level && !m_opaque[m_blocks[to]]; };
			if((x > 0 && dim(at - 1)) || (x < kWide - 1 && dim(at + 1)) || (z > 0 && dim(at - kWide)) || (z < kWide - 1 && dim(at + kWide)) || (y > 0 && dim(at - layer))) m_queue.push_back(static_cast<std::uint32_t>(at));
		}
		Spread<Shaped>(m_sky, false);

		m_queue.clear();
		for(std::size_t at = 0; at < m_blocks.size(); ++at) if(const std::uint8_t emit = m_emit[Shaped ? Real(at).block : m_blocks[at]]){
			m_light[at] = emit;
			m_emitter[at] = Shaped ? Real(at).block : m_blocks[at];
			m_queue.push_back(static_cast<std::uint32_t>(at));
		}
		if(!m_queue.empty()) Spread<Shaped>(m_light, true);
	}

	// 同じ値の並びを長方形にまとめる。spans(値) = 横 / 縦へ伸ばしてよいか。
	template<typename T, std::size_t Count, typename Same, typename Spans, typename Emit>
	static void Merge(std::array<T, Count>& mask, T none, Same&& same, Spans&& spans, Emit&& emit){
		constexpr int side = Count == kChunk * kChunk ? kChunk : kChunk * 2;
		static_assert(static_cast<std::size_t>(side) * side == Count);
		for(int j = 0; j < side; ++j) for(int i = 0; i < side;){
			const T value = mask[static_cast<std::size_t>(j * side + i)];
			if(value == none){ ++i; continue; }
			const auto [wide, tall] = spans(value);
			int w = 1, h = 1;
			if(wide) while(i + w < side && same(value, mask[static_cast<std::size_t>(j * side + i + w)])) ++w;
			if(tall) for(; j + h < side; ++h){
				bool all = true;
				for(int n = 0; n < w && all; ++n) all = same(value, mask[static_cast<std::size_t>((j + h) * side + i + n)]);
				if(!all) break;
			}
			for(int y = 0; y < h; ++y) for(int x = 0; x < w; ++x) mask[static_cast<std::size_t>((j + y) * side + i + x)] = none;
			emit(i, j, w, h, value);
			i += w;
		}
	}

	// まとめる前の面 1 枚: bit 0..39 角の値 (Corners)、40..43 区画 (丸ごとなら 0)、44 マスの真ん中の面、45 印 (kQuadMark)、46 斜面のつながり、47 向きのある丸太 (44..45 が QuadKind::Log の印)、48..55 ブロック、56..63 光の元。
	using Mask = std::array<std::uint64_t, kChunk * kChunk>;
	static constexpr int kQuarterShift = 40;
	static constexpr std::uint64_t kMiddleBit = 1ull << 44, kMarkBit = 1ull << 45, kSlopeBit = 1ull << 46, kLogBit = 1ull << 47;
	std::uint64_t LogFace(std::size_t at, int face) const {
		if(!m_logged || !m_logs[at]) return 0;
		const Log log = LogOf(m_logs[at]);
		const int axis = face / 2;
		const std::uint64_t look = axis == log.axis ? (face % 2 ? log.low : log.high) ? 0 : 1 : log.axis == (axis == 0 ? 2 : 0) ? 2 : 1;
		return kLogBit | look << 44;
	}

	void Emit(ChunkMesh& mesh, Mask& mask, int face, int slice) const {
		Merge(mask, std::uint64_t{0}, [](std::uint64_t a, std::uint64_t b){ return a == b; },
			[](std::uint64_t value){
				const auto part = static_cast<int>(value >> kQuarterShift & 15);
				return std::pair{Invariant(value, true) && (!part || part == 3 || part == 12), Invariant(value, false) && (!part || part == 5 || part == 10)};
			},
			[&](int i, int j, int w, int h, std::uint64_t value){ Add(mesh, face, slice, i, j, w, h, value); });
	}
	void Add(ChunkMesh& mesh, int face, int slice, int i, int j, int w, int h, std::uint64_t value, std::uint8_t beside = 0) const {
		const int axis = face / 2, u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1;
		int p[3];
		p[axis] = slice; p[u] = i; p[v] = j;
		const auto block = static_cast<std::uint32_t>(value >> 48 & 255);
		const BlockShape shape = m_shape[block];
		const bool log = (value & kLogBit) != 0;
		std::uint32_t marks = log ? static_cast<std::uint32_t>(value >> 44 & 3) << 26 : value & kMarkBit ? kQuadMark : 0u;
		if(const auto part = static_cast<int>(value >> kQuarterShift & 15)){
			// 区画の左右 (上下) のどちらか半分だけなら、そちらへ寄せて縮める。
			if(!(part & 5)) marks |= kQuadHalfU;
			if(!(part & 3)) marks |= kQuadHalfV;
			if(!(part & 5) || !(part & 10)) marks |= kQuadThinU;
			if(!(part & 3) || !(part & 12)) marks |= kQuadThinV;
		}
		if(!log && value & kMiddleBit) marks |= kQuadMiddle;
		const Quad quad{Pack(p[0], p[1], p[2], face, w, h) | static_cast<std::uint32_t>(beside) << 23 | (value & kSlopeBit ? 1u << 31 : 0u),
			block | static_cast<std::uint32_t>(value & 255) << 8 | static_cast<std::uint32_t>(value >> 56) << 16 | static_cast<std::uint32_t>(shape == BlockShape::Liquid ? QuadKind::Water : log ? QuadKind::Log : QuadKind::Face) << 24 | marks,
			static_cast<std::uint32_t>(value >> 8 & 0xffff) | static_cast<std::uint32_t>(value >> 24 & 0xffff) << 16};
		const bool lit = (quad.c & 0xffff) != 0;
		if(shape == BlockShape::Liquid){
			if(axis != 1 && h == 1 && !(value >> 32 & 255) && (value >> 24 & 255) == 255) return;      // 上の縁も下の縁も底: 高さの無い側面
			mesh.water.push_back(quad);
		}
		else if(shape == BlockShape::Leaves) mesh.leaves.push_back(quad);
		else (lit ? mesh.opaque : mesh.dark).push_back(quad);
		if(lit){ mesh.low = (std::min)(mesh.low, p[1]); mesh.high = (std::max)(mesh.high, p[1] + (axis == 1 ? 1 : h)); }
	}

	// 面に沿った 8 つの隣のうち、同じ仲間の面が続いている所。bit 0..3 = -u +u -v +v、4..7 = 角 (u + v * 2)。
	std::uint8_t Neighbours8(std::size_t at, std::ptrdiff_t out, std::ptrdiff_t su, std::ptrdiff_t sv, std::uint8_t group) const {
		const auto joined = [&](std::ptrdiff_t step){
			const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + step), front = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(to) + out);
			return Group(to) == group && Group(front) != group;
		};
		const std::ptrdiff_t steps[8] = {-su, su, -sv, sv, -su - sv, su - sv, -su + sv, su + sv};
		std::uint8_t found = 0;
		for(int n = 0; n < 8; ++n) if(joined(steps[n])) found |= static_cast<std::uint8_t>(1 << n);
		return found;
	}
	// 面の高さが分かる形: 1 = 丸ごと、2 = 下半分の段の上面。それ以外と、前がふさがっている面は 0。
	int Level(std::size_t at, std::ptrdiff_t out, int face) const {
		if(at >= m_blocks.size()) return 0;
		const BlockId block = m_blocks[at];
		if(block == kShaped) return face == 2 && FormOf(m_cells[at].state) == kSlab ? 2 : 0;
		if(!m_opaque[block]) return 0;
		const auto front = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + out);
		return front < m_blocks.size() && !m_opaque[m_blocks[front]] ? 1 : 0;
	}
	// 同じ平面の隣から、順の高いブロックがかぶさる縁。ブロックの種類ごとに 1 枚を、葉と同じ「抜ける面」として足す。
	void Spills(ChunkMesh& mesh, int face, int slice, int i, int j, std::size_t at, std::ptrdiff_t out, std::ptrdiff_t su, std::ptrdiff_t sv, std::uint64_t value) const {
		const int level = Level(at, out, face);
		if(!level) return;
		const std::uint8_t own = m_spill[static_cast<std::size_t>(value >> 48 & 255)];
		const std::ptrdiff_t steps[8] = {-su, su, -sv, sv, -su - sv, su - sv, -su + sv, su + sv};
		std::array<BlockId, 8> over{};
		bool any = false;
		for(int n = 0; n < 8; ++n){
			const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + steps[n]);
			if(to >= m_blocks.size()) continue;
			const BlockId block = Real(to).block;
			if(m_spill[block] <= own || (face / 2 != 1 && !m_rules.Of(block).spill.sides) || face == 3 || Level(to, out, face) != level) continue;
			over[static_cast<std::size_t>(n)] = block;
			any = true;
		}
		if(!any) return;
		for(int n = 0; n < 8; ++n) if(const BlockId block = over[static_cast<std::size_t>(n)]){
			std::uint8_t beside = 0;
			for(int k = n; k < 8; ++k) if(over[static_cast<std::size_t>(k)] == block){ beside |= static_cast<std::uint8_t>(1 << k); over[static_cast<std::size_t>(k)] = kAir; }
			const int axis = face / 2, u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1;
			int p[3];
			p[axis] = slice; p[u] = i; p[v] = j;
			mesh.leaves.push_back({Pack(p[0], p[1], p[2], face, 1, 1) | static_cast<std::uint32_t>(beside) << 23,
				block | static_cast<std::uint32_t>(value & 255) << 8 | static_cast<std::uint32_t>(value >> 56) << 16 | static_cast<std::uint32_t>(QuadKind::Plant) << 24 | (level == 2 ? kQuadMiddle : 0u),
				static_cast<std::uint32_t>(value >> 8 & 0xffff) | static_cast<std::uint32_t>(value >> 24 & 0xffff) << 16});
		}
	}
	std::uint8_t Group(std::size_t at) const { return at < m_blocks.size() ? m_group[Real(at).block] : std::uint8_t{0}; }

	template<bool Shaped>
	void Faces(ChunkMesh& mesh){
		// 1 つのマスから同じ向きに出る面は、外側 2 枚 + 真ん中 2 枚 + 水 2 枚まで。足りない時だけ次の段を使う。
		std::array<Mask, Shaped ? 6 : 1> masks;
		const std::ptrdiff_t strides[3] = {1, kWide * kWide, kWide};
		for(int face = 0; face < 6; ++face){
			const int axis = face / 2, u = axis == 0 ? 2 : 0, v = axis == 1 ? 2 : 1;
			const std::ptrdiff_t out = face % 2 ? -strides[axis] : strides[axis], su = strides[u], sv = strides[v];
			for(int slice = 0; slice < kChunk; ++slice){
				std::size_t used = 0;
				const auto put = [&](std::size_t layer, std::size_t index, std::uint64_t value){
					const auto block = static_cast<std::size_t>(value >> 48 & 255);
					if(m_spills && m_shape[block] == BlockShape::Cube && !(value >> kQuarterShift & 15)){
						int p[3];
						const int i = static_cast<int>(index % kChunk), j = static_cast<int>(index / kChunk);
						p[axis] = slice; p[u] = i; p[v] = j;
						Spills(mesh, face, slice, i, j, At(p[0], p[1], p[2]), out, su, sv, value);
					}
					if(m_connect[block] != Connection::Type::None){
						int p[3];
						p[axis] = slice; p[u] = static_cast<int>(index % kChunk); p[v] = static_cast<int>(index / kChunk);
						const std::size_t at = At(p[0], p[1], p[2]);
						if(m_connect[block] == Connection::Type::Slope){
							// 面の前の 1 段下 (か、半分の段) に仲間の上面が続いている。
							const std::size_t open = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + out), under = open - kWide * kWide;
							if(axis != 1 && (Group(open) == m_group[block] || Group(under) == m_group[block])) value = (value | kSlopeBit) & ~kMarkBit;
						}
						else{ Add(mesh, face, slice, p[u], p[v], 1, 1, value, Neighbours8(at, out, su, sv, m_group[block])); return; }
					}
					for(; used <= layer; ++used) masks[used].fill(0);
					masks[layer][index] = value;
				};
				for(int j = 0; j < kChunk; ++j) for(int i = 0; i < kChunk; ++i){
					const auto index = static_cast<std::size_t>(j * kChunk + i);
					int p[3];
					p[axis] = slice; p[u] = i; p[v] = j;
					const std::size_t at = At(p[0], p[1], p[2]), open = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + out);
					const BlockId block = m_blocks[at], next = m_blocks[open];
					if constexpr(Shaped) if(block >= kSoaked || next >= kSoaked){
						if(block != kAir && (block == kShaped || !m_opaque[next])) Pieces(at, open, face, su, sv, [&, layer = std::size_t{0}](std::uint64_t value) mutable { put(layer++, index, value); });
						continue;
					}
					const BlockShape shape = m_shape[block];
					if(shape == BlockShape::Air || shape == BlockShape::Cross || m_opaque[next]) continue;
					if(shape != BlockShape::Cube && next == block) continue;
					if(shape == BlockShape::Leaves && m_shape[next] == BlockShape::Leaves) continue;
					if(shape == BlockShape::Liquid && (face == 3 || (m_shape[next] != BlockShape::Air && m_shape[next] != BlockShape::Cross && !(m_shape[next] == BlockShape::Liquid && m_emit[block])))) continue;     // 水の中から見える溶岩の面は作る
					const std::uint64_t corners = Corners<Shaped>(open, su, sv, at, face);
					put(0, index, (shape == BlockShape::Liquid ? Watery(corners, at, face, true) : corners) | static_cast<std::uint64_t>(block) << 48 | static_cast<std::uint64_t>(m_light[open] ? m_emitter[open] : 0) << 56 | LogFace(at, face));
				}
				for(std::size_t layer = 0; layer < used; ++layer) Emit(mesh, masks[layer], face, slice);
			}
		}
	}

	// マスの角 (dx, dz は 0 か 1) の水面の高さ。角を囲む 4 マスの平均なので、隣のマスと必ず同じ値になり、水面が坂としてつながる。
	// 0..14 = 満ちた水面までの 14 段 (0 = 1 段下の水面へ下りる縁)、15 = マスの上の面まで (囲む 4 マスのどれかの上に、水がある)。
	std::uint64_t WaterHeight(std::size_t at, int dx, int dz) const {
		constexpr std::size_t layer = kWide * kWide;
		float sum = 0.0f, weight = 0.0f;
		bool falls = false;
		for(int n = 0; n < 4; ++n){
			const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + (n & 1) - 1 + dx + ((n >> 1) - 1 + dz) * kWide);
			if(Liquid(to + layer)) return 15;
			const BlockId block = m_blocks[to];
			float height = 0.0f, share = 0.0f;
			if(block == kAir && Liquid(to - layer)) falls = true;
			if(block == kAir) share = 0.5f;                                                      // 開いた縁では、水面が下がる
			else if(m_shape[block] == BlockShape::Liquid){ share = 1.0f; height = m_sloped ? static_cast<float>(8 - m_low[to]) / 8.0f : 1.0f; }
			else if(Liquid(to)){ share = 0.01f; height = 1.0f; }                                  // 浸かったスラブや草は、隣の水に合わせる
			sum += height * share;
			weight += share;
		}
		if(falls) return 0;
		return static_cast<std::uint64_t>(std::clamp(static_cast<int>(sum / (std::max)(weight, 1.0e-4f) * 14.0f + 0.5f), 1, 14));
	}
	// Corners の light (bit 24..39) を、水面の高さに替える。水は自分の明かりの影響を描かない。
	std::uint64_t Watery(std::uint64_t corners, std::size_t at, int face, bool upper) const {
		std::uint64_t result = corners & ~(std::uint64_t{0xffff} << 24);
		for(int n = 0; n < 4; ++n){
			const int side = face % 2 ? 0 : 1;
			std::uint64_t height = 15;
			if(face / 2 == 1) height = WaterHeight(at, n & 1, n >> 1);
			else if(upper && n >> 1) height = face / 2 == 0 ? WaterHeight(at, side, n & 1) : WaterHeight(at, n & 1, side);
			result |= height << (24 + n * 4);
		}
		return result;
	}

	// 自分か隣が、丸ごとでないか水に浸かっている時の面。
	template<typename Put>
	void Pieces(std::size_t at, std::size_t open, int face, std::ptrdiff_t su, std::ptrdiff_t sv, Put&& put) const {
		const Cell cell = Real(at);
		const BlockShape shape = m_shape[cell.block];
		const std::uint8_t cover = Cover(open, face ^ 1);
		const auto rects = [&](std::uint8_t part, bool middle, BlockId block, bool water){
			// 横の列ごとに見て、上下が同じなら 1 枚。
			std::uint8_t pieces[2]{};
			if((part & 3) * 4 == (part & 12)) pieces[0] = part;
			else{ pieces[0] = static_cast<std::uint8_t>(part & 3); pieces[1] = static_cast<std::uint8_t>(part & 12); }
			const std::size_t air = middle ? at : open;
			for(const std::uint8_t piece : pieces) if(piece){
				bool mark = false;
				if(!water && face / 2 != 1 && !(piece & 12) && cell.Partial()){
					// 上の縁がマスの真ん中で、その上が空いている側面。
					const std::uint8_t octants = Octants(cell.state);
					mark = true;
					for(int n = 0; n < 2; ++n) if(piece >> n & 1){
						const int side = (face % 2 ? 0 : 1) ^ (middle ? 1 : 0);
						const int x = face / 2 == 0 ? side : n, z = face / 2 == 0 ? n : side;
						mark &= !(octants >> (4 + x + z * 2) & 1);
					}
				}
				const std::uint64_t corners = Corners<true>(air, su, sv, at, face, piece, middle);
				put((water ? Watery(corners, at, face, (piece & 12) != 0) : corners) | static_cast<std::uint64_t>(block) << 48 | static_cast<std::uint64_t>(m_light[air] ? m_emitter[air] : 0) << 56 |
					static_cast<std::uint64_t>(piece == 15 ? 0 : piece) << kQuarterShift | (middle ? kMiddleBit : 0) | (mark ? kMarkBit : 0) | (water ? 0 : LogFace(at, face)));
			}
		};
		std::uint8_t own = 0;
		if(shape == BlockShape::Cube){
			const auto& sides = SidesOf(cell.state);
			own = sides.outer[static_cast<std::size_t>(face)];
			rects(static_cast<std::uint8_t>(own & ~cover), false, cell.block, false);
			if(cell.Partial()) rects(sides.inner[static_cast<std::size_t>(face)], true, cell.block, false);
		}
		else if(shape == BlockShape::Leaves){
			if(m_shape[m_blocks[open]] != BlockShape::Leaves) rects(static_cast<std::uint8_t>(15 & ~cover), false, cell.block, false);
			return;
		}
		// 水の面: 自分にも隣にも覆われていない所。隣も水か葉なら無い。
		const BlockId liquid = Liquid(at);
		if(liquid && face != 3 && !Liquid(open) && m_shape[m_blocks[open]] != BlockShape::Leaves) rects(static_cast<std::uint8_t>(15 & ~own & ~cover), false, liquid, true);
	}

	static std::uint32_t Pack(int x, int y, int z, int face, int w, int h){
		return static_cast<std::uint32_t>(x) | static_cast<std::uint32_t>(y) << 5 | static_cast<std::uint32_t>(z) << 15 | static_cast<std::uint32_t>(face) << 20 |
			static_cast<std::uint32_t>(w - 1) << 23 | static_cast<std::uint32_t>(h - 1) << 27;
	}

	// 横 (縦) へ伸ばしても、角の値が変わらないか。
	static bool Invariant(std::uint64_t value, bool across){
		const auto corner = [&](int n){ return (value >> (n * 2) & 3) | (value >> (8 + n * 4) & 15) << 4 | (value >> (24 + n * 4) & 15) << 8; };
		return across ? corner(0) == corner(1) && corner(2) == corner(3) : corner(0) == corner(2) && corner(1) == corner(3);
	}

	// 面の 4 つの角の AO (0..3)、sky、light。bit 0..7 ao, 8..23 sky, 24..39 light。open = 面の前のマス。
	// 形のあるマスの近くでは、角の外側を半マスずつ 2 つ見る。埋まっている数 (0..2) が陰の濃さで、丸ごとのブロックなら 2 になる。
	// piece と middle は、丸ごとでない面 (Pieces) だけが渡す。at = 面のあるマス。
	template<bool Shaped>
	std::uint64_t Corners(std::size_t open, std::ptrdiff_t su, std::ptrdiff_t sv, std::size_t at = 0, int face = 0, std::uint8_t piece = 15, bool middle = false) const {
		std::uint64_t result = 0;
		const auto cell = [&](std::ptrdiff_t offset){ return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(open) + offset); };
		const auto valid = [&](std::size_t to){ return to < m_blocks.size(); };
		const auto wall = [&](std::size_t to){ return valid(to) && (m_opaque[m_blocks[to]] || m_shape[m_blocks[to]] == BlockShape::Leaves); };
		const auto blocked = [&](std::size_t to){ return valid(to) && m_opaque[m_blocks[to]]; };
		bool halves = false;
		if constexpr(Shaped){
			halves = piece != 15 || middle;
			for(const std::ptrdiff_t dv : {-sv, std::ptrdiff_t{0}, sv}) for(const std::ptrdiff_t du : {-su, std::ptrdiff_t{0}, su}) halves |= valid(cell(du + dv)) && m_blocks[cell(du + dv)] == kShaped;
		}
		for(int corner = 0; corner < 4; ++corner){
			std::ptrdiff_t du = corner & 1 ? su : -su, dv = corner & 2 ? sv : -sv;
			int ao = 0;
			if(halves){
				// 角がマスの真ん中にあれば、そちらの隣は同じマスの中。
				const bool insideU = corner & 1 ? !(piece & 10) : !(piece & 5), insideV = corner & 2 ? !(piece & 12) : !(piece & 3);
				ao = Shade(face, middle, open, at, corner, insideU, insideV, su, sv);
				if(insideU) du = 0;
				if(insideV) dv = 0;
			}
			const std::size_t around[3] = {cell(du), cell(dv), cell(du + dv)};
			if(!halves){
				const bool a = wall(around[0]), b = wall(around[1]), c = wall(around[2]);
				ao = a && b ? 0 : 3 - a - b - c;
			}
			int sky = m_sky[open], light = m_light[open], count = 1;
			const bool hidden = blocked(around[0]) && blocked(around[1]);
			for(int n = 0; n < 3; ++n){
				if(!valid(around[n]) || blocked(around[n]) || (n == 2 && hidden)) continue;
				if constexpr(Shaped) if(halves && m_blocks[around[n]] == kShaped && around[n] != open && !m_sky[around[n]] && !m_light[around[n]]) continue;     // 光の入らない側へ向いた形
				sky += m_sky[around[n]];
				light += m_light[around[n]];
				++count;
			}
			result |= static_cast<std::uint64_t>(ao) << (corner * 2);
			result |= static_cast<std::uint64_t>((std::max)((sky + count / 2) / count, m_sky[open] ? 1 : 0)) << (8 + corner * 4);
			result |= static_cast<std::uint64_t>((light + count / 2) / count) << (24 + corner * 4);
		}
		return result;
	}

	// 半マスの格子で見た角の陰 (0..3)。
	int Shade(int face, bool middle, std::size_t open, std::size_t at, int corner, bool insideU, bool insideV, std::ptrdiff_t su, std::ptrdiff_t sv) const {
		const std::ptrdiff_t strides[3] = {1, kWide * kWide, kWide};
		const int axis = face / 2, uAxis = axis == 0 ? 2 : 0, vAxis = axis == 1 ? 2 : 1, up = face % 2 ? 0 : 1;
		const std::ptrdiff_t out = face % 2 ? -strides[axis] : strides[axis];
		const int sideU = corner & 1, sideV = corner >> 1;
		// 角から見て外側 (true) か内側かの、半マスの中身。depth: 面から 1 つ目か 2 つ目。
		const auto solid = [&](bool awayU, bool awayV, int depth){
			std::ptrdiff_t cell = static_cast<std::ptrdiff_t>(middle ? at : open);
			int half[3];
			half[axis] = middle ? up : 1 - up;                  // 面のすぐ前
			if(depth){ if(middle) cell += out; half[axis] ^= 1; }
			// 角の座標のすぐ外側か内側の半分。
			const auto place = [&](bool away, bool inside, int side, std::ptrdiff_t stride, int& bit){
				if(inside) bit = away ? side : 1 - side;        // 角はマスの真ん中
				else{ bit = away ? 1 - side : side; if(away) cell += side ? stride : -stride; }
			};
			place(awayU, insideU, sideU, su, half[uAxis]);
			place(awayV, insideV, sideV, sv, half[vAxis]);
			const auto to = static_cast<std::size_t>(cell);
			if(to >= m_blocks.size()) return 0;
			const BlockId block = m_blocks[to];
			if(block == kShaped) return Octants(m_cells[to].state) >> (half[0] + half[2] * 2 + half[1] * 4) & 1;
			return m_opaque[block] || m_shape[block] == BlockShape::Leaves ? 1 : 0;
		};
		const int a = solid(true, false, 0) + solid(true, false, 1), b = solid(false, true, 0) + solid(false, true, 1), c = solid(true, true, 0) + solid(true, true, 1);
		return a == 2 && b == 2 ? 0 : 3 - (a + b + c + 1) / 2;
	}

	// 草花と、葉のはみ出し。
	void Details(ChunkMesh& mesh) const {
		for(int y = 0; y < kChunk; ++y) for(int z = 0; z < kChunk; ++z) for(int x = 0; x < kChunk; ++x){
			const std::size_t at = At(x, y, z);
			if(const BlockShape shape = m_shape[m_blocks[at]]; shape != BlockShape::Cross && shape != BlockShape::Leaves) continue;
			const BlockId block = Real(at).block;
			const BlockShape shape = m_shape[block];
			std::size_t open = at;
			if(shape == BlockShape::Leaves){
				if(!m_rules.Of(block).fringe) continue;
				bool found = false;
				for(const std::ptrdiff_t step : {static_cast<std::ptrdiff_t>(kWide * kWide), std::ptrdiff_t{1}, std::ptrdiff_t{-1}, static_cast<std::ptrdiff_t>(kWide), -static_cast<std::ptrdiff_t>(kWide), -static_cast<std::ptrdiff_t>(kWide * kWide)}){
					const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + step);
					if(to < m_blocks.size() && m_blocks[to] == kAir){ if(!found || m_sky[to] > m_sky[open]) open = to; found = true; }
				}
				if(!found) continue;
			}
			const std::uint32_t sky = m_sky[open], light = m_light[open];
			const auto same = [&](std::ptrdiff_t step){ const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + step); return to < m_blocks.size() && Real(to).block == block; };
			// 上下につながる物は、根元 (垂れる物は付け根) から数えた段を入れる。14 段より先は同じ扱い。
			constexpr std::ptrdiff_t layer = kWide * kWide;
			int step = 0, links = m_blocks[at] == kSoaked ? 8 : 0, medium = links * 2;
			if(shape == BlockShape::Cross){
				const std::uint8_t group = m_connect[block] == Connection::Type::Column ? m_group[block] : std::uint8_t{0};
				const auto joined = [&](std::ptrdiff_t offset){
					if(!group) return same(offset);
					const auto to = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + offset);
					return m_shape[m_blocks[to]] == BlockShape::Cross && Group(to) == group;
				};
				const bool below = joined(-layer), above = joined(layer), hang = m_rules.Of(block).connect.hang;
				links |= (below ? 1 : 0) | (above ? 2 : 0) | (hang ? 4 : 0);
				if(below || above) for(step = 1; step < 15 && joined(hang ? layer * step : -layer * step); ++step){}
				const auto wet = [&](int from){ return m_blocks[static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + (hang ? layer : -layer) * (step - 1 - from))] == kSoaked; };   // from: 根元から数えた段
				if(step > 1){
					medium = wet(0) ? 16 : 0;
					int turn = 1;
					while(turn < step && wet(turn) == wet(0)) ++turn;
					if(turn < step) medium |= turn;
				}
			}
			// 根元がスラブなら、その上面まで下げる。
			bool low = false;
			if(m_shaped && shape == BlockShape::Cross){
				std::size_t under = at - kWide * kWide;
				while(under >= kWide * kWide && m_shape[m_blocks[under]] == BlockShape::Cross) under -= kWide * kWide;
				low = m_blocks[under] == kShaped && FormOf(m_cells[under].state) == kSlab;
			}
			// つながる段どうしは、継ぎ目で同じ明るさにする。
			const auto corners = [&](std::uint32_t skyHere, std::uint32_t lightHere, int joinedTo){
				std::uint32_t packed = 0;
				for(int side = 0; side < 2; ++side){
					std::uint32_t s = skyHere, l = lightHere;
					if(joinedTo >> side & 1){
						const std::size_t next = side ? at + layer : at - layer;
						s = (s + m_sky[next] + 1) / 2;
						l = (l + m_light[next] + 1) / 2;
					}
					packed |= (s * 0x11u | l * 0x110000u) << (side * 8);
				}
				return packed;
			};
			mesh.cards.push_back({Pack(x, y, z, 2, step + 1, links + 1),
				block | static_cast<std::uint32_t>(medium) << 8 | static_cast<std::uint32_t>(light ? m_emitter[open] : 0) << 16 | static_cast<std::uint32_t>(shape == BlockShape::Leaves ? QuadKind::LeafCard : QuadKind::Plant) << 24 | (low ? kQuadMark : 0u),
				corners(sky, light, links)});
		}
	}
};

// 気候で変わる草の色。草の画像に掛ける。
inline std::array<float, 3> GrassTint(float temperature, float humidity, bool foliage) noexcept {
	const float dry = SmoothStep(0.5f, 0.15f, humidity) * SmoothStep(-0.2f, 0.4f, temperature), cold = SmoothStep(0.0f, -0.6f, temperature), lush = SmoothStep(0.55f, 0.85f, humidity) * SmoothStep(0.1f, 0.6f, temperature);
	std::array<float, 3> color{1.0f, 1.0f, 1.0f};
	const auto mix = [&](std::array<float, 3> to, float amount){ for(std::size_t k = 0; k < 3; ++k) color[k] = Lerp(color[k], to[k], amount); };
	mix(foliage ? std::array{1.25f, 1.05f, 0.7f} : std::array{1.75f, 1.2f, 0.75f}, dry);
	mix({0.88f, 0.9f, 1.05f}, cold);
	mix({0.78f, 1.02f, 0.7f}, lush * 0.8f);
	return color;
}

// 遠景: 高さと地面のブロックだけの格子と、簡単な形の木。色は描く時に、近くと同じ画像の平均から出す。
struct FarVertex {
	float height = 0.0f;
	float water = -1000.0f;                 // 水面。無ければ地面より下
	std::uint32_t ground = 0, foliage = 0;  // 気候で決まる色の倍率 (rgb、2 倍まで)
	std::uint32_t ids = 0;                  // 地面のブロック | 木の葉のブロック << 8 | 葉の割合 << 16 | 気温 << 24 (PackClimate)
};
struct FarTree { float x = 0.0f, y = 0.0f, z = 0.0f; std::uint32_t foliage = 0, climate = 0; };      // x, z はタイルの角から。foliage: 色の倍率 | 木の番号 << 24
struct FarTreeShape { float base = 0.0f, top = 1.0f, width[3]{}, trunk = 0.0f; std::uint32_t leaf = 0, wood = 0; };   // 葉を上下 3 段に分けた幅
struct FarTile { std::vector<FarVertex> points; std::vector<FarTree> trees; };
inline constexpr int kFarCells = 64, kFarSide = kFarCells + 3;    // 外側に 1 列ずつ (法線用)
inline constexpr int kFarTreeStep = 8;                            // これより荒いタイルでは、木を地面の色と高さに混ぜる

inline std::uint32_t PackTint(const std::array<float, 3>& color) noexcept {
	const auto byte = [](float value){ return static_cast<std::uint32_t>(Saturate(value * 0.5f) * 255.0f + 0.5f); };
	return byte(color[0]) | byte(color[1]) << 8 | byte(color[2]) << 16;
}

// 気温 -1..1 → 0..255
inline std::uint32_t PackClimate(float temperature) noexcept { return static_cast<std::uint32_t>(Saturate(temperature * 0.5f + 0.5f) * 255.0f + 0.5f); }

inline FarTreeShape MakeFarTreeShape(const Rules& rules, const Pattern& pattern){
	FarTreeShape shape;
	std::map<BlockId, int> leaves, woods;
	for(const Cell& id : pattern.cells) if(id != kKeep && id != kAir) ++(rules.Of(id).shape == BlockShape::Leaves ? leaves : woods)[id];
	const auto most = [](const std::map<BlockId, int>& counts){ BlockId best = kAir; int count = 0; for(const auto& [id, n] : counts) if(n > count){ best = id; count = n; } return best; };
	const std::map<BlockId, int>& body = leaves.empty() ? woods : leaves;
	shape.leaf = most(body);
	shape.wood = most(woods);
	std::vector<int> count(static_cast<std::size_t>(pattern.height), 0), wood(count);
	int low = pattern.height, high = 0;
	for(int y = 0; y < pattern.height; ++y) for(int z = 0; z < pattern.depth; ++z) for(int x = 0; x < pattern.width; ++x){
		const BlockId id = pattern.At(x, y, z);
		if(id == kKeep || id == kAir) continue;
		if(body.contains(id)){ ++count[static_cast<std::size_t>(y)]; low = (std::min)(low, y); high = (std::max)(high, y + 1); }
		if(woods.contains(id)) ++wood[static_cast<std::size_t>(y)];
	}
	if(low >= high) return shape;
	shape.base = static_cast<float>(low - pattern.sink);
	shape.top = static_cast<float>(high - pattern.sink);
	for(int part = 0; part < 3; ++part){
		const int from = low + (high - low) * part / 3, to = (std::max)(low + (high - low) * (part + 1) / 3, from + 1);
		float sum = 0.0f;
		for(int y = from; y < to && y < high; ++y) sum += std::sqrt(static_cast<float>(count[static_cast<std::size_t>(y)]));
		shape.width[part] = (std::max)(sum / static_cast<float>(to - from) * 1.06f, 1.0f);
	}
	shape.trunk = std::sqrt(static_cast<float>(wood[static_cast<std::size_t>((std::min)(pattern.sink, pattern.height - 1))]));
	return shape;
}

inline FarTile BuildFarTile(const World& world, int x0, int z0, int step){
	const Rules& rules = world.GetRules();
	const std::vector<TerrainColumn> region = world.Land().Region(x0 - step, z0 - step, kFarSide, kFarSide, step, step >= 8);
	FarTile made;
	made.points.resize(region.size());
	std::vector<std::uint8_t> biomes(region.size());
	for(std::size_t n = 0; n < region.size(); ++n){
		const TerrainColumn& column = region[n];
		const double x = x0 + (static_cast<int>(n) % kFarSide - 1) * static_cast<double>(step), z = z0 + (static_cast<int>(n) / kFarSide - 1) * static_cast<double>(step);
		const int index = world.BiomeOf(column, x, z);
		biomes[n] = static_cast<std::uint8_t>(index);
		const Biome& biome = rules.biomes[static_cast<std::size_t>(index)];
		BlockId ground = biome.cliff && column.slope > biome.cliffSlope ? biome.cliff : biome.layers.back().block;
		if(ground == rules.stone) ground = world.StoneFar(x, column.height - 1.0f, z);
		float cover = 0.0f, lift = 0.0f;
		BlockId leaf = kAir;
		if(!biome.trees.empty() && biome.treeDensity > 0.3f && column.slope < 1.1f && !column.HasWater()){
			// 荒いタイルの森は、こずえの高さまで盛り上げて葉の色を混ぜる。細かいタイルでは木を立てるので、間に見える分だけ。
			const Pattern& tree = rules.patterns[static_cast<std::size_t>(biome.trees[0])];
			for(auto id = tree.cells.rbegin(); id != tree.cells.rend() && leaf == kAir; ++id) if(*id != kKeep) leaf = *id;
			cover = Saturate(biome.treeDensity * 0.16f) * SmoothStep(-0.5f, 0.1f, Noise(world.Seed(76), x / 42.0, z / 42.0) + 0.35f * Noise(world.Seed(77), x / 9.0, z / 9.0));
			if(step > kFarTreeStep) lift = cover * static_cast<float>(tree.height) * 0.6f;
			else cover *= 0.35f;
		}
		if(column.HasWater() && world.Frozen(column, x, z)){
			const float surface = std::floor(column.water) - 0.3f;
			made.points[n] = {surface, surface - 5.0f, 0, 0, rules.ice | PackClimate(column.temperature) << 24};
			continue;
		}
		// ブロックの上面は高さの切り捨てなので、1 m 下げて、近くのチャンクの下へ隠れるようにする。
		made.points[n] = {column.height - 1.0f + lift, column.HasWater() ? world.WaterSurface(column) : column.height - 6.0f,
			PackTint(GrassTint(column.temperature, column.humidity, false)), PackTint(GrassTint(column.temperature, column.humidity, true)),
			ground | static_cast<std::uint32_t>(leaf) << 8 | static_cast<std::uint32_t>(cover * 255.0f + 0.5f) << 16 | PackClimate(column.temperature) << 24};
	}
	if(step > kFarTreeStep) return made;

	const int perChunk = kChunk / step, chunks = kFarCells / perChunk;
	for(int cz = 0; cz < chunks; ++cz) for(int cx = 0; cx < chunks; ++cx){
		const auto at = [&](int x, int z){ return static_cast<std::size_t>((cz * perChunk + z + 1) * kFarSide + cx * perChunk + x + 1); };
		std::vector<int> here;
		for(int z = 0; z < perChunk; ++z) for(int x = 0; x < perChunk; ++x) if(const int biome = biomes[at(x, z)]; std::find(here.begin(), here.end(), biome) == here.end()) here.push_back(biome);
		world.EachTree(x0 / kChunk + cx, z0 / kChunk + cz, here, [&](int x, int z){ return static_cast<int>(biomes[at(x / step, z / step)]); }, [&](int x, int z, int pattern){
			const std::size_t corner = at(x / step, z / step);
			const TerrainColumn& land = region[corner];
			if(land.HasWater() || land.slope > 1.1f || rules.patterns[static_cast<std::size_t>(pattern)].positionType != "ground") return;
			const float u = static_cast<float>(x % step) / static_cast<float>(step), v = static_cast<float>(z % step) / static_cast<float>(step);
			const float height = Lerp(Lerp(land.height, region[corner + 1].height, u), Lerp(region[corner + kFarSide].height, region[corner + kFarSide + 1].height, u), v);
			made.trees.push_back({static_cast<float>(cx * kChunk + x) + 0.5f, std::floor(height), static_cast<float>(cz * kChunk + z) + 0.5f, made.points[corner].foliage | static_cast<std::uint32_t>(pattern & 255) << 24, PackClimate(land.temperature)});
		});
	}
	return made;
}

} // namespace voxel
