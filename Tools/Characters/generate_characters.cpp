// =======================================================================
//
// generate_characters.cpp
//
// 見本のゲームのキャラクターと動きを計算だけで作る。外部のモデルやモーションは使わない。
//   Asset/Model/Characters/<名前>.glb          Keeper / Guard / Explorer / Robot
//   Asset/Model/Characters/Motion/<動き>.glb   Idle / Walk / Run / JumpUp / Fall / Wave と、パルクール (Sprint / Slide / Roll / WallRunLeft …)
//
// 体は部品ごとの距離の式 (中が負) から網目を作る。色は部品ごとに 1 列の色見本 (下が影、上が明るい) で、
// 縦の位置に周りの遮られ具合を焼き込んである。だから Texture は 1 枚、描画も 1 回で済む。
// 骨組みは全員同じで、初期姿勢の回転はすべて 0。動きはどのキャラクターにも使える。
// 単位は m、+Y が上、+Z が正面、キャラクターの左が +X (glTF の決まり)。
//
//   build_characters.ps1 が Compile して実行する。
//
// =======================================================================
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr float kPi = 3.14159265f, kTau = 2 * kPi;

struct V { float x = 0, y = 0, z = 0; };
V operator+(V a, V b){ return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b){ return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float s){ return {a.x * s, a.y * s, a.z * s}; }
float Dot(V a, V b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b){ return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(V a){ return std::sqrt(Dot(a, a)); }
V Unit(V a){ const float n = Length(a); return n > 1e-9f ? a * (1 / n) : V{0, 1, 0}; }
V Mix(V a, V b, float t){ return a * (1 - t) + b * t; }
float Mix(float a, float b, float t){ return a * (1 - t) + b * t; }
float Clamp01(float v){ return std::clamp(v, 0.0f, 1.0f); }
float Smooth(float t){ t = Clamp01(t); return t * t * (3 - 2 * t); }

struct Q { float x = 0, y = 0, z = 0, w = 1; };
Q operator*(Q a, Q b){
	return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
		a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Q Inverse(Q q){ return {-q.x, -q.y, -q.z, q.w}; }
Q Unit(Q q){ const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return {q.x / n, q.y / n, q.z / n, q.w / n}; }
Q Turn(V axis, float angle){ const V a = Unit(axis) * std::sin(angle / 2); return {a.x, a.y, a.z, std::cos(angle / 2)}; }
Q TurnX(float a){ return Turn({1, 0, 0}, a); }
Q TurnY(float a){ return Turn({0, 1, 0}, a); }
Q TurnZ(float a){ return Turn({0, 0, 1}, a); }
V Rotate(Q q, V v){ const V u{q.x, q.y, q.z}; return v + Cross(u, Cross(u, v) + v * q.w) * 2; }
Q Between(V from, V to){
	from = Unit(from); to = Unit(to);
	const V c = Cross(from, to);
	return Unit(Q{c.x, c.y, c.z, 1 + Dot(from, to)});
}

// ---- 骨組み ----

enum Bone { Hips, Spine, Chest, Neck, Head, LeftShoulder, LeftArm, LeftForeArm, LeftHand, RightShoulder, RightArm, RightForeArm, RightHand,
	LeftUpLeg, LeftLeg, LeftFoot, LeftToe, RightUpLeg, RightLeg, RightFoot, RightToe, Cape1, Cape2, kBones };
struct Joint { const char* name; int parent; V at, end; };   // end は骨の先 (頂点の重みを決めるのに使う)
constexpr V kArm{0.77f, -0.638f, 0};                         // 初期姿勢の腕の向き
const V kShoulderAt{0.17f, 1.335f, -0.005f}, kElbowAt = kShoulderAt + kArm * 0.265f, kWristAt = kElbowAt + kArm * 0.235f;
V Flip(V v){ return {-v.x, v.y, v.z}; }
const std::array<Joint, kBones>& Skeleton(){
	static const std::array<Joint, kBones> joints = []{
		std::array<Joint, kBones> j{};
		j[Hips] = {"Hips", -1, {0, 0.92f, 0}, {0, 1.0f, 0}};
		j[Spine] = {"Spine", Hips, {0, 1.03f, 0}, {0, 1.14f, 0}};
		j[Chest] = {"Chest", Spine, {0, 1.17f, -0.01f}, {0, 1.34f, -0.01f}};
		j[Neck] = {"Neck", Chest, {0, 1.39f, -0.01f}, {0, 1.46f, 0}};
		j[Head] = {"Head", Neck, {0, 1.48f, 0}, {0, 1.68f, 0}};
		j[Cape1] = {"Cape1", Chest, {0, 1.32f, -0.13f}, {0, 0.98f, -0.19f}};
		j[Cape2] = {"Cape2", Cape1, {0, 0.95f, -0.2f}, {0, 0.6f, -0.26f}};
		for(const bool left : {true, false}){
			const auto side = [&](V v){ return left ? v : Flip(v); };
			const int shoulder = left ? LeftShoulder : RightShoulder, leg = left ? LeftUpLeg : RightUpLeg;
			j[shoulder] = {left ? "LeftShoulder" : "RightShoulder", Chest, side({0.05f, 1.34f, -0.005f}), side(kShoulderAt)};
			j[shoulder + 1] = {left ? "LeftArm" : "RightArm", shoulder, side(kShoulderAt), side(kElbowAt)};
			j[shoulder + 2] = {left ? "LeftForeArm" : "RightForeArm", shoulder + 1, side(kElbowAt), side(kWristAt)};
			j[shoulder + 3] = {left ? "LeftHand" : "RightHand", shoulder + 2, side(kWristAt), side(kWristAt + kArm * 0.15f)};
			j[leg] = {left ? "LeftUpLeg" : "RightUpLeg", Hips, side({0.092f, 0.88f, 0}), side({0.1f, 0.49f, 0.012f})};
			j[leg + 1] = {left ? "LeftLeg" : "RightLeg", leg, side({0.1f, 0.49f, 0.012f}), side({0.105f, 0.09f, -0.02f})};
			j[leg + 2] = {left ? "LeftFoot" : "RightFoot", leg + 1, side({0.105f, 0.09f, -0.02f}), side({0.11f, 0.035f, 0.09f})};
			j[leg + 3] = {left ? "LeftToe" : "RightToe", leg + 2, side({0.11f, 0.03f, 0.09f}), side({0.112f, 0.03f, 0.16f})};
		}
		return j;
	}();
	return joints;
}

// ---- 距離の式 ----

using Field = std::function<float(V)>;
float Union(float a, float b, float k){ const float h = (std::max)(k - std::fabs(a - b), 0.0f) / k; return (std::min)(a, b) - h * h * k * 0.25f; }
float Cut(float a, float b, float k){ return -Union(-a, b, k); }      // a から b を引く
float Both(float a, float b, float k){ return -Union(-a, -b, k); }
float Limb(V p, V a, V b, float ra, float rb){ const V ab = b - a; const float t = Clamp01(Dot(p - a, ab) / Dot(ab, ab)); return Length(p - a - ab * t) - Mix(ra, rb, t); }
float Egg(V p, V c, V r){
	const V d = p - c, a{d.x / r.x, d.y / r.y, d.z / r.z}, b{a.x / r.x, a.y / r.y, a.z / r.z};
	const float k = Length(a), g = Length(b);
	return g > 1e-6f ? k * (k - 1) / g : -(std::min)({r.x, r.y, r.z});
}
float Box(V p, V c, V half, float round){
	const V d{std::fabs(p.x - c.x) - half.x + round, std::fabs(p.y - c.y) - half.y + round, std::fabs(p.z - c.z) - half.z + round};
	return Length({(std::max)(d.x, 0.0f), (std::max)(d.y, 0.0f), (std::max)(d.z, 0.0f)}) + (std::min)((std::max)({d.x, d.y, d.z}), 0.0f) - round;
}
float Ring(V p, V c, float radius, float thick, float squash = 1){ const V d = p - c; const float q = std::hypot(d.x, d.z / squash) - radius; return std::hypot(q * squash, d.y) - thick; }
// 横から見て筒 (高さで半径が変わる)。rx, rz は高さ y の時の半径。
float Tube(V p, float bottom, float top, const std::function<std::array<float, 2>(float)>& radius){
	const auto [rx, rz] = radius(std::clamp(p.y, bottom, top));
	const float d = (std::hypot(p.x / rx, p.z / rz) - 1) * (std::min)(rx, rz);
	return (std::max)({d, bottom - p.y, p.y - top});
}

// ---- 部品 ----

struct Paint { std::array<int, 3> color; float roughness = 0.85f, metallic = 0; };
struct Part {
	int paint = 0;
	std::vector<int> bones;
	V low, high;
	float cell = 0.02f;
	Field field;
};
struct Character {
	std::string name;
	std::vector<Paint> paints;
	std::vector<Part> parts;

	int Color(int r, int g, int b, float roughness = 0.85f, float metallic = 0){ paints.push_back({{r, g, b}, roughness, metallic}); return static_cast<int>(paints.size()) - 1; }
	// 頭の部品は少し大きくする。上から見るゲームでも顔と向きが分かる。
	void Add(int paint, std::vector<int> bones, V low, V high, float cell, Field field){
		if(bones.front() == Head){
			constexpr float grow = 1.13f;
			const V centre{0, 1.47f, 0};
			field = [field = std::move(field), centre](V p){ return field(centre + (p - centre) * (1 / grow)) * grow; };
			low = centre + (low - centre) * grow;
			high = centre + (high - centre) * grow;
		}
		if(cell > 0.0135f) cell *= 1.15f;   // 大きい部品は少し粗くてよい
		parts.push_back({paint, std::move(bones), low, high, cell, std::move(field)});
	}
	// 左を作り、右へ写す。骨は左の番号で書く。
	void Pair(int paint, const std::vector<int>& bones, V low, V high, float cell, const Field& field){
		Add(paint, bones, low, high, cell, field);
		std::vector<int> mirrored;
		for(const int b : bones) mirrored.push_back(b >= LeftShoulder && b <= LeftHand ? b + 4 : b >= LeftUpLeg && b <= LeftToe ? b + 4 : b);
		Add(paint, mirrored, {-high.x, low.y, low.z}, {-low.x, high.y, high.z}, cell, [field](V p){ return field(Flip(p)); });
	}
};

struct Vertex { V position, normal; float u = 0, v = 0; std::array<uint8_t, 4> bones{}; std::array<float, 4> weights{}; };
struct Mesh { std::vector<Vertex> vertices; std::vector<uint32_t> indices; };

V Gradient(const Field& f, V p, float h = 0.0015f){
	return {f({p.x + h, p.y, p.z}) - f({p.x - h, p.y, p.z}), f({p.x, p.y + h, p.z}) - f({p.x, p.y - h, p.z}), f({p.x, p.y, p.z + h}) - f({p.x, p.y, p.z - h})};
}

// Surface Nets: 境目を含む升目ごとに頂点を 1 つ置き、隣どうしをつなぐ。
void Polygonize(const Part& part, Mesh& mesh){
	const float cell = part.cell;
	const V low = part.low - V{cell, cell, cell} * 1.5f, size = part.high - low;
	const int nx = static_cast<int>(size.x / cell) + 3, ny = static_cast<int>(size.y / cell) + 3, nz = static_cast<int>(size.z / cell) + 3;
	const auto at = [&](int x, int y, int z){ return static_cast<size_t>((z * ny + y) * nx + x); };
	const auto point = [&](int x, int y, int z){ return low + V{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} * cell; };
	std::vector<float> value(static_cast<size_t>(nx) * ny * nz);
	for(int z = 0; z < nz; ++z) for(int y = 0; y < ny; ++y) for(int x = 0; x < nx; ++x) value[at(x, y, z)] = part.field(point(x, y, z));
	std::vector<int> index(value.size(), -1);
	for(int z = 0; z + 1 < nz; ++z) for(int y = 0; y + 1 < ny; ++y) for(int x = 0; x + 1 < nx; ++x){
		V sum;
		int crossings = 0;
		const auto edge = [&](int ax, int ay, int az, int bx, int by, int bz){
			const float a = value[at(x + ax, y + ay, z + az)], b = value[at(x + bx, y + by, z + bz)];
			if((a < 0) == (b < 0)) return;
			sum = sum + Mix(point(x + ax, y + ay, z + az), point(x + bx, y + by, z + bz), a / (a - b));
			++crossings;
		};
		for(int i = 0; i < 2; ++i) for(int j = 0; j < 2; ++j){ edge(0, i, j, 1, i, j); edge(i, 0, j, i, 1, j); edge(i, j, 0, i, j, 1); }
		if(crossings == 0) continue;
		V p = sum * (1.0f / static_cast<float>(crossings));
		for(int k = 0; k < 3; ++k){   // 式の表面へ寄せる
			const V g = Gradient(part.field, p) * (1 / 0.003f);
			const float slope = Dot(g, g);
			if(slope < 0.05f) break;
			const V move = g * (-part.field(p) / slope);
			if(Length(move) > cell) break;
			p = p + move;
		}
		index[at(x, y, z)] = static_cast<int>(mesh.vertices.size());
		mesh.vertices.push_back({p, Unit(Gradient(part.field, p))});
	}
	const auto quad = [&](int a, int b, int c, int d, bool flip){
		if(a < 0 || b < 0 || c < 0 || d < 0) return;
		const std::array<int, 6> order = flip ? std::array{a, c, b, a, d, c} : std::array{a, b, c, a, c, d};
		for(const int i : order) mesh.indices.push_back(static_cast<uint32_t>(i));
	};
	for(int z = 1; z + 1 < nz; ++z) for(int y = 1; y + 1 < ny; ++y) for(int x = 1; x + 1 < nx; ++x){
		const bool inside = value[at(x, y, z)] < 0;
		if(inside != (value[at(x + 1, y, z)] < 0)) quad(index[at(x, y - 1, z - 1)], index[at(x, y, z - 1)], index[at(x, y, z)], index[at(x, y - 1, z)], !inside);
		if(inside != (value[at(x, y + 1, z)] < 0)) quad(index[at(x - 1, y, z - 1)], index[at(x - 1, y, z)], index[at(x, y, z)], index[at(x, y, z - 1)], !inside);
		if(inside != (value[at(x, y, z + 1)] < 0)) quad(index[at(x - 1, y - 1, z)], index[at(x, y - 1, z)], index[at(x, y, z)], index[at(x - 1, y, z)], !inside);
	}
}

Mesh Build(const Character& character){
	Mesh out;
	const float columns = static_cast<float>(character.paints.size());
	for(size_t self = 0; self < character.parts.size(); ++self){
		const Part& part = character.parts[self];
		Mesh mesh;
		Polygonize(part, mesh);
		const auto others = [&](V p, bool includeSelf){
			float nearest = 1;
			for(size_t i = 0; i < character.parts.size(); ++i){
				if(i == self && !includeSelf) continue;
				const Part& other = character.parts[i];
				if(p.x < other.low.x - 0.15f || p.y < other.low.y - 0.15f || p.z < other.low.z - 0.15f || p.x > other.high.x + 0.15f || p.y > other.high.y + 0.15f || p.z > other.high.z + 0.15f) continue;
				nearest = (std::min)(nearest, other.field(p));
			}
			return nearest;
		};
		std::vector<bool> buried(mesh.vertices.size());
		for(size_t i = 0; i < mesh.vertices.size(); ++i){
			Vertex& vertex = mesh.vertices[i];
			buried[i] = others(vertex.position, false) < -0.03f;
			if(buried[i]) continue;
			float blocked = 0, weight = 1;
			for(const float h : {0.012f, 0.03f, 0.06f, 0.1f}){
				blocked += weight * (h - (std::min)(others(vertex.position + vertex.normal * h, true), h)) / h;
				weight *= 0.75f;
			}
			const float open = Clamp01(1 - blocked * 0.42f);
			vertex.u = (static_cast<float>(part.paint) + 0.5f) / columns;
			// glTF の v は上が 0。上を向いた面を少し明るく、下を向いた面を少し暗くする。
			vertex.v = 1 - std::clamp(open * 0.8f + 0.1f + 0.1f * vertex.normal.y, 0.02f, 0.98f);
			std::array<std::pair<float, int>, kBones> near{};
			size_t count = 0;
			for(const int b : part.bones){
				const Joint& joint = Skeleton()[static_cast<size_t>(b)];
				const V ab = joint.end - joint.at;
				const float d = Length(vertex.position - joint.at - ab * Clamp01(Dot(vertex.position - joint.at, ab) / Dot(ab, ab)));
				near[count++] = {1 / std::pow(d * d + 0.0006f, 2.6f), b};
			}
			std::sort(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(count), [](const auto& a, const auto& b){ return a.first > b.first; });
			count = (std::min)(count, size_t{4});
			float total = 0;
			for(size_t k = 0; k < count; ++k) total += near[k].first;
			for(size_t k = 0; k < count; ++k){ vertex.bones[k] = static_cast<uint8_t>(near[k].second); vertex.weights[k] = near[k].first / total; }
		}
		// 他の部品の奥に隠れた面は捨てる。
		std::vector<int> moved(mesh.vertices.size(), -1);
		for(size_t i = 0; i < mesh.indices.size(); i += 3){
			const std::array<uint32_t, 3> t{mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
			if(buried[t[0]] || buried[t[1]] || buried[t[2]]) continue;
			const V a = mesh.vertices[t[0]].position, b = mesh.vertices[t[1]].position, d = mesh.vertices[t[2]].position;
			if(Length(Cross(b - a, d - a)) < 1e-9f) continue;
			for(const uint32_t k : t){
				if(moved[k] < 0){ moved[k] = static_cast<int>(out.vertices.size()); out.vertices.push_back(mesh.vertices[k]); }
				out.indices.push_back(static_cast<uint32_t>(moved[k]));
			}
		}
	}
	return out;
}

// ---- PNG (無圧縮) ----

std::string Png(int width, int height, const std::vector<uint8_t>& rgb){
	const auto big = [](uint32_t v){ return std::string{static_cast<char>(v >> 24), static_cast<char>(v >> 16), static_cast<char>(v >> 8), static_cast<char>(v)}; };
	const auto chunk = [&](const std::string& type, const std::string& data){
		uint32_t crc = 0xFFFFFFFFu;
		for(const char c : type + data){
			crc ^= static_cast<uint8_t>(c);
			for(int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0u);
		}
		return big(static_cast<uint32_t>(data.size())) + type + data + big(~crc);
	};
	std::string raw;
	for(int y = 0; y < height; ++y){
		raw += '\0';
		raw.append(reinterpret_cast<const char*>(&rgb[static_cast<size_t>(y) * width * 3]), static_cast<size_t>(width) * 3);
	}
	uint32_t a = 1, b = 0;
	for(const char c : raw){ a = (a + static_cast<uint8_t>(c)) % 65521; b = (b + a) % 65521; }
	std::string body = "\x78\x01";
	for(size_t at = 0; at < raw.size(); at += 65535){
		const uint16_t size = static_cast<uint16_t>((std::min)(raw.size() - at, size_t{65535})), inverse = static_cast<uint16_t>(~size);
		body += at + size >= raw.size() ? '\1' : '\0';
		body.append(reinterpret_cast<const char*>(&size), 2);
		body.append(reinterpret_cast<const char*>(&inverse), 2);
		body.append(raw, at, size);
	}
	body += big((b << 16) | a);
	return "\x89PNG\r\n\x1a\n" + chunk("IHDR", big(static_cast<uint32_t>(width)) + big(static_cast<uint32_t>(height)) + std::string("\x08\x02\0\0\0", 5)) + chunk("IDAT", body) + chunk("IEND", "");
}

constexpr int kColumn = 16, kRows = 64;
std::string ColorSheet(const std::vector<Paint>& paints){
	const int width = kColumn * static_cast<int>(paints.size());
	std::vector<uint8_t> rgb(static_cast<size_t>(width) * kRows * 3);
	for(int y = 0; y < kRows; ++y) for(int x = 0; x < width; ++x) for(size_t c = 0; c < 3; ++c){
		const float light = 1 - (static_cast<float>(y) + 0.5f) / kRows;
		const float color = static_cast<float>(paints[static_cast<size_t>(x / kColumn)].color[c]);
		const std::array<float, 3> cool{0.40f, 0.42f, 0.54f};   // 影は少し青い
		const float shade = light < 0.8f ? Mix(cool[c], 1.0f, Smooth(light / 0.8f)) : 1 + (light - 0.8f) * 0.5f;
		rgb[(static_cast<size_t>(y) * width + x) * 3 + c] = static_cast<uint8_t>(std::clamp(color * shade, 0.0f, 255.0f));
	}
	return Png(width, kRows, rgb);
}
std::string SurfaceSheet(const std::vector<Paint>& paints){   // G = 粗さ, B = 金属
	const int width = kColumn * static_cast<int>(paints.size());
	std::vector<uint8_t> rgb(static_cast<size_t>(width) * 8 * 3, 255);
	for(int y = 0; y < 8; ++y) for(int x = 0; x < width; ++x){
		const Paint& paint = paints[static_cast<size_t>(x / kColumn)];
		rgb[(static_cast<size_t>(y) * width + x) * 3 + 1] = static_cast<uint8_t>(paint.roughness * 255);
		rgb[(static_cast<size_t>(y) * width + x) * 3 + 2] = static_cast<uint8_t>(paint.metallic * 255);
	}
	return Png(width, 8, rgb);
}

// ---- glb ----

std::string Text(float v){ char text[32]; std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(v)); return text; }
std::string Text(V v){ return "[" + Text(v.x) + "," + Text(v.y) + "," + Text(v.z) + "]"; }

struct Glb {
	std::string bin, views, accessors;
	int viewCount = 0, accessorCount = 0;

	int View(const void* data, size_t bytes, const char* target = ""){
		while(bin.size() % 4) bin += '\0';
		views += std::string(viewCount ? "," : "") + "{\"buffer\":0,\"byteOffset\":" + std::to_string(bin.size()) + ",\"byteLength\":" + std::to_string(bytes) + target + "}";
		bin.append(static_cast<const char*>(data), bytes);
		return viewCount++;
	}
	int Accessor(const void* data, size_t bytes, size_t count, int component, const char* type, const std::string& range = {}, const char* target = ""){
		const int view = View(data, bytes, target);
		accessors += std::string(accessorCount ? "," : "") + "{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" + std::to_string(component) +
			",\"count\":" + std::to_string(count) + ",\"type\":\"" + type + "\"" + range + "}";
		return accessorCount++;
	}
	// node 0 が全体、1 が体、2 からが骨。
	static std::string Nodes(bool body){
		const auto& joints = Skeleton();
		std::string nodes = std::string("{\"name\":\"Character\",\"children\":[1,2]},{\"name\":\"Body\"") + (body ? ",\"mesh\":0,\"skin\":0" : "") + "}";
		for(int i = 0; i < kBones; ++i){
			const Joint& joint = joints[static_cast<size_t>(i)];
			std::string children;
			for(int k = 0; k < kBones; ++k) if(joints[static_cast<size_t>(k)].parent == i) children += (children.empty() ? "" : ",") + std::to_string(k + 2);
			const V offset = joint.parent < 0 ? joint.at : joint.at - joints[static_cast<size_t>(joint.parent)].at;
			nodes += std::string(",{\"name\":\"") + joint.name + "\",\"translation\":" + Text(offset) + (children.empty() ? "" : ",\"children\":[" + children + "]") + "}";
		}
		return nodes;
	}
	bool Save(const std::filesystem::path& path, bool body, const std::string& rest){
		while(bin.size() % 4) bin += '\0';
		std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Tools/Characters\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[" + Nodes(body) + "]," + rest +
			",\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}],\"bufferViews\":[" + views + "],\"accessors\":[" + accessors + "]}";
		while(json.size() % 4) json += ' ';
		std::ofstream file(path, std::ios::binary);
		const auto word = [&](uint32_t v){ file.write(reinterpret_cast<const char*>(&v), 4); };
		word(0x46546C67); word(2); word(static_cast<uint32_t>(28 + json.size() + bin.size()));
		word(static_cast<uint32_t>(json.size())); word(0x4E4F534A); file << json;
		word(static_cast<uint32_t>(bin.size())); word(0x004E4942); file.write(bin.data(), static_cast<std::streamsize>(bin.size()));
		return file.flush().good();
	}
};

bool SaveCharacter(const std::filesystem::path& folder, const Character& character){
	const Mesh mesh = Build(character);
	const size_t count = mesh.vertices.size();
	std::vector<V> positions, normals;
	std::vector<std::array<float, 2>> uvs;
	std::vector<std::array<uint8_t, 4>> bones;
	std::vector<std::array<float, 4>> weights;
	V low = mesh.vertices[0].position, high = low;
	for(const Vertex& v : mesh.vertices){
		positions.push_back(v.position); normals.push_back(v.normal); uvs.push_back({v.u, v.v}); bones.push_back(v.bones); weights.push_back(v.weights);
		low = {(std::min)(low.x, v.position.x), (std::min)(low.y, v.position.y), (std::min)(low.z, v.position.z)};
		high = {(std::max)(high.x, v.position.x), (std::max)(high.y, v.position.y), (std::max)(high.z, v.position.z)};
	}
	std::vector<std::array<float, 16>> inverse;
	for(const Joint& joint : Skeleton()) inverse.push_back({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -joint.at.x, -joint.at.y, -joint.at.z, 1});
	Glb glb;
	constexpr const char* kArray = ",\"target\":34962";
	const std::string p = std::to_string(glb.Accessor(positions.data(), count * 12, count, 5126, "VEC3", ",\"min\":" + Text(low) + ",\"max\":" + Text(high), kArray));
	const std::string n = std::to_string(glb.Accessor(normals.data(), count * 12, count, 5126, "VEC3", {}, kArray));
	const std::string t = std::to_string(glb.Accessor(uvs.data(), count * 8, count, 5126, "VEC2", {}, kArray));
	const std::string j = std::to_string(glb.Accessor(bones.data(), count * 4, count, 5121, "VEC4", {}, kArray));
	const std::string w = std::to_string(glb.Accessor(weights.data(), count * 16, count, 5126, "VEC4", {}, kArray));
	const std::string i = std::to_string(glb.Accessor(mesh.indices.data(), mesh.indices.size() * 4, mesh.indices.size(), 5125, "SCALAR", {}, ",\"target\":34963"));
	const std::string m = std::to_string(glb.Accessor(inverse.data(), inverse.size() * 64, inverse.size(), 5126, "MAT4"));
	const std::string color = ColorSheet(character.paints), surface = SurfaceSheet(character.paints);
	const std::string colorView = std::to_string(glb.View(color.data(), color.size())), surfaceView = std::to_string(glb.View(surface.data(), surface.size()));
	std::string joints;
	for(int k = 0; k < kBones; ++k) joints += (k ? "," : "") + std::to_string(k + 2);
	std::printf("%-10s %6zu vertices %6zu triangles  height %.2f m\n", character.name.c_str(), count, mesh.indices.size() / 3, high.y - low.y);
	return glb.Save(folder / (character.name + ".glb"), true,
		"\"meshes\":[{\"name\":\"" + character.name + "\",\"primitives\":[{\"attributes\":{\"POSITION\":" + p + ",\"NORMAL\":" + n + ",\"TEXCOORD_0\":" + t + ",\"JOINTS_0\":" + j +
		",\"WEIGHTS_0\":" + w + "},\"indices\":" + i + ",\"material\":0}]}],\"skins\":[{\"inverseBindMatrices\":" + m + ",\"skeleton\":2,\"joints\":[" + joints + "]}]," +
		"\"materials\":[{\"name\":\"" + character.name + "\",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},\"metallicRoughnessTexture\":{\"index\":1}}}]," +
		"\"textures\":[{\"source\":0,\"sampler\":0},{\"source\":1,\"sampler\":0}],\"samplers\":[{\"wrapS\":33071,\"wrapT\":33071}]," +
		"\"images\":[{\"name\":\"" + character.name + "_color\",\"mimeType\":\"image/png\",\"bufferView\":" + colorView + "},{\"name\":\"" + character.name + "_surface\",\"mimeType\":\"image/png\",\"bufferView\":" + surfaceView + "}]");
}

// ---- 体の部品 ----

const std::vector<int> kTorso{Hips, Spine, Chest, LeftShoulder, RightShoulder};
const std::vector<int> kArms{LeftArm, LeftForeArm}, kLegs{Hips, LeftUpLeg, LeftLeg}, kBoots{LeftLeg, LeftFoot, LeftToe};

void AddFace(Character& c, int skin, int dark, int white, int lips, bool brows){
	c.Add(skin, {Head, Neck}, {-0.17f, 1.36f, -0.15f}, {0.17f, 1.79f, 0.18f}, 0.0155f, [](V p){
		float d = Egg(p, {0, 1.63f, 0.005f}, {0.132f, 0.142f, 0.138f});
		d = Union(d, Egg(p, {0, 1.555f, 0.035f}, {0.092f, 0.082f, 0.092f}), 0.06f);
		d = Union(d, Egg(p, {0, 1.592f, 0.143f}, {0.017f, 0.019f, 0.022f}), 0.02f);
		const V side{std::fabs(p.x), p.y, p.z};
		d = Union(d, Egg(side, {0.133f, 1.605f, 0.0f}, {0.018f, 0.034f, 0.025f}), 0.015f);
		return Union(d, Limb(p, {0, 1.36f, -0.01f}, {0, 1.5f, 0}, 0.055f, 0.05f), 0.03f);
	});
	c.Pair(dark, {Head}, {0.025f, 1.58f, 0.1f}, {0.08f, 1.66f, 0.16f}, 0.007f, [](V p){ return Egg(p, {0.05f, 1.62f, 0.128f}, {0.0165f, 0.026f, 0.013f}); });
	c.Pair(white, {Head}, {0.04f, 1.62f, 0.12f}, {0.06f, 1.645f, 0.15f}, 0.004f, [](V p){ return Egg(p, {0.0535f, 1.631f, 0.139f}, {0.0055f, 0.0065f, 0.005f}); });
	c.Add(lips, {Head}, {-0.035f, 1.53f, 0.1f}, {0.035f, 1.555f, 0.15f}, 0.005f, [](V p){ return Limb({std::fabs(p.x), p.y, p.z}, {0, 1.54f, 0.127f}, {0.022f, 1.5435f, 0.121f}, 0.0055f, 0.004f); });
	if(brows) c.Pair(c.paints.size() > 5 ? 5 : dark, {Head}, {0.02f, 1.65f, 0.1f}, {0.09f, 1.69f, 0.16f}, 0.007f, [](V p){ return Limb(p, {0.031f, 1.665f, 0.134f}, {0.071f, 1.669f, 0.119f}, 0.0075f, 0.005f); });
}
void AddHands(Character& c, int paint, float grow = 1){
	c.Pair(paint, {LeftHand, LeftForeArm}, {0.5f, 0.83f, -0.09f}, {0.75f, 1.05f, 0.11f}, 0.0105f, [grow](V p){
		const V w = kWristAt, d = kArm, out{0.638f, 0.77f, 0};
		float v = Union(Limb(p, w - d * 0.02f, w + d * 0.03f, 0.027f * grow, 0.03f * grow), Egg(p, w + d * 0.055f, {0.04f * grow, 0.042f * grow, 0.043f * grow}), 0.03f);
		for(int i = 0; i < 4; ++i){
			const float z = (static_cast<float>(i) - 1.5f) * 0.0195f * grow, length = i == 0 || i == 3 ? 0.13f : 0.145f;
			const V knuckle = w + d * 0.08f + V{0, 0, z}, tip = w + d * length + V{0, 0, z * 0.9f} - out * 0.014f;
			v = Union(v, Limb(p, knuckle, tip, 0.0125f * grow, 0.0115f * grow), 0.008f);
		}
		return Union(v, Limb(p, w + d * 0.035f + V{0, 0, 0.032f}, w + d * 0.085f + V{0, 0, 0.066f} - out * 0.01f, 0.0145f * grow, 0.0125f * grow), 0.015f);
	});
}
void AddTorso(Character& c, int paint, float bulk){
	c.Add(paint, kTorso, {-0.24f, 0.86f, -0.17f}, {0.24f, 1.43f, 0.18f}, 0.021f, [bulk](V p){
		float d = Egg(p, {0, 1.24f, -0.005f}, {0.152f * bulk, 0.165f, 0.112f * bulk});
		d = Union(d, Egg(p, {0, 1.03f, 0.0f}, {0.128f * bulk, 0.16f, 0.1f * bulk}), 0.09f);
		const V side{std::fabs(p.x), p.y, p.z};
		return Union(d, Limb(side, {0.03f, 1.355f, -0.005f}, {0.155f, 1.335f, -0.005f}, 0.055f, 0.06f * bulk), 0.05f);
	});
}
void AddSleeves(Character& c, int paint, float shoulder, float elbow, float cuff, float until = 1){
	const V end = Mix(kElbowAt, kWristAt, until);
	c.Pair(paint, kArms, {0.08f, end.y - 0.1f, -0.1f}, {end.x + 0.1f, 1.43f, 0.1f}, 0.0175f, [=](V p){
		const float d = Union(Limb(p, kShoulderAt - kArm * 0.01f, kElbowAt, shoulder, elbow), Limb(p, kElbowAt, end, elbow, cuff), 0.02f);
		return Both(d, Dot(p - end, kArm) - 0.008f, 0.02f);
	});
}
void AddTrousers(Character& c, int paint, float bulk, float hem = 0.16f){
	const std::vector<int> bones{Hips, LeftUpLeg, LeftLeg, RightUpLeg, RightLeg};
	c.Add(paint, bones, {-0.21f, hem - 0.02f, -0.15f}, {0.21f, 1.02f, 0.15f}, 0.0205f, [=](V p){
		const V side{std::fabs(p.x), p.y, p.z};
		const float leg = Union(Limb(side, {0.088f, 0.84f, 0}, {0.1f, 0.49f, 0.012f}, 0.082f * bulk, 0.058f * bulk), Limb(side, {0.1f, 0.49f, 0.012f}, {0.105f, 0.12f, -0.015f}, 0.058f * bulk, 0.05f * bulk), 0.02f);
		const float hips = Egg(p, {0, 0.92f, 0}, {0.142f * bulk, 0.1f, 0.108f * bulk});
		return Both(Union(hips, leg, 0.045f), hem - p.y, 0.022f);
	});
}
void AddBoots(Character& c, int paint, int sole, float top, float bulk = 1){
	c.Pair(paint, kBoots, {0.02f, 0.0f, -0.11f}, {0.2f, top + 0.03f, 0.2f}, 0.0155f, [=](V p){
		float d = Limb(p, {0.107f, 0.06f, -0.03f}, {0.112f, 0.045f, 0.115f}, 0.055f * bulk, 0.052f * bulk);
		d = Union(d, Limb(p, {0.106f, 0.1f, -0.025f}, {0.1035f, top, 0.0f}, 0.055f * bulk, 0.066f * bulk), 0.05f);
		return Both((std::max)(d, 0.022f - p.y), p.y - top, 0.02f);
	});
	c.Pair(sole, {LeftFoot, LeftToe}, {0.02f, -0.01f, -0.12f}, {0.2f, 0.04f, 0.21f}, 0.0155f, [=](V p){
		const V flat{p.x, 0.05f, p.z};
		return Both(Limb(flat, {0.107f, 0.05f, -0.03f}, {0.112f, 0.05f, 0.118f}, 0.061f * bulk, 0.058f * bulk), std::fabs(p.y - 0.014f) - 0.014f, 0.008f);
	});
}
void AddBelt(Character& c, int leather, int metal, float bulk){
	c.Add(leather, {Hips, Spine}, {-0.21f, 0.93f, -0.17f}, {0.21f, 1.0f, 0.17f}, 0.015f, [=](V p){ return Ring(p, {0, 0.965f, 0}, 0.137f * bulk, 0.021f, 0.79f); });
	c.Add(metal, {Hips, Spine}, {-0.04f, 0.93f, 0.08f}, {0.04f, 1.0f, 0.17f}, 0.009f, [=](V p){ return Box(p, {0, 0.965f, 0.108f * bulk + 0.018f}, {0.028f, 0.024f, 0.011f}, 0.008f); });
}
void AddCape(Character& c, int paint, float bottom, float width){
	c.Add(paint, {Chest, Cape1, Cape2}, {-width - 0.06f, bottom - 0.02f, -0.36f}, {width + 0.06f, 1.42f, 0.02f}, 0.0134f, [=](V p){
		const float t = Clamp01((1.39f - p.y) / (1.39f - bottom)), half = Mix(0.15f, width, std::sqrt(t));
		const float z = -0.105f - 0.13f * t + 0.30f * p.x * p.x / (half * half) * 0.28f + 0.012f * t * std::sin(p.x * 42.0f);
		return Both((std::max)(std::fabs(p.x) - half, (std::max)(bottom - p.y, p.y - 1.39f)), std::fabs(p.z - z) * 0.85f - 0.0135f, 0.012f);
	});
}

// 灯籠の庭の主人公: 青緑のコートに赤い襟巻き。
Character Keeper(){
	Character c{"Keeper"};
	const int skin = c.Color(236, 184, 150, 0.65f), dark = c.Color(34, 26, 30, 0.3f), white = c.Color(250, 250, 250, 0.4f), lips = c.Color(158, 86, 78, 0.6f);
	const int coat = c.Color(44, 122, 128, 0.9f), hair = c.Color(98, 58, 36, 0.7f), trousers = c.Color(72, 62, 70, 0.9f), leather = c.Color(112, 70, 42, 0.6f);
	const int scarf = c.Color(206, 62, 48, 0.95f), brass = c.Color(222, 172, 78, 0.35f, 0.9f), trim = c.Color(232, 212, 172, 0.9f), sole = c.Color(48, 36, 32, 0.9f);
	AddFace(c, skin, dark, white, lips, true);
	c.Add(hair, {Head}, {-0.19f, 1.5f, -0.2f}, {0.19f, 1.84f, 0.2f}, 0.0145f, [](V p){
		float d = Egg(p, {0, 1.655f, -0.012f}, {0.152f, 0.152f, 0.156f});
		d = Cut(d, Egg(p, {0, 1.56f, 0.15f}, {0.118f, 0.135f, 0.14f}), 0.02f);                              // 顔
		d = Cut(d, 1.53f - p.y, 0.03f) > d ? (std::max)(d, 1.53f - p.y) : d;
		for(const auto& [a, b, r] : {std::tuple{V{-0.07f, 1.77f, 0.08f}, V{0.045f, 1.695f, 0.148f}, 0.036f}, {V{-0.06f, 1.77f, 0.07f}, V{-0.095f, 1.68f, 0.118f}, 0.034f},
			{V{0.03f, 1.78f, 0.06f}, V{0.105f, 1.69f, 0.108f}, 0.034f}, {V{0.0f, 1.8f, -0.02f}, V{0.05f, 1.825f, -0.075f}, 0.028f}, {V{-0.04f, 1.79f, -0.03f}, V{-0.075f, 1.81f, -0.09f}, 0.026f},
			{V{0.1f, 1.6f, -0.07f}, V{0.12f, 1.53f, -0.09f}, 0.034f}, {V{-0.1f, 1.6f, -0.07f}, V{-0.12f, 1.53f, -0.09f}, 0.034f}, {V{0.0f, 1.6f, -0.12f}, V{0.0f, 1.52f, -0.14f}, 0.045f}})
			d = Union(d, Limb(p, a, b, r, 0.007f), 0.022f);
		return d;
	});
	AddTorso(c, coat, 1);
	AddSleeves(c, coat, 0.066f, 0.05f, 0.052f, 0.93f);
	c.Pair(trim, {LeftForeArm}, {0.42f, 0.95f, -0.09f}, {0.62f, 1.13f, 0.09f}, 0.0125f, [](V p){
		const V at = Mix(kElbowAt, kWristAt, 0.88f);
		const float along = Dot(p - at, kArm);
		return Both(Length(p - at - kArm * along) - 0.058f, std::fabs(along) - 0.02f, 0.014f);
	});
	AddHands(c, skin);
	AddTrousers(c, trousers, 1);
	// すその広がったコート。前は開いている。
	c.Add(coat, {Hips, LeftUpLeg, RightUpLeg}, {-0.27f, 0.6f, -0.26f}, {0.27f, 0.98f, 0.24f}, 0.0135f, [](V p){
		const float gap = std::fabs(p.x) - 0.008f - 0.16f * Clamp01(0.93f - p.y);
		const float t = Clamp01((0.975f - p.y) / 0.355f), rx = 0.142f + 0.085f * t, rz = 0.113f + 0.09f * t;
		const float wall = std::fabs((std::hypot(p.x / rx, p.z / rz) - 0.93f) * (std::min)(rx, rz)) - 0.0125f;   // 厚さ 2.5 cm の布
		return Cut(Both(wall, std::fabs(p.y - 0.7975f) - 0.1775f, 0.012f), (std::max)(gap, -p.z), 0.014f);
	});
	AddBelt(c, leather, brass, 1.04f);
	for(const float y : {1.08f, 1.16f, 1.24f}) c.Add(brass, {Spine, Chest}, {-0.02f, y - 0.02f, 0.06f}, {0.02f, y + 0.02f, 0.14f}, 0.007f, [y](V p){ return Egg(p, {0, y, y < 1.1f ? 0.103f : 0.109f}, {0.013f, 0.013f, 0.008f}); });
	c.Add(scarf, {Neck, Chest}, {-0.16f, 1.34f, -0.15f}, {0.16f, 1.5f, 0.17f}, 0.0165f, [](V p){
		return Union(Ring(p, {0, 1.405f, 0.004f}, 0.082f, 0.037f, 1.0f), Ring(p, {0.008f, 1.44f, 0.006f}, 0.076f, 0.029f, 1.0f), 0.012f);
	});
	c.Add(scarf, {Chest, Cape1, Cape2}, {-0.03f, 0.88f, -0.28f}, {0.13f, 1.43f, -0.04f}, 0.0155f, [](V p){   // 背中に流れる端
		const float t = Clamp01((1.41f - p.y) / 0.5f);
		return Box(p, {0.05f + 0.012f * std::sin(t * 6), 1.155f, -0.098f - 0.1f * t}, {0.038f + 0.012f * t, 0.255f, 0.014f}, 0.012f) * 0.95f;
	});
	AddBoots(c, leather, sole, 0.3f);
	c.Pair(trim, {LeftLeg}, {0.0f, 0.26f, -0.1f}, {0.21f, 0.34f, 0.11f}, 0.0145f, [](V p){ return Ring(p, {0.1035f, 0.3f, 0.0f}, 0.06f, 0.017f); });
	return c;
}

// 庭の見張り: 面頬の兜に赤い房と外套。
Character Guard(){
	Character c{"Guard"};
	const int steel = c.Color(150, 156, 170, 0.38f, 0.85f), black = c.Color(22, 20, 26, 0.6f), cloth = c.Color(150, 32, 40, 0.92f), brass = c.Color(214, 160, 70, 0.35f, 0.9f);
	const int mail = c.Color(82, 84, 96, 0.55f, 0.6f), leather = c.Color(70, 48, 38, 0.7f), sole = c.Color(36, 30, 30, 0.9f), eyes = c.Color(255, 206, 96, 0.4f);
	const Field helmet = [](V p){
		float d = Union(Egg(p, {0, 1.64f, 0.0f}, {0.152f, 0.165f, 0.166f}), Tube(p, 1.46f, 1.64f, [](float y){ return std::array{0.13f + (1.64f - y) * 0.1f, 0.142f + (1.64f - y) * 0.1f}; }), 0.03f);
		return Union(d, Limb(p, {0, 1.83f, 0.05f}, {0, 1.5f, 0.182f}, 0.008f, 0.012f), 0.05f);                 // 鼻筋
	};
	c.Add(steel, {Head}, {-0.19f, 1.44f, -0.2f}, {0.19f, 1.86f, 0.23f}, 0.0145f, [helmet](V p){
		const float slit = Box(p, {0, 1.63f, 0.18f}, {0.092f, 0.013f, 0.075f}, 0.008f), breath = (std::max)(std::fabs(std::fabs(p.x) - 0.045f) - 0.0065f, Box(p, {0, 1.55f, 0.18f}, {0.08f, 0.032f, 0.075f}, 0.005f));
		return Cut(Cut(helmet(p), slit, 0.008f), breath, 0.006f);
	});
	c.Add(black, {Head}, {-0.15f, 1.5f, -0.05f}, {0.15f, 1.7f, 0.16f}, 0.02f, [](V p){ return Egg(p, {0, 1.61f, 0.0f}, {0.136f, 0.13f, 0.149f}); });
	c.Pair(eyes, {Head}, {0.025f, 1.61f, 0.11f}, {0.075f, 1.65f, 0.17f}, 0.006f, [](V p){ return Egg(p, {0.05f, 1.63f, 0.139f}, {0.017f, 0.0095f, 0.012f}); });
	c.Add(brass, {Head}, {-0.18f, 1.67f, -0.19f}, {0.18f, 1.73f, 0.2f}, 0.0125f, [](V p){ return Ring(p, {0, 1.7f, 0.0f}, 0.143f, 0.0145f, 1.09f); });
	c.Add(cloth, {Head}, {-0.05f, 1.62f, -0.31f}, {0.05f, 1.97f, 0.1f}, 0.0155f, [](V p){                       // 房
		const float angle = std::atan2(p.y - 1.66f, -(p.z + 0.0f)), reach = std::hypot(p.y - 1.66f, p.z);
		const float along = Clamp01((angle - 0.05f) / 1.9f), wave = 0.012f * std::sin(angle * 11);
		return Both(std::hypot((reach - 0.19f - wave - 0.02f * along) * 0.75f, p.x) - 0.034f, (std::max)(0.02f - angle, angle - 1.95f) * 0.2f, 0.02f);
	});
	AddTorso(c, mail, 1.08f);
	c.Add(mail, {Neck, Chest, Head}, {-0.14f, 1.33f, -0.14f}, {0.14f, 1.57f, 0.15f}, 0.013f, [](V p){ return Union(Limb(p, {0, 1.36f, -0.01f}, {0, 1.55f, 0}, 0.078f, 0.07f), Ring(p, {0, 1.415f, 0}, 0.086f, 0.034f), 0.03f); });
	c.Add(steel, {Spine, Chest}, {-0.21f, 1.06f, -0.17f}, {0.21f, 1.41f, 0.18f}, 0.0185f, [](V p){            // 胸当て
		const float d = Union(Egg(p, {0, 1.245f, -0.003f}, {0.18f, 0.18f, 0.141f}), Limb(p, {0, 1.36f, 0.09f}, {0, 1.12f, 0.137f}, 0.012f, 0.016f), 0.05f);
		return Cut((std::max)(d, 1.09f - p.y), Limb({std::fabs(p.x), p.y, p.z}, {0.2f, 1.3f, 0}, {0.3f, 1.28f, 0}, 0.068f, 0.09f), 0.015f);
	});
	c.Pair(steel, {LeftArm, LeftShoulder}, {0.08f, 1.2f, -0.13f}, {0.33f, 1.45f, 0.13f}, 0.0155f, [](V p){     // 肩当て
		const V at = kShoulderAt + kArm * 0.02f;
		float d = 1;
		for(int i = 0; i < 2; ++i){
			const V centre = at + kArm * (0.055f * static_cast<float>(i));
			const float r = 0.108f - 0.012f * static_cast<float>(i);
			d = (std::min)(d, Both(Length(p - centre) - r, Dot(p - centre, kArm) - 0.052f, 0.012f));
		}
		return d;
	});
	AddSleeves(c, mail, 0.066f, 0.054f, 0.05f, 0.8f);
	c.Pair(steel, {LeftForeArm}, {0.38f, 0.93f, -0.1f}, {0.63f, 1.17f, 0.1f}, 0.0145f, [](V p){                // 籠手
		const float along = Dot(p - kElbowAt, kArm), radius = Length(p - kElbowAt - kArm * along);
		return Both(radius - (0.066f - 0.05f * (along - 0.05f)) - 0.012f * Smooth((0.1f - along) / 0.05f), std::fabs(along - 0.135f) - 0.085f, 0.026f);
	});
	AddHands(c, leather, 1.12f);
	AddTrousers(c, mail, 1.04f);
	c.Pair(steel, {LeftUpLeg}, {0.0f, 0.5f, -0.11f}, {0.21f, 0.85f, 0.12f}, 0.0175f, [](V p){                  // 腿当て
		return Both(Limb(p, {0.094f, 0.82f, 0.006f}, {0.1f, 0.54f, 0.016f}, 0.097f, 0.076f), std::fabs(p.y - 0.665f) - 0.135f, 0.024f);
	});
	c.Pair(brass, {LeftLeg, LeftUpLeg}, {0.03f, 0.42f, 0.0f}, {0.17f, 0.56f, 0.12f}, 0.0125f, [](V p){ return Egg(p, {0.1f, 0.49f, 0.06f}, {0.05f, 0.055f, 0.036f}); });
	AddBoots(c, steel, sole, 0.42f, 1.1f);
	AddBelt(c, leather, brass, 1.14f);
	c.Add(cloth, {Hips, LeftUpLeg, RightUpLeg}, {-0.12f, 0.6f, 0.08f}, {0.12f, 0.98f, 0.24f}, 0.0165f, [](V p){  // 前垂れ
		const float t = Clamp01((0.96f - p.y) / 0.34f);
		return Box(p, {0, 0.785f, 0.125f + 0.055f * t - 1.6f * p.x * p.x}, {0.085f + 0.01f * t, 0.175f, 0.0135f}, 0.01f) * 0.93f;
	});
	AddCape(c, cloth, 0.42f, 0.27f);
	c.Pair(brass, {Chest}, {0.05f, 1.3f, 0.03f}, {0.15f, 1.42f, 0.14f}, 0.0095f, [](V p){ return Egg(p, {0.1f, 1.355f, 0.086f}, {0.024f, 0.024f, 0.016f}); });
	return c;
}

// 3D の雛形の主人公: つば付き帽子に背負い袋。
Character Explorer(){
	Character c{"Explorer"};
	const int skin = c.Color(206, 146, 108, 0.65f), dark = c.Color(32, 24, 26, 0.3f), white = c.Color(250, 250, 250, 0.4f), lips = c.Color(140, 74, 62, 0.6f);
	const int jacket = c.Color(236, 138, 44, 0.85f), hair = c.Color(46, 34, 34, 0.7f), shorts = c.Color(94, 106, 84, 0.9f), leather = c.Color(122, 80, 48, 0.65f);
	const int cap = c.Color(52, 92, 142, 0.85f), pack = c.Color(70, 112, 92, 0.9f), shirt = c.Color(240, 234, 220, 0.9f), sole = c.Color(52, 44, 42, 0.9f), socks = c.Color(222, 216, 202, 0.95f), metal = c.Color(180, 184, 192, 0.4f, 0.8f);
	AddFace(c, skin, dark, white, lips, true);
	c.Add(hair, {Head}, {-0.18f, 1.46f, -0.23f}, {0.18f, 1.72f, 0.13f}, 0.0145f, [](V p){
		float d = Egg(p, {0, 1.64f, -0.018f}, {0.15f, 0.135f, 0.152f});
		d = Cut(d, Egg(p, {0, 1.58f, 0.15f}, {0.135f, 0.17f, 0.15f}), 0.02f);
		d = Union(d, Limb(p, {0, 1.6f, -0.15f}, {0, 1.52f, -0.19f}, 0.036f, 0.012f), 0.02f);
		return Union(d, Limb({std::fabs(p.x), p.y, p.z}, {0.136f, 1.64f, 0.055f}, {0.132f, 1.565f, 0.06f}, 0.018f, 0.007f), 0.015f);
	});
	c.Add(cap, {Head}, {-0.18f, 1.64f, -0.19f}, {0.18f, 1.84f, 0.3f}, 0.0145f, [](V p){
		const float crown = Both(Egg(p, {0, 1.69f, -0.008f}, {0.16f, 0.127f, 0.164f}), 1.672f - p.y, 0.012f);
		const float brim = Both(Egg({p.x, 1.69f, p.z}, {0, 1.69f, 0.12f}, {0.125f, 0.1f, 0.155f}), std::fabs(p.y - 1.687f + 1.3f * p.x * p.x + 0.12f * (std::max)(p.z - 0.14f, 0.0f)) - 0.011f, 0.01f);
		return Union(Union(crown, brim, 0.012f), Egg(p, {0, 1.818f, -0.008f}, {0.016f, 0.011f, 0.016f}), 0.006f);
	});
	c.Add(shirt, {Head}, {-0.05f, 1.7f, 0.1f}, {0.05f, 1.79f, 0.19f}, 0.0095f, [](V p){ return Egg(p, {0, 1.742f, 0.137f}, {0.03f, 0.027f, 0.014f}); });
	AddTorso(c, jacket, 1);
	AddSleeves(c, jacket, 0.067f, 0.054f, 0.052f, 0.86f);
	c.Add(shirt, {Chest, Neck}, {-0.12f, 1.33f, -0.12f}, {0.12f, 1.45f, 0.13f}, 0.0145f, [](V p){ return Ring(p, {0, 1.4f, 0.0f}, 0.07f, 0.024f); });
	c.Add(shirt, {Spine, Chest}, {-0.04f, 0.98f, 0.06f}, {0.04f, 1.38f, 0.14f}, 0.0125f, [](V p){                // 前立て
		return (std::max)(Union(Egg(p, {0, 1.24f, -0.005f}, {0.155f, 0.168f, 0.117f}), Egg(p, {0, 1.03f, 0.0f}, {0.131f, 0.163f, 0.105f}), 0.09f), (std::max)(std::fabs(p.x) - 0.016f - 0.05f * Clamp01(p.y - 1.2f), 0.06f - p.z));
	});
	AddHands(c, leather, 1.06f);
	AddTrousers(c, shorts, 1.08f, 0.5f);
	c.Pair(skin, {LeftUpLeg, LeftLeg}, {0.03f, 0.27f, -0.08f}, {0.18f, 0.6f, 0.1f}, 0.0175f, [](V p){ return Union(Limb(p, {0.096f, 0.6f, 0.008f}, {0.1f, 0.49f, 0.014f}, 0.056f, 0.05f), Limb(p, {0.1f, 0.49f, 0.014f}, {0.104f, 0.27f, -0.006f}, 0.05f, 0.051f), 0.02f); });
	c.Pair(socks, {LeftLeg}, {0.02f, 0.21f, -0.1f}, {0.19f, 0.32f, 0.1f}, 0.0145f, [](V p){ return Union(Ring(p, {0.104f, 0.285f, -0.004f}, 0.045f, 0.02f), Ring(p, {0.104f, 0.255f, -0.006f}, 0.048f, 0.022f), 0.01f); });
	AddBoots(c, leather, sole, 0.24f, 1.06f);
	AddBelt(c, leather, metal, 1.06f);
	c.Add(pack, {Chest, Spine}, {-0.16f, 1.0f, -0.33f}, {0.16f, 1.43f, -0.07f}, 0.0185f, [](V p){                 // 背負い袋
		float d = Box(p, {0, 1.19f, -0.19f}, {0.125f, 0.165f, 0.085f}, 0.05f);
		d = Union(d, Box(p, {0, 1.13f, -0.275f}, {0.085f, 0.075f, 0.04f}, 0.03f), 0.012f);
		return Union(d, Limb(p, {-0.12f, 1.385f, -0.18f}, {0.12f, 1.385f, -0.18f}, 0.042f, 0.042f), 0.012f);
	});
	c.Pair(leather, {Chest, Spine}, {0.03f, 1.02f, -0.14f}, {0.17f, 1.43f, 0.16f}, 0.0125f, [](V p){              // 肩ひも
		const float body = Union(Egg(p, {0, 1.24f, -0.005f}, {0.152f, 0.165f, 0.112f}), Limb({std::fabs(p.x), p.y, p.z}, {0.03f, 1.355f, -0.005f}, {0.155f, 1.335f, -0.005f}, 0.055f, 0.06f), 0.05f);
		return Both(Both(body - 0.016f, std::fabs(p.x - 0.088f) - 0.018f, 0.01f), 1.1f - p.y, 0.01f);
	});
	return c;
}

// 白と青の作業ロボット。
Character Robot(){
	Character c{"Robot"};
	const int shell = c.Color(232, 236, 240, 0.35f, 0.1f), black = c.Color(28, 32, 42, 0.18f, 0.2f), glow = c.Color(90, 240, 255, 0.3f), blue = c.Color(44, 104, 206, 0.4f, 0.1f);
	const int joint = c.Color(74, 80, 92, 0.45f, 0.7f), orange = c.Color(250, 148, 44, 0.5f);
	c.Add(shell, {Head}, {-0.2f, 1.47f, -0.18f}, {0.2f, 1.82f, 0.2f}, 0.0155f, [](V p){ return Cut(Box(p, {0, 1.64f, 0.0f}, {0.168f, 0.142f, 0.148f}, 0.085f), Box(p, {0, 1.64f, 0.16f}, {0.135f, 0.09f, 0.03f}, 0.06f), 0.01f); });
	c.Add(black, {Head}, {-0.15f, 1.53f, 0.05f}, {0.15f, 1.75f, 0.16f}, 0.0155f, [](V p){ return Box(p, {0, 1.64f, 0.095f}, {0.134f, 0.09f, 0.05f}, 0.05f); });
	c.Pair(glow, {Head}, {0.02f, 1.59f, 0.12f}, {0.1f, 1.7f, 0.17f}, 0.0075f, [](V p){ return Box(p, {0.058f, 1.65f, 0.144f}, {0.02f, 0.034f, 0.01f}, 0.0095f); });
	c.Add(glow, {Head}, {-0.04f, 1.56f, 0.12f}, {0.04f, 1.6f, 0.17f}, 0.0065f, [](V p){ return Limb({std::fabs(p.x), p.y, p.z}, {0, 1.578f, 0.144f}, {0.026f, 1.587f, 0.143f}, 0.0065f, 0.0055f); });
	c.Pair(blue, {Head}, {0.15f, 1.57f, -0.07f}, {0.22f, 1.71f, 0.07f}, 0.0125f, [](V p){ return Both(std::hypot(p.y - 1.64f, p.z) - 0.055f, std::fabs(p.x - 0.18f) - 0.022f, 0.016f); });
	c.Add(joint, {Head}, {-0.02f, 1.77f, -0.02f}, {0.02f, 1.9f, 0.02f}, 0.0065f, [](V p){ return Limb(p, {0, 1.77f, 0}, {0, 1.88f, 0}, 0.008f, 0.0075f); });
	c.Add(orange, {Head}, {-0.04f, 1.86f, -0.04f}, {0.04f, 1.94f, 0.04f}, 0.0095f, [](V p){ return Length(p - V{0, 1.9f, 0}) - 0.027f; });
	c.Add(joint, {Neck, Chest, Head}, {-0.09f, 1.36f, -0.09f}, {0.09f, 1.53f, 0.09f}, 0.0115f, [](V p){ return Union(Ring(p, {0, 1.415f, 0}, 0.042f, 0.022f), Union(Ring(p, {0, 1.46f, 0}, 0.042f, 0.02f), Limb(p, {0, 1.36f, 0}, {0, 1.52f, 0}, 0.042f, 0.042f), 0.004f), 0.004f); });
	c.Add(shell, {Chest}, {-0.22f, 1.09f, -0.18f}, {0.22f, 1.42f, 0.18f}, 0.0175f, [](V p){
		const float narrow = 1 + 0.55f * Clamp01(1.3f - p.y);
		return Box({p.x * narrow, p.y, p.z * narrow}, {0, 1.255f, 0}, {0.18f, 0.15f, 0.135f}, 0.07f) * 0.88f;
	});
	c.Add(glow, {Chest}, {-0.06f, 1.24f, 0.1f}, {0.06f, 1.36f, 0.17f}, 0.0095f, [](V p){ return Both(std::hypot(p.x, p.y - 1.3f) - 0.036f, std::fabs(p.z - 0.128f) - 0.018f, 0.01f); });
	c.Add(blue, {Chest}, {-0.08f, 1.22f, 0.08f}, {0.08f, 1.38f, 0.17f}, 0.0095f, [](V p){ return std::hypot(std::hypot(p.x, p.y - 1.3f) - 0.045f, p.z - 0.132f) - 0.0125f; });
	c.Add(joint, {Hips, Spine, Chest}, {-0.13f, 0.94f, -0.12f}, {0.13f, 1.16f, 0.12f}, 0.0135f, [](V p){
		float d = Limb(p, {0, 0.95f, 0}, {0, 1.15f, 0}, 0.085f, 0.085f);
		for(const float y : {0.99f, 1.035f, 1.08f}) d = Union(d, Ring(p, {0, y, 0}, 0.085f, 0.0185f), 0.004f);
		return d;
	});
	c.Add(blue, {Hips}, {-0.18f, 0.81f, -0.15f}, {0.18f, 0.99f, 0.15f}, 0.0165f, [](V p){ return Box(p, {0, 0.905f, 0}, {0.15f, 0.07f, 0.115f}, 0.05f); });
	c.Pair(blue, {LeftArm}, {0.09f, 1.22f, -0.11f}, {0.3f, 1.45f, 0.11f}, 0.0145f, [](V p){ return Egg(p, kShoulderAt + kArm * 0.012f, {0.086f, 0.086f, 0.086f}); });
	c.Pair(joint, {LeftArm, LeftForeArm}, {0.2f, 1.08f, -0.08f}, {0.46f, 1.3f, 0.08f}, 0.0125f, [](V p){ return Union(Limb(p, kShoulderAt + kArm * 0.05f, kElbowAt, 0.038f, 0.038f), Length(p - kElbowAt) - 0.052f, 0.008f); });
	c.Pair(shell, {LeftForeArm}, {0.35f, 0.93f, -0.1f}, {0.64f, 1.2f, 0.1f}, 0.0145f, [](V p){
		const float along = Dot(p - kElbowAt, kArm);
		return Both(Length(p - kElbowAt - kArm * along) - 0.05f - 0.13f * (std::max)(along - 0.04f, 0.0f), std::fabs(along - 0.135f) - 0.09f, 0.03f);
	});
	AddHands(c, joint, 1.25f);
	c.Pair(joint, {LeftUpLeg, LeftLeg}, {0.03f, 0.4f, -0.08f}, {0.17f, 0.86f, 0.1f}, 0.0145f, [](V p){ return Union(Limb(p, {0.092f, 0.85f, 0}, {0.1f, 0.49f, 0.012f}, 0.052f, 0.042f), Limb(p, {0.06f, 0.49f, 0.012f}, {0.14f, 0.49f, 0.012f}, 0.048f, 0.048f), 0.008f); });
	c.Pair(shell, {LeftUpLeg}, {0.0f, 0.55f, -0.11f}, {0.2f, 0.82f, 0.12f}, 0.0155f, [](V p){ return Both(Limb(p, {0.094f, 0.8f, 0.0f}, {0.1f, 0.56f, 0.01f}, 0.08f, 0.066f), std::fabs(p.y - 0.68f) - 0.105f, 0.025f); });
	c.Pair(shell, {LeftLeg}, {0.0f, 0.12f, -0.12f}, {0.21f, 0.45f, 0.12f}, 0.0155f, [](V p){ return Both(Limb(p, {0.101f, 0.43f, 0.01f}, {0.105f, 0.14f, -0.012f}, 0.062f, 0.088f), std::fabs(p.y - 0.285f) - 0.14f, 0.03f); });
	c.Pair(blue, {LeftFoot, LeftToe}, {0.0f, -0.01f, -0.13f}, {0.22f, 0.15f, 0.23f}, 0.0155f, [](V p){ return Both(Box(p, {0.11f, 0.04f, 0.045f}, {0.078f, 0.085f, 0.148f}, 0.07f), 0.002f - p.y, 0.02f); });
	return c;
}

// ---- 動き ----

// 全身の姿勢。回転はキャラクターの座標での絶対値 (初期姿勢からの差) で持つ。
struct Pose {
	V hips = Skeleton()[Hips].at;
	std::array<Q, kBones> turn{};
};
V Place(const Pose& pose, int bone){   // その骨の根元の位置
	const auto& joints = Skeleton();
	if(bone == Hips) return pose.hips;
	const int parent = joints[static_cast<size_t>(bone)].parent;
	return Place(pose, parent) + Rotate(pose.turn[static_cast<size_t>(parent)], joints[static_cast<size_t>(bone)].at - joints[static_cast<size_t>(parent)].at);
}
void Body(Pose& pose, V hips, Q pelvis, Q chest, Q head){
	pose.hips = hips;
	pose.turn[Hips] = pelvis;
	const auto half = [](Q a, Q b, float t){ const float s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0 ? -1.0f : 1.0f; return Unit(Q{Mix(a.x, b.x * s, t), Mix(a.y, b.y * s, t), Mix(a.z, b.z * s, t), Mix(a.w, b.w * s, t)}); };
	pose.turn[Spine] = half(pelvis, chest, 0.5f);
	pose.turn[Chest] = chest;
	pose.turn[Neck] = half(chest, head, 0.5f);
	pose.turn[Head] = head;
	pose.turn[LeftShoulder] = pose.turn[RightShoulder] = chest;
	pose.turn[Cape1] = pose.turn[Cape2] = chest;
}
// swing: 前へ振る角度、spread: 体から離す角度、bend: 肘の曲げ、inward: 前腕を内へ。胸に対する角度。
void Arm(Pose& pose, bool left, float swing, float spread, float bend, float inward = 0, float shrug = 0){
	const float side = left ? 1.0f : -1.0f;
	const int shoulder = left ? LeftShoulder : RightShoulder;
	const float rest = std::atan2(-kArm.y, kArm.x);   // 初期姿勢で水平から下がっている角度
	const Q chest = pose.turn[Chest], hang = TurnZ(-side * (kPi / 2 - rest - spread));
	pose.turn[static_cast<size_t>(shoulder)] = chest * TurnZ(side * shrug);
	const Q upper = TurnX(-swing) * hang;
	pose.turn[static_cast<size_t>(shoulder + 1)] = chest * upper;
	pose.turn[static_cast<size_t>(shoulder + 2)] = chest * TurnX(-swing) * TurnY(-side * inward) * TurnX(-bend) * hang;
	pose.turn[static_cast<size_t>(shoulder + 3)] = chest * TurnX(-swing) * TurnY(-side * inward) * TurnX(-bend - 0.12f) * hang;
}
// 足首の位置と足の傾き (つま先上げが正) から、ももとすねの向きを決める。
void Leg(Pose& pose, bool left, V ankle, float pitch, float out = 0.08f, float toe = 0){
	const int up = left ? LeftUpLeg : RightUpLeg;
	const auto& joints = Skeleton();
	const V thigh = joints[static_cast<size_t>(up + 1)].at - joints[static_cast<size_t>(up)].at, shin = joints[static_cast<size_t>(up + 2)].at - joints[static_cast<size_t>(up + 1)].at;
	const V root = Place(pose, up);
	const float a = Length(thigh), b = Length(shin), reach = std::clamp(Length(ankle - root), 0.2f, (a + b) * 0.9995f);
	const V line = Unit(ankle - root), forward = Unit(V{(left ? out : -out), 0, 1});
	const V bend = Unit(forward - line * Dot(forward, line));
	const float along = (a * a - b * b + reach * reach) / (2 * reach);
	const V knee = root + line * along + bend * std::sqrt((std::max)(a * a - along * along, 0.0f)), foot = root + line * reach;
	pose.turn[static_cast<size_t>(up)] = Between(thigh, knee - root);
	pose.turn[static_cast<size_t>(up + 1)] = Between(shin, foot - knee);
	pose.turn[static_cast<size_t>(up + 2)] = TurnY(left ? out : -out) * TurnX(-pitch);
	pose.turn[static_cast<size_t>(up + 3)] = TurnY(left ? out : -out) * TurnX(-pitch - toe);
}
constexpr V kHeel{0.0f, -0.09f, -0.06f}, kBall{0.0f, -0.09f, 0.115f};   // 足首から見た接地点
struct Gait { float period, speed, stance, lift, drop, bob, lean, swing, bend, twist, toeOff, heel, width; };
// 片足の 1 周期。phase 0 で接地し、stance まで地面を後ろへ送り、残りで前へ戻す。
void Step(Pose& pose, bool left, float phase, const Gait& g){
	phase -= std::floor(phase);
	const float x = (left ? 1.0f : -1.0f) * g.width, travel = g.speed * g.period * g.stance, front = travel / 2 + 0.02f;
	const auto planted = [&](float t){   // t = 0..1 の接地中の {足首, 傾き}
		const float up = g.heel * (1 - Smooth(t / 0.16f)), off = g.toeOff * Smooth((t - 0.5f) / 0.5f), pitch = up - off;
		const V pivot = pitch > 0 ? kHeel : kBall;
		const V ankle = V{x, 0.09f, front - travel * t} + pivot - Rotate(TurnX(-pitch), pivot);
		return std::pair{ankle, pitch};
	};
	V ankle;
	float pitch = 0;
	if(phase < g.stance){
		std::tie(ankle, pitch) = planted(phase / g.stance);
	}else{
		const float t = (phase - g.stance) / (1 - g.stance);
		const auto [from, fromPitch] = planted(1);
		const auto [to, toPitch] = planted(0);
		// 速さが途切れないよう、両端の動きに合わせた曲線で戻す。
		const float slope = -g.speed * g.period * (1 - g.stance), t2 = t * t, t3 = t2 * t;
		ankle = Mix(from, to, Smooth(t));
		ankle.z = (2 * t3 - 3 * t2 + 1) * from.z + (t3 - 2 * t2 + t) * slope + (3 * t2 - 2 * t3) * to.z + (t3 - t2) * slope;
		ankle.y += g.lift * std::sin(kPi * std::pow(t, 0.8f));
		pitch = Mix(fromPitch, toPitch, Smooth(t * 1.15f));
	}
	Leg(pose, left, ankle, pitch, 0.06f, pitch < 0 ? -pitch * 0.55f : 0);
}
Pose Move(float t, const Gait& g){   // t = 0..1 で 1 周期 (左右 1 歩ずつ)
	Pose pose;
	const float wave = std::cos(kTau * t), twice = std::cos(kTau * 2 * (t - g.stance / 2));
	const V rest = Skeleton()[Hips].at;
	const Q pelvis = TurnY(-g.twist * 0.55f * wave) * TurnX(g.lean * 0.45f) * TurnZ(0.05f * std::sin(kTau * t));
	const Q chest = TurnY(g.twist * wave) * TurnX(g.lean) * TurnZ(-0.03f * std::sin(kTau * t));
	Body(pose, {rest.x + 0.016f * std::sin(kTau * t), rest.y - g.drop - g.bob * twice, rest.z}, pelvis, chest, TurnX(g.lean * 0.25f) * TurnY(0.03f * wave));
	Step(pose, true, t, g);
	Step(pose, false, t + 0.5f, g);
	Arm(pose, true, -g.swing * wave + g.bend * 0.1f, 0.13f, g.bend - 0.3f * g.swing * wave, 0.25f);
	Arm(pose, false, g.swing * wave + g.bend * 0.1f, 0.13f, g.bend + 0.3f * g.swing * wave, 0.25f);
	const float lift = std::clamp(g.speed * 0.13f, 0.0f, 0.62f), flap = 0.06f + 0.05f * lift;
	pose.turn[Cape1] = TurnX(lift + flap * std::sin(kTau * 2 * t)) * TurnZ(0.04f * wave);
	pose.turn[Cape2] = TurnX(lift * 1.35f + flap * 1.8f * std::sin(kTau * 2 * t - 1.1f)) * TurnZ(0.07f * std::cos(kTau * t - 0.8f));
	return pose;
}
void Stand(Pose& pose, float width = 0.115f){
	Leg(pose, true, {width, 0.09f, 0.03f}, 0, 0.16f);
	Leg(pose, false, {-width, 0.09f, -0.03f}, 0, 0.16f);
}
Pose Idle(float t){
	Pose pose;
	const float breath = std::sin(kTau * 2 * t), sway = std::sin(kTau * t);
	Body(pose, {0.008f * sway, Skeleton()[Hips].at.y - 0.022f + 0.003f * breath, 0}, TurnZ(0.012f * sway), TurnX(0.03f - 0.018f * breath) * TurnZ(-0.012f * sway), TurnY(0.1f * std::sin(kTau * t + 0.6f)) * TurnX(0.012f * breath));
	Stand(pose);
	Arm(pose, true, 0.05f + 0.02f * breath, 0.15f + 0.012f * breath, 0.28f, 0.3f, 0.02f * breath);
	Arm(pose, false, 0.02f + 0.02f * breath, 0.15f + 0.012f * breath, 0.24f, 0.3f, 0.02f * breath);
	pose.turn[Cape1] = TurnX(0.02f + 0.018f * std::sin(kTau * t));
	pose.turn[Cape2] = TurnX(0.03f + 0.035f * std::sin(kTau * t - 1));
	return pose;
}
Pose Wave(float t){
	Pose pose = Idle(t);
	const float raise = Smooth(t / 0.15f) * (1 - Smooth((t - 0.85f) / 0.15f)), shake = std::sin(kTau * 5 * t) * raise;
	pose.turn[Head] = TurnZ(0.08f * raise) * pose.turn[Head];
	Arm(pose, false, 0.02f, 0.15f + 1.45f * raise, 0.24f * (1 - raise), 0.3f * (1 - raise), 0.12f * raise);
	const Q fore = pose.turn[RightArm] * TurnZ(-(1.15f + 0.32f * shake) * raise);
	const auto blend = [&](Q a, Q b){ const float s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0 ? -1.0f : 1.0f; return Unit(Q{Mix(a.x, b.x * s, raise), Mix(a.y, b.y * s, raise), Mix(a.z, b.z * s, raise), Mix(a.w, b.w * s, raise)}); };
	pose.turn[RightForeArm] = blend(pose.turn[RightForeArm], fore);
	pose.turn[RightHand] = blend(pose.turn[RightHand], fore * TurnZ(-0.2f * shake));
	return pose;
}
Pose Air(float tuck, float arms, float t){   // tuck: 足の畳み具合、arms: 腕の上げ具合
	Pose pose;
	const float flap = std::sin(kTau * t);
	const V hips{0, Skeleton()[Hips].at.y, 0};
	Body(pose, hips, TurnX(0.05f), TurnX(0.1f + 0.1f * tuck), TurnX(-0.05f));
	Leg(pose, true, {0.12f, 0.12f + 0.36f * tuck, 0.1f + 0.14f * tuck}, -0.35f, 0.08f, -0.1f);
	Leg(pose, false, {-0.12f, 0.1f + 0.2f * tuck, -0.1f - 0.18f * tuck}, -0.7f, 0.08f, 0.25f);
	Arm(pose, true, 0.35f * arms, 0.35f + 0.85f * arms + 0.09f * flap, 0.55f, 0.2f, 0.12f * arms);
	Arm(pose, false, -0.2f * arms, 0.35f + 0.85f * arms - 0.09f * flap, 0.55f, 0.2f, 0.12f * arms);
	pose.turn[Cape1] = TurnX(0.25f + 0.55f * arms + 0.07f * flap);
	pose.turn[Cape2] = TurnX(0.3f + 0.9f * arms + 0.12f * std::sin(kTau * t - 1));
	return pose;
}
Pose Jump(float t){   // 踏み切りから頂点まで
	const float push = 1 - Smooth(t / 0.25f);
	Pose pose = Air(Smooth(t / 0.7f) * 0.85f, 0.35f + 0.4f * Smooth(t / 0.4f) - 0.25f * push, 0);
	return pose;
}

// ---- パルクール ----
// 出来上がった姿勢を、centre のまわりに丸ごと回す。
Pose Whole(Pose pose, Q turn, V centre){
	pose.hips = centre + Rotate(turn, pose.hips - centre);
	for(Q& bone : pose.turn) bone = turn * bone;
	return pose;
}
Pose Slide(float t){   // 足から滑り込む
	Pose pose;
	const float shake = 0.02f * std::sin(kTau * t);
	Body(pose, {0, 0.27f, -0.12f}, TurnX(-0.75f), TurnX(-0.62f + shake) * TurnY(0.25f), TurnX(-0.12f) * TurnY(0.1f));
	Leg(pose, true, {0.1f, 0.12f, 0.72f}, 0.75f, 0.1f);
	Leg(pose, false, {-0.16f, 0.1f, 0.3f}, 0.1f, 0.5f);
	Arm(pose, true, -0.75f + shake, 0.55f, 0.35f);
	Arm(pose, false, 0.75f - shake, 0.35f, 0.7f, 0.3f);
	pose.turn[Cape1] = TurnX(0.5f);
	pose.turn[Cape2] = TurnX(0.9f + shake);
	return pose;
}
Pose Tuck(){
	Pose pose;
	Body(pose, {0, 0.92f, 0}, TurnX(0.35f), TurnX(1.05f), TurnX(1.45f));
	Leg(pose, true, {0.1f, 0.62f, 0.2f}, -0.5f, 0.1f);
	Leg(pose, false, {-0.1f, 0.6f, 0.17f}, -0.5f, 0.1f);
	Arm(pose, true, 0.85f, 0.2f, 1.35f, 0.5f);
	Arm(pose, false, 0.85f, 0.2f, 1.35f, 0.5f);
	pose.turn[Cape1] = TurnX(1.2f);
	pose.turn[Cape2] = TurnX(1.5f);
	return pose;
}
Pose Roll(float t){   // 前へ 1 回転
	Pose pose = Whole(Tuck(), TurnX(kTau * t), {0, 0.98f, 0.1f});
	pose.hips.y -= 0.58f;
	return pose;
}
Pose HardLanding(float t){
	Pose pose;
	const float deep = 1 - 0.55f * Smooth((t - 0.45f) / 0.55f);
	Body(pose, {0, 0.88f - 0.42f * deep, -0.1f * deep}, TurnX(0.4f * deep), TurnX(0.85f * deep), TurnX(0.25f * deep));
	Leg(pose, true, {0.16f, 0.09f, 0.14f}, 0, 0.3f);
	Leg(pose, false, {-0.17f, 0.09f, -0.12f}, 0, 0.3f);
	Arm(pose, true, 0.35f * deep, 0.6f * deep + 0.15f, 0.5f);
	Arm(pose, false, 0.2f * deep, 0.75f * deep + 0.15f, 0.45f);
	return pose;
}
Pose WallRun(float t, const Gait& g, bool left){   // 壁の側へ足を、頭は外へ
	const float side = left ? 1.0f : -1.0f;
	Pose pose = Move(t, g);
	Arm(pose, left, 0.45f + 0.15f * std::sin(kTau * t), 0.95f, 0.45f);
	pose = Whole(pose, TurnZ(side * 0.36f), {side * 0.1f, 0.85f, 0});
	pose.turn[Head] = TurnZ(side * 0.1f) * TurnX(0.05f);
	return pose;
}
Pose WallSlide(float t){   // 壁に手と足を付けて滑り落ちる
	Pose pose;
	const float shake = std::sin(kTau * t);
	Body(pose, {0, 0.76f, -0.14f}, TurnX(-0.1f), TurnX(0.12f + 0.02f * shake), TurnX(-0.25f) * TurnY(0.25f));
	Leg(pose, true, {0.15f, 0.4f, 0.17f}, 0.7f, 0.45f);
	Leg(pose, false, {-0.13f, 0.1f, 0.14f}, 0.6f, 0.35f);
	Arm(pose, true, 2.25f, 0.2f, 0.45f);
	Arm(pose, false, 1.75f, 0.35f, 0.7f);
	return pose;
}
Pose Vault(float t){   // 片手を突いて、足を横へ流して越える
	Pose pose;
	const float over = std::sin(kPi * std::clamp(t, 0.0f, 1.0f));
	Body(pose, {-0.05f * over, 0.9f + 0.12f * over, 0}, TurnZ(-0.45f * over) * TurnX(0.35f), TurnZ(-0.25f * over) * TurnX(0.75f), TurnX(0.1f));
	Leg(pose, true, {0.35f, 0.55f + 0.12f * over, 0.12f}, -0.3f, 0.2f);
	Leg(pose, false, {0.16f, 0.42f + 0.16f * over, -0.28f}, -0.6f, 0.2f);
	Arm(pose, false, 0.75f - 0.9f * t, 0.12f, 0.12f);
	Arm(pose, true, -0.35f, 0.75f, 0.7f);
	return pose;
}
Pose Hanging(float legs, float knee, float sway){   // 両手で頭の上を掴む。legs: 足を後ろへ、knee: 膝の曲げ
	Pose pose;
	Body(pose, {0, 0.93f, 0}, TurnX(0.02f), TurnX(-0.04f), TurnX(-0.22f));
	Leg(pose, true, {0.09f, 0.1f + knee, -legs + 0.05f * sway}, -0.75f, 0.05f);
	Leg(pose, false, {-0.09f, 0.13f + knee * 1.5f, -legs * 1.4f - 0.05f * sway}, -0.85f, 0.05f);
	Arm(pose, true, 2.98f, 0.1f, 0.16f, 0, 0.35f);
	Arm(pose, false, 2.98f, 0.1f, 0.16f, 0, 0.35f);
	pose.turn[Cape1] = pose.turn[Cape2] = TurnX(0.08f);
	return pose;
}
Pose Climb(float t){   // 引き上げて、手を突いて立つ
	const float pull = Smooth(t / 0.45f), push = Smooth((t - 0.4f) / 0.5f);
	Pose pose;
	Body(pose, {0, 0.93f - 0.12f * pull * (1 - push), 0.05f * pull}, TurnX(0.3f * pull * (1 - push)), TurnX(-0.04f + 0.85f * pull * (1 - push)), TurnX(-0.2f + 0.3f * pull));
	Leg(pose, true, {0.12f, 0.12f + 0.42f * pull * (1 - push), 0.05f + 0.25f * pull * (1 - push)}, -0.6f * (1 - push), 0.15f);
	Leg(pose, false, {-0.11f, 0.12f + 0.1f * pull * (1 - push), -0.1f}, -0.8f * (1 - push), 0.1f);
	for(const bool left : {true, false}) Arm(pose, left, 2.98f - 2.1f * pull - 0.8f * push, 0.12f + 0.2f * pull * (1 - push), 0.16f + 1.1f * pull * (1 - pull) * 2 + 0.2f * push, 0, 0.35f * (1 - pull));
	return pose;
}
Pose PoleClimb(float t){   // 棒を抱えて、手足を交互に送る
	Pose pose;
	const float a = std::sin(kTau * t);
	Body(pose, {0, 0.86f, -0.05f}, TurnX(0.1f), TurnX(0.12f), TurnX(-0.2f));
	Leg(pose, true, {0.07f, 0.3f + 0.13f * a, 0.24f}, -0.1f, 0.6f);
	Leg(pose, false, {-0.07f, 0.3f - 0.13f * a, 0.24f}, -0.1f, 0.6f);
	Arm(pose, true, 2.15f + 0.4f * a, 0.05f, 0.75f - 0.3f * a, 0.3f);
	Arm(pose, false, 2.15f - 0.4f * a, 0.05f, 0.75f + 0.3f * a, 0.3f);
	return pose;
}
Pose RailSlide(float t){   // 横向きに腰を落として、両手で釣り合いを取る
	Pose pose;
	const float a = std::sin(kTau * t);
	const Q side = TurnY(1.0f);
	Body(pose, {0, 0.68f, 0}, side * TurnX(0.15f), side * TurnX(0.4f) * TurnZ(0.07f * a), TurnY(0.25f));
	Leg(pose, true, {0.05f, 0.09f, -0.3f}, 0, 0.9f);
	Leg(pose, false, {-0.04f, 0.09f, 0.3f}, 0, -0.75f);
	Arm(pose, true, 0.15f + 0.12f * a, 1.2f + 0.12f * a, 0.35f);
	Arm(pose, false, 0.15f - 0.12f * a, 1.2f - 0.12f * a, 0.35f);
	return pose;
}

bool SaveMotion(const std::filesystem::path& folder, const std::string& name, float seconds, const std::function<Pose(float)>& make){
	const auto& joints = Skeleton();
	const int frames = static_cast<int>(std::lround(seconds * 30));
	std::vector<float> times;
	std::vector<V> hips;
	std::array<std::vector<Q>, kBones> turns;
	float lowest = 1;
	for(int f = 0; f <= frames; ++f){
		const float t = static_cast<float>(f) / static_cast<float>(frames);
		const Pose pose = make(t);
		times.push_back(t * seconds);
		hips.push_back(pose.hips);
		for(int b = 0; b < kBones; ++b){
			const int parent = joints[static_cast<size_t>(b)].parent;
			Q local = Unit(parent < 0 ? pose.turn[static_cast<size_t>(b)] : Inverse(pose.turn[static_cast<size_t>(parent)]) * pose.turn[static_cast<size_t>(b)]);
			auto& list = turns[static_cast<size_t>(b)];
			if(!list.empty() && list.back().x * local.x + list.back().y * local.y + list.back().z * local.z + list.back().w * local.w < 0) local = {-local.x, -local.y, -local.z, -local.w};
			list.push_back(local);
		}
		for(const int foot : {LeftFoot, RightFoot}) for(const V sole : {kHeel, kBall}) lowest = (std::min)(lowest, (Place(pose, foot) + Rotate(pose.turn[static_cast<size_t>(foot)], sole)).y);
	}
	Glb glb;
	const std::string time = std::to_string(glb.Accessor(times.data(), times.size() * 4, times.size(), 5126, "SCALAR", ",\"min\":[0],\"max\":[" + Text(seconds) + "]"));
	std::string samplers = "{\"input\":" + time + ",\"output\":" + std::to_string(glb.Accessor(hips.data(), hips.size() * 12, hips.size(), 5126, "VEC3")) + "}";
	std::string channels = "{\"sampler\":0,\"target\":{\"node\":2,\"path\":\"translation\"}}";
	for(int b = 0; b < kBones; ++b){
		const auto& list = turns[static_cast<size_t>(b)];
		samplers += ",{\"input\":" + time + ",\"output\":" + std::to_string(glb.Accessor(list.data(), list.size() * 16, list.size(), 5126, "VEC4")) + "}";
		channels += ",{\"sampler\":" + std::to_string(b + 1) + ",\"target\":{\"node\":" + std::to_string(b + 2) + ",\"path\":\"rotation\"}}";
	}
	std::printf("%-10s %5.2f s  lowest sole %+.3f m\n", name.c_str(), seconds, lowest);
	return glb.Save(folder / (name + ".glb"), false, "\"animations\":[{\"name\":\"" + name + "\",\"samplers\":[" + samplers + "],\"channels\":[" + channels + "]}]");
}

} // namespace

int main(int argc, char** argv){
	if(argc < 2){ std::fprintf(stderr, "usage: generate_characters <out folder>\n"); return 2; }
	const std::filesystem::path out = argv[1], motion = out / "Motion";
	std::filesystem::create_directories(motion);
	bool ok = true;
	for(const Character& character : {Keeper(), Guard(), Explorer(), Robot()}) ok &= SaveCharacter(out, character);
	//                period speed stance lift   drop   bob    lean   swing bend  twist toeOff heel  width
	const Gait walk{0.95f, 1.45f, 0.60f, 0.045f, 0.035f, 0.014f, 0.05f, 0.42f, 0.35f, 0.12f, 0.62f, 0.30f, 0.085f};
	const Gait run{0.62f, 4.6f, 0.30f, 0.20f, 0.075f, 0.030f, 0.24f, 0.85f, 1.45f, 0.24f, 0.85f, 0.12f, 0.065f};
	ok &= SaveMotion(motion, "Idle", 4, Idle);
	ok &= SaveMotion(motion, "Walk", walk.period, [&](float t){ return Move(t, walk); });
	ok &= SaveMotion(motion, "Run", run.period, [&](float t){ return Move(t, run); });
	ok &= SaveMotion(motion, "JumpUp", 0.45f, Jump);
	ok &= SaveMotion(motion, "Fall", 0.8f, [](float t){ return Air(0.45f, 1, t); });
	ok &= SaveMotion(motion, "Wave", 4, Wave);

	const Gait sprint{0.48f, 10.0f, 0.19f, 0.30f, 0.085f, 0.035f, 0.36f, 1.05f, 1.6f, 0.28f, 0.95f, 0.05f, 0.05f};
	const Gait crouch{0.95f, 1.8f, 0.58f, 0.08f, 0.40f, 0.015f, 0.75f, 0.3f, 0.7f, 0.1f, 0.5f, 0.2f, 0.12f};
	ok &= SaveMotion(motion, "Sprint", sprint.period, [&](float t){ return Move(t, sprint); });
	ok &= SaveMotion(motion, "Crouch", crouch.period, [&](float t){ return Move(t, crouch); });
	ok &= SaveMotion(motion, "WallRunLeft", sprint.period, [&](float t){ return WallRun(t, sprint, true); });
	ok &= SaveMotion(motion, "WallRunRight", sprint.period, [&](float t){ return WallRun(t, sprint, false); });
	ok &= SaveMotion(motion, "Slide", 0.8f, Slide);
	ok &= SaveMotion(motion, "Roll", 0.5f, Roll);
	ok &= SaveMotion(motion, "HardLanding", 0.4f, HardLanding);
	ok &= SaveMotion(motion, "WallSlide", 0.8f, WallSlide);
	ok &= SaveMotion(motion, "Vault", 0.45f, Vault);
	ok &= SaveMotion(motion, "Hang", 2, [](float t){ return Hanging(0.04f, 0.0f, std::sin(kTau * t)); });
	ok &= SaveMotion(motion, "Climb", 0.65f, Climb);
	ok &= SaveMotion(motion, "Swing", 1, [](float t){ return Hanging(0.16f, 0.1f, std::sin(kTau * t)); });
	ok &= SaveMotion(motion, "PoleClimb", 0.8f, PoleClimb);
	ok &= SaveMotion(motion, "RailSlide", 1, RailSlide);
	return ok ? 0 : 1;
}
