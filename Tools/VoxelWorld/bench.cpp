// 生成と面作りにかかる時間を測る (1 スレッド)。面の数とブロックのメモリも出す。
//   bench <World.yaml> [x z [列の数の半分]]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "Engine/Voxel/VoxelMesh.h"
using namespace voxel;

int main(int argc, char** argv){
	if(argc < 2) return 1;
	const Rules rules = RulesLoader::LoadFile(argv[1]);
	for(const std::string& error : rules.errors) std::printf("error %s\n", error.c_str());
	const int x = argc > 3 ? CubeOf(std::atoi(argv[2])) : -135, z = argc > 3 ? CubeOf(std::atoi(argv[3])) : 84, half = argc > 4 ? std::atoi(argv[4]) : 8;
	using Clock = std::chrono::steady_clock;
	const auto ms = [](Clock::time_point from){ return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); };

	const World world(rules);
	Clock::time_point start = Clock::now();
	for(int cz = -half - 2; cz <= half + 2; ++cz) for(int cx = -half - 2; cx <= half + 2; ++cx) world.ColumnsAt(x + cx, z + cz);
	const double columns = ms(start);

	std::map<CubeKey, std::shared_ptr<const Cube>> cubes;
	const auto cubeAt = [&](int cx, int cy, int cz){
		std::shared_ptr<const Cube>& cube = cubes[{cx, cy, cz}];
		if(!cube) cube = world.MakeCube(cx, cy, cz);
		return cube;
	};
	std::map<CubeKey, std::shared_ptr<const SkyColumn>> skies;
	std::vector<CubeKey> wanted;
	start = Clock::now();
	for(int cz = -half - 1; cz <= half + 1; ++cz) for(int cx = -half - 1; cx <= half + 1; ++cx){
		skies[{x + cx, 0, z + cz}] = std::make_shared<SkyColumn>(MakeSkyColumn(world.GetRules(), world.Highest(x + cx, z + cz), [&](int cy){ return cubeAt(x + cx, cy, z + cz); }));
	}
	for(int cz = -half; cz <= half; ++cz) for(int cx = -half; cx <= half; ++cx){
		const SkyColumn& sky = *skies[{x + cx, 0, z + cz}];
		for(int cy = (std::min)(CubeOf(world.ColumnsAt(x + cx, z + cz)->lowest - 1), sky.Bottom()); cy < sky.top; ++cy) wanted.push_back({x + cx, cy, z + cz});
	}
	for(const CubeKey& key : wanted) for(int n = 0; n < 27; ++n) cubeAt(key.x + n % 3 - 1, key.y + n / 9 - 1, key.z + n / 3 % 3 - 1);
	const double blocks = ms(start);

	double meshing = 1.0e9, colliding = 1.0e9;
	std::size_t quads[5]{}, triangles = 0;
	Mesher mesher(world.GetRules());
	for(int round = 0; round < 3; ++round){
		for(std::size_t& count : quads) count = 0;
		triangles = 0;
		double mesh = 0.0, collide = 0.0;
		for(const CubeKey& key : wanted){
			Mesher::Neighbours around;
			for(int n = 0; n < 27; ++n) around[static_cast<std::size_t>(n)] = cubeAt(key.x + n % 3 - 1, key.y + n / 9 - 1, key.z + n / 3 % 3 - 1);
			start = Clock::now();
			if(!mesher.Hidden(around)){
				Mesher::Skies sky;
				for(int n = 0; n < 9; ++n) sky[static_cast<std::size_t>(n)] = skies[{key.x + n % 3 - 1, 0, key.z + n / 3 - 1}];
				const ChunkMesh made = mesher.Build(around, sky, key.y);
				quads[0] += made.opaque.size(); quads[1] += made.dark.size(); quads[2] += made.leaves.size(); quads[3] += made.cards.size(); quads[4] += made.water.size();
			}
			mesh += ms(start);
			start = Clock::now();
			std::vector<float> vertices;
			std::vector<std::uint32_t> indices;
			Mesher::Collision(world.GetRules(), around, vertices, indices);
			triangles += indices.size() / 3;
			collide += ms(start);
		}
		meshing = (std::min)(meshing, mesh);
		colliding = (std::min)(colliding, collide);
	}
	std::printf("columns %.3f ms each (%d)\n", columns / ((half * 2 + 5) * (half * 2 + 5)), (half * 2 + 5) * (half * 2 + 5));
	std::printf("blocks  %.3f ms per cube (%zu cubes)\n", blocks / static_cast<double>(cubes.size()), cubes.size());
	std::printf("mesh    %.3f ms per cube (%zu cubes)  collision %.3f ms\n", meshing / static_cast<double>(wanted.size()), wanted.size(), colliding / static_cast<double>(wanted.size()));
	std::printf("quads   opaque %zu dark %zu leaves %zu cards %zu water %zu  triangles %zu\n", quads[0], quads[1], quads[2], quads[3], quads[4], triangles);
	return 0;
}
