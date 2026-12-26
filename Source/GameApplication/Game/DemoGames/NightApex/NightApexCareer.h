#pragma once

// What the player owns and has done in Night Apex: the cars, the classes of the cup, the records and the
// running cup. Plain data and text; standard library only. NightApexRace keeps it in the save slot.

#include "Game/DemoGames/NightApex/NightApexCourses.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <sstream>
#include <string>

namespace DemoGames::NightApex {

inline constexpr int kCars = 4, kGrades = 3, kCourses = 4;

// Multipliers on the vehicle constants of NightApexRace.
struct CarSpec {
	const char* id;                       // texts: car.<id>.name / .about
	float power, top, grip, slide;        // engine force, top speed, tyre grip, how fast a drift fills the boost
	std::array<float, 3> paint, glow;
};
inline constexpr std::array<CarSpec, kCars> kCarSpecs = {{
	{"ember", 1.0f, 1.0f, 1.0f, 1.0f, {0.86f, 0.05f, 0.08f}, {1.0f, 0.15f, 0.2f}},
	{"azure", 0.96f, 1.08f, 0.96f, 0.9f, {0.05f, 0.62f, 0.85f}, {0.1f, 0.9f, 1.0f}},
	{"citrine", 0.98f, 0.96f, 1.09f, 0.9f, {0.95f, 0.62f, 0.05f}, {1.0f, 0.7f, 0.1f}},
	{"violet", 1.1f, 0.97f, 0.95f, 1.5f, {0.55f, 0.18f, 0.9f}, {0.75f, 0.3f, 1.0f}},
}};

// How fast the rivals take the corners (scale on their speed). Texts: grade.<id>
struct Grade { const char* id; float pace; };
inline constexpr std::array<Grade, kGrades> kGradeList = {{ {"rookie", 0.86f}, {"pro", 0.95f}, {"apex", 1.03f} }};

inline constexpr std::array<int, kCars> kPoints = {10, 6, 4, 2};      // 1st .. 4th place of one race

struct CourseRecord { float lap = -1.0f, race = -1.0f; };

struct Cup {
	bool running = false;
	int grade = 0, race = 0, car = 0;             // race = the next course to drive
	std::array<int, kCars> points{};              // by car slot of the scene; 0 = the player

	// Places after the races so far. Equal points: the player first, then the order of the grid.
	std::array<int, kCars> Order() const {
		std::array<int, kCars> order{};
		std::iota(order.begin(), order.end(), 0);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return points[static_cast<size_t>(a)] > points[static_cast<size_t>(b)]; });
		return order;
	}
	int Place(int car_) const {
		const auto order = Order();
		return static_cast<int>(std::find(order.begin(), order.end(), car_) - order.begin()) + 1;
	}
};

struct Career {
	int car = 0;
	std::array<int, kGrades> best{};              // best place in the cup of each class, 0 = never finished
	std::array<CourseRecord, kCourses> records{};
	Cup cup;

	// A class opens with first or second place in the class before it.
	bool Open(int grade) const { return grade <= 0 || (best[static_cast<size_t>(grade - 1)] > 0 && best[static_cast<size_t>(grade - 1)] <= 2); }

	std::string Text() const {
		std::ostringstream out;
		out << "nightapex 1\ncar " << car << "\nbest";
		for(const int place : best) out << ' ' << place;
		out << '\n';
		for(size_t i = 0; i < records.size(); ++i) out << "record " << Courses()[i].id << ' ' << records[i].lap << ' ' << records[i].race << '\n';
		if(cup.running) {
			out << "cup " << cup.grade << ' ' << cup.race << ' ' << cup.car;
			for(const int points : cup.points) out << ' ' << points;
			out << '\n';
		}
		return out.str();
	}

	// Unknown lines and values out of range are ignored: a save of another version still opens.
	static Career Read(const std::string& text) {
		Career career;
		std::istringstream lines(text);
		for(std::string line; std::getline(lines, line);) {
			std::istringstream in(line);
			std::string key;
			in >> key;
			if(key == "car") {
				int value = 0;
				if(in >> value) career.car = std::clamp(value, 0, kCars - 1);
			} else if(key == "best") {
				for(int& place : career.best) { int value = 0; if(in >> value) place = std::clamp(value, 0, kCars); }
			} else if(key == "record") {
				std::string id;
				CourseRecord record;
				if(!(in >> id >> record.lap >> record.race) || !std::isfinite(record.lap) || !std::isfinite(record.race)) continue;
				for(size_t i = 0; i < career.records.size(); ++i) if(id == Courses()[i].id) career.records[i] = record;
			} else if(key == "cup") {
				Cup cup;
				in >> cup.grade >> cup.race >> cup.car;
				for(int& points : cup.points) in >> points;
				cup.running = !in.fail() && cup.grade >= 0 && cup.grade < kGrades && cup.race >= 0 && cup.race < kCourses && cup.car >= 0 && cup.car < kCars;
				if(cup.running) career.cup = cup;
			}
		}
		return career;
	}
};

} // namespace DemoGames::NightApex
