// NightApex の 2 〜 4 番目のコース。車・Ghost・音・画面は Main.scene (手で編集する) から写し、コースと景色をここで作る。
// 道・線・縁石・壁は 1 本につながった Mesh (Asset/Model/Course/*.obj)。壁の当たりは見えない箱を並べる。
#include "ui_writer.h"
#include "../../Source/GameApplication/Game/DemoGames/NightApex/NightApexCourses.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace scenes {

namespace {

using DemoGames::NightApex::Course;
using DemoGames::NightApex::CoursePoint;

constexpr double kRoad = 14, kWall = 10;   // 道の幅、真ん中から壁まで
constexpr int kCheckpoints = 8;

struct Path {
	std::vector<Vec3> point, tangent, right;
	std::vector<double> curvature, along;    // along は最後に全長が付く
	size_t size() const { return point.size(); }
	double Length() const { return along.back(); }

	explicit Path(const std::vector<CoursePoint>& source){
		for(const CoursePoint& p : source) point.push_back({p.x, 0, p.z});
		const size_t n = point.size();
		along.push_back(0);
		for(size_t i = 0; i < n; ++i){
			const Vec3 a = point[(i + n - 1) % n], b = point[(i + 1) % n];
			const double length = std::hypot(b.x - a.x, b.z - a.z);
			tangent.push_back({(b.x - a.x) / length, 0, (b.z - a.z) / length});
			right.push_back({tangent[i].z, 0, -tangent[i].x});
			along.push_back(along[i] + std::hypot(b.x - point[i].x, b.z - point[i].z));
		}
		for(size_t i = 0; i < n; ++i){
			const Vec3 a = tangent[(i + n - 1) % n], b = tangent[(i + 1) % n];
			curvature.push_back(std::asin(std::clamp(a.x * b.z - a.z * b.x, -1.0, 1.0)) / (2 * Length() / static_cast<double>(n)));   // + = 左
		}
	}
	Vec3 At(size_t i, double side, double y = 0) const {
		i %= size();
		return {point[i].x + right[i].x * side, y, point[i].z + right[i].z * side};
	}
	double Yaw(size_t i) const { return std::atan2(tangent[i % size()].x, tangent[i % size()].z); }
	// p から真ん中の線までの距離 (m)
	double Distance(double x, double z) const {
		double best = 1e9;
		for(const Vec3& p : point) best = (std::min)(best, std::hypot(p.x - x, p.z - z));
		return best;
	}
};

// ---- コースに沿って断面を伸ばした Mesh ----

struct Strip { double from, to, y; };   // 真ん中からの位置 (右が +)。from から to へ張る
class Ribbon {
public:
	Ribbon(const Path& path, double tile) : m_Path(path), m_Tile(tile) {}
	// 上向きの帯。first から count 区間 (0 = 1 周)
	void Flat(const Strip& strip, size_t first = 0, size_t count = 0){
		const bool loop = count == 0;
		if(loop) count = m_Path.size();
		for(size_t i = 0; i < count; ++i) Quad(first + i, {strip.from, strip.y}, {strip.to, strip.y});
	}
	// 断面の折れ線 (横の位置, 高さ) を 1 周ぶん押し出す。表は進む向きに見て、折れ線の進む向きの左。
	void Profile(const std::vector<std::array<double, 2>>& line){
		for(size_t i = 0; i < m_Path.size(); ++i)
			for(size_t k = 0; k + 1 < line.size(); ++k) Quad(i, {line[k][0], line[k][1]}, {line[k + 1][0], line[k + 1][1]});
	}
	void Write(const std::filesystem::path& file) const {
		std::filesystem::create_directories(file.parent_path());
		std::ofstream out(file, std::ios::binary);
		out << "# Tools/TemplateScenes/racing_scene.cpp\no " << file.stem().string() << "\n" << m_Text.str();
		if(!out.flush()) throw std::runtime_error("cannot write " + file.string());
	}

private:
	void Quad(size_t i, std::array<double, 2> a, std::array<double, 2> b){
		const size_t n = m_Path.size(), at = i % n, next = (at + 1) % n;
		// 隣り合う四角の法線は、断面の向きだけで決める (コースに沿ってなめらかに続く)
		const double dx = b[0] - a[0], dy = b[1] - a[1], length = std::hypot(dx, dy);
		const double side = -dy / length, up = dx / length;
		const auto vertex = [&](size_t p, double u, std::array<double, 2> s, double along){
			const Vec3 v = m_Path.At(p, s[0], s[1]);
			m_Text << "v " << Num(v.x) << " " << Num(v.y) << " " << Num(-v.z) << "\nvt " << Num(u / m_Tile) << " " << Num(along / m_Tile)
				<< "\nvn " << Num(m_Path.right[p].x * side) << " " << Num(up) << " " << Num(-m_Path.right[p].z * side) << "\n";
		};
		const double begin = m_Path.along[at], end = m_Path.along[at + 1];
		vertex(at, 0, a, begin); vertex(next, 0, a, end); vertex(next, length, b, end); vertex(at, length, b, begin);
		const int v = m_Count;
		m_Count += 4;
		// OBJ は右手系として読まれ、z の向きと面の回りが読む時に逆になる
		const auto face = [&](int p, int q, int r){
			m_Text << "f";
			for(const int c : {p, q, r}) m_Text << " " << v + c << "/" << v + c << "/" << v + c;
			m_Text << "\n";
		};
		face(1, 3, 2); face(1, 4, 3);
	}

	const Path& m_Path;
	double m_Tile;
	std::ostringstream m_Text;
	int m_Count = 0;
};

// ---- 景色 ----

struct Theme {
	std::string id;
	Fields sky, look;
	Vec3 sun, sunColor, sunAmbient, ground;
	std::string groundSurface = "Grass";
	bool grass = true, skyline = true;
	Paint road, line, wall, stripLeft, stripRight;
	Vec3 lampWarm{3.6, 2.45, 1.15}, lampCool{2.7, 3.17, 3.6};
	double lampEvery = 15;
};

Paint Glow(Vec3 color, double power){ return {.color = color, .emissive = color, .emissivePower = power}; }
const Paint kSteel{.color = {0.5, 0.5, 0.56}, .metallic = 0.7, .roughness = 0.5, .surface = "MetalPanel", .tile = 2};
const Paint kPole{.color = {0.25, 0.25, 0.28}, .metallic = 0.7, .roughness = 0.5};

class CourseScene {
public:
	CourseScene(const Course& course, const Theme& theme, const std::filesystem::path& templates)
		: m_Course(course), m_Theme(theme), m_Path(DemoGames::NightApex::SampleCourse(course)), m_Root(templates / "NightApex"), m_Random(1977) { ReadBase(); }

	std::string Build(){
		CheckLayout();
		World(); Road(); Walls(); Gates(); Lamps(); Grid();
		if(m_Theme.id == "dockside") Harbour();
		if(m_Theme.id == "pine") Forest();
		if(m_Theme.id == "skyline") Towers();
		std::string text = m_Settings + m_Base + m_Scene.Body();
		std::cout << "  " << m_Theme.id << ": " << std::lround(m_Path.Length()) << " m, " << m_Scene.NextId() - kFirstId << " entities\n";
		return text;
	}

private:
	static constexpr int kFirstId = 2000;

	double Random(double low, double high){ return std::uniform_real_distribution<double>(low, high)(m_Random); }

	// Main.scene から、コースと景色でない物を写す。
	void ReadBase(){
		std::ifstream file(m_Root / "Asset/Scene/Main.scene", std::ios::binary);
		std::stringstream all;
		all << file.rdbuf();
		std::string text = all.str();
		text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
		if(text.empty()) throw std::runtime_error("NightApex/Asset/Scene/Main.scene is missing");
		size_t at = text.find("  - Entity: ");
		m_Settings = text.substr(0, at);
		while(at != std::string::npos){
			const size_t next = text.find("\n  - Entity: ", at);
			std::string entity = text.substr(at, next == std::string::npos ? std::string::npos : next + 1 - at);
			at = next == std::string::npos ? next : next + 1;
			const size_t begin = entity.find("Name: ") + 6;
			const std::string name = entity.substr(begin, entity.find('\n', begin) - begin);
			if(Scenery(name)) continue;
			if(name == "Race Manager") Rules(entity);
			if(name == "Camera") Eye(entity);
			m_Base += entity;
		}
		if(!m_Base.empty() && m_Base.back() != '\n') m_Base += '\n';
	}
	bool Scenery(const std::string& name) const {
		for(const char* prefix : {"Road ", "Edge Line", "Kerb ", "Barrier", "Centre Dash", "Checkpoint ", "Gantry", "Lamp ", "Stand Step", "Crowd", "Flood ", "Tree",
			"Sky", "Moon", "Ground"}) if(name.starts_with(prefix)) return !(m_Theme.skyline && name.starts_with("Skyline"));
		return false;
	}
	static void Replace(std::string& text, const std::string& key, const std::string& value){
		const size_t at = text.find(key + ": ");
		if(at == std::string::npos) throw std::runtime_error("Main.scene has no " + key);
		text.replace(at, text.find('\n', at) - at, key + ": " + value);
	}
	void Rules(std::string& entity) const {
		size_t begin = entity.find("        TrackPoints:");
		size_t end = entity.find('\n', begin) + 1;
		while(entity.compare(end, 13, "          - [") == 0) end = entity.find('\n', end) + 1;
		std::string points = "        TrackPoints:\n";
		for(const Vec3& p : m_Path.point) points += "          - [" + Num(p.x) + ", " + Num(p.z) + "]\n";
		entity.replace(begin, end - begin, points);
		Replace(entity, "TrackWidth", Num(kRoad));
		Replace(entity, "Checkpoints", Num(kCheckpoints));
		Replace(entity, "Course", m_Course.id);
		Replace(entity, "Rain", Bool(m_Theme.id == "dockside"));
	}
	void Eye(std::string& entity) const {
		const size_t look = entity.find("        Look:\n");
		if(look == std::string::npos) throw std::runtime_error("the camera of Main.scene has no Look");
		entity.resize(look);
		entity += "        Look:\n";
		for(const auto& [key, value] : m_Theme.look) entity += "          " + key + ": " + value + "\n";
	}

	// 壁どうしが重ならず、壁が裏返る急な角も無い。
	void CheckLayout() const {
		for(size_t i = 0; i < m_Path.size(); ++i){
			if(std::fabs(m_Path.curvature[i]) * (kWall + 1.5) > 1) throw std::runtime_error(m_Theme.id + ": corner too tight");
			for(size_t j = 0; j < m_Path.size(); ++j){
				const double gap = std::fabs(m_Path.along[i] - m_Path.along[j]);
				if((std::min)(gap, m_Path.Length() - gap) < 60) continue;
				if(std::hypot(m_Path.point[i].x - m_Path.point[j].x, m_Path.point[i].z - m_Path.point[j].z) < 2 * kWall + 4)
					throw std::runtime_error(m_Theme.id + ": the road comes too close to itself near " + Num(m_Path.point[i].x) + ", " + Num(m_Path.point[i].z));
			}
		}
	}

	std::vector<std::string> Parts(const Ribbon& ribbon, const std::string& part, const Paint& paint){
		const std::string file = "Asset/Model/Course/" + m_Theme.id + "_" + part + ".obj";
		ribbon.Write(m_Root / file);
		return {Material(paint), paint.surface.empty() ? Texture() : Texture("Asset/Texture/Surface/" + paint.surface + ".png"), Model(file)};
	}

	void World(){
		Sun(m_Scene, "Sun (CSM)", m_Theme.sun, m_Theme.sunColor, m_Theme.sunAmbient, 3, 600);
		Sky(m_Scene, m_Theme.sky);
		const Paint ground{.color = m_Theme.ground, .roughness = m_Theme.id == "dockside" ? 0.55 : 0.95, .surface = m_Theme.groundSurface, .tile = 4};
		// 港は手前が海。地面は岸で終わる
		const double front = m_Theme.id == "dockside" ? -46 : -320, back = 420;
		std::vector<std::string> extra;
		if(m_Theme.grass) extra.push_back(Component("GrassComponent", {{"Density", "60"}, {"Height", "0.4"}, {"Width", "0.035"},
			{"RootColor", "[0.07, 0.11, 0.045]"}, {"TipColor", "[0.2, 0.26, 0.09]"}}));
		SolidBox(m_Scene, "Ground", {30, -0.52, (front + back) / 2}, {900, 1, back - front}, ground, {}, extra);
	}

	void Road(){
		Ribbon road(m_Path, 5);
		road.Flat({-kRoad / 2, kRoad / 2, 0});
		m_Scene.Add("Road", {}, Join(Parts(road, "road", m_Theme.road), {}));
		// 当たりは箱。車輪の Ray は道の層 (8) を探す
		const size_t n = m_Path.size();
		for(size_t i = 0; i < n; ++i){
			const double bend = 1 + std::fabs(m_Path.curvature[i]) * kRoad / 2;
			m_Scene.Add("Road " + Pad(static_cast<int>(i), 3), {m_Path.At(i, 0, -0.15), {kRoad, 0.3, m_Path.Length() / static_cast<double>(n) * bend + 0.2}, Yaw(m_Path.Yaw(i))},
				{Collider({.staticFriction = 0.9, .dynamicFriction = 0.8, .layer = 8})});
		}
		Ribbon line(m_Path, 1);
		line.Flat({-kRoad / 2 + 0.2, -kRoad / 2 + 0.45, 0.012});
		line.Flat({kRoad / 2 - 0.45, kRoad / 2 - 0.2, 0.012});
		for(size_t i = 0; i < n; i += 4) line.Flat({-0.09, 0.09, 0.012}, i, 1);
		m_Scene.Add("Lines", {}, Parts(line, "line", m_Theme.line));
		// 角の内側と出口の縁石。赤と白を交互に
		std::vector<int> kerb(n, 0);
		for(size_t i = 0; i < n; ++i) for(size_t k = 0; k < 5; ++k){
			const double bend = m_Path.curvature[(i + k + n - 2) % n];
			if(std::fabs(bend) > 0.012) kerb[i] = 1;
		}
		Ribbon red(m_Path, 1), white(m_Path, 1);
		for(size_t i = 0; i < n; ++i) if(kerb[i]) for(const double side : {-1.0, 1.0}){
			Ribbon& ribbon = i % 2 ? red : white;
			const double inner = side * (kRoad / 2 - 0.05), outer = side * (kRoad / 2 + 1.1);
			ribbon.Flat({(std::min)(inner, outer), (std::max)(inner, outer), 0.03}, i, 1);
		}
		m_Scene.Add("Kerb Red", {}, Parts(red, "kerb_red", {.color = {0.75, 0.06, 0.05}, .roughness = 0.5}));
		m_Scene.Add("Kerb White", {}, Parts(white, "kerb_white", {.color = {0.85, 0.85, 0.85}, .roughness = 0.5}));
		// スタートの市松模様と、スタート位置の枠
		for(int row = 0; row < 3; ++row) for(int column = 0; column < 14; ++column) if((row + column) % 2 == 0)
			StaticBox(m_Scene, "Control Line", {-10.6 + row * 0.6, 0.01, -6.5 + column}, {0.6, 0.02, 1}, m_Theme.line);
	}

	void Walls(){
		for(const double side : {-1.0, 1.0}){
			const double in = side * (kWall - 0.35), out = side * (kWall + 0.45);
			Ribbon wall(m_Path, 2.5), strip(m_Path, 1);
			// 内側の面、上、外側の面。左の壁は折れ線の向きを逆にして表を外に向ける
			std::vector<std::array<double, 2>> profile = {{in, -0.05}, {in + side * 0.12, 0.9}, {out, 0.9}, {out, -0.05}};
			std::vector<std::array<double, 2>> top = {{in + side * 0.06, 0.82}, {in + side * 0.06, 0.98}, {out + side * 0.03, 0.98}, {out + side * 0.03, 0.82}};
			if(side < 0){ std::reverse(profile.begin(), profile.end()); std::reverse(top.begin(), top.end()); }
			wall.Profile(profile);
			strip.Profile(top);
			const std::string name = side < 0 ? "left" : "right";
			m_Scene.Add("Barrier " + name, {}, Parts(wall, "wall_" + name, m_Theme.wall));
			m_Scene.Add("Barrier Strip " + name, {}, Parts(strip, "strip_" + name, side < 0 ? m_Theme.stripLeft : m_Theme.stripRight));
			for(size_t i = 0; i < m_Path.size(); ++i){
				const Vec3 a = m_Path.At(i, side * (kWall + 0.05)), b = m_Path.At(i + 1, side * (kWall + 0.05));
				m_Scene.Add("Barrier Body", {{(a.x + b.x) / 2, 0.8, (a.z + b.z) / 2}, {0.8, 2, std::hypot(b.x - a.x, b.z - a.z) + 0.15}, scenes::Yaw(std::atan2(b.x - a.x, b.z - a.z))},
					{Collider({.staticFriction = 0.05, .dynamicFriction = 0.05, .restitution = 0.2})});
			}
		}
	}

	void Gates(){
		for(int i = 0; i < kCheckpoints; ++i){
			const size_t at = m_Path.size() * static_cast<size_t>(i) / kCheckpoints;
			const Quat turn = Yaw(m_Path.Yaw(at));
			m_Scene.Add("Checkpoint " + Pad(i, 2), {m_Path.At(at, 0, 2), {20, 4, 2}, turn}, {Collider({.layer = 8, .trigger = true})});
			const Vec3 glow = i == 0 ? Vec3{1, 1, 1} : i % 2 ? m_Theme.stripRight.color : m_Theme.stripLeft.color;
			for(const double side : {-11.0, 11.0}) StaticBox(m_Scene, "Gantry Pillar", m_Path.At(at, side, 3.6), {0.7, 7.2, 0.7}, kSteel, turn);
			StaticBox(m_Scene, "Gantry Beam", m_Path.At(at, 0, 7), {22.5, 0.8, 0.8}, kSteel, turn);
			StaticBox(m_Scene, "Gantry Neon", m_Path.At(at, 0, 6.45), {21.5, 0.18, 0.86}, Glow(glow, 5), turn);
			for(const double side : {-4.2, 4.2}) PointLight(m_Scene, "Gantry Light", m_Path.At(at, side, 6), glow * 3.3, 18);
		}
	}

	void Lamps(){
		const int count = static_cast<int>(m_Path.Length() / m_Theme.lampEvery);
		for(int i = 0; i < count; ++i){
			const size_t at = m_Path.size() * static_cast<size_t>(i) / static_cast<size_t>(count);
			const double side = i % 2 ? 1 : -1;
			const bool warm = i % 5 != 0;
			const Vec3 light = warm ? m_Theme.lampWarm : m_Theme.lampCool;
			const double top = (std::max)({light.x, light.y, light.z});
			StaticBox(m_Scene, "Lamp Pole", m_Path.At(at, side * 11.4, 3.2), {0.18, 6.4, 0.18}, kPole);
			StaticBox(m_Scene, "Lamp Head", m_Path.At(at, side * 10.5, 6.3), {2.3, 0.16, 0.3}, Glow(light * (1 / top), 7), Yaw(m_Path.Yaw(at)));
			PointLight(m_Scene, "Lamp Light", m_Path.At(at, side * 9.6, 5.6), light, 17);
		}
	}

	// 4 台のスタート位置 (Main.scene の並びと同じで、遊ぶ人が最後尾)。
	void Grid(){
		const std::array<Vec3, 4> slots = {{{-40, 0.75, -3}, {-22, 0.75, 3}, {-28, 0.75, -3}, {-34, 0.75, 3}}};
		for(int car = 0; car < 4; ++car){
			const std::string name = "Name: Car " + Num(car) + "\n";
			const size_t at = m_Base.find(name);
			const size_t position = m_Base.find("Position: ", at), rotation = m_Base.find("Rotation: ", at);
			if(at == std::string::npos) throw std::runtime_error("Main.scene has no Car " + Num(car));
			const Quat east = Yaw(kPi / 2);
			m_Base.replace(rotation, m_Base.find('\n', rotation) - rotation, "Rotation: [0, " + Num(east.y) + ", 0, " + Num(east.w) + "]");
			m_Base.replace(position, m_Base.find('\n', position) - position, "Position: " + Xyz(slots[static_cast<size_t>(car)]));
			for(const double side : {-1.3, 1.3}) StaticBox(m_Scene, "Grid Box", {slots[static_cast<size_t>(car)].x, 0.01, slots[static_cast<size_t>(car)].z + side}, {4, 0.02, 0.12}, m_Theme.line);
			StaticBox(m_Scene, "Grid Box", {slots[static_cast<size_t>(car)].x + 2.6, 0.01, slots[static_cast<size_t>(car)].z}, {0.12, 0.02, 2.7}, m_Theme.line);
		}
	}

	// 道から margin m 以上離れた場所
	bool Clear(double x, double z, double margin) const { return m_Path.Distance(x, z) > margin; }

	void Container(double x, double z, double yaw, int level){
		static const std::array<Vec3, 6> colors = {{{0.62, 0.13, 0.08}, {0.08, 0.25, 0.5}, {0.75, 0.4, 0.07}, {0.12, 0.36, 0.22}, {0.6, 0.6, 0.62}, {0.3, 0.08, 0.3}}};
		StaticBox(m_Scene, "Container", {x, 1.3 + level * 2.62, z}, {2.5, 2.6, 12}, {.color = colors[static_cast<size_t>(Random(0, 5.99))],
			.metallic = 0.2, .roughness = 0.55, .surface = "MetalPanel", .tile = 1.3}, Yaw(yaw));
	}

	void Harbour(){
		// 海。岸の壁と、向こう岸へ続く暗い水面
		StaticBox(m_Scene, "Sea", {30, -3, -250}, {900, 1, 408}, {.color = {0.015, 0.03, 0.045}, .roughness = 0.12});
		StaticBox(m_Scene, "Quay", {30, -1.4, -45.6}, {900, 3.2, 1.2}, {.color = {0.5, 0.5, 0.52}, .roughness = 0.8, .surface = "Concrete", .tile = 3});
		for(int i = -20; i <= 20; ++i) StaticBox(m_Scene, "Bollard", {30 + i * 14.0, 0.35, -44}, {0.5, 0.8, 0.5}, {.color = {0.7, 0.55, 0.08}, .roughness = 0.5});
		// 積まれたコンテナ。道に沿って並べ、ところどころ高くする
		for(double x = -190; x <= 240; x += 14.5) for(double z = 20; z <= 250; z += 3.1){
			const int block = static_cast<int>(std::floor((z + 500) / 24.8));
			if(static_cast<int>(std::floor((z + 500) / 3.1)) % 8 >= 5 || (static_cast<int>(std::floor(x)) + block * 7) % 3 == 0) continue;
			const double distance = m_Path.Distance(x, z);
			if(distance < 20 || distance > 46) continue;
			const int levels = 1 + static_cast<int>(Random(0, 3.4));
			for(int level = 0; level < levels; ++level) Container(x, z, kPi / 2, level);
		}
		// 岸の大きなクレーン
		const Paint orange{.color = {0.8, 0.25, 0.05}, .metallic = 0.2, .roughness = 0.5};
		for(const double x : {-120.0, -40.0, 45.0, 125.0}){
			for(const double dx : {-7.0, 7.0}) for(const double z : {-42.0, -28.0}) StaticBox(m_Scene, "Crane Leg", {x + dx, 15, z}, {1.1, 30, 1.1}, orange);
			for(const double z : {-42.0, -28.0}) StaticBox(m_Scene, "Crane Beam", {x, 13, z}, {15, 1, 1}, orange);
			for(const double dx : {-7.0, 7.0}) StaticBox(m_Scene, "Crane Beam", {x + dx, 29.5, -35}, {1.2, 1.4, 16}, orange);
			StaticBox(m_Scene, "Crane Boom", {x, 31, -58}, {2.4, 1.8, 66}, orange);
			StaticBox(m_Scene, "Crane House", {x, 33.4, -32}, {5, 3.4, 8}, {.color = {0.6, 0.6, 0.62}, .roughness = 0.6, .surface = "MetalPanel", .tile = 2});
			StaticBox(m_Scene, "Crane Mast", {x, 38, -38}, {0.8, 12, 0.8}, orange);
			for(const double z : {-90.0, -60.0, -30.0}) StaticBox(m_Scene, "Crane Lamp", {x, 32.3, z}, {0.7, 0.7, 0.7}, Glow({1, 0.12, 0.08}, 8));
			PointLight(m_Scene, "Crane Light", {x, 22, -34}, {5, 4.4, 3.4}, 40);
		}
		// 停泊した貨物船
		StaticBox(m_Scene, "Ship Hull", {40, 1.5, -78}, {150, 9, 22}, {.color = {0.09, 0.12, 0.2}, .metallic = 0.3, .roughness = 0.5, .surface = "MetalPanel", .tile = 5});
		StaticBox(m_Scene, "Ship Line", {40, -1.9, -66.9}, {150, 1.6, 0.3}, {.color = {0.5, 0.05, 0.04}, .roughness = 0.6});
		StaticBox(m_Scene, "Ship Bridge", {-22, 14, -78}, {14, 16, 18}, {.color = {0.85, 0.85, 0.85}, .metallic = 1, .roughness = 1, .emissive = {1, 1, 1}, .emissivePower = 2, .surface = "WindowsOffice", .tile = 8});
		for(int row = 0; row < 3; ++row) for(int i = 0; i < 7; ++i) for(int level = 0; level < 3; ++level)
			if(Random(0, 1) < 0.85 - level * 0.2) StaticBox(m_Scene, "Ship Cargo", {-4.0 + i * 14, 7.4 + level * 2.62, -84.0 + row * 6}, {13, 2.6, 5},
				{.color = {Random(0.1, 0.7), Random(0.1, 0.4), Random(0.05, 0.4)}, .roughness = 0.6, .surface = "MetalPanel", .tile = 1.5});
		// 倉庫
		for(const std::array<double, 3>& spot : {std::array<double, 3>{-95, 65, 38}, {-25, 128, 44}, {120, 158, 60}, {40, 25, 60}, {215, 60, 46}}){
			if(!Clear(spot[0], spot[1], 22)) continue;
			StaticBox(m_Scene, "Warehouse", {spot[0], 4.5, spot[1]}, {spot[2] * 0.6, 9, 14}, {.color = {0.55, 0.58, 0.62}, .roughness = 0.7, .surface = "MetalPanel", .tile = 3});
			StaticBox(m_Scene, "Warehouse Roof", {spot[0], 9.3, spot[1]}, {spot[2] * 0.6 + 1, 0.6, 15}, {.color = {0.12, 0.13, 0.15}, .roughness = 0.8});
			StaticBox(m_Scene, "Warehouse Light", {spot[0], 7.6, spot[1]}, {spot[2] * 0.6 + 0.2, 0.5, 14.2}, Glow({1, 0.7, 0.35}, 3));
		}
		// 水たまり
		for(size_t i = 3; i < m_Path.size(); i += 7) FloorDecal(m_Scene, "Puddle", "Puddle", m_Path.At(i, Random(-5.5, 5.5), 0), Random(3, 6), Random(2.5, 4.5), Random(0, 6), 1, 0.05, {0.35, 0.38, 0.42}, 0.9);
	}

	void Plant(const std::string& model, double x, double z, double size){
		m_Scene.Add("Tree", {{x, -0.05, z}, {size, size, size}, Yaw(Random(0, 2 * kPi))}, {Static(), Model("Asset/Model/Basic/" + model + ".obj")});
	}
	void Forest(){
		int planted = 0;
		for(int i = 0; i < 9000 && planted < 620; ++i){
			const double x = Random(-230, 250), z = Random(-90, 290), distance = m_Path.Distance(x, z);
			if(distance < 15 || distance > 80) continue;
			++planted;
			Plant(Random(0, 1) < 0.78 ? "tree_pine" : "tree_birch", x, z, Random(0.8, 1.7) + (distance > 40 ? 0.4 : 0));
		}
		for(int i = 0, placed = 0; i < 3000 && placed < 90; ++i){
			const double x = Random(-200, 220), z = Random(-60, 260);
			const double distance = m_Path.Distance(x, z);
			if(distance < 12.5 || distance > 30) continue;
			++placed;
			const double size = Random(0.6, 1.8);
			m_Scene.Add("Rock", {{x, 0, z}, {size, size, size}, Yaw(Random(0, 6))}, {Static(), Model(Random(0, 1) < 0.5 ? "Asset/Model/Basic/rock_a.obj" : "Asset/Model/Basic/rock_b.obj")});
		}
		// 灯りのついた山小屋
		const Paint planks{.color = {0.55, 0.4, 0.28}, .roughness = 0.85, .surface = "WoodPlanks", .tile = 2}, roof{.color = {0.2, 0.12, 0.1}, .roughness = 0.9, .surface = "WoodPlanks", .tile = 1.5};
		for(const std::array<double, 2>& spot : {std::array<double, 2>{20, 40}, {-75, 35}, {60, 150}, {120, 25}, {-70, 215}}){
			if(!Clear(spot[0], spot[1], 17)) continue;
			StaticBox(m_Scene, "Cabin", {spot[0], 1.6, spot[1]}, {7, 3.2, 5}, planks);
			for(const double side : {-1.0, 1.0}) StaticBox(m_Scene, "Cabin Roof", {spot[0], 4.05, spot[1] + side * 1.55}, {8, 0.25, 3.9}, roof, Pitch(side * 0.62));
			StaticBox(m_Scene, "Cabin Window", {spot[0], 1.8, spot[1]}, {3.4, 1.1, 5.1}, Glow({1, 0.6, 0.24}, 3));
			PointLight(m_Scene, "Cabin Light", {spot[0], 2.4, spot[1] - 4.5}, {3, 1.7, 0.7}, 13);
		}
	}

	void Towers(){
		const std::array<Vec3, 4> neon = {{{1, 0.2, 0.6}, {0.2, 0.7, 1}, {0.65, 0.3, 1}, {1, 0.55, 0.2}}};
		for(int i = 0, placed = 0; i < 4000 && placed < 95; ++i){
			const double x = Random(-300, 360), z = Random(-140, 360), width = Random(14, 26), depth = Random(14, 26);
			const double distance = m_Path.Distance(x, z);
			if(distance < 16 + (std::max)(width, depth) * 0.75 || distance > 150) continue;
			bool apart = true;
			for(const Vec3& other : m_Towers) apart = apart && std::hypot(other.x - x, other.z - z) > 30;
			if(!apart) continue;
			m_Towers.push_back({x, 0, z});
			++placed;
			const double height = Random(18, 60) + (distance > 60 ? Random(0, 50) : 0), yaw = Random(0, 1) < 0.5 ? 0 : 0.35;
			const Vec3 color = neon[static_cast<size_t>(Random(0, 3.99))];
			StaticBox(m_Scene, "Tower", {x, height / 2, z}, {width, height, depth}, {.color = {0.75, 0.75, 0.8}, .metallic = 1, .roughness = 1, .emissive = {1, 1, 1}, .emissivePower = 1.6,
				.surface = Random(0, 1) < 0.7 ? "WindowsOffice" : "WindowsHome", .tile = 24}, Yaw(yaw));
			StaticBox(m_Scene, "Tower Roof", {x, height + 1.2, z}, {width * 0.6, 2.4, depth * 0.6}, {.color = {0.04, 0.045, 0.06}, .roughness = 0.8}, Yaw(yaw));
			if(placed % 2) StaticBox(m_Scene, "Tower Crown", {x, height - 0.5, z}, {width + 0.5, 0.5, depth + 0.5}, Glow(color, 5), Yaw(yaw));
			if(placed % 5 == 0) StaticBox(m_Scene, "Tower Sign", {x, height * 0.55, z}, {width * 0.3, height * 0.5, depth + 0.7}, Glow(color, 2.5), Yaw(yaw));
		}
		// 道をまたぐ光の門
		for(size_t i = 12, k = 0; i + 8 < m_Path.size(); i += 26, ++k){
			const Quat turn = Yaw(m_Path.Yaw(i));
			const Vec3 color = neon[k % neon.size()];
			for(const double side : {-11.6, 11.6}) StaticBox(m_Scene, "Arch", m_Path.At(i, side, 4.2), {0.35, 8.4, 0.35}, Glow(color, 4), turn);
			StaticBox(m_Scene, "Arch", m_Path.At(i, 0, 8.5), {23.5, 0.35, 0.35}, Glow(color, 4), turn);
			PointLight(m_Scene, "Arch Light", m_Path.At(i, 0, 7), color * 3.5, 20);
		}
	}

	const Course& m_Course;
	const Theme& m_Theme;
	Path m_Path;
	std::filesystem::path m_Root;
	std::mt19937 m_Random;
	std::string m_Settings, m_Base;
	std::vector<Vec3> m_Towers;
	Scene m_Scene{kFirstId};
};

const std::vector<Theme>& Themes(){
	static const std::vector<Theme> themes = {
		{.id = "dockside",
			.sky = {{"Intensity", "0.05"}, {"Tint", "{x: 0.5, y: 0.62, z: 0.8}"}, {"AmbientIntensity", "2"}, {"CloudAmount", "0.95"}, {"SunDisc", "0"}, {"Fog", "true"}, {"FogDensity", "0.007"},
				{"FogStart", "20"}, {"FogUseSkyColor", "false"}, {"FogColor", "{x: 0.03, y: 0.04, z: 0.055}"}, {"FogLight", "true"}, {"FogSunLight", "0"}, {"FogLocalLight", "1.2"}, {"FogLightDistance", "120"}},
			.look = {{"Exposure", "0.35"}, {"BloomIntensity", "0.45"}, {"Vignette", "0.3"}},
			.sun = {-0.35, -0.75, 0.55}, .sunColor = {0.28, 0.34, 0.45}, .sunAmbient = {0.04, 0.05, 0.07}, .ground = {0.42, 0.43, 0.46}, .groundSurface = "Concrete", .grass = false,
			.road = {.color = {0.32, 0.33, 0.36}, .roughness = 0.28, .surface = "Asphalt"}, .line = {.color = {0.8, 0.8, 0.82}, .roughness = 0.3},
			.wall = {.color = {0.7, 0.72, 0.76}, .roughness = 0.6, .surface = "Concrete"}, .stripLeft = Glow({1, 0.62, 0.1}, 3), .stripRight = Glow({0.15, 0.8, 1}, 3)},
		{.id = "pine",
			.sky = {{"Intensity", "0.55"}, {"Tint", "{x: 1, y: 0.86, z: 0.8}"}, {"AmbientIntensity", "1"}, {"CloudAmount", "0.5"}, {"Haze", "0.75"}, {"Fog", "true"}, {"FogDensity", "0.006"},
				{"FogHeightFalloff", "0.03"}, {"FogStart", "15"}, {"FogUseSkyColor", "true"}, {"FogColor", "{x: 1, y: 0.95, z: 0.95}"}, {"FogLight", "true"}, {"FogSunLight", "1.2"}, {"FogAnisotropy", "0.6"}, {"FogLightDistance", "160"}},
			.look = {{"Exposure", "0"}, {"BloomIntensity", "0.25"}, {"Vignette", "0.22"}},
			.sun = {-0.72, -0.2, 0.55}, .sunColor = {3.2, 1.9, 1.05}, .sunAmbient = {0.12, 0.13, 0.17}, .ground = {0.75, 0.8, 0.65}, .skyline = false,
			.road = {.color = {0.62, 0.62, 0.64}, .roughness = 0.85, .surface = "Asphalt"}, .line = {.color = {0.85, 0.83, 0.78}, .roughness = 0.6},
			.wall = {.color = {0.8, 0.66, 0.5}, .roughness = 0.85, .surface = "WoodPlanks"}, .stripLeft = {.color = {0.85, 0.85, 0.82}, .roughness = 0.5}, .stripRight = {.color = {0.72, 0.1, 0.06}, .roughness = 0.5},
			.lampEvery = 38},
		{.id = "skyline",
			.sky = {{"Intensity", "0.4"}, {"Tint", "{x: 1, y: 0.62, z: 0.95}"}, {"AmbientIntensity", "1.1"}, {"CloudAmount", "0.55"}, {"Haze", "0.6"}, {"Fog", "true"}, {"FogDensity", "0.002"},
				{"FogStart", "60"}, {"FogUseSkyColor", "true"}, {"FogColor", "{x: 1, y: 0.8, z: 1}"}},
			.look = {{"Exposure", "0.1"}, {"BloomIntensity", "0.4"}, {"Vignette", "0.28"}},
			.sun = {0.8, -0.13, 0.5}, .sunColor = {2.3, 1.05, 0.7}, .sunAmbient = {0.1, 0.08, 0.14}, .ground = {0.4, 0.4, 0.44}, .groundSurface = "Concrete", .grass = false,
			.road = {.color = {0.5, 0.5, 0.56}, .roughness = 0.6, .surface = "Asphalt"}, .line = {.color = {0.85, 0.85, 0.9}, .roughness = 0.5},
			.wall = {.color = {0.6, 0.6, 0.66}, .roughness = 0.7, .surface = "Concrete"}, .stripLeft = Glow({0.7, 0.25, 1}, 3.5), .stripRight = Glow({1, 0.3, 0.5}, 3.5), .lampEvery = 24},
	};
	return themes;
}

} // namespace

std::vector<Output> RacingScenes(const std::filesystem::path& templates){
	std::vector<Output> outputs;
	for(const Theme& theme : Themes()) for(const Course& course : DemoGames::NightApex::Courses()) if(theme.id == course.id)
		outputs.push_back({std::string("NightApex/") + course.scene, {}, [&theme, &course, templates]{ return CourseScene(course, theme, templates).Build(); }});
	return outputs;
}

} // namespace scenes
