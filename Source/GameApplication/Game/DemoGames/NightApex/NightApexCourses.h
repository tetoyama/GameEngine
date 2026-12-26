#pragma once

// The courses of Night Apex. Read by the game (menu, records, cup) and by the generator that builds the
// scenes (Tools/TemplateScenes/racing_scene.cpp), so it uses nothing but the standard library.
//
// A course is a closed loop of corners: straight lines between them, each rounded with its own radius.
// Every loop runs through (-10, 0) towards +x: the start line and the grid are there.

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

namespace DemoGames::NightApex {

struct Corner { double x, z, radius; };
struct CoursePoint { double x, z; };

struct Course {
	const char* id;           // key of the texts (course.<id>) and of the records
	const char* scene;
	double grip;              // tyre grip of the surface
	std::vector<Corner> corners;
};

inline const std::vector<Course>& Courses() {
	static const std::vector<Course> courses = {
		// The scene of the first course is edited by hand; here is only its outline for the menu.
		{"bay", "Asset/Scene/Main.scene", 1.0, {
			{95, -0.9, 0}, {109.9, 0.7, 0}, {124.7, 3.4, 0}, {138.6, 9, 0}, {149.3, 19.4, 0}, {156.5, 32.5, 0}, {158.2, 47.2, 0}, {154.7, 61.8, 0},
			{146.1, 73.9, 0}, {133.2, 81.4, 0}, {118.6, 83.9, 0}, {104.3, 79.3, 0}, {92.5, 70.3, 0}, {85, 57.3, 0}, {73.5, 47.9, 0}, {59.2, 44.1, 0},
			{45.3, 49.4, 0}, {36.5, 61.2, 0}, {29.6, 74.4, 0}, {18.4, 84.3, 0}, {5.2, 91.5, 0}, {-9.3, 95.3, 0}, {-24.2, 96.4, 0}, {-39.2, 95.5, 0},
			{-53.9, 92.6, 0}, {-67.9, 87.2, 0}, {-79.9, 78.3, 0}, {-89.4, 66.8, 0}, {-95.2, 53, 0}, {-97, 38.1, 0}, {-93.6, 23.7, 0}, {-84.6, 11.7, 0},
			{-71.9, 3.9, 0}, {-57.4, 0.3, 0}, {-42.5, -1.4, 0}, {-27.5, -1, 0}}},
		// Rain in the harbour: right angles between the containers, little grip.
		{"dockside", "Asset/Scene/Dockside.scene", 0.86, {
			{130, 0, 18}, {130, 60, 16}, {70, 60, 16}, {70, 120, 16}, {170, 120, 19}, {170, 190, 21}, {10, 190, 22}, {10, 60, 18},
			{-60, 60, 16}, {-60, 130, 17}, {-130, 130, 21}, {-130, 0, 22}}},
		// Dawn in the mountains: one bend flows into the next.
		{"pine", "Asset/Scene/PineRidge.scene", 1.0, {
			{95, 0, 35}, {150, 55, 28}, {95, 95, 22}, {150, 150, 24}, {80, 200, 30}, {20, 140, 22}, {-30, 195, 24}, {-95, 170, 28},
			{-60, 100, 20}, {-140, 70, 26}, {-130, 0, 30}}},
		// Sunset between the towers: wide open corners taken at full speed.
		{"skyline", "Asset/Scene/Skyline.scene", 1.05, {
			{190, 0, 60}, {260, 110, 55}, {200, 220, 60}, {90, 180, 50}, {0, 250, 60}, {-130, 220, 60}, {-110, 110, 45}, {-200, 70, 30}, {-170, 0, 28}}},
	};
	return courses;
}

// The centre line as evenly spaced points, from the start line on.
inline std::vector<CoursePoint> SampleCourse(const Course& course, double spacing = 2.5) {
	const auto& corners = course.corners;
	const size_t n = corners.size();
	std::vector<CoursePoint> fine;
	const auto line = [&](CoursePoint from, CoursePoint to) {
		const double length = std::hypot(to.x - from.x, to.z - from.z);
		const int steps = (std::max)(1, static_cast<int>(length / 0.2));
		for(int i = 0; i < steps; ++i) fine.push_back({from.x + (to.x - from.x) * i / steps, from.z + (to.z - from.z) * i / steps});
	};
	const auto towards = [&](size_t i) {      // unit direction from corner i to the next
		const Corner& a = corners[i % n]; const Corner& b = corners[(i + 1) % n];
		const double length = std::hypot(b.x - a.x, b.z - a.z);
		return CoursePoint{(b.x - a.x) / length, (b.z - a.z) / length};
	};
	const auto cut = [&](size_t i) {          // how far before the corner its arc begins
		const CoursePoint in = towards(i + n - 1), out = towards(i);
		const double turn = std::acos(std::clamp(in.x * out.x + in.z * out.z, -1.0, 1.0));
		return corners[i % n].radius * std::tan(turn / 2);
	};
	for(size_t i = 0; i < n; ++i) {
		const Corner& c = corners[i];
		const CoursePoint in = towards(i + n - 1), out = towards(i);
		const double before = cut(i), after = cut(i + 1);
		if(c.radius > 0) {
			const double side = in.x * out.z - in.z * out.x > 0 ? 1.0 : -1.0;
			const CoursePoint begin{c.x - in.x * before, c.z - in.z * before};
			const CoursePoint center{begin.x - in.z * side * c.radius, begin.z + in.x * side * c.radius};
			const double turn = std::acos(std::clamp(in.x * out.x + in.z * out.z, -1.0, 1.0));
			const int steps = (std::max)(1, static_cast<int>(turn * c.radius / 0.2));
			for(int k = 0; k < steps; ++k) {
				const double angle = side * turn * k / steps, cs = std::cos(angle), sn = std::sin(angle);
				const double x = begin.x - center.x, z = begin.z - center.z;
				fine.push_back({center.x + x * cs - z * sn, center.z + x * sn + z * cs});
			}
		}
		const Corner& next = corners[(i + 1) % n];
		line({c.x + out.x * before, c.z + out.z * before}, {next.x - out.x * after, next.z - out.z * after});
	}
	const auto start = std::min_element(fine.begin(), fine.end(), [](const CoursePoint& a, const CoursePoint& b) {
		return std::hypot(a.x + 10, a.z) < std::hypot(b.x + 10, b.z);
	});
	std::rotate(fine.begin(), start, fine.end());
	fine.push_back(fine.front());

	std::vector<double> along{0.0};
	for(size_t i = 1; i < fine.size(); ++i) along.push_back(along.back() + std::hypot(fine[i].x - fine[i - 1].x, fine[i].z - fine[i - 1].z));
	const int count = (std::max)(8, static_cast<int>(std::lround(along.back() / spacing)));
	std::vector<CoursePoint> points;
	size_t at = 0;
	for(int i = 0; i < count; ++i) {
		const double s = along.back() * i / count;
		while(at + 2 < along.size() && along[at + 1] < s) ++at;
		const double f = (s - along[at]) / (std::max)(1e-9, along[at + 1] - along[at]);
		points.push_back({fine[at].x + (fine[at + 1].x - fine[at].x) * f, fine[at].z + (fine[at + 1].z - fine[at].z) * f});
	}
	return points;
}

} // namespace DemoGames::NightApex
