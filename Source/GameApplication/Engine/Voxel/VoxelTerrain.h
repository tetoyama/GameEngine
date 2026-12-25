// =======================================================================
//
// VoxelTerrain.h
//
// 地面の高さ・川・気候 (std のみ)。どの座標も周りだけを見て決まるので、チャンクを作る順に左右されない。
//
//   1. 大陸      : 外洋に大陸が浮かぶ。深海 → 大陸棚 → 海岸 (砂浜か海食崖) → 平野 → 高原
//   2. プレート  : 動く向きの違う板がぶつかる境目に沿って山脈が盛り上がる
//   3. 川        : 大まかな高さの一番低い隣へ流れる網の目。上流の広さで川幅と谷が広がり、必ず下って海か湖に着く。
//                  平らな下流では何本にも分かれてまた合わさり、河口は三角州、硬い岩の地方では峡谷と滝になる
//   4. 侵食      : 斜面を下る向きに大きな谷筋を刻んだ後、区画ごとに雨粒を流して土を削り、ふもとに積もらせ、急すぎる崖を崩す。
//                  隣の区画と重なる帯をなめらかに混ぜるので、継ぎ目は出ない
//   5. 気候      : 南北 (z) が緯度。赤道から極へ寒くなり、赤道と中緯度に雨が多く、緯度 25 度あたりは乾く。
//                  風は低緯度と極で東から、中緯度で西から。海から来た風が雨を運び、山を越えると乾く
//
// 1 単位 = 1 ブロック = 1 m。
//
// =======================================================================
#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "VoxelNoise.h"

namespace voxel {

struct TerrainSettings {
	std::uint64_t seed = 1;
	float seaLevel = 112.0f;
	float topLevel = 2000.0f;            // 山頂はこれを超えない
	int bottomLevel = -256;              // 奈落。これより下へは掘れない
	int deepLevel = 40;                  // これより下は深い所の岩
	float continentScale = 11000.0f;     // 大陸と大陸の間隔 (m)
	float landAmount = 0.0f;             // 大きいほど陸が増える (-0.5..0.5)
	float poleDistance = 20000.0f;       // 赤道から極まで (m)
	float originLatitude = 42.0f;        // z = 0 の緯度 (度)。+z が北
	float plateScale = 3600.0f;          // 山脈と山脈の間隔 (m)
	float mountainHeight = 230.0f;       // 山脈の高さ (m)
	float hillHeight = 26.0f;
	float erosion = 1.0f;                // 谷筋の深さ
	float riverSpacing = 360.0f;         // 川の網の目 (m)
	float riverWidth = 1.0f;
	float climateScale = 4200.0f;
	float temperature = 0.0f;            // 全体を暖かく / 寒く (-1..1)
	float humidity = 0.0f;
};

struct TerrainColumn {
	float height = 0.0f;         // 地面の高さ
	float water = -1.0e9f;       // 水面の高さ (水が無ければ地面より下)
	float river = 0.0f;          // 0..1。川の中で 1、岸で 0 へ
	float mountain = 0.0f;       // 0..1。山脈らしさ
	float soil = 0.0f;           // 侵食で積もった土の厚さ (m)。負なら削られて岩が出ている
	float hard = 0.0f;           // 0..1。硬い岩の地方 (崖・段丘・峡谷)
	float bank = 0.0f;           // 0..1。川と湖の谷の中。1 = 水辺
	float temperature = 0.0f;    // -1 (氷) .. 1 (砂漠)
	float humidity = 0.0f;       // 0..1
	float slope = 0.0f;          // 高さの変化 / 1 m
	bool HasWater() const noexcept { return water > height; }
};

class Terrain {
public:
	explicit Terrain(const TerrainSettings& settings = {}) : m_settings(settings){}
	Terrain(const Terrain&) = delete;
	Terrain& operator=(const Terrain&) = delete;

	const TerrainSettings& Settings() const noexcept { return m_settings; }

	// 緯度 (度。北が正)。極を越えると反対側を赤道へ戻る。
	float Latitude(double z) const noexcept {
		double degrees = std::fmod(m_settings.originLatitude + z * 90.0 / m_settings.poleDistance + 90.0, 360.0);
		if(degrees < 0.0) degrees += 360.0;
		return static_cast<float>(degrees <= 180.0 ? degrees - 90.0 : 270.0 - degrees);
	}
	// 経度 (度。東が正)。気候には使わない。
	float LandMass(double x, double z) const { return Continent(x, z); }   // 1 = 大陸の奥、0 = 海岸、-1 = 外洋
	float Longitude(double x) const noexcept {
		double degrees = std::fmod(x * 90.0 / m_settings.poleDistance + 180.0, 360.0);
		if(degrees < 0.0) degrees += 360.0;
		return static_cast<float>(degrees - 180.0);
	}

	TerrainColumn Sample(double x, double z) const { return Region(x, z, 1, 1, 1.0).front(); }

	// (x, z) から step おきに columns × rows 本。まとめて頼むほど速い。
	// rough: 雨粒の侵食を省く。遠くの景色と地図用で、数 m ずれるがずっと速い。
	std::vector<TerrainColumn> Region(double x, double z, int columns, int rows, double step, bool rough = false) const {
		const int wide = columns + 2;
		std::vector<TerrainColumn> all(static_cast<std::size_t>(wide) * (rows + 2));
		for(int row = 0; row < rows + 2; ++row) for(int column = 0; column < wide; ++column){
			all[static_cast<std::size_t>(row) * wide + column] = Ground(x + (column - 1) * step, z + (row - 1) * step, rough);
		}
		std::vector<TerrainColumn> result(static_cast<std::size_t>(columns) * rows);
		for(int row = 0; row < rows; ++row) for(int column = 0; column < columns; ++column){
			const TerrainColumn* at = &all[static_cast<std::size_t>(row + 1) * wide + column + 1];
			TerrainColumn& out = result[static_cast<std::size_t>(row) * columns + column] = *at;
			const float dx = at[1].height - at[-1].height, dz = at[wide].height - at[-wide].height;
			out.slope = std::sqrt(dx * dx + dz * dz) / static_cast<float>(2.0 * step);
			Climate(x + column * step, z + row * step, out);
		}
		return result;
	}

private:
	enum : std::uint64_t { kContinent = 11, kWarp = 23, kPlate = 37, kHill = 53, kPeak = 71, kNode = 89, kMeander = 97, kGully = 113, kHeat = 131, kRain = 149, kRough = 167 };
	std::uint64_t Seed(std::uint64_t what) const noexcept { return Mix(m_settings.seed * 0x9e3779b97f4a7c15ull + what); }

	struct Macro { float height = 0.0f, mountain = 0.0f, hard = 0.0f; };   // height は海面から

	// ---- 1. 大陸 ----
	static float ContinentHeight(float c) noexcept {
		static constexpr float kPoints[][2] = {{-1.0f, -98}, {-0.5f, -84}, {-0.27f, -62}, {-0.2f, -34}, {-0.07f, -16}, {-0.015f, -4}, {0.012f, 2.5f}, {0.1f, 10}, {0.25f, 24}, {0.5f, 52}, {1.0f, 80}};
		if(c <= kPoints[0][0]) return kPoints[0][1];
		for(std::size_t index = 1; index < std::size(kPoints); ++index){
			if(c > kPoints[index][0]) continue;
			const float t = (c - kPoints[index - 1][0]) / (kPoints[index][0] - kPoints[index - 1][0]);
			return Lerp(kPoints[index - 1][1], kPoints[index][1], t);
		}
		return kPoints[std::size(kPoints) - 1][1];
	}
	// 1 = 大陸の真ん中、0 = 海岸、-1 = 外洋。
	float Continent(double x, double z) const {
		const double scale = 1.0 / m_settings.continentScale;
		// 大きなうねりと細かいうねりで引き伸ばし、丸い形と格子の並びを崩す。
		const double px = x * scale + 0.62 * Fbm(Seed(kWarp), x * scale * 0.55, z * scale * 0.55, 2) + 0.2 * Fbm(Seed(kWarp) + 1, x * scale * 2.3, z * scale * 2.3, 4) + 0.5;
		const double pz = z * scale + 0.62 * Fbm(Seed(kWarp) + 2, x * scale * 0.55, z * scale * 0.55, 2) + 0.2 * Fbm(Seed(kWarp) + 3, x * scale * 2.3, z * scale * 2.3, 4) + 0.5;
		const auto cx = static_cast<std::int64_t>(std::floor(px)), cz = static_cast<std::int64_t>(std::floor(pz));
		// 陸のかたまり。大小の差が大きく、無い升もある。近い物どうしは溶け合って大きな大陸になる。
		float sum = 0.0f;
		for(int dz = -2; dz <= 2; ++dz) for(int dx = -2; dx <= 2; ++dx){
			Random random(Hash(Seed(kContinent), cx + dx, cz + dz));
			if(!random.Chance(0.62f)) continue;
			const float ox = static_cast<float>(static_cast<double>(cx + dx) + random.Value() - px), oz = static_cast<float>(static_cast<double>(cz + dz) + random.Value() - pz);
			const float size = random.Value(), radius = 0.13f + 0.72f * size * size * size;
			const float angle = random.Value() * 3.1415927f, stretch = random.Range(0.42f, 1.0f);
			const float along = ox * std::cos(angle) + oz * std::sin(angle), across = (oz * std::cos(angle) - ox * std::sin(angle)) / stretch;
			sum += std::exp(5.0f * ((std::max)(1.0f - std::sqrt(along * along + across * across) / radius, -2.0f) * (std::min)(radius / 0.32f, 1.0f)));
		}
		const float mass = (std::clamp)(std::log(sum + 0.0067f) / 5.0f, -1.0f, 1.0f);
		// 始まりの場所の近くには必ず陸がある。
		const double home = (x * x + z * z) * scale * scale;
		float shape = mass * 0.72f + m_settings.landAmount + 0.09f + 0.55f * static_cast<float>(std::exp(-home * 9.0))
			+ 0.26f * Fbm(Seed(kContinent) + 5, x * scale * 0.7, z * scale * 0.7, 2)      // 広い外洋と、陸の多い側
			+ 0.44f * Fbm(Seed(kContinent) + 3, px * 2.4, pz * 2.4, 5, 0.52f);            // 半島・内海・地峡
		shape = (std::clamp)(shape, -1.0f, 1.0f);
		// 岬と入り江。ノイズが強い海岸と、なめらかな砂浜の海岸がある。
		const float rugged = 0.35f + 0.65f * SmoothStep(-0.2f, 0.3f, Noise(Seed(kContinent) + 9, x / 2100.0, z / 2100.0));
		return shape + 0.11f * rugged * Fbm(Seed(kContinent) + 8, x / 460.0, z / 460.0, 3);
	}

	// ---- 2. プレート ----
	// 近くの板どうしの重みの積は、境目で大きく、板の中で 0。ぶつかる速さを掛けて足すと、つなぎ目の無い山脈になる。
	float Uplift(double x, double z) const {
		const double scale = 1.0 / m_settings.plateScale;
		const double px = x * scale + 0.16 * Fbm(Seed(kPlate) + 2, x / 1300.0, z / 1300.0, 4);
		const double pz = z * scale + 0.16 * Fbm(Seed(kPlate) + 3, x / 1300.0, z / 1300.0, 4);
		const auto cx = static_cast<std::int64_t>(std::floor(px)), cz = static_cast<std::int64_t>(std::floor(pz));
		struct Plate { float x, z, mx, mz, weight; } plates[9];
		float total = 0.0f, nearest = 1.0e9f;
		int count = 0;
		for(int dz = -1; dz <= 1; ++dz) for(int dx = -1; dx <= 1; ++dx){
			Random random(Hash(Seed(kPlate), cx + dx, cz + dz));
			Plate& plate = plates[count++];
			plate.x = static_cast<float>(static_cast<double>(cx + dx) + 0.15 + 0.7 * random.Value() - px);
			plate.z = static_cast<float>(static_cast<double>(cz + dz) + 0.15 + 0.7 * random.Value() - pz);
			const float angle = random.Value() * 6.2831853f, speed = random.Range(0.4f, 1.0f);
			plate.mx = std::cos(angle) * speed;
			plate.mz = std::sin(angle) * speed;
			plate.weight = plate.x * plate.x + plate.z * plate.z;
			nearest = (std::min)(nearest, plate.weight);
		}
		for(Plate& plate : plates){ plate.weight = std::exp(-(plate.weight - nearest) * 6.0f); total += plate.weight; }
		float uplift = 0.0f;
		for(int a = 0; a < 9; ++a) for(int b = a + 1; b < 9; ++b){
			const float both = 4.0f * plates[a].weight * plates[b].weight / (total * total);
			if(both < 1.0e-4f) continue;
			float dx = plates[b].x - plates[a].x, dz = plates[b].z - plates[a].z;
			const float inverse = 1.0f / (std::max)(std::sqrt(dx * dx + dz * dz), 1.0e-4f);
			dx *= inverse; dz *= inverse;
			const float closing = (plates[a].mx - plates[b].mx) * dx + (plates[a].mz - plates[b].mz) * dz;
			uplift += both * (std::max)(closing + 0.15f, 0.0f);
		}
		return uplift;
	}

	Macro MacroAt(double x, double z) const {
		const float continent = Continent(x, z);
		Macro macro;
		const float inland = SmoothStep(-0.05f, 0.16f, continent);
		// 山脈の途中にも峠と切れ目を作る。
		const float broken = 0.72f + 0.55f * Fbm(Seed(kPeak) + 5, x / 1500.0, z / 1500.0, 2);
		macro.mountain = Saturate(SmoothStep(0.12f, 0.85f, Uplift(x, z) * broken) * inland);
		// 海の底でぶつかった所には、海溝の横に火山島の列ができる。
		const float arc = SmoothStep(0.45f, 1.05f, Uplift(x, z)) * (1.0f - inland) * SmoothStep(-0.05f, 0.35f, Noise(Seed(kPeak) + 9, x / 520.0, z / 520.0));
		macro.hard = SmoothStep(0.08f, 0.3f, Noise(Seed(kRough) + 11, x / 1900.0, z / 1900.0) + 0.25f * Noise(Seed(kRough) + 12, x / 450.0, z / 450.0));
		macro.height = ContinentHeight(continent) + arc * 105.0f;
		macro.height += macro.mountain * m_settings.mountainHeight * 0.42f;
		macro.height += inland * m_settings.hillHeight * 0.55f * Fbm(Seed(kHill), x / 900.0, z / 900.0, 2);
		return macro;
	}

	// 大まかな値はゆるやかなので、16 m おきの格子で 1 度だけ計算して間をつなぐ。
	static constexpr int kMacroStep = 16, kMacroTile = 32, kMacroSide = kMacroTile + 3;
	struct MacroTile { std::array<Macro, kMacroSide * kMacroSide> at; };
	Macro Coarse(double x, double z) const {
		constexpr double size = kMacroStep * kMacroTile;
		const auto tx = static_cast<std::int64_t>(std::floor(x / size)), tz = static_cast<std::int64_t>(std::floor(z / size));
		const std::shared_ptr<const MacroTile> tile = m_macro.Get(tx, tz, [&]{
			auto made = std::make_shared<MacroTile>();
			for(int row = 0; row < kMacroSide; ++row) for(int column = 0; column < kMacroSide; ++column){
				made->at[static_cast<std::size_t>(row * kMacroSide + column)] =
					MacroAt(static_cast<double>(tx) * size + (column - 1) * kMacroStep, static_cast<double>(tz) * size + (row - 1) * kMacroStep);
			}
			return made;
		});
		// 4 × 4 点でつなぐ。2 × 2 点だと傾きが升目ごとに折れて、侵食が縞になる。
		const float u = static_cast<float>((x - static_cast<double>(tx) * size) / kMacroStep) + 1.0f, v = static_cast<float>((z - static_cast<double>(tz) * size) / kMacroStep) + 1.0f;
		const int column = (std::min)(static_cast<int>(u), kMacroTile), row = (std::min)(static_cast<int>(v), kMacroTile);
		const std::array<float, 4> wu = Spline(u - static_cast<float>(column)), wv = Spline(v - static_cast<float>(row));
		Macro result;
		for(int j = 0; j < 4; ++j) for(int i = 0; i < 4; ++i){
			const Macro& at = tile->at[static_cast<std::size_t>((row + j - 1) * kMacroSide + column + i - 1)];
			const float weight = wu[static_cast<std::size_t>(i)] * wv[static_cast<std::size_t>(j)];
			result.height += at.height * weight;
			result.mountain += at.mountain * weight;
			result.hard += at.hard * weight;
		}
		return result;
	}
	static std::array<float, 4> Spline(float t) noexcept {
		const float s = 1.0f - t, t2 = t * t, t3 = t2 * t;
		return {s * s * s / 6.0f, (3.0f * t3 - 6.0f * t2 + 4.0f) / 6.0f, (-3.0f * t3 + 3.0f * t2 + 3.0f * t + 1.0f) / 6.0f, t3 / 6.0f};
	}

	// ---- 3. 川 ----
	static constexpr int kRiverTile = 16, kRiverReach = 14;   // 14 節先の上流までを数える
	struct RiverNode { float x = 0, z = 0, height = 0, flow = 0; int to = -1; };   // to: 隣の番号 (0..8)、-1 = くぼ地
	struct RiverTile { std::array<RiverNode, kRiverTile * kRiverTile> at; };
	struct Rivers {
		float blend = 0.0f;      // 1 = 川の高さにそろえる
		float ground = 0.0f;     // そろえる先の高さ
		float level = -1.0e9f;   // 水面
		float wet = 0.0f;        // 川の中か
		float shore = 0.0f, hold = 0.0f;   // 岸の一番低い高さと、それを守る強さ (水際で 1)
	};

	std::shared_ptr<const RiverTile> RiverTileAt(std::int64_t tx, std::int64_t tz) const {
		return m_rivers.Get(tx, tz, [&]{
			constexpr int side = kRiverTile + 2 * (kRiverReach + 1);
			const auto index = [](int column, int row){ return static_cast<std::size_t>(row * side + column); };
			std::vector<RiverNode> nodes(static_cast<std::size_t>(side) * side);
			for(int row = 0; row < side; ++row) for(int column = 0; column < side; ++column){
				const std::int64_t gx = tx * kRiverTile + column - kRiverReach - 1, gz = tz * kRiverTile + row - kRiverReach - 1;
				Random random(Hash(Seed(kNode), gx, gz));
				RiverNode& node = nodes[index(column, row)];
				node.x = static_cast<float>((static_cast<double>(gx) + 0.12 + 0.76 * random.Value()) * m_settings.riverSpacing);
				node.z = static_cast<float>((static_cast<double>(gz) + 0.12 + 0.76 * random.Value()) * m_settings.riverSpacing);
				node.height = MacroAt(node.x, node.z).height;     // Coarse だと 16 km 四方の格子を全部作ってしまう
			}
			// 一番低い隣へ流す。坂の急さで選ばないので、流れどうしが交わらない。
			for(int row = 1; row + 1 < side; ++row) for(int column = 1; column + 1 < side; ++column){
				RiverNode& node = nodes[index(column, row)];
				float lowest = node.height;
				for(int next = 0; next < 9; ++next){
					const RiverNode& other = nodes[index(column + next % 3 - 1, row + next / 3 - 1)];
					if(other.height < lowest){ lowest = other.height; node.to = next; }
				}
			}
			std::vector<float> flow(nodes.size(), 0.0f);
			for(int row = 1; row + 1 < side; ++row) for(int column = 1; column + 1 < side; ++column){
				int c = column, r = row;
				for(int step = 0; step <= kRiverReach; ++step){
					flow[index(c, r)] += 1.0f;
					const int to = nodes[index(c, r)].to;
					if(to < 0 || nodes[index(c, r)].height < 0.0f) break;
					c += to % 3 - 1;
					r += to / 3 - 1;
					if(c < 1 || r < 1 || c + 1 >= side || r + 1 >= side) break;
				}
			}
			auto made = std::make_shared<RiverTile>();
			for(int row = 0; row < kRiverTile; ++row) for(int column = 0; column < kRiverTile; ++column){
				const std::size_t from = index(column + kRiverReach + 1, row + kRiverReach + 1);
				RiverNode node = nodes[from];
				node.flow = flow[from];
				made->at[static_cast<std::size_t>(row * kRiverTile + column)] = node;
			}
			return made;
		});
	}

	Rivers FindRivers(double x, double z) const {
		// 川を曲がりくねらせる。
		const double qx = x + 78.0 * Noise(Seed(kMeander), x / 230.0, z / 230.0) + 17.0 * Noise(Seed(kMeander) + 1, x / 62.0, z / 62.0);
		const double qz = z + 78.0 * Noise(Seed(kMeander) + 2, x / 230.0, z / 230.0) + 17.0 * Noise(Seed(kMeander) + 3, x / 62.0, z / 62.0);
		// 分かれた流れ: 同じ川を別の曲がり方で引くと、離れてはまた合わさる。
		const float splitX = Noise(Seed(kMeander) + 4, x / 120.0, z / 120.0), splitZ = Noise(Seed(kMeander) + 5, x / 120.0, z / 120.0);
		const auto cx = static_cast<std::int64_t>(std::floor(qx / m_settings.riverSpacing)), cz = static_cast<std::int64_t>(std::floor(qz / m_settings.riverSpacing));
		std::array<RiverNode, 49> nodes;
		std::shared_ptr<const RiverTile> tile;
		std::int64_t atX = 0, atZ = 0;
		for(int row = 0; row < 7; ++row) for(int column = 0; column < 7; ++column){
			const std::int64_t gx = cx + column - 3, gz = cz + row - 3;
			const std::int64_t tx = Floor(gx, kRiverTile), tz = Floor(gz, kRiverTile);
			if(!tile || tx != atX || tz != atZ){ tile = RiverTileAt(tx, tz); atX = tx; atZ = tz; }
			nodes[static_cast<std::size_t>(row * 7 + column)] = tile->at[static_cast<std::size_t>((gz - tz * kRiverTile) * kRiverTile + gx - tx * kRiverTile)];
		}

		// 流れ出る先の無いくぼ地 = 湖。湖でなければ 0。
		const auto lake = [&](const RiverNode& node){ return node.to < 0 && node.flow >= 3.0f && node.height >= 2.0f ? (std::min)(38.0f + node.flow * 5.0f, m_settings.riverSpacing * 0.42f) : 0.0f; };
		Rivers result;
		float weightSum = 0.0f, groundSum = 0.0f, lakeLevel = -1.0e9f, lakeEdge = 1.0f;
		const Macro macro = Coarse(x, z);   // 山の中ほど谷を広く開き、硬い岩では狭い峡谷にする
		const float opening = (1.0f + 2.2f * macro.mountain) * Lerp(1.0f, 0.42f, macro.hard * SmoothStep(8.0f, 25.0f, macro.height));
		const auto add = [&](float distance, float width, float valley, float level, float depth, float strength){
			const float edge = distance / width;
			valley *= opening;
			const float blend = (1.0f - SmoothStep(width, width + valley, distance)) * strength;
			if(blend <= 0.0f) return;
			// 水面のブロックの段 (level の切り捨て) より、岸は必ず高い。水際から 6 m かけて、なだらかに上がる。
			const float shore = std::floor(level) + 0.05f, beyond = distance - width * 1.12f;
			const float ground = edge < 1.0f ? level - depth * (1.0f - edge * edge) - 0.4f
				: (std::max)(level - 0.4f + 1.6f * SmoothStep(0.0f, 6.0f, distance - width), shore) + (std::min)((distance - width) * 0.05f, 2.5f);
			// ほかの川や湖と混ざって低くなった所も、水際では水面より下げない。
			if(edge >= 1.0f && strength > 0.6f && beyond < 14.0f){
				const float hold = 1.0f - SmoothStep(1.5f, 14.0f, beyond);
				if(shore > result.shore || result.hold <= 0.0f) result.shore = shore;
				result.hold = (std::max)(result.hold, hold);
			}
			const float weight = blend * blend * blend * blend;
			weightSum += weight;
			groundSum += ground * weight;
			result.blend = (std::max)(result.blend, blend);
			if(edge < 1.12f && strength > 0.6f && level > result.level){
				result.level = level;
				result.wet = Saturate((1.12f - edge) * 4.0f);
			}
		};
		for(int row = 1; row < 6; ++row) for(int column = 1; column < 6; ++column){
			const RiverNode& from = nodes[static_cast<std::size_t>(row * 7 + column)];
			if(from.height < -6.0f) continue;
			if(from.to < 0){
				const float radius = lake(from);
				if(radius <= 0.0f) continue;
				const float dx = static_cast<float>(from.x - qx), dz = static_cast<float>(from.z - qz), distance = std::sqrt(dx * dx + dz * dz);
				add(distance, radius, 90.0f, m_settings.seaLevel + from.height, 6.0f + radius * 0.09f, 1.0f);
				if(distance < radius * 1.1f){ lakeLevel = m_settings.seaLevel + from.height; lakeEdge = distance / radius; }
				continue;
			}
			if(from.flow < 2.0f) continue;
			const RiverNode& to = nodes[static_cast<std::size_t>((row + from.to / 3 - 1) * 7 + column + from.to % 3 - 1)];
			const float ex = to.x - from.x, ez = to.z - from.z;
			// 平らな下流は 3 本に分かれ、河口に近いほど広がる。
			const float low = 1.0f - SmoothStep(6.0f, 22.0f, (std::max)(from.height, to.height));
			const float delta = 1.0f - SmoothStep(0.0f, 7.0f, to.height);
			const int channels = low > 0.05f && from.flow >= 5.0f ? 3 : 1;
			for(int channel = 0; channel < channels; ++channel){
				const float spread = channel == 0 ? 0.0f : (channel == 1 ? 1.0f : -1.0f) * low * (55.0f + 60.0f * delta);
				const float px = static_cast<float>(qx - from.x) + spread * splitX, pz = static_cast<float>(qz - from.z) + spread * splitZ;
				const float t = Saturate((px * ex + pz * ez) / (std::max)(ex * ex + ez * ez, 1.0f));
				const float dx = px - ex * t, dz = pz - ez * t;
				const float flow = Lerp(from.flow, (std::max)(to.flow, from.flow), t);
				const float width = (1.8f + 1.5f * std::sqrt(flow)) * m_settings.riverWidth * (channel == 0 ? 1.0f : 0.62f);
				// 硬い岩では、段になって落ちる = 滝。
				// 湖へ入る川は、岸に着くまでに湖面の高さへ下りる。
				const float length = std::sqrt(ex * ex + ez * ez), along = Saturate(t * length / (std::max)(length - lake(to) * 1.25f, length * 0.2f));
				const float fall = Lerp(along, SmoothStep(0.47f, 0.53f, along), SmoothStep(0.5f, 0.8f, Coarse(from.x, from.z).hard));
				const float level = m_settings.seaLevel + (std::max)(Lerp(from.height, to.height, fall), 0.0f);
				add(std::sqrt(dx * dx + dz * dz), width, 26.0f + 9.0f * std::sqrt(flow), level, 1.6f + 0.55f * std::sqrt(flow), SmoothStep(2.0f, 3.0f, flow));   // 水源は浅いくぼみから始まる
			}
		}
		if(weightSum > 0.0f) result.ground = groundSum / weightSum;
		if(lakeLevel > 0.0f){       // 湖を横切る川も、湖の水面にそろえる
			result.level = lakeLevel;
			if(lakeEdge < 0.96f) result.ground = (std::min)(result.ground, lakeLevel - 1.5f);
		}
		return result;
	}

	// ---- 4. 侵食 ----
	// 斜面を下る向きの溝を大きい順に重ねる。次の段は、前の段で刻んだ溝の斜面を下るので、枝分かれした谷筋になる。
	float Erode(double x, double z, float slopeX, float slopeZ, float strength) const {
		float sum = 0.0f;
		float cell = 170.0f, mask = 1.0f;
		for(int octave = 0; octave < 3; ++octave){
			const float steep = std::sqrt(slopeX * slopeX + slopeZ * slopeZ);
			const float inverse = 1.0f / (std::max)(steep, 1.0e-4f);
			const float sideX = -slopeZ * inverse, sideZ = slopeX * inverse;   // 溝を横切る向き
			const double px = x / cell, pz = z / cell;
			const double fx = std::floor(px), fz = std::floor(pz);
			float cosine = 0.0f, sine = 0.0f, total = 0.0f;
			for(int dz = -1; dz <= 2; ++dz) for(int dx = -1; dx <= 2; ++dx){
				const std::uint64_t hash = Hash(Seed(kGully) + static_cast<std::uint64_t>(octave), static_cast<std::int64_t>(fx) + dx, static_cast<std::int64_t>(fz) + dz);
				const float ox = static_cast<float>(px - fx) - static_cast<float>(dx) - 0.5f * (Unit(hash) - 0.5f);
				const float oz = static_cast<float>(pz - fz) - static_cast<float>(dz) - 0.5f * (Unit(hash << 24) - 0.5f);
				const float weight = (std::max)(std::exp(-2.0f * (ox * ox + oz * oz)) - 0.0111f, 0.0f);
				const float wave = (ox * sideX + oz * sideZ) * 6.2831853f * 0.72f;
				cosine += std::cos(wave) * weight;
				sine += std::sin(wave) * weight;
				total += weight;
			}
			cosine /= total;
			sine /= total;
			const float length = (std::max)(std::sqrt(cosine * cosine + sine * sine), 0.35f);
			cosine /= length;
			sine /= length;
			// 平らな所と、前の段の尾根・谷底では刻まない。
			const float active = mask * SmoothStep(0.06f, 0.45f, steep);
			const float amplitude = strength * cell * 0.095f;
			sum += (cosine - 0.35f) * amplitude * active;

			const float push = -sine * amplitude * active * 6.2831853f * 0.72f / cell * 1.4f;
			slopeX += sideX * push;
			slopeZ += sideZ * push;
			mask *= Saturate(std::abs(sine) * 1.6f);
			cell *= 0.5f;
		}
		return sum;
	}

	// 川と谷筋の無い、なめらかな山と丘 (海面から)。
	float Shape(double x, double z, const Macro& macro) const {
		const double wx = x + 70.0 * Noise(Seed(kWarp) + 7, x / 380.0, z / 380.0), wz = z + 70.0 * Noise(Seed(kWarp) + 8, x / 380.0, z / 380.0);
		const float land = SmoothStep(-4.0f, 14.0f, macro.height);
		float height = macro.height;
		if(macro.mountain > 0.001f){
			const float peak = Ridged(Seed(kPeak), wx / 1150.0, wz / 1150.0, 4);
			height += macro.mountain * m_settings.mountainHeight * 1.25f * peak * peak * 1.25f;
		}
		// 平野・丘・起伏の強い丘陵が、地方ごとに変わる。
		const float region = SmoothStep(-0.3f, 0.4f, Noise(Seed(kHill) + 2, x / 1500.0, z / 1500.0));
		const float hill = Fbm(Seed(kHill) + 1, wx / 260.0, wz / 260.0, 4) + 0.3f;
		const float ridge = Ridged(Seed(kHill) + 4, wx / 520.0, wz / 520.0, 3);
		height += land * m_settings.hillHeight * (1.0f - 0.5f * macro.mountain) * ((std::max)(hill, 0.0f) * (0.35f + 1.1f * region) + 1.5f * ridge * ridge * region);
		// 硬い岩の地方: 海岸は切り立ち、内陸は地層の段が残る。
		if(macro.hard > 0.01f && land > 0.0f){
			height += macro.hard * 24.0f * SmoothStep(2.6f, 3.6f, macro.height + 0.7f * Noise(Seed(kRough) + 13, x / 40.0, z / 40.0)) * (1.0f - SmoothStep(14.0f, 45.0f, macro.height));
			const float layer = 17.0f + 5.0f * Noise(Seed(kRough) + 14, x / 1400.0, z / 1400.0);
			const float wavy = height + 5.0f * Noise(Seed(kRough) + 15, x / 130.0, z / 130.0);
			const float step = std::floor(wavy / layer), part = wavy / layer - step;
			const float terraced = (step + 0.22f * part + 0.78f * SmoothStep(0.62f, 0.86f, part)) * layer;
			height = Lerp(height, terraced - (wavy - height), macro.hard * SmoothStep(12.0f, 30.0f, height) * (1.0f - 0.6f * macro.mountain));
		}
		if(height > 300.0f) height = 300.0f + 130.0f * (1.0f - std::exp((300.0f - height) / 130.0f));
		if(macro.height < 0.0f) height += 5.0f * Fbm(Seed(kHill) + 3, x / 210.0, z / 210.0, 3) * SmoothStep(-4.0f, -30.0f, macro.height);
		return height;
	}

	// 雨粒を流す前の区画。1 升 2 m、中身は 512 m 四方で、周りに 64 m ずつ余分に計算する。
	static constexpr int kCell = 2, kCore = 256, kMargin = 32, kSide = kCore + 2 * kMargin, kFade = 14;
	struct ErosionTile { std::vector<float> height, soil; };

	std::shared_ptr<const ErosionTile> ErosionAt(std::int64_t tx, std::int64_t tz) const {
		return m_erosion.Get(tx, tz, [&]{
			const std::int64_t left = tx * kCore - kMargin, top = tz * kCore - kMargin;   // 升目の番号
			// もとの形はなめらかなので、4 m おきに計算してから細かくする。
			constexpr int half = kSide / 2 + 3;
			std::vector<float> coarse(static_cast<std::size_t>(half) * half), shape(coarse.size());
			constexpr double step = 2.0 * kCell;
			const auto at = [](int column, int row){ return static_cast<std::size_t>(row) * half + column; };
			const auto worldX = [&](int column){ return static_cast<double>(left) * kCell + (column - 1) * step; };
			const auto worldZ = [&](int row){ return static_cast<double>(top) * kCell + (row - 1) * step; };
			for(int row = 0; row < half; ++row) for(int column = 0; column < half; ++column) shape[at(column, row)] = Shape(worldX(column), worldZ(row), Coarse(worldX(column), worldZ(row)));
			for(int row = 0; row < half; ++row) for(int column = 0; column < half; ++column){
				const Macro macro = Coarse(worldX(column), worldZ(row));
				float height = shape[at(column, row)];
				const float relief = (0.1f + 0.9f * macro.mountain) * SmoothStep(0.0f, 16.0f, macro.height) * m_settings.erosion;
				if(relief > 0.01f){
					const int c0 = (std::max)(column - 1, 0), c1 = (std::min)(column + 1, half - 1), r0 = (std::max)(row - 1, 0), r1 = (std::min)(row + 1, half - 1);
					height += Erode(worldX(column), worldZ(row), (shape[at(c1, row)] - shape[at(c0, row)]) / static_cast<float>((c1 - c0) * step),
						(shape[at(column, r1)] - shape[at(column, r0)]) / static_cast<float>((r1 - r0) * step), relief);
				}
				coarse[at(column, row)] = height;
			}
			auto made = std::make_shared<ErosionTile>();
			std::vector<float>& height = made->height;
			height.resize(static_cast<std::size_t>(kSide) * kSide);
			for(int row = 0; row < kSide; ++row) for(int column = 0; column < kSide; ++column){
				const std::array<float, 4> wu = Spline((column & 1) * 0.5f), wv = Spline((row & 1) * 0.5f);
				float value = 0.0f;
				for(int j = 0; j < 4; ++j) for(int i = 0; i < 4; ++i) value += coarse[at(column / 2 + i, row / 2 + j)] * wu[static_cast<std::size_t>(i)] * wv[static_cast<std::size_t>(j)];
				const double x = static_cast<double>(left + column) * kCell, z = static_cast<double>(top + row) * kCell;
				height[static_cast<std::size_t>(row) * kSide + column] = value + 1.6f * Fbm(Seed(kRough), x / 44.0, z / 44.0, 3) * SmoothStep(-20.0f, 6.0f, value);
			}
			const std::vector<float> before = height;
			Rain(height, left, top);
			Slump(height, left, top);
			made->soil.resize(height.size());
			for(std::size_t index = 0; index < height.size(); ++index) made->soil[index] = height[index] - before[index];
			return made;
		});
	}

	// 雨粒: 低い方へ流れ、速いほど土を運べる。運べる分より少なければ地面を削り、多ければ置いていく。
	void Rain(std::vector<float>& height, std::int64_t left, std::int64_t top) const {
		if(m_settings.erosion <= 0.0f) return;
		constexpr int block = 4, waves = 14, life = 44;
		constexpr float inertia = 0.06f, capacityScale = 5.0f, evaporate = 0.022f, deposit = 0.28f;
		const float erode = 0.32f * m_settings.erosion;
		for(int wave = 0; wave < waves; ++wave) for(int blockZ = 0; blockZ < kSide / block; ++blockZ) for(int blockX = 0; blockX < kSide / block; ++blockX){
			// 降る場所は世界の座標で決まる。隣の区画でも、重なる帯には同じ雨が降る。
			Random random(Hash(Seed(kRain) + 77 + static_cast<std::uint64_t>(wave), Floor(left, block) + blockX, Floor(top, block) + blockZ));
			float x = static_cast<float>(blockX * block) + random.Value() * block, z = static_cast<float>(blockZ * block) + random.Value() * block;
			float dirX = 0.0f, dirZ = 0.0f, speed = 1.0f, water = 1.0f, load = 0.0f;
			for(int step = 0; step < life; ++step){
				const int cx = static_cast<int>(x), cz = static_cast<int>(z);
				if(cx < 2 || cz < 2 || cx >= kSide - 3 || cz >= kSide - 3) break;
				const float u = x - static_cast<float>(cx), v = z - static_cast<float>(cz);
				float* at = &height[static_cast<std::size_t>(cz) * kSide + cx];
				const float h00 = at[0], h10 = at[1], h01 = at[kSide], h11 = at[kSide + 1];
				const float here = Lerp(Lerp(h00, h10, u), Lerp(h01, h11, u), v);
				if(here < -3.0f) break;   // 海
				dirX = dirX * inertia - Lerp(h10 - h00, h11 - h01, v) * (1.0f - inertia);
				dirZ = dirZ * inertia - Lerp(h01 - h00, h11 - h10, u) * (1.0f - inertia);
				const float length = std::sqrt(dirX * dirX + dirZ * dirZ);
				if(length < 1.0e-5f) break;
				dirX /= length;
				dirZ /= length;
				const float nx = x + dirX, nz = z + dirZ;
				const int ncx = static_cast<int>(nx), ncz = static_cast<int>(nz);
				const float nu = nx - static_cast<float>(ncx), nv = nz - static_cast<float>(ncz);
				const float* next = &height[static_cast<std::size_t>(ncz) * kSide + ncx];
				const float delta = Lerp(Lerp(next[0], next[1], nu), Lerp(next[kSide], next[kSide + 1], nu), nv) - here;
				const float capacity = (std::max)(-delta, 0.01f) * speed * water * capacityScale;
				if(delta > 0.0f || load > capacity){
					const float put = delta > 0.0f ? (std::min)(delta, load) : (load - capacity) * deposit;
					load -= put;
					at[0] += put * (1.0f - u) * (1.0f - v);
					at[1] += put * u * (1.0f - v);
					at[kSide] += put * (1.0f - u) * v;
					at[kSide + 1] += put * u * v;
				}
				else{
					const float take = (std::min)((capacity - load) * erode, -delta);
					load += take;
					// 周り 3 × 3 升を広く削る。1 点だけ削ると針のような穴になる。
					static constexpr float kBrush[3] = {0.25f, 0.5f, 0.25f};
					float* centre = &height[static_cast<std::size_t>(v < 0.5f ? cz : cz + 1) * kSide + (u < 0.5f ? cx : cx + 1)];
					for(int j = -1; j <= 1; ++j) for(int i = -1; i <= 1; ++i) centre[j * kSide + i] -= take * kBrush[i + 1] * kBrush[j + 1];
				}
				speed = (std::min)(std::sqrt((std::max)(speed * speed - delta * 1.6f, 0.02f)), 7.0f);
				water *= 1.0f - evaporate;
				x = nx;
				z = nz;
			}
		}
	}

	// 崖崩れ: 積もっていられる角度より急な所の土を、低い隣へ落とす。硬い岩の地方では急な崖が残る。
	void Slump(std::vector<float>& height, std::int64_t left, std::int64_t top) const {
		std::vector<float> limit(height.size());
		for(int row = 0; row < kSide; ++row) for(int column = 0; column < kSide; ++column){
			const float hard = SmoothStep(0.1f, 0.45f, Noise(Seed(kRough) + 5, static_cast<double>(left + column) / 90.0, static_cast<double>(top + row) / 90.0));
			const float region = Coarse(static_cast<double>(left + column) * kCell, static_cast<double>(top + row) * kCell).hard;
			limit[static_cast<std::size_t>(row) * kSide + column] = Lerp(0.95f, 6.0f, (std::max)(0.3f * hard, region)) * kCell;
		}
		std::vector<float> move(height.size());
		for(int pass = 0; pass < 24; ++pass){
			std::fill(move.begin(), move.end(), 0.0f);
			for(int row = 1; row + 1 < kSide; ++row) for(int column = 1; column + 1 < kSide; ++column){
				const std::size_t from = static_cast<std::size_t>(row) * kSide + column;
				for(const int next : {1, -1, kSide, -kSide}){
					const std::size_t to = from + static_cast<std::size_t>(static_cast<std::ptrdiff_t>(next));
					const float over = height[from] - height[to] - limit[from];
					if(over <= 0.0f) continue;
					move[from] -= over * 0.18f;
					move[to] += over * 0.18f;
				}
			}
			for(std::size_t index = 0; index < height.size(); ++index) height[index] += move[index];
		}
	}

	// 侵食した高さ (海面から) と土の厚さ。区画の境目では両方の区画を混ぜる。
	void Eroded(double x, double z, float& height, float& soil) const {
		const double px = x / kCell, pz = z / kCell;
		const auto tx = static_cast<std::int64_t>(std::floor(px / kCore)), tz = static_cast<std::int64_t>(std::floor(pz / kCore));
		const float u = static_cast<float>(px - static_cast<double>(tx * kCore)), v = static_cast<float>(pz - static_cast<double>(tz * kCore));
		const auto side = [](float at, int& other){   // 隣の区画と、その重み
			if(at < kFade){ other = -1; return 1.0f - SmoothStep(-1.0f, 1.0f, at / kFade); }
			if(at > kCore - kFade){ other = 1; return 1.0f - SmoothStep(-1.0f, 1.0f, (kCore - at) / kFade); }
			other = 0;
			return 0.0f;
		};
		int otherX = 0, otherZ = 0;
		const float wx = side(u, otherX), wz = side(v, otherZ);
		height = soil = 0.0f;
		for(int j = 0; j < (otherZ ? 2 : 1); ++j) for(int i = 0; i < (otherX ? 2 : 1); ++i){
			const float weight = (i ? wx : 1.0f - wx) * (j ? wz : 1.0f - wz);
			if(weight <= 0.0f) continue;
			const int dx = i ? otherX : 0, dz = j ? otherZ : 0;
			const std::shared_ptr<const ErosionTile> tile = ErosionAt(tx + dx, tz + dz);
			const float gx = u - static_cast<float>(dx * kCore) + kMargin, gz = v - static_cast<float>(dz * kCore) + kMargin;
			const int column = static_cast<int>(gx), row = static_cast<int>(gz);
			const std::array<float, 4> wu = Spline(gx - static_cast<float>(column)), wv = Spline(gz - static_cast<float>(row));
			for(int b = 0; b < 4; ++b) for(int a = 0; a < 4; ++a){
				const std::size_t index = static_cast<std::size_t>(row + b - 1) * kSide + column + a - 1;
				const float share = weight * wu[static_cast<std::size_t>(a)] * wv[static_cast<std::size_t>(b)];
				height += tile->height[index] * share;
				soil += tile->soil[index] * share;
			}
		}
	}

	TerrainColumn Ground(double x, double z, bool rough) const {
		TerrainColumn column;
		const Rivers rivers = FindRivers(x, z);
		const Macro macro = Coarse(x, z);
		float height = 0.0f;
		if(rough){
			height = Shape(x, z, macro);
			const float relief = (0.1f + 0.9f * macro.mountain) * SmoothStep(0.0f, 16.0f, macro.height) * m_settings.erosion;
			if(relief > 0.05f){
				constexpr double step = 6.0;
				const float slopeX = (Shape(x + step, z, macro) - height) / static_cast<float>(step), slopeZ = (Shape(x, z + step, macro) - height) / static_cast<float>(step);
				height += Erode(x, z, slopeX, slopeZ, relief);
			}
		}
		else Eroded(x, z, height, column.soil);
		height += m_settings.seaLevel;
		if(rivers.blend > 0.0f){
			// 海の近くでは掘るだけにして、海の中に土手を作らない。
			const float bank = SmoothStep(1.0f, 7.0f, rivers.ground - m_settings.seaLevel);
			height = Lerp(height, Lerp((std::min)(height, rivers.ground), rivers.ground, bank), rivers.blend);
			const float dry = SmoothStep(-3.0f, 0.0f, height - m_settings.seaLevel);      // 海底は上げない
			if(rivers.wet <= 0.0f && rivers.hold > 0.0f && height < rivers.shore) height = Lerp(height, rivers.shore, rivers.hold * dry);
		}
		column.height = height;
		column.soil *= 1.0f - rivers.blend;
		column.height = (std::min)(column.height, m_settings.topLevel);
		column.mountain = macro.mountain;
		column.hard = macro.hard;
		column.bank = rivers.blend;
		column.water = m_settings.seaLevel;
		if(rivers.wet > 0.0f){
			column.water = (std::max)(column.water, rivers.level);
			column.river = rivers.wet;
		}
		return column;
	}

	// ---- 5. 気候 ----
	// 風が海から運ぶ湿り気 (0..1) を、128 m おきに求めて間をつなぐ。
	static constexpr int kRainStep = 128, kRainTile = 16;
	struct RainTile { std::array<float, (kRainTile + 1) * (kRainTile + 1)> at; };
	float Moisture(double x, double z) const {
		constexpr double size = kRainStep * kRainTile;
		const auto tx = static_cast<std::int64_t>(std::floor(x / size)), tz = static_cast<std::int64_t>(std::floor(z / size));
		const std::shared_ptr<const RainTile> tile = m_rain.Get(tx, tz, [&]{
			auto made = std::make_shared<RainTile>();
			for(int row = 0; row <= kRainTile; ++row) for(int column = 0; column <= kRainTile; ++column){
				const double px = static_cast<double>(tx) * size + column * kRainStep, pz = static_cast<double>(tz) * size + row * kRainStep;
				// 貿易風は東から、偏西風は西から、極の風は東から。境目では弱い。
				const float latitude = std::abs(Latitude(pz));
				const float west = SmoothStep(26.0f, 36.0f, latitude) * (1.0f - SmoothStep(58.0f, 68.0f, latitude));
				float wet = 0.0f;
				for(int side = 0; side < 2; ++side){
					const float share = side == 0 ? west : 1.0f - west;
					if(share <= 0.0f) continue;
					const double from = side == 0 ? -1.0 : 1.0;
					// 遠い所から風と一緒に進む。海で湿り、陸で雨を落とし、山で大きく落とす。
					float carried = 0.6f;
					for(const double distance : {5200.0, 3900.0, 2900.0, 2100.0, 1500.0, 1000.0, 600.0, 300.0, 0.0}){
						const Macro macro = MacroAt(px + from * distance, pz + distance * 0.15);
						if(macro.height < 0.0f) carried += (1.0f - carried) * 0.62f;
						else carried *= 0.86f - 0.42f * macro.mountain;
					}
					wet += carried * share;
				}
				made->at[static_cast<std::size_t>(row * (kRainTile + 1) + column)] = wet;
			}
			return made;
		});
		const float u = static_cast<float>((x - static_cast<double>(tx) * size) / kRainStep), v = static_cast<float>((z - static_cast<double>(tz) * size) / kRainStep);
		const int column = (std::min)(static_cast<int>(u), kRainTile - 1), row = (std::min)(static_cast<int>(v), kRainTile - 1);
		const float* at = &tile->at[static_cast<std::size_t>(row * (kRainTile + 1) + column)];
		const float s = SmoothStep(0.0f, 1.0f, u - static_cast<float>(column)), t = SmoothStep(0.0f, 1.0f, v - static_cast<float>(row));
		return Lerp(Lerp(at[0], at[1], s), Lerp(at[kRainTile + 1], at[kRainTile + 2], s), t);
	}

	void Climate(double x, double z, TerrainColumn& column) const {
		const double scale = 1.0 / m_settings.climateScale;
		const float above = (std::max)(column.height - m_settings.seaLevel, 0.0f);
		// 気候の帯の境目をくねらせる。
		const float latitude = std::abs(Latitude(z + 1700.0 * Fbm(Seed(kHeat) + 1, x * scale * 0.8, z * scale * 0.8, 3)));
		const float heat = 0.92f - 1.72f * std::pow(latitude / 90.0f, 1.55f);
		column.temperature = (std::clamp)(heat + 0.32f * Fbm(Seed(kHeat), x * scale, z * scale, 3, 0.4f) + m_settings.temperature - above * 0.0038f, -1.0f, 1.0f);
		const auto band = [&](float centre, float width){ const float d = (latitude - centre) / width; return std::exp(-d * d); };
		const float belt = 0.34f * band(0.0f, 13.0f) - 0.36f * band(25.0f, 9.0f) + 0.16f * band(50.0f, 14.0f) - 0.12f * band(90.0f, 18.0f);
		column.humidity = Saturate(0.12f + 0.66f * Moisture(x, z) + belt + 0.3f * Fbm(Seed(kRain), x * scale * 1.5, z * scale * 1.5, 3, 0.4f) + 0.12f * column.river + m_settings.humidity);
	}

	static std::int64_t Floor(std::int64_t value, std::int64_t size) noexcept { return value >= 0 ? value / size : -((-value + size - 1) / size); }

	// 作った格子の置き場。古い物から捨てる。同時に 2 回作られても値は同じ。
	template<typename Tile>
	class TileCache {
	public:
		template<typename Make>
		std::shared_ptr<const Tile> Get(std::int64_t x, std::int64_t z, Make&& make) const {
			struct Last { const void* owner = nullptr; std::uint64_t id = 0; std::int64_t x = 0, z = 0; std::shared_ptr<const Tile> tile; };
			thread_local std::array<Last, 4> last;
			Last& slot = last[static_cast<std::size_t>((x & 1) | ((z & 1) << 1))];
			if(slot.tile && slot.owner == this && slot.id == m_id && slot.x == x && slot.z == z) return slot.tile;
			const std::uint64_t key = Hash(7, x, z);
			std::shared_ptr<const Tile> tile;
			{
				std::shared_lock lock(m_mutex);
				if(const auto found = m_tiles.find(key); found != m_tiles.end()) tile = found->second;
			}
			if(!tile){
				tile = make();
				std::unique_lock lock(m_mutex);
				if(m_tiles.size() > 1200) m_tiles.clear();
				m_tiles.emplace(key, tile);
			}
			slot = {this, m_id, x, z, tile};
			return tile;
		}
	private:
		static std::uint64_t NextId(){ static std::atomic<std::uint64_t> next{1}; return next++; }
		std::uint64_t m_id = NextId();
		mutable std::shared_mutex m_mutex;
		mutable std::unordered_map<std::uint64_t, std::shared_ptr<const Tile>> m_tiles;
	};

	TerrainSettings m_settings;
	TileCache<MacroTile> m_macro;
	TileCache<RiverTile> m_rivers;
	TileCache<RainTile> m_rain;
	TileCache<ErosionTile> m_erosion;
};

} // namespace voxel
