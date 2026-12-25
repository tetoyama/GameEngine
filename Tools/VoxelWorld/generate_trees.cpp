// 木の形を作って YAML に書く: generate_trees <Trees.yaml>
// 幹と枝を線で伸ばし、枝先に葉のかたまりを付ける。結果はただの 3 次元の配列なので、手で直してもよい。
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <tuple>

#include "Engine/Voxel/VoxelNoise.h"
using voxel::Random;

struct Tree {
	std::map<std::tuple<int, int, int>, char> cells;   // y, z, x
	std::uint64_t seed;
	explicit Tree(std::uint64_t s) : seed(s){}
	void Put(float x, float y, float z, char id, bool over){
		const std::tuple key{static_cast<int>(std::lround(y)), static_cast<int>(std::lround(z)), static_cast<int>(std::lround(x))};
		if(std::get<0>(key) < 0) return;
		if(over) cells[key] = id; else cells.try_emplace(key, id);
	}
	void Line(float x0, float y0, float z0, float x1, float y1, float z1, char id, float radius = 0.0f){
		const int steps = static_cast<int>(std::ceil((std::max)({std::abs(x1 - x0), std::abs(y1 - y0), std::abs(z1 - z0)}) * 1.5f)) + 1;
		for(int n = 0; n <= steps; ++n){
			const float t = static_cast<float>(n) / static_cast<float>(steps), r = radius * (1.0f - 0.5f * t);
			const int reach = static_cast<int>(std::ceil(r));
			for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx) if(static_cast<float>(dx * dx + dz * dz) <= r * r + 0.01f)
				Put(x0 + (x1 - x0) * t + static_cast<float>(dx), y0 + (y1 - y0) * t, z0 + (z1 - z0) * t + static_cast<float>(dz), id, true);
		}
	}
	// でこぼこの葉のかたまり。
	void Clump(float x, float y, float z, float rx, float ry, char id, float rough = 0.35f){
		const int reach = static_cast<int>(std::ceil((std::max)(rx, ry) * 1.4f));
		for(int dy = -reach; dy <= reach; ++dy) for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx){
			const float ex = static_cast<float>(dx) / rx, ey = static_cast<float>(dy) / ry, ez = static_cast<float>(dz) / rx;
			const float bump = 1.0f + rough * voxel::Noise(seed + 9, (x + static_cast<float>(dx)) / 1.7, (y + static_cast<float>(dy)) / 1.7, (z + static_cast<float>(dz)) / 1.7);
			if(ex * ex + ey * ey + ez * ez < bump * bump) Put(x + static_cast<float>(dx), y + static_cast<float>(dy), z + static_cast<float>(dz), id, false);
		}
	}
};

static std::ofstream out;
static void Write(const std::string& name, const Tree& tree, const std::string& log, const std::string& leaves, float rarity, const char* extra = ""){
	int low[3] = {999, 999, 999}, high[3] = {-999, -999, -999};
	for(const auto& [key, id] : tree.cells){
		const int at[3] = {std::get<0>(key), std::get<1>(key), std::get<2>(key)};
		for(int n = 0; n < 3; ++n){ low[n] = (std::min)(low[n], at[n]); high[n] = (std::max)(high[n], at[n]); }
	}
	// 幹 (0, 0) が真ん中に来るようにそろえる。
	const int rx = (std::max)(high[2], -low[2]), rz = (std::max)(high[1], -low[1]);
	out << "  - name: " << name << "\n    category: tree\n    size: {width: " << rx * 2 + 1 << ", height: " << high[0] + 1 << ", depth: " << rz * 2 + 1 << "}\n    rarity: " << rarity
		<< "\n    rotation: true\n" << extra << "    blocks: [{id: 0, block: air}, {id: 1, block: " << log << "}";
	if(!leaves.empty()) out << ", {id: 2, block: " << leaves << "}";
	out << "]\n    data:\n";
	for(int y = 0; y <= high[0]; ++y){
		out << "      - [";
		for(int z = -rz; z <= rz; ++z){
			out << (z > -rz ? ", \"" : "\"");
			for(int x = -rx; x <= rx; ++x){ const auto found = tree.cells.find({y, z, x}); out << (found == tree.cells.end() ? '0' : found->second); }
			out << '"';
		}
		out << "]\n";
	}
	std::printf("%s %d x %d x %d\n", name.c_str(), rx * 2 + 1, high[0] + 1, rz * 2 + 1);
}

// 枝を広げる広葉樹。
static Tree Broad(std::uint64_t seed, float height, float spread, float thick, int branches, float clump, float flat = 0.75f, float bare = 0.42f){
	Tree tree(seed);
	Random random(seed);
	const float leanX = random.Range(-0.9f, 0.9f), leanZ = random.Range(-0.9f, 0.9f);
	tree.Line(0, 0, 0, leanX, height * 0.85f, leanZ, '1', thick);
	if(thick >= 0.9f) for(int n = 0; n < 4; ++n){ const float a = 1.5708f * static_cast<float>(n) + 0.4f; tree.Line(0, 1.5f, 0, std::cos(a) * 2.2f, 0, std::sin(a) * 2.2f, '1'); }
	const float turn = random.Value() * 6.28f;
	for(int n = 0; n < branches; ++n){
		const float t = bare + (0.95f - bare) * static_cast<float>(n) / static_cast<float>((std::max)(branches - 1, 1));
		const float angle = turn + 2.4f * static_cast<float>(n), length = spread * (1.0f - 0.45f * (t - bare) / (1.0f - bare)) * random.Range(0.75f, 1.1f);
		const float x0 = leanX * t, y0 = height * 0.85f * t, z0 = leanZ * t;
		const float x1 = x0 + std::cos(angle) * length, y1 = y0 + length * random.Range(0.35f, 0.7f), z1 = z0 + std::sin(angle) * length;
		tree.Line(x0, y0, z0, x1, y1, z1, '1');
		tree.Clump(x1, y1 + 0.5f, z1, clump * random.Range(0.85f, 1.15f), clump * flat, '2');
	}
	tree.Clump(leanX, height * 0.93f, leanZ, clump * 1.15f, clump * flat * 1.1f, '2');
	return tree;
}

// 段になった針葉樹。
static Tree Spruce(std::uint64_t seed, float height, float radius, float bare, float thick = 0.0f){
	Tree tree(seed);
	Random random(seed);
	tree.Line(0, 0, 0, 0, height - 2, 0, '1', thick);
	const int top = static_cast<int>(height), bottom = static_cast<int>(height * bare);
	for(int y = bottom; y <= top; ++y){
		const float t = static_cast<float>(y - bottom) / static_cast<float>(top - bottom);
		const int phase = (top - y) % 3;
		float wide = radius * std::pow(1.0f - t, 0.85f) * (phase == 0 ? 0.45f : phase == 1 ? 0.72f : 1.0f) + 0.4f;
		if(y == top) wide = 0.4f;
		const int reach = static_cast<int>(std::ceil(wide)) + 1;
		for(int dz = -reach; dz <= reach; ++dz) for(int dx = -reach; dx <= reach; ++dx){
			const float bump = 1.0f + 0.3f * voxel::Noise(seed, dx / 1.6, y / 1.3, dz / 1.6);
			if(std::sqrt(static_cast<float>(dx * dx + dz * dz)) < wide * bump) tree.Put(static_cast<float>(dx), static_cast<float>(y), static_cast<float>(dz), '2', false);
		}
	}
	return tree;
}

// 平たい傘のアカシア。
static Tree Acacia(std::uint64_t seed, float height, float spread){
	Tree tree(seed);
	Random random(seed);
	const float bend = random.Range(1.0f, 2.2f);
	tree.Line(0, 0, 0, bend, height * 0.5f, 0, '1');
	for(int n = 0; n < 4; ++n){
		const float angle = 1.57f * static_cast<float>(n) + random.Range(-0.4f, 0.4f), length = spread * random.Range(0.6f, 1.0f);
		const float x = bend + std::cos(angle) * length, z = std::sin(angle) * length, y = height * random.Range(0.86f, 1.0f);
		tree.Line(bend, height * 0.5f, 0, x, y, z, '1');
		tree.Clump(x, y + 0.6f, z, spread * 0.72f, 1.05f, '2', 0.2f);
	}
	return tree;
}

static Tree Palm(std::uint64_t seed, float height){
	Tree tree(seed);
	Random random(seed);
	const float lean = random.Range(1.5f, 3.2f);
	for(int n = 0; n < 24; ++n){ const float t = static_cast<float>(n) / 23.0f; tree.Put(lean * t * t, height * t, 0, '1', true); }
	for(int n = 0; n < 8; ++n){
		const float angle = 0.7854f * static_cast<float>(n);
		for(int k = 0; k < 12; ++k){
			const float t = static_cast<float>(k) / 11.0f, r = t * 4.6f;
			tree.Put(lean + std::cos(angle) * r, height + 1.0f + 1.1f * std::sin(t * 2.2f) - t * t * 2.6f, std::sin(angle) * r, '2', false);
		}
	}
	return tree;
}

static Tree Cactus(std::uint64_t seed, int height, int arms){
	Tree tree(seed);
	Random random(seed);
	tree.Line(0, 0, 0, 0, static_cast<float>(height), 0, '1');
	for(int n = 0; n < arms; ++n){
		const float side = n % 2 ? -1.0f : 1.0f, from = static_cast<float>(random.Int(2, height - 2));
		tree.Line(0, from, 0, side * 2, from, 0, '1');
		tree.Line(side * 2, from, 0, side * 2, from + static_cast<float>(random.Int(1, 3)), 0, '1');
	}
	return tree;
}

int main(int argc, char** argv){
	if(argc < 2) return 1;
	out.open(argv[1], std::ios::binary);
	out << "# Tools/VoxelWorld/generate_trees.cpp が作った木の形。手で直してもよいが、作り直すと消える。\ntrees:\n";
	Write("oak_a", Broad(11, 9, 3.4f, 0, 6, 2.4f), "oak_log", "oak_leaves", 8);
	Write("oak_b", Broad(12, 11, 3.9f, 0, 7, 2.5f), "oak_log", "oak_leaves", 7);
	Write("oak_c", Broad(13, 7.5f, 2.8f, 0, 5, 2.2f), "oak_log", "oak_leaves", 7);
	Write("oak_big", Broad(14, 17, 6.6f, 1.0f, 11, 3.1f), "oak_log", "oak_leaves", 2);
	Write("birch_a", Broad(21, 12, 2.1f, 0, 7, 1.8f, 0.95f, 0.45f), "birch_log", "birch_leaves", 5);
	Write("birch_b", Broad(22, 14.5f, 2.3f, 0, 8, 1.8f, 1.0f, 0.42f), "birch_log", "birch_leaves", 5);
	Write("maple_a", Broad(31, 10, 3.6f, 0, 7, 2.6f), "oak_log", "autumn_leaves", 6);
	Write("maple_b", Broad(32, 12.5f, 4.2f, 0, 8, 2.7f), "oak_log", "autumn_leaves", 5);
	Write("cherry_a", Broad(41, 8, 4.4f, 0, 6, 2.6f, 0.62f), "spruce_log", "blossom_leaves", 6);
	Write("cherry_b", Broad(42, 10, 5.2f, 0, 8, 2.7f, 0.6f), "spruce_log", "blossom_leaves", 4);
	Write("swamp_oak", Broad(51, 9.5f, 4.6f, 0.6f, 7, 2.7f, 0.55f), "spruce_log", "oak_leaves", 6);
	Write("spruce_small", Spruce(61, 8, 2.6f, 0.15f), "spruce_log", "spruce_leaves", 5);
	Write("spruce_a", Spruce(62, 14, 3.7f, 0.16f), "spruce_log", "spruce_leaves", 8);
	Write("spruce_b", Spruce(63, 19, 4.3f, 0.2f), "spruce_log", "spruce_leaves", 6);
	Write("spruce_c", Spruce(64, 25, 4.9f, 0.26f, 1.0f), "spruce_log", "spruce_leaves", 2);
	Write("snowy_spruce_a", Spruce(65, 13, 3.6f, 0.14f), "spruce_log", "snowy_leaves", 8);
	Write("snowy_spruce_b", Spruce(66, 18, 4.2f, 0.18f), "spruce_log", "snowy_leaves", 6);
	Write("snowy_spruce_c", Spruce(67, 8, 2.7f, 0.12f), "spruce_log", "snowy_leaves", 4);
	Write("acacia_a", Acacia(71, 8.5f, 4.2f), "oak_log", "oak_leaves", 6);
	Write("acacia_b", Acacia(72, 10.5f, 5.0f), "oak_log", "oak_leaves", 4);
	Write("jungle_a", Broad(81, 21, 5.6f, 0.9f, 9, 3.0f, 0.62f, 0.6f), "oak_log", "oak_leaves", 6);
	Write("jungle_b", Broad(82, 28, 7.2f, 1.2f, 11, 3.4f, 0.6f, 0.64f), "oak_log", "oak_leaves", 3);
	Write("palm_a", Palm(91, 9), "palm_log", "palm_leaves", 3);
	Write("palm_b", Palm(92, 11.5f), "palm_log", "palm_leaves", 3);
	Write("cactus_a", Cactus(95, 5, 2), "cactus", "", 5);
	Write("cactus_b", Cactus(96, 3, 0), "cactus", "", 4);
	return out ? 0 : 1;
}
