// Mixamo の骨組みのモデル (.fbx) を、手持ちの動きの骨組みに合わせた .glb に直す。
//   fit_mixamo <モデル.fbx> <動きのフォルダー> <出力モデル.glb> <出力する動きのフォルダー>
// 動きは骨の回転なので、骨の長さが違うと手足の着く所がずれる。そこで動きの側は変えず、モデルを動きの初期姿勢へ曲げ、
// 腰・脚・背骨・腕の関節を動きの骨組みと同じ所に置く (網目は骨ごとに伸び縮みさせて焼き直す)。
// 肩幅・手・指・つま先はモデルの比率のまま。動きのファイルに書かれた、その骨の長さだけを書き換える。
// 動きの骨の名前は VRM を Blender で書き出した物 (hips、upper_arm.L など)。使わない骨 (髪・飾り・目) は、動きから外す。
#include "../../Source/GameApplication/Backends/llama/vendor/nlohmann/json.hpp"
#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <algorithm>
#include <array>
#include <cmath>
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
namespace fs = std::filesystem;

struct V { float x = 0, y = 0, z = 0; };
V operator+(V a, V b){ return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b){ return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float s){ return {a.x * s, a.y * s, a.z * s}; }
V operator*(V a, V b){ return {a.x * b.x, a.y * b.y, a.z * b.z}; }
float Dot(V a, V b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b){ return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(V a){ return std::sqrt(Dot(a, a)); }
V Unit(V a){ const float n = Length(a); return n > 1e-9f ? a * (1 / n) : V{0, 1, 0}; }

struct Q { float x = 0, y = 0, z = 0, w = 1; };
Q operator*(Q a, Q b){
	return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Q Back(Q q){ return {-q.x, -q.y, -q.z, q.w}; }
Q Unit(Q q){ const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return {q.x / n, q.y / n, q.z / n, q.w / n}; }
V Rotate(Q q, V v){ const V u{q.x, q.y, q.z}; return v + Cross(u, Cross(u, v) + v * q.w) * 2; }
Q Between(V from, V to){ from = Unit(from); to = Unit(to); const V c = Cross(from, to); return Unit(Q{c.x, c.y, c.z, 1 + Dot(from, to)}); }

// ---- .glb ----

struct Glb {
	json document;
	std::string bin;

	static Glb Read(const fs::path& path){
		std::ifstream input(path, std::ios::binary);
		const std::string file((std::istreambuf_iterator<char>(input)), {});
		uint32_t length = 0;
		if(file.size() < 28 || file.compare(0, 4, "glTF") != 0) throw std::runtime_error("not a .glb: " + path.string());
		std::memcpy(&length, file.data() + 12, 4);
		if(28ull + length > file.size()) throw std::runtime_error("the .glb is cut short: " + path.string());
		return {json::parse(file.data() + 20, file.data() + 20 + length), file.substr(28ull + length)};
	}
	void Write(const fs::path& path){
		bin.resize((bin.size() + 3) / 4 * 4);
		document["buffers"] = json::array({{{"byteLength", bin.size()}}});
		std::string text = document.dump();
		text.resize((text.size() + 3) / 4 * 4, ' ');
		std::ofstream file(path, std::ios::binary);
		const auto word = [&](size_t v){ const uint32_t w = static_cast<uint32_t>(v); file.write(reinterpret_cast<const char*>(&w), 4); };
		word(0x46546C67); word(2); word(28 + text.size() + bin.size());
		word(text.size()); word(0x4E4F534A); file << text;
		word(bin.size()); word(0x004E4942); file << bin;
		if(!file.flush()) throw std::runtime_error("could not write " + path.string());
	}
	template<class T> int Add(const std::vector<T>& data, int component, const char* type, int target = 0){
		bin.resize((bin.size() + 3) / 4 * 4);
		json view = {{"buffer", 0}, {"byteOffset", bin.size()}, {"byteLength", data.size() * sizeof(T)}};
		if(target) view["target"] = target;
		bin.append(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(T));
		document["bufferViews"].push_back(view);
		document["accessors"].push_back({{"bufferView", document["bufferViews"].size() - 1}, {"componentType", component}, {"count", data.size()}, {"type", type}});
		return static_cast<int>(document["accessors"].size()) - 1;
	}
};

// ---- 骨 ----

struct Bone {
	std::string name;
	int parent = -1;
	V offset, place;               // 親から見た位置、全体から見た位置
	Q local, turn;                 // 親から見た回転、全体から見た回転
	// 網目の移し方: place + bend * ((v - from) * stretch)。長さは骨の向き (axis) だけ別の倍率
	V from, anchor, stretch{1, 1, 1}, axis;
	Q bend;
	float along = 0;               // 0 でなければ、axis の向きの倍率
};
using Skeleton = std::vector<Bone>;

bool Used(const std::string& name){ return name.rfind("MIRAGE_", 0) != 0 && name.rfind("eye.", 0) != 0; }

// 動きのファイルから、初期姿勢の骨組みを読む。親が先に並ぶ。
Skeleton ReadSkeleton(const Glb& glb){
	const json& nodes = glb.document.at("nodes");
	std::vector<int> parent(nodes.size(), -1);
	for(size_t i = 0; i < nodes.size(); ++i) for(const json& child : nodes[i].value("children", json::array())) parent.at(child.get<size_t>()) = static_cast<int>(i);
	Skeleton bones;
	const auto add = [&](auto&& self, size_t node, int above) -> void {
		const std::string name = nodes[node].value("name", "");
		if(!Used(name)) return;
		Bone bone;
		bone.name = name; bone.parent = above;
		if(nodes[node].contains("translation")){ const json& t = nodes[node]["translation"]; bone.offset = {t[0], t[1], t[2]}; }
		if(nodes[node].contains("rotation")){ const json& r = nodes[node]["rotation"]; bone.local = {r[0], r[1], r[2], r[3]}; }
		bone.place = above < 0 ? bone.offset : bones[above].place + Rotate(bones[above].turn, bone.offset);
		bone.turn = above < 0 ? bone.local : Unit(bones[above].turn * bone.local);
		const int index = static_cast<int>(bones.size());
		bones.push_back(bone);
		for(const json& child : nodes[node].value("children", json::array())) self(self, child.get<size_t>(), index);
	};
	for(size_t i = 0; i < nodes.size(); ++i) if(parent[i] < 0) add(add, i, -1);
	return bones;
}

// ---- モデル ----

struct Model {
	Assimp::Importer importer;
	const aiScene* scene = nullptr;
	float unit = 0.01f;
	std::map<std::string, V> joints;      // "Hips" など → 初期姿勢での位置 (m)

	explicit Model(const fs::path& path){
		importer.SetPropertyBool("IMPORT_FBX_PRESERVE_PIVOTS", false);
		const std::u8string name = path.u8string();
		scene = importer.ReadFile(std::string(name.begin(), name.end()), aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights | aiProcess_GenSmoothNormals);
		if(!scene) throw std::runtime_error(importer.GetErrorString());
		const auto walk = [&](auto&& self, const aiNode* node, const aiMatrix4x4& above) -> void {
			const aiMatrix4x4 place = above * node->mTransformation;
			joints[Short(node->mName.C_Str())] = V{place.a4, place.b4, place.c4} * unit;
			for(unsigned i = 0; i < node->mNumChildren; ++i) self(self, node->mChildren[i], place);
		};
		walk(walk, scene->mRootNode, {});
	}
	static std::string Short(std::string name){ const size_t at = name.find(':'); return at == std::string::npos ? name : name.substr(at + 1); }
	V At(const std::string& name) const { const auto it = joints.find(name); if(it == joints.end()) throw std::runtime_error("the model has no bone: " + name); return it->second; }
};

constexpr float kTorso = 0.90f, kHead = 0.92f, kArm = 0.90f, kHand = 0.82f, kLeg = 0.95f, kFoot = 1.08f;     // 太さと大きさの倍率
constexpr float kSole = -0.035f;                    // 動きの骨組みの初期姿勢での、靴底の高さ

// 動きの骨組み bones の関節を、モデルの体型に合わせて動かし、網目の移し方を決める。返すのは、モデルの骨 → 動きの骨の番号。
std::map<std::string, int> Fit(const Model& model, Skeleton& bones){
	std::map<std::string, int> named, uses;
	for(size_t i = 0; i < bones.size(); ++i) named[bones[i].name] = static_cast<int>(i);
	const auto bone = [&](const std::string& name) -> Bone& { const auto it = named.find(name); if(it == named.end()) throw std::runtime_error("the motions have no bone: " + name); return bones[static_cast<size_t>(it->second)]; };
	const auto use = [&](const std::string& mixamo, const std::string& name) -> Bone& { Bone& b = bone(name); uses[mixamo] = named.at(name); b.from = model.At(mixamo); b.anchor = b.place; return b; };
	const float middle = bone("hips").place.x, shiftZ = bone("hips").place.z - model.At("Hips").z * kTorso;

	// 胴: 曲げずに、関節の高さだけ合わせる。前後は、背中の丸みが変わらないよう腰からの位置を保つ
	const auto trunk = [&](const char* mixamo, const char* name, const char* next, const char* above, float width){
		Bone& b = use(mixamo, name);
		b.anchor = {middle, b.place.y, b.from.z * kTorso + shiftZ};
		b.stretch = {width, next ? (bone(next).place.y - b.place.y) / (model.At(above).y - b.from.y) : width, width};
	};
	trunk("Hips", "hips", "spine", "Spine", kTorso);
	trunk("Spine", "spine", "chest", "Spine1", kTorso);
	trunk("Spine1", "chest", "neck", "Neck", kTorso);
	trunk("Neck", "neck", "head", "Head", kTorso);
	trunk("Head", "head", nullptr, nullptr, kHead);
	uses["Spine2"] = named.at("chest");
	uses["HeadTop_End"] = named.at("head");

	const auto limb = [&](Bone& b, const Bone* above, V direction, V toward, float thick, float length){
		const Q base = above ? above->bend : Q{};
		b.bend = Unit(Between(Rotate(base, direction), toward) * base);
		b.axis = Unit(direction); b.stretch = {thick, thick, thick}; b.along = length;
	};
	const auto pointing = [](const Bone& b){ return Rotate(b.turn, V{0, 1, 0}); };         // 骨は自分の +Y へ伸びる
	for(const auto& [side, end] : {std::pair<std::string, std::string>{"Left", ".L"}, {"Right", ".R"}}){
		// 腕: 肩の高さと長さは動きに、肩幅はモデルに合わせる
		Bone &shoulder = use(side + "Shoulder", "shoulder" + end), &upper = use(side + "Arm", "upper_arm" + end), &lower = use(side + "ForeArm", "lower_arm" + end), &hand = use(side + "Hand", "hand" + end);
		const float upperLength = Length(lower.place - upper.place), lowerLength = Length(hand.place - lower.place);
		upper.place.x = middle + upper.from.x * kTorso;
		lower.place = upper.place + pointing(upper) * upperLength;
		hand.place = lower.place + pointing(lower) * lowerLength;
		shoulder.from = upper.from; shoulder.anchor = upper.place;
		shoulder.stretch = {kTorso, bone("chest").stretch.y, kTorso};
		limb(upper, nullptr, lower.from - upper.from, pointing(upper), kArm, upperLength / Length(lower.from - upper.from));
		limb(lower, &upper, hand.from - lower.from, pointing(lower), kArm, lowerLength / Length(hand.from - lower.from));
		limb(hand, &lower, model.At(side + "HandMiddle1") - hand.from, pointing(hand), kHand, kHand);
		for(Bone* b : {&upper, &lower, &hand}) b->anchor = b->place;
		for(const auto& [mixamo, name] : {std::pair<std::string, std::string>{"Thumb", "thumb"}, {"Index", "index"}, {"Middle", "middle"}, {"Ring", "ring"}, {"Pinky", "little"}}){
			const std::string finger = side + "Hand" + mixamo;
			const Bone* above = &hand;
			int part = 1;
			for(const char* joint : {"_proximal", "_intermediate", "_distal"}){
				Bone& b = use(finger + std::to_string(part), name + joint + end);
				b.place = b.anchor = above->place + Rotate(above->bend, b.from - above->from) * kHand;
				limb(b, above, model.At(finger + std::to_string(++part)) - b.from, pointing(b), kHand, kHand);
				uses[finger + std::to_string(part)] = named.at(name + joint + end);
				above = &b;
			}
		}
		// 脚: 関節は動きの骨組みと同じ所。足は水平のまま、靴底の高さが合うように伸ばす
		Bone &thigh = use(side + "UpLeg", "upper_leg" + end), &shin = use(side + "Leg", "lower_leg" + end), &foot = use(side + "Foot", "foot" + end), &toes = use(side + "ToeBase", "toes" + end);
		limb(thigh, nullptr, shin.from - thigh.from, shin.place - thigh.place, kLeg, Length(shin.place - thigh.place) / Length(shin.from - thigh.from));
		limb(shin, &thigh, foot.from - shin.from, foot.place - shin.place, kLeg, Length(foot.place - shin.place) / Length(foot.from - shin.from));
		foot.stretch = toes.stretch = {kFoot, (foot.place.y - kSole) / foot.from.y, kFoot};
		toes.place = toes.anchor = foot.place + (toes.from - foot.from) * foot.stretch;
		uses[side + "Toe_End"] = named.at("toes" + end);
	}
	for(Bone& b : bones) if(b.parent >= 0 && b.name != "hips" && b.name != "root") b.offset = Rotate(Back(bones[static_cast<size_t>(b.parent)].turn), b.place - bones[static_cast<size_t>(b.parent)].place);
	return uses;
}

V Squash(const Bone& b, V v, bool normal){
	const auto scale = [&](float s){ return normal ? 1 / s : s; };
	if(b.along == 0) return v * V{scale(b.stretch.x), scale(b.stretch.y), scale(b.stretch.z)};
	const float t = Dot(v, b.axis);
	return (v - b.axis * t) * scale(b.stretch.x) + b.axis * (t * scale(b.along));
}

void WriteModel(const Model& model, const Skeleton& bones, const std::map<std::string, int>& uses, const fs::path& path){
	Glb glb;
	json& d = glb.document;
	d["asset"] = {{"version", "2.0"}, {"generator", "Tools/Characters/fit_mixamo"}};
	d["scene"] = 0;
	d["scenes"] = json::array({{{"nodes", json::array({0})}}});
	json &nodes = d["nodes"] = json::array(), children = json::array(), joints = json::array();
	nodes.push_back({{"name", "Character"}});
	std::vector<std::array<float, 16>> inverse;
	for(size_t i = 0; i < bones.size(); ++i){
		const Bone& b = bones[i];
		if(b.name == "Character") continue;
		json below = json::array();
		for(size_t k = 0; k < bones.size(); ++k) if(bones[k].parent == static_cast<int>(i)) below.push_back(k);
		json node = {{"name", b.name}, {"translation", {b.offset.x, b.offset.y, b.offset.z}}, {"rotation", {b.local.x, b.local.y, b.local.z, b.local.w}}};
		if(!below.empty()) node["children"] = below;
		nodes.push_back(node);
		if(nodes.size() - 1 != i) throw std::runtime_error("the motions must have one top node named Character");
		if(b.parent == 0) children.push_back(i);
		joints.push_back(i);
		const V x = Rotate(b.turn, {1, 0, 0}), y = Rotate(b.turn, {0, 1, 0}), z = Rotate(b.turn, {0, 0, 1});
		inverse.push_back({x.x, y.x, z.x, 0, x.y, y.y, z.y, 0, x.z, y.z, z.z, 0, -Dot(x, b.place), -Dot(y, b.place), -Dot(z, b.place), 1});
	}
	json primitives = json::array();
	size_t vertexCount = 0, triangleCount = 0;
	float low = 1e9f, high = -1e9f;
	for(unsigned m = 0; m < model.scene->mNumMeshes; ++m){
		const aiMesh& mesh = *model.scene->mMeshes[m];
		std::vector<V> positions(mesh.mNumVertices), normals(mesh.mNumVertices);
		std::vector<std::array<float, 2>> uvs(mesh.mNumVertices);
		std::vector<std::array<uint8_t, 4>> ids(mesh.mNumVertices);
		std::vector<std::array<float, 4>> weights(mesh.mNumVertices);
		std::vector<int> filled(mesh.mNumVertices, 0);
		for(unsigned k = 0; k < mesh.mNumBones; ++k){
			const aiBone& from = *mesh.mBones[k];
			const auto found = uses.find(Model::Short(from.mName.C_Str()));
			if(found == uses.end()) throw std::runtime_error(std::string("a bone of the model has no match: ") + from.mName.C_Str());
			const Bone& b = bones[static_cast<size_t>(found->second)];
			for(unsigned w = 0; w < from.mNumWeights; ++w){
				const unsigned v = from.mWeights[w].mVertexId;
				const float weight = from.mWeights[w].mWeight;
				const aiVector3D &p = mesh.mVertices[v], &n = mesh.mNormals[v];
				positions[v] = positions[v] + (b.anchor + Rotate(b.bend, Squash(b, V{p.x, p.y, p.z} * model.unit - b.from, false))) * weight;
				normals[v] = normals[v] + Unit(Rotate(b.bend, Squash(b, {n.x, n.y, n.z}, true))) * weight;
				if(filled[v] >= 4) throw std::runtime_error("a vertex uses more than 4 bones");
				ids[v][static_cast<size_t>(filled[v])] = static_cast<uint8_t>(found->second - 1);
				weights[v][static_cast<size_t>(filled[v]++)] = weight;
			}
		}
		V small{1e9f, 1e9f, 1e9f}, large{-1e9f, -1e9f, -1e9f};
		for(size_t v = 0; v < positions.size(); ++v){
			float total = 0;
			for(const float w : weights[v]) total += w;
			if(total < 0.5f) throw std::runtime_error("a vertex has no bone");
			for(float& w : weights[v]) w /= total;
			positions[v] = positions[v] * (1 / total); normals[v] = Unit(normals[v]);
			if(mesh.HasTextureCoords(0)) uvs[v] = {mesh.mTextureCoords[0][v].x, 1 - mesh.mTextureCoords[0][v].y};
			const V p = positions[v];
			small = {(std::min)(small.x, p.x), (std::min)(small.y, p.y), (std::min)(small.z, p.z)};
			large = {(std::max)(large.x, p.x), (std::max)(large.y, p.y), (std::max)(large.z, p.z)};
		}
		low = (std::min)(low, small.y); high = (std::max)(high, large.y);
		std::vector<uint32_t> indices;
		for(unsigned f = 0; f < mesh.mNumFaces; ++f) if(mesh.mFaces[f].mNumIndices == 3) indices.insert(indices.end(), mesh.mFaces[f].mIndices, mesh.mFaces[f].mIndices + 3);
		vertexCount += positions.size(); triangleCount += indices.size() / 3;

		const aiMaterial& material = *model.scene->mMaterials[mesh.mMaterialIndex];
		aiColor3D color(0.8f, 0.8f, 0.8f);
		material.Get(AI_MATKEY_COLOR_DIFFUSE, color);
		for(unsigned k = 0; k < 3; ++k) color[k] = color[k] <= 0.0031308f ? color[k] * 12.92f : 1.055f * std::pow(color[k], 1 / 2.4f) - 0.055f;     // エンジンは頂点の色を sRGB の値として読む
		const std::vector<std::array<float, 4>> colors(positions.size(), {color.r, color.g, color.b, 1.0f});       // エンジンは頂点の色を使う
		const int position = glb.Add(positions, 5126, "VEC3", 34962);
		d["accessors"][static_cast<size_t>(position)]["min"] = {small.x, small.y, small.z};
		d["accessors"][static_cast<size_t>(position)]["max"] = {large.x, large.y, large.z};
		json attributes = {{"POSITION", position}, {"NORMAL", glb.Add(normals, 5126, "VEC3", 34962)}, {"TEXCOORD_0", glb.Add(uvs, 5126, "VEC2", 34962)}, {"COLOR_0", glb.Add(colors, 5126, "VEC4", 34962)},
			{"JOINTS_0", glb.Add(ids, 5121, "VEC4", 34962)}, {"WEIGHTS_0", glb.Add(weights, 5126, "VEC4", 34962)}};
		primitives.push_back({{"attributes", attributes}, {"indices", glb.Add(indices, 5125, "SCALAR", 34963)}, {"material", m}});
		std::printf("  %s: color %.3f %.3f %.3f\n", material.GetName().C_Str(), static_cast<double>(color.r), static_cast<double>(color.g), static_cast<double>(color.b));
		d["materials"].push_back({{"name", material.GetName().C_Str()}, {"pbrMetallicRoughness", {{"baseColorFactor", {color.r, color.g, color.b, 1.0f}}, {"metallicFactor", 0}, {"roughnessFactor", 0.6}}}});
	}
	nodes.push_back({{"name", "Body"}, {"mesh", 0}, {"skin", 0}});
	children.push_back(nodes.size() - 1);
	nodes[0]["children"] = children;
	d["meshes"] = json::array({{{"name", "Body"}, {"primitives", primitives}}});
	d["skins"] = json::array({{{"joints", joints}, {"skeleton", 1}, {"inverseBindMatrices", glb.Add(inverse, 5126, "MAT4")}}});
	glb.Write(path);
	std::printf("%s: %zu vertices, %zu triangles, %zu bones, %.2f m tall\n", path.filename().string().c_str(), vertexCount, triangleCount, joints.size(), static_cast<double>(high - low));
}

// 動きから使わない骨を外し、腰以外の骨の位置を、合わせた骨組みの物にする。
void WriteMotion(const fs::path& from, const fs::path& to, const Skeleton& bones){
	Glb glb = Glb::Read(from);
	json& d = glb.document;
	const json before = d.at("nodes");
	std::map<std::string, size_t> named;
	for(size_t i = 0; i < bones.size(); ++i) named[bones[i].name] = i;
	std::vector<int> moved(before.size(), -1);
	json after = json::array();
	for(size_t i = 0; i < before.size(); ++i) if(Used(before[i].value("name", ""))){ moved[i] = static_cast<int>(after.size()); after.push_back(before[i]); }
	for(json& node : after){
		const auto found = named.find(node.value("name", ""));
		if(found == named.end()) throw std::runtime_error("an unknown bone in " + from.string());
		const Bone& b = bones[found->second];
		if(node.contains("translation")) node["translation"] = {b.offset.x, b.offset.y, b.offset.z};
		if(!node.contains("children")) continue;
		json children = json::array();
		for(const json& child : node["children"]) if(moved.at(child.get<size_t>()) >= 0) children.push_back(moved[child.get<size_t>()]);
		if(children.empty()) node.erase("children");
		else node["children"] = children;
	}
	for(json& scene : d.at("scenes")) for(json& node : scene.at("nodes")) node = moved.at(node.get<size_t>());
	d.erase("skins");
	for(json& animation : d.at("animations")){
		json channels = json::array();
		std::map<int, std::string> written;
		for(json channel : animation.at("channels")){
			const size_t node = channel.at("target").at("node").get<size_t>();
			if(moved.at(node) < 0) continue;
			channel["target"]["node"] = moved[node];
			channels.push_back(channel);
			const std::string name = before[node].value("name", "");
			if(channel["target"]["path"] != "translation" || name == "hips" || name == "root") continue;
			const int index = animation.at("samplers").at(channel.at("sampler").get<size_t>()).at("output").get<int>();
			if(!written.emplace(index, name).second) throw std::runtime_error("two bones share the same keys: " + name + " and " + written[index]);
			json& accessor = d.at("accessors").at(static_cast<size_t>(index));
			const json& view = d.at("bufferViews").at(accessor.at("bufferView").get<size_t>());
			const size_t start = view.value("byteOffset", size_t(0)) + accessor.value("byteOffset", size_t(0)), step = view.value("byteStride", size_t(12)), count = accessor.at("count").get<size_t>();
			if(accessor.at("componentType") != 5126 || count == 0 || start + (count - 1) * step + 12 > glb.bin.size()) throw std::runtime_error("unexpected keys in " + from.string());
			const V& offset = bones[named.at(name)].offset;
			for(size_t k = 0; k < count; ++k) std::memcpy(glb.bin.data() + start + k * step, &offset, 12);
			if(accessor.contains("min")) accessor["min"] = accessor["max"] = {offset.x, offset.y, offset.z};
		}
		animation["channels"] = channels;
	}
	d["nodes"] = after;
	glb.Write(to);
}

int Run(const fs::path& input, const fs::path& motions, const fs::path& output, const fs::path& motionOutput){
	std::vector<fs::path> files;
	for(const auto& entry : fs::directory_iterator(motions)) if(entry.path().extension() == ".glb") files.push_back(entry.path());
	if(files.empty()) throw std::runtime_error("no motions");
	std::sort(files.begin(), files.end());
	Skeleton bones = ReadSkeleton(Glb::Read(files.front()));
	const Model model(input);
	const std::map<std::string, int> uses = Fit(model, bones);
	fs::create_directories(output.parent_path());
	fs::create_directories(motionOutput);
	WriteModel(model, bones, uses, output);
	for(const fs::path& file : files) WriteMotion(file, motionOutput / file.filename(), bones);
	std::printf("%zu motions\n", files.size());
	return 0;
}
}

int wmain(int count, wchar_t** arguments){
	if(count != 5){ std::puts("fit_mixamo <model.fbx> <motion folder> <out.glb> <out motion folder>"); return 2; }
	try{ return Run(arguments[1], arguments[2], arguments[3], arguments[4]); }
	catch(const std::exception& error){ std::fprintf(stderr, "fit_mixamo: %s\n", error.what()); return 1; }
}
