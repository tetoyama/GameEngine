// 動きの .glb (骨とアニメーションだけのファイル) を左右反転する。
//   mirror_motion <入力.glb> <出力.glb>
// 左右の骨の名前が ".L" / ".R" で終わること。骨の向きが左右対称でない所は、基準の姿勢から求めたずれで直す。
#include "../../Source/GameApplication/Backends/llama/vendor/nlohmann/json.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using nlohmann::json;

struct Turn { float x = 0, y = 0, z = 0, w = 1; };
Turn operator*(const Turn& a, const Turn& b){
	return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Turn Back(const Turn& q){ return {-q.x, -q.y, -q.z, q.w}; }
Turn Flip(const Turn& q){ return {q.x, -q.y, -q.z, q.w}; }         // 左右 (x) を裏返す

std::string Other(const std::string& name){
	const size_t n = name.size();
	if(n < 2 || name[n - 2] != '.' || (name[n - 1] != 'L' && name[n - 1] != 'R')) return name;
	return name.substr(0, n - 1) + (name[n - 1] == 'L' ? 'R' : 'L');
}

void Mirror(const std::filesystem::path& from, const std::filesystem::path& to){
	std::ifstream input(from, std::ios::binary);
	std::vector<char> file((std::istreambuf_iterator<char>(input)), {});
	uint32_t length = 0, magic = 0;
	if(file.size() < 28) throw std::runtime_error("not a .glb");
	std::memcpy(&magic, file.data(), 4);
	std::memcpy(&length, file.data() + 12, 4);
	if(magic != 0x46546C67u || 28ull + length > file.size()) throw std::runtime_error("not a .glb");
	const json document = json::parse(file.data() + 20, file.data() + 20 + length);
	const size_t binary = 28ull + length;
	const std::vector<char> source = file;

	const json& nodes = document.at("nodes");
	const int count = static_cast<int>(nodes.size());
	std::map<std::string, int> named;
	std::vector<int> parent(count, -1);
	for(int i = 0; i < count; ++i){
		named[nodes[i].value("name", "")] = i;
		if(nodes[i].contains("children")) for(const json& child : nodes[i]["children"]) parent.at(child.get<int>()) = i;
	}
	std::vector<Turn> rest(count), fix(count);
	for(int i = 0; i < count; ++i) for(int at = i; at >= 0; at = parent[at]) if(nodes[at].contains("rotation")){
		const json& r = nodes[at]["rotation"];
		rest[i] = Turn{r[0].get<float>(), r[1].get<float>(), r[2].get<float>(), r[3].get<float>()} * rest[i];
	}
	for(int i = 0; i < count; ++i){
		const std::string name = nodes[i].value("name", "");
		const auto pair = named.find(Other(name));
		if(pair == named.end()) throw std::runtime_error("no other side: " + name);
		if(pair->second != i) fix[i] = Back(Flip(rest[pair->second])) * rest[i];       // 真ん中の骨は、もとの向きのまま裏返せる
	}

	struct Data { size_t at, count, step; };
	const auto data = [&](int index, size_t width){
		const json& accessor = document.at("accessors").at(index);
		const json& view = document.at("bufferViews").at(accessor.at("bufferView").get<int>());
		if(accessor.at("componentType").get<int>() != 5126) throw std::runtime_error("only float keys are supported");
		const Data found{binary + view.value("byteOffset", size_t(0)) + accessor.value("byteOffset", size_t(0)), accessor.at("count").get<size_t>(), view.value("byteStride", width * 4)};
		if(found.count == 0 || found.at + (found.count - 1) * found.step + width * 4 > source.size()) throw std::runtime_error("keys outside the file");
		return found;
	};
	for(const json& animation : document.at("animations")){
		const json& samplers = animation.at("samplers");
		std::map<std::string, const json*> channels;        // 骨の名前 + 種類 → sampler
		const auto key = [&](const json& target, bool other){
			const std::string name = nodes.at(target.at("node").get<int>()).value("name", "");
			return (other ? Other(name) : name) + "/" + target.at("path").get<std::string>();
		};
		for(const json& channel : animation.at("channels")) channels[key(channel.at("target"), false)] = &samplers.at(channel.at("sampler").get<int>());
		for(const json& channel : animation.at("channels")){
			const json& target = channel.at("target");
			const std::string path = target.at("path");
			if(path == "scale") continue;
			const auto pair = channels.find(key(target, true));
			if(pair == channels.end()) throw std::runtime_error("only one side moves: " + key(target, false));
			const json &mine = samplers.at(channel.at("sampler").get<int>()), &theirs = *pair->second;
			const size_t width = path == "rotation" ? 4 : 3;
			const Data out = data(mine.at("output"), width), in = data(theirs.at("output"), width);
			if(out.count != in.count) throw std::runtime_error("the two sides have different keys: " + key(target, false));
			for(size_t i = 0; i < out.count; ++i){
				float value[4] = {};
				std::memcpy(value, source.data() + in.at + i * in.step, width * 4);
				if(width == 4){
					const int node = target.at("node").get<int>();
					Turn turn = Flip({value[0], value[1], value[2], value[3]}) * fix[node];
					if(parent[node] >= 0) turn = Back(fix[parent[node]]) * turn;
					value[0] = turn.x; value[1] = turn.y; value[2] = turn.z; value[3] = turn.w;
				}
				else value[0] = -value[0];
				std::memcpy(file.data() + out.at + i * out.step, value, width * 4);
			}
		}
	}
	std::ofstream output(to, std::ios::binary);
	output.write(file.data(), static_cast<std::streamsize>(file.size()));
	if(!output) throw std::runtime_error("could not write the file");
}
}

int wmain(int count, wchar_t** arguments){
	if(count != 3){ std::puts("mirror_motion <in.glb> <out.glb>"); return 2; }
	try{ Mirror(arguments[1], arguments[2]); }
	catch(const std::exception& error){ std::fprintf(stderr, "mirror_motion: %s\n", error.what()); return 1; }
	std::puts("mirrored");
	return 0;
}
