// =======================================================================
//
// GrassScatter.h
//
// 草の生える場所を決める計算 (GPU も Scene も知らない。Tests/GrassScatterSmokeTest.cpp)。
//
//   Field : 正方形の区画を真上から見た升目。地面の一番上の高さと傾きを覚え、上に載った物の升目を塞ぐ。
//   Scatter: 塞がれていない升目に、毎回同じ並びで草を撒く。
//
// 物は「地面から clearance までの高さを横切る所」だけを塞ぐので、木の枝の下や橋の下には生え、
// 道・建物・幹・岩の下には生えない。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace grass {

struct Point { float x = 0.0f, y = 0.0f, z = 0.0f; };

// GPU へ渡す 1 本 (Grass.hlsli の GrassBlade)。
struct Blade {
	Point position;
	uint32_t shape = 0;    // 8 bit ずつ: 地面の法線 x, z (snorm)、向き、大きさ
	uint32_t look = 0;     // 下位 16 bit: 並び順 (0..1)、次の 8 bit: 色のゆらぎ、上位 8 bit: 倒れ具合
};
static_assert(sizeof(Blade) == 20);

class Field {
public:
	Field(float minX, float minZ, float size, int cells)
		: m_minX(minX), m_minZ(minZ), m_size(size), m_cells(cells), m_step(size / static_cast<float>(cells)),
		m_ground(static_cast<size_t>(cells) * cells, Cell{}), m_low(m_ground.size(), kNone), m_high(m_ground.size(), -kNone){}

	void AddGround(const Point& a, const Point& b, const Point& c){
		Rasterize(a, b, c, [&](size_t index, float y, const Point& normal){
			Cell& cell = m_ground[index];
			if(cell.valid && y <= cell.y) return;
			cell.y = y;
			cell.normal = normal;
			cell.valid = true;
			m_hasGround = true;
		});
	}

	// 1 つの物の三角形を全部 AddBlocker してから EndBlocker を呼ぶ (上下の面の間を中身とみなす)。
	void AddBlocker(const Point& a, const Point& b, const Point& c){
		Rasterize(a, b, c, [&](size_t index, float y, const Point&){
			m_low[index] = (std::min)(m_low[index], y);
			m_high[index] = (std::max)(m_high[index], y);
			m_touched = true;
		});
	}
	void EndBlocker(float clearance){
		if(!m_touched) return;
		for(size_t i = 0; i < m_ground.size(); ++i){
			if(m_ground[i].valid && m_high[i] > m_ground[i].y + 0.005f && m_low[i] < m_ground[i].y + clearance) m_ground[i].blocked = true;
			m_low[i] = kNone;
			m_high[i] = -kNone;
		}
		m_touched = false;
	}

	bool HasGround() const { return m_hasGround; }

	// density は 1 平方 m の本数。minNormalY より傾いた面には生えない。結果は「近くだけ密にする」ため、
	// 前から順に取っても区画全体に散らばる並びになっている。
	std::vector<Blade> Scatter(float density, float minNormalY, uint32_t seed) const {
		std::vector<Blade> blades;
		if(!m_hasGround || density <= 0.0f) return blades;
		const uint32_t wanted = static_cast<uint32_t>((std::min)(density * m_size * m_size, 65535.0f));
		uint32_t state = Hash(seed ^ Hash(static_cast<uint32_t>(static_cast<int32_t>(std::floor(m_minX)))
			^ Hash(static_cast<uint32_t>(static_cast<int32_t>(std::floor(m_minZ))))));
		const float shiftX = Unit(state), shiftZ = Unit(state);
		blades.reserve(wanted);
		for(uint32_t i = 0; i < wanted; ++i){
			// R2 列: 途中までの本数でも偏らない。少しずらして規則正しさを消す。
			const float u = Fraction(shiftX + static_cast<float>(Fraction64(0.7548776662466927 * i)) + (Unit(state) - 0.5f) * 0.02f);
			const float v = Fraction(shiftZ + static_cast<float>(Fraction64(0.5698402909980532 * i)) + (Unit(state) - 0.5f) * 0.02f);
			const uint32_t traits = Next(state);
			const int cx = (std::min)(static_cast<int>(u * m_cells), m_cells - 1), cz = (std::min)(static_cast<int>(v * m_cells), m_cells - 1);
			const Cell& cell = At(cx, cz);
			if(!cell.valid || cell.normal.y < minNormalY || Blocked(cx, cz)) continue;
			const float x = m_minX + u * m_size, z = m_minZ + v * m_size;
			const float dx = x - CenterX(cx), dz = z - CenterZ(cz);
			Blade blade;
			blade.position = { x, cell.y - (cell.normal.x * dx + cell.normal.z * dz) / cell.normal.y, z };
			blade.shape = Snorm8(cell.normal.x) | Snorm8(cell.normal.z) << 8 | (traits & 0xffu) << 16 | (traits >> 8 & 0xffu) << 24;
			blade.look = static_cast<uint32_t>(static_cast<float>(i) / wanted * 65535.0f) | (traits >> 16 & 0xffu) << 16 | (traits >> 24) << 24;
			blades.push_back(blade);
		}
		return blades;
	}

	float LowestGround() const { return Extreme(false); }
	float HighestGround() const { return Extreme(true); }

private:
	static constexpr float kNone = (std::numeric_limits<float>::max)();
	struct Cell {
		float y = 0.0f;
		Point normal{ 0.0f, 1.0f, 0.0f };
		bool valid = false;
		bool blocked = false;
	};

	const Cell& At(int x, int z) const { return m_ground[static_cast<size_t>(z) * m_cells + x]; }
	float CenterX(int x) const { return m_minX + (x + 0.5f) * m_step; }
	float CenterZ(int z) const { return m_minZ + (z + 0.5f) * m_step; }

	// 隣の升目も見る: 葉の幅のぶん、道や壁の縁から離す。
	bool Blocked(int x, int z) const {
		for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx){
			const int nx = x + dx, nz = z + dz;
			if(nx >= 0 && nz >= 0 && nx < m_cells && nz < m_cells && At(nx, nz).blocked) return true;
		}
		return false;
	}

	float Extreme(bool highest) const {
		float result = highest ? -kNone : kNone;
		for(const Cell& cell : m_ground) if(cell.valid) result = highest ? (std::max)(result, cell.y) : (std::min)(result, cell.y);
		return result;
	}

	template<typename Write>
	void Rasterize(const Point& a, const Point& b, const Point& c, Write&& write){
		const float lowX = (std::min)({ a.x, b.x, c.x }), highX = (std::max)({ a.x, b.x, c.x });
		const float lowZ = (std::min)({ a.z, b.z, c.z }), highZ = (std::max)({ a.z, b.z, c.z });
		if(highX < m_minX || lowX > m_minX + m_size || highZ < m_minZ || lowZ > m_minZ + m_size) return;
		const float area = (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
		if(std::fabs(area) < 1.0e-9f) return;   // 真横を向いた面
		Point normal{ (b.y - a.y) * (c.z - a.z) - (b.z - a.z) * (c.y - a.y), (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z),
			(b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) };
		const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z) * (normal.y < 0.0f ? -1.0f : 1.0f);
		normal = { normal.x / length, normal.y / length, normal.z / length };
		const auto cell = [&](float value, float origin){ return static_cast<int>(std::clamp((value - origin) / m_step, 0.0f, static_cast<float>(m_cells - 1))); };
		const int x0 = cell(lowX, m_minX), x1 = cell(highX, m_minX), z0 = cell(lowZ, m_minZ), z1 = cell(highZ, m_minZ);
		for(int z = z0; z <= z1; ++z) for(int x = x0; x <= x1; ++x){
			const float px = CenterX(x), pz = CenterZ(z);
			const float wb = ((px - a.x) * (c.z - a.z) - (c.x - a.x) * (pz - a.z)) / area;
			const float wc = ((b.x - a.x) * (pz - a.z) - (px - a.x) * (b.z - a.z)) / area;
			if(wb < -1.0e-5f || wc < -1.0e-5f || wb + wc > 1.00001f) continue;
			write(static_cast<size_t>(z) * m_cells + x, a.y + wb * (b.y - a.y) + wc * (c.y - a.y), normal);
		}
	}

	static uint32_t Hash(uint32_t value){
		value = (value ^ 61u) ^ (value >> 16);
		value *= 9u;
		value ^= value >> 4;
		value *= 0x27d4eb2du;
		return value ^ (value >> 15);
	}
	static uint32_t Next(uint32_t& state){ state += 0x9e3779b9u; return Hash(state); }
	static float Unit(uint32_t& state){ return static_cast<float>(Next(state) >> 8) / 16777216.0f; }
	static float Fraction(float value){ return (std::min)(value - std::floor(value), 0.999999f); }
	static double Fraction64(double value){ return value - std::floor(value); }
	static uint32_t Snorm8(float value){ return static_cast<uint32_t>(static_cast<int32_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 127.0f)) + 128) & 0xffu; }

	float m_minX, m_minZ, m_size;
	int m_cells;
	float m_step;
	std::vector<Cell> m_ground;
	std::vector<float> m_low, m_high;
	bool m_hasGround = false, m_touched = false;
};

} // namespace grass
