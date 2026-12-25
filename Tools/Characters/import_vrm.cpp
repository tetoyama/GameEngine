// =======================================================================
//
// import_vrm.cpp
//
// VRM 1.0 の人型モデルを、見本のキャラクターと同じ骨組みの .glb に直す。
//   import_vrm <入力.vrm> <出力.glb> [身長 m]
//
// 見本の動き (Asset/Model/Characters/Motion) は、骨の名前が同じで、初期姿勢の回転がすべて 0 のモデルに使える。
// そこで、腕と脚を見本の初期姿勢の向きへ曲げた形で網目を焼き直し、骨の名前を揃え、脚の長さが合う大きさにする。
// 身長は、骨組みの上の全体の倍率で合わせる (動きごと大きくなるので、足は地面に着いたまま)。
// 指・髪・飾りの骨は、名前を変えずに残す。表情 (morph target) と揺れものの設定は写さない。
//
//   import_vrm.ps1 が Compile して実行する。
//
// =======================================================================
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

struct V { float x = 0, y = 0, z = 0; };
V operator+(V a, V b){ return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b){ return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float s){ return {a.x * s, a.y * s, a.z * s}; }
float Dot(V a, V b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b){ return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(V a){ return std::sqrt(Dot(a, a)); }
V Unit(V a){ const float n = Length(a); return n > 1e-9f ? a * (1 / n) : V{0, 1, 0}; }

struct Q { float x = 0, y = 0, z = 0, w = 1; };
Q operator*(Q a, Q b){
	return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Q Unit(Q q){ const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return {q.x / n, q.y / n, q.z / n, q.w / n}; }
Q Turn(V axis, float angle){ const V a = Unit(axis) * std::sin(angle / 2); return {a.x, a.y, a.z, std::cos(angle / 2)}; }
V Rotate(Q q, V v){ const V u{q.x, q.y, q.z}; return v + Cross(u, Cross(u, v) + v * q.w) * 2; }
Q Between(V from, V to){
	from = Unit(from); to = Unit(to);
	const V c = Cross(from, to);
	return Unit(Q{c.x, c.y, c.z, 1 + Dot(from, to)});
}

// ---- JSON ----

struct Json {
	enum Kind { Null, Number, Text, List, Object } kind = Null;
	double number = 0;
	std::string text;
	std::vector<Json> list;
	std::map<std::string, Json> object;

	bool Has(const std::string& key) const { return object.count(key) != 0; }
	const Json& operator[](const std::string& key) const { static const Json none; const auto it = object.find(key); return it == object.end() ? none : it->second; }
	const Json& operator[](size_t i) const { if(i >= list.size()) throw std::runtime_error("index out of range"); return list[i]; }
	int Int(int fallback = -1) const { return kind == Number ? static_cast<int>(number) : fallback; }
	float Float(float fallback = 0) const { return kind == Number ? static_cast<float>(number) : fallback; }
};

struct Reader {
	const std::string& s;
	size_t at = 0;
	int depth = 0;
	[[noreturn]] void Fail() const { throw std::runtime_error("broken JSON at " + std::to_string(at)); }
	char Next(){ while(at < s.size() && std::strchr(" \t\r\n", s[at])) ++at; if(at >= s.size()) Fail(); return s[at]; }
	std::string String(){
		if(Next() != '"') Fail();
		std::string out;
		for(++at; at < s.size() && s[at] != '"'; ++at){
			if(s[at] == '\\' && at + 1 < s.size()){ ++at; out += s[at] == 'n' ? '\n' : s[at] == 't' ? '\t' : s[at]; }
			else out += s[at];
		}
		if(at >= s.size()) Fail();
		++at;
		return out;
	}
	Json Value(){
		if(++depth > 200) Fail();
		Json v;
		const char c = Next();
		if(c == '{'){
			v.kind = Json::Object; ++at;
			if(Next() == '}') ++at;
			else for(;;){
				const std::string key = String();
				if(Next() != ':') Fail();
				++at; v.object[key] = Value();
				const char end = Next(); ++at;
				if(end == '}') break;
				if(end != ',') Fail();
			}
		}
		else if(c == '['){
			v.kind = Json::List; ++at;
			if(Next() == ']') ++at;
			else for(;;){
				v.list.push_back(Value());
				const char end = Next(); ++at;
				if(end == ']') break;
				if(end != ',') Fail();
			}
		}
		else if(c == '"'){ v.kind = Json::Text; v.text = String(); }
		else if(s.compare(at, 4, "true") == 0){ v.kind = Json::Number; v.number = 1; at += 4; }
		else if(s.compare(at, 5, "false") == 0){ v.kind = Json::Number; at += 5; }
		else if(s.compare(at, 4, "null") == 0) at += 4;
		else {
			char* end = nullptr;
			v.kind = Json::Number; v.number = std::strtod(s.c_str() + at, &end);
			if(end == s.c_str() + at) Fail();
			at = static_cast<size_t>(end - s.c_str());
		}
		--depth;
		return v;
	}
};

// ---- 読み込み ----

struct Source {
	Json json;
	std::string bin;

	explicit Source(const std::filesystem::path& path){
		std::ifstream file(path, std::ios::binary);
		const std::string all((std::istreambuf_iterator<char>(file)), {});
		const auto word = [&](size_t at){ uint32_t v = 0; if(at + 4 > all.size()) throw std::runtime_error("not a glb file"); std::memcpy(&v, all.data() + at, 4); return static_cast<size_t>(v); };
		if(word(0) != 0x46546C67 || word(4) != 2) throw std::runtime_error("not a glTF 2.0 binary file");
		for(size_t at = 12; at + 8 <= all.size();){
			const size_t size = word(at), type = word(at + 4);
			if(size > all.size() - at - 8) throw std::runtime_error("the file is cut short");
			if(type == 0x4E4F534A){ const std::string text = all.substr(at + 8, size); json = Reader{text}.Value(); }
			else if(type == 0x004E4942 && bin.empty()) bin = all.substr(at + 8, size);
			at += 8 + size;
		}
	}
	std::string View(int index) const {
		const Json& view = json["bufferViews"][static_cast<size_t>(index)];
		const size_t from = static_cast<size_t>(view["byteOffset"].Int(0)), size = static_cast<size_t>(view["byteLength"].Int(0));
		if(from > bin.size() || size > bin.size() - from) throw std::runtime_error("a buffer view is out of range");
		return bin.substr(from, size);
	}
	// 1 要素 width 個の数の並びにして返す。整数は normalized の時だけ 0〜1 に直す。
	std::vector<double> Numbers(int index, size_t width) const {
		const Json& a = json["accessors"][static_cast<size_t>(index)];
		if(a.Has("sparse") || !a.Has("bufferView")) throw std::runtime_error("sparse accessors are not supported");
		const std::string data = View(a["bufferView"].Int());
		const int type = a["componentType"].Int();
		const size_t each = type == 5126 || type == 5125 ? 4 : type == 5123 || type == 5122 ? 2 : 1, count = static_cast<size_t>(a["count"].Int(0));
		const size_t stride = static_cast<size_t>(json["bufferViews"][static_cast<size_t>(a["bufferView"].Int())]["byteStride"].Int(static_cast<int>(each * width)));
		const size_t first = static_cast<size_t>(a["byteOffset"].Int(0));
		if(count && first + stride * (count - 1) + each * width > data.size()) throw std::runtime_error("an accessor is out of range");
		std::vector<double> out;
		out.reserve(count * width);
		for(size_t i = 0; i < count; ++i) for(size_t k = 0; k < width; ++k){
			const char* p = data.data() + first + i * stride + k * each;
			if(type == 5126){ float v; std::memcpy(&v, p, 4); out.push_back(static_cast<double>(v)); }
			else if(type == 5125){ uint32_t v; std::memcpy(&v, p, 4); out.push_back(v); }
			else if(type == 5123){ uint16_t v; std::memcpy(&v, p, 2); out.push_back(a["normalized"].Int(0) ? v / 65535.0 : v); }
			else if(type == 5121){ const uint8_t v = static_cast<uint8_t>(*p); out.push_back(a["normalized"].Int(0) ? v / 255.0 : v); }
			else throw std::runtime_error("unsupported number type");
		}
		return out;
	}
};

// ---- 書き出し ----

std::string Text(float v){ char text[32]; std::snprintf(text, sizeof(text), "%.7g", static_cast<double>(v)); return text; }
std::string Text(V v){ return "[" + Text(v.x) + "," + Text(v.y) + "," + Text(v.z) + "]"; }
std::string Quoted(const std::string& s){ std::string out = "\""; for(const char c : s){ if(c == '"' || c == '\\') out += '\\'; if(static_cast<unsigned char>(c) >= 32) out += c; } return out + "\""; }

struct Glb {
	std::string bin, views, accessors;
	int viewCount = 0, accessorCount = 0;
	int View(const void* data, size_t bytes, const char* target = ""){
		while(bin.size() % 4) bin += '\0';
		views += std::string(viewCount ? "," : "") + "{\"buffer\":0,\"byteOffset\":" + std::to_string(bin.size()) + ",\"byteLength\":" + std::to_string(bytes) + target + "}";
		bin.append(static_cast<const char*>(data), bytes);
		return viewCount++;
	}
	template<class T> std::string Accessor(const std::vector<T>& data, int component, const char* type, const std::string& range = {}, const char* target = ",\"target\":34962"){
		const int view = View(data.data(), data.size() * sizeof(T), target);
		accessors += std::string(accessorCount ? "," : "") + "{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" + std::to_string(component) +
			",\"count\":" + std::to_string(data.size()) + ",\"type\":\"" + type + "\"" + range + "}";
		return std::to_string(accessorCount++);
	}
	bool Save(const std::filesystem::path& path, const std::string& body){
		while(bin.size() % 4) bin += '\0';
		std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Tools/Characters/import_vrm\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}]," + body +
			",\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}],\"bufferViews\":[" + views + "],\"accessors\":[" + accessors + "]}";
		while(json.size() % 4) json += ' ';
		std::ofstream file(path, std::ios::binary);
		const auto word = [&](size_t v){ const uint32_t w = static_cast<uint32_t>(v); file.write(reinterpret_cast<const char*>(&w), 4); };
		word(0x46546C67); word(2); word(28 + json.size() + bin.size());
		word(json.size()); word(0x4E4F534A); file << json;
		word(bin.size()); word(0x004E4942); file.write(bin.data(), static_cast<std::streamsize>(bin.size()));
		return file.flush().good();
	}
};

// ---- 変換 ----

struct Node { std::string name; int parent = -1; V at, to; Q turn, bend; float scale = 1; std::string human; int joint = -1; };
struct Vertex { V position, normal; std::array<float, 2> uv{}; std::array<uint8_t, 4> bones{}; std::array<float, 4> weights{}; };

// VRM の骨の名前 → 見本の骨の名前。向きを合わせる骨には、次の骨と、見本の初期姿勢での向きを書く (generate_characters.cpp の Skeleton)。
struct Match { const char *from, *to, *next; V toward; };
constexpr V kArm{0.77f, -0.638f, 0}, kThigh{0.008f, -0.39f, 0.012f}, kShin{0.005f, -0.4f, -0.032f};
constexpr V Flip(V v){ return {-v.x, v.y, v.z}; }
const Match kMatches[] = {
	{"hips", "Hips", "", {}}, {"spine", "Spine", "", {}}, {"chest", "Chest", "", {}}, {"neck", "Neck", "", {}}, {"head", "Head", "", {}},
	{"leftShoulder", "LeftShoulder", "", {}}, {"leftUpperArm", "LeftArm", "leftLowerArm", kArm}, {"leftLowerArm", "LeftForeArm", "leftHand", kArm}, {"leftHand", "LeftHand", "leftMiddleProximal", kArm},
	{"rightShoulder", "RightShoulder", "", {}}, {"rightUpperArm", "RightArm", "rightLowerArm", Flip(kArm)}, {"rightLowerArm", "RightForeArm", "rightHand", Flip(kArm)}, {"rightHand", "RightHand", "rightMiddleProximal", Flip(kArm)},
	{"leftUpperLeg", "LeftUpLeg", "leftLowerLeg", kThigh}, {"leftLowerLeg", "LeftLeg", "leftFoot", kShin}, {"leftFoot", "LeftFoot", "", {}}, {"leftToes", "LeftToe", "", {}},
	{"rightUpperLeg", "RightUpLeg", "rightLowerLeg", Flip(kThigh)}, {"rightLowerLeg", "RightLeg", "rightFoot", Flip(kShin)}, {"rightFoot", "RightFoot", "", {}}, {"rightToes", "RightToe", "", {}}};
constexpr float kHipsHeight = 0.92f, kLegTop = 0.88f;

int Import(const std::filesystem::path& input, const std::filesystem::path& output, float height){
	const Source source(input);
	const Json& json = source.json;
	const Json& vrm = json["extensions"]["VRMC_vrm"];
	if(vrm.kind != Json::Object) throw std::runtime_error("this is not a VRM 1.0 file (VRMC_vrm is missing)");
	const Json& meta = vrm["meta"];
	std::string authors;
	for(const Json& a : meta["authors"].list) authors += (authors.empty() ? "" : ", ") + a.text;
	std::printf("%s / %s\n  redistribution: %s  modification: %s\n  %s\n", meta["name"].text.c_str(), authors.c_str(), meta["allowRedistribution"].Int(0) ? "allowed" : "not allowed",
		meta["modification"].text.c_str(), meta["copyrightInformation"].text.c_str());

	// 骨: 元の初期姿勢での位置
	std::vector<Node> nodes(json["nodes"].list.size());
	std::vector<Q> local(nodes.size());
	std::vector<V> offset(nodes.size());
	std::vector<float> size(nodes.size(), 1);
	for(size_t i = 0; i < nodes.size(); ++i){
		const Json& n = json["nodes"][i];
		if(n.Has("matrix")) throw std::runtime_error("nodes with a matrix are not supported");
		nodes[i].name = n["name"].text;
		if(n.Has("translation")) offset[i] = {n["translation"][0].Float(), n["translation"][1].Float(), n["translation"][2].Float()};
		if(n.Has("rotation")) local[i] = {n["rotation"][0].Float(), n["rotation"][1].Float(), n["rotation"][2].Float(), n["rotation"][3].Float(1)};
		if(n.Has("scale")) size[i] = n["scale"][0].Float(1);
		for(const Json& child : n["children"].list) nodes.at(static_cast<size_t>(child.Int())).parent = static_cast<int>(i);
	}
	std::vector<int> order;                                      // 親が先
	std::vector<char> done(nodes.size(), 0);
	const std::function<void(int)> visit = [&](int i){
		Node& node = nodes[static_cast<size_t>(i)];
		if(done[static_cast<size_t>(i)]) return;
		done[static_cast<size_t>(i)] = 1;
		if(node.parent >= 0) visit(node.parent);
		if(node.parent < 0){ node.at = offset[static_cast<size_t>(i)]; node.turn = local[static_cast<size_t>(i)]; node.scale = size[static_cast<size_t>(i)]; }
		else {
			const Node& p = nodes[static_cast<size_t>(node.parent)];
			node.at = p.at + Rotate(p.turn, offset[static_cast<size_t>(i)] * p.scale);
			node.turn = Unit(p.turn * local[static_cast<size_t>(i)]); node.scale = p.scale * size[static_cast<size_t>(i)];
		}
		order.push_back(i);
	};
	for(size_t i = 0; i < nodes.size(); ++i) visit(static_cast<int>(i));

	const Json& human = vrm["humanoid"]["humanBones"];
	const auto bone = [&](const std::string& name){ return human[name]["node"].Int(); };
	std::map<int, const Match*> matches;
	for(const Match& m : kMatches){
		const int node = bone(m.from);
		if(node < 0){ std::printf("  no bone: %s\n", m.from); continue; }
		matches[node] = &m;
	}
	const int hips = bone("hips"), thigh = bone("leftUpperLeg");
	if(hips < 0 || thigh < 0) throw std::runtime_error("the model has no hips or legs");

	// 見本の初期姿勢へ曲げる。指は軽く握る。
	for(const int i : order){
		Node& node = nodes[static_cast<size_t>(i)];
		const Node* p = node.parent < 0 ? nullptr : &nodes[static_cast<size_t>(node.parent)];
		node.to = p ? p->to + Rotate(p->bend, node.at - p->at) : node.at;
		node.bend = p ? p->bend : Q{};
		if(const auto m = matches.find(i); m != matches.end()){
			node.human = m->second->to;
			const std::string next = m->second->next;
			if(!next.empty() && bone(next) >= 0) node.bend = Unit(Between(Rotate(node.bend, nodes[static_cast<size_t>(bone(next))].at - node.at), m->second->toward) * node.bend);
			else if(node.human.find("Foot") != std::string::npos || node.human.find("Toe") != std::string::npos) node.bend = {};
		}
	}
	const auto curl = [&](const std::string& side, const std::string& finger, const std::string& part, float angle){
		const int i = bone(side + finger + part);
		if(i < 0) return;
		const float sign = side == "left" ? 1.0f : -1.0f;
		// 指を手のひら側へ: 腕の向きと、手の甲の向き (体の外) に直交する前後の軸で回す
		nodes[static_cast<size_t>(i)].bend = Unit(Turn({0, 0, 1}, -sign * angle) * nodes[static_cast<size_t>(i)].bend);
	};
	for(const std::string side : {"left", "right"}) for(const std::string finger : {"Index", "Middle", "Ring", "Little"}){
		const float more = finger == "Index" ? 0.0f : finger == "Middle" ? 0.06f : finger == "Ring" ? 0.12f : 0.16f;
		curl(side, finger, "Proximal", 0.28f + more); curl(side, finger, "Intermediate", 0.62f + 2 * more); curl(side, finger, "Distal", 0.85f + 3 * more);
	}
	for(const int i : order){                                    // 曲げた後の位置を出し直す
		Node& node = nodes[static_cast<size_t>(i)];
		if(node.parent >= 0){ const Node& p = nodes[static_cast<size_t>(node.parent)]; node.to = p.to + Rotate(p.bend, node.at - p.at); }
	}

	// 網目: 材質ごとにまとめ、曲げた形で焼く
	const size_t materialCount = json["materials"].list.size();
	std::vector<std::vector<Vertex>> vertices(materialCount);
	std::vector<std::vector<uint32_t>> indices(materialCount);
	float low = 1e9f, high = -1e9f;
	for(size_t holder = 0; holder < nodes.size(); ++holder){
		const Json& n = json["nodes"][holder];
		if(!n.Has("mesh") || !n.Has("skin")) continue;
		const std::vector<Json>& joints = json["skins"][static_cast<size_t>(n["skin"].Int())]["joints"].list;
		const std::vector<double> inverse = source.Numbers(json["skins"][static_cast<size_t>(n["skin"].Int())]["inverseBindMatrices"].Int(), 16);
		if(inverse.size() < joints.size() * 16) throw std::runtime_error("the skin has too few matrices");
		for(const Json& part : json["meshes"][static_cast<size_t>(n["mesh"].Int())]["primitives"].list){
			const Json& a = part["attributes"];
			const std::vector<double> p = source.Numbers(a["POSITION"].Int(), 3), nn = source.Numbers(a["NORMAL"].Int(), 3), uv = source.Numbers(a["TEXCOORD_0"].Int(), 2),
				jj = source.Numbers(a["JOINTS_0"].Int(), 4), ww = source.Numbers(a["WEIGHTS_0"].Int(), 4), ii = source.Numbers(part["indices"].Int(), 1);
			const size_t count = p.size() / 3, material = static_cast<size_t>(part["material"].Int(0));
			if(material >= materialCount || nn.size() < count * 3 || uv.size() < count * 2 || jj.size() < count * 4 || ww.size() < count * 4) throw std::runtime_error("a mesh is incomplete");
			auto& out = vertices[material];
			const uint32_t base = static_cast<uint32_t>(out.size());
			for(size_t v = 0; v < count; ++v){
				Vertex vertex;
				vertex.uv = {static_cast<float>(uv[v * 2]), static_cast<float>(uv[v * 2 + 1])};
				V position, normal;
				float total = 0;
				for(size_t k = 0; k < 4; ++k) total += static_cast<float>(ww[v * 4 + k]);
				for(size_t k = 0; k < 4; ++k){
					const float weight = static_cast<float>(ww[v * 4 + k]) / (std::max)(total, 1e-6f);
					if(weight <= 0) continue;
					const size_t joint = static_cast<size_t>(jj[v * 4 + k]);
					if(joint >= joints.size()) throw std::runtime_error("a vertex uses a missing bone");
					const double* m = &inverse[joint * 16];
					const auto apply = [&](const std::vector<double>& from, double w){
						const double x = from[v * 3], y = from[v * 3 + 1], z = from[v * 3 + 2];
						return V{static_cast<float>(m[0] * x + m[4] * y + m[8] * z + m[12] * w), static_cast<float>(m[1] * x + m[5] * y + m[9] * z + m[13] * w), static_cast<float>(m[2] * x + m[6] * y + m[10] * z + m[14] * w)};
					};
					int at = joints[joint].Int();
					const Node& node = nodes.at(static_cast<size_t>(at));
					const Q turn = node.bend * node.turn;
					position = position + (node.to + Rotate(turn, apply(p, 1) * node.scale)) * weight;
					normal = normal + Rotate(turn, apply(nn, 0)) * weight;
					// 腰より上 (root など) の骨は書き出さないので、腰に付ける
					bool under = false;
					for(int up = at; up >= 0; up = nodes[static_cast<size_t>(up)].parent) under |= up == hips;
					if(!under) at = hips;
					if(at > 255) throw std::runtime_error("too many nodes");
					vertex.bones[k] = static_cast<uint8_t>(at); vertex.weights[k] = weight;
				}
				vertex.position = position; vertex.normal = Unit(normal);
				low = (std::min)(low, position.y); high = (std::max)(high, position.y);
				out.push_back(vertex);
			}
			for(const double i : ii) indices[material].push_back(base + static_cast<uint32_t>(i));
		}
	}
	// 脚の付け根の高さを見本に合わせる
	const Node& leg = nodes[static_cast<size_t>(thigh)];
	const float scale = kLegTop / (leg.to.y - low), shiftX = -nodes[static_cast<size_t>(hips)].to.x, shiftZ = -leg.to.z;
	const auto fit = [&](V v){ return V{(v.x + shiftX) * scale, (v.y - low) * scale, (v.z + shiftZ) * scale}; };
	for(Node& node : nodes) node.to = fit(node.to);
	nodes[static_cast<size_t>(hips)].to = {0, kHipsHeight, 0};

	// 骨の番号を付け直す (腰から下だけ)
	std::vector<int> bones;
	for(const int i : order){
		bool under = false;
		for(int up = i; up >= 0; up = nodes[static_cast<size_t>(up)].parent) under |= up == hips;
		if(under && !json["nodes"][static_cast<size_t>(i)].Has("mesh")){ nodes[static_cast<size_t>(i)].joint = static_cast<int>(bones.size()); bones.push_back(i); }
	}
	const size_t meshes = static_cast<size_t>(std::count_if(vertices.begin(), vertices.end(), [](const auto& v){ return !v.empty(); }));
	const float tall = (high - low) * scale, whole = height > 0 ? height / tall : 1;
	std::string text = "\"nodes\":[{\"name\":\"Character\",\"scale\":" + Text(V{whole, whole, whole}) + ",\"children\":[1,2]},{\"name\":\"Body\",\"mesh\":0,\"skin\":0}";
	std::string jointList;
	std::vector<std::array<float, 16>> inverse;
	for(const int i : bones){
		const Node& node = nodes[static_cast<size_t>(i)];
		std::string children;
		for(const int c : bones) if(nodes[static_cast<size_t>(c)].parent == i && c != hips) children += (children.empty() ? "" : ",") + std::to_string(nodes[static_cast<size_t>(c)].joint + 2);
		const V from = i == hips ? node.to : node.to - nodes[static_cast<size_t>(node.parent)].to;
		text += ",{\"name\":" + Quoted(node.human.empty() ? node.name : node.human) + ",\"translation\":" + Text(from) + (children.empty() ? "" : ",\"children\":[" + children + "]") + "}";
		jointList += (jointList.empty() ? "" : ",") + std::to_string(node.joint + 2);
		inverse.push_back({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -node.to.x, -node.to.y, -node.to.z, 1});
	}

	Glb glb;
	std::string primitives, materials, images;
	size_t vertexCount = 0, triangleCount = 0;
	for(size_t m = 0; m < materialCount; ++m){
		if(vertices[m].empty()) continue;
		std::vector<V> positions, normals;
		std::vector<std::array<float, 2>> uvs;
		std::vector<std::array<uint8_t, 4>> joints;
		std::vector<std::array<float, 4>> weights;
		V small{1e9f, 1e9f, 1e9f}, large{-1e9f, -1e9f, -1e9f};
		for(Vertex v : vertices[m]){
			v.position = fit(v.position);
			for(size_t k = 0; k < 4; ++k) v.bones[k] = v.weights[k] > 0 ? static_cast<uint8_t>(nodes[v.bones[k]].joint) : uint8_t{0};
			positions.push_back(v.position); normals.push_back(v.normal); uvs.push_back(v.uv); joints.push_back(v.bones); weights.push_back(v.weights);
			small = {(std::min)(small.x, v.position.x), (std::min)(small.y, v.position.y), (std::min)(small.z, v.position.z)};
			large = {(std::max)(large.x, v.position.x), (std::max)(large.y, v.position.y), (std::max)(large.z, v.position.z)};
		}
		vertexCount += positions.size(); triangleCount += indices[m].size() / 3;
		const Json& material = json["materials"][m];
		const Json& pbr = material["pbrMetallicRoughness"];
		const std::string number = std::to_string(static_cast<size_t>(std::count(primitives.begin(), primitives.end(), '{') / 2));
		const std::string p = glb.Accessor(positions, 5126, "VEC3", ",\"min\":" + Text(small) + ",\"max\":" + Text(large)), n = glb.Accessor(normals, 5126, "VEC3"), t = glb.Accessor(uvs, 5126, "VEC2"),
			j = glb.Accessor(joints, 5121, "VEC4"), w = glb.Accessor(weights, 5126, "VEC4"), i = glb.Accessor(indices[m], 5125, "SCALAR", {}, ",\"target\":34963");
		primitives += (primitives.empty() ? "" : ",") + std::string("{\"attributes\":{\"POSITION\":") + p + ",\"NORMAL\":" + n + ",\"TEXCOORD_0\":" + t + ",\"JOINTS_0\":" + j + ",\"WEIGHTS_0\":" + w + "},\"indices\":" + i + ",\"material\":" + number + "}";
		std::string look = "\"metallicFactor\":0,\"roughnessFactor\":0.8";
		if(pbr["baseColorFactor"].list.size() == 4){
			look += ",\"baseColorFactor\":[";
			for(size_t k = 0; k < 4; ++k) look += (k ? "," : "") + Text(pbr["baseColorFactor"][k].Float(1));
			look += "]";
		}
		if(const int texture = pbr["baseColorTexture"]["index"].Int(); texture >= 0){
			const Json& image = json["images"][static_cast<size_t>(json["textures"][static_cast<size_t>(texture)]["source"].Int())];
			const std::string data = source.View(image["bufferView"].Int());
			const int view = glb.View(data.data(), data.size());
			look += ",\"baseColorTexture\":{\"index\":" + std::to_string(std::count(images.begin(), images.end(), '{')) + "}";
			images += (images.empty() ? "" : ",") + std::string("{\"name\":") + Quoted(image["name"].text) + ",\"mimeType\":" + Quoted(image["mimeType"].text) + ",\"bufferView\":" + std::to_string(view) + "}";
		}
		materials += (materials.empty() ? "" : ",") + std::string("{\"name\":") + Quoted(material["name"].text) + ",\"doubleSided\":" + (material["doubleSided"].Int(0) ? "true" : "false") + ",\"pbrMetallicRoughness\":{" + look + "}}";
	}
	const std::string matrices = glb.Accessor(inverse, 5126, "MAT4", {}, "");
	std::string textures;
	for(long long i = 0; i < std::count(images.begin(), images.end(), '{'); ++i) textures += (i ? "," : "") + std::string("{\"source\":") + std::to_string(i) + "}";
	text += "],\"meshes\":[{\"name\":" + Quoted(meta["name"].text) + ",\"primitives\":[" + primitives + "]}],\"skins\":[{\"inverseBindMatrices\":" + matrices + ",\"skeleton\":2,\"joints\":[" + jointList + "]}],\"materials\":[" + materials + "]";
	if(!images.empty()) text += ",\"images\":[" + images + "],\"textures\":[" + textures + "]";
	std::printf("  %zu vertices, %zu triangles, %zu materials, %zu bones, height %.2f m (legs match at %.2f m)\n", vertexCount, triangleCount, meshes, bones.size(), static_cast<double>(tall * whole), static_cast<double>(tall));
	return glb.Save(output, text) ? 0 : 1;
}

} // namespace

int wmain(int argc, wchar_t** argv){
	if(argc < 3 || argc > 4){ std::fprintf(stderr, "usage: import_vrm <in.vrm> <out.glb> [height in m]\n"); return 2; }
	try { return Import(argv[1], argv[2], argc > 3 ? static_cast<float>(_wtof(argv[3])) : 0); }
	catch(const std::exception& e){ std::fprintf(stderr, "import_vrm: %s\n", e.what()); return 1; }
}
