#pragma once

// The menu of Night Apex: a list on the left, what the chosen line means on the right. It only decides;
// NightApexRace does what Step() returns. Works with the keyboard, a gamepad and the mouse.

#include "Game/DemoGames/Common/DemoGameKit.h"
#include "Game/DemoGames/NightApex/NightApexCareer.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace DemoGames::NightApex {

enum class Mode : uint8_t { Single, Cup, TimeAttack };

class Menu {
public:
	enum class Page : uint8_t { Top, Course, Grade, Car, Records, Room };
	enum class Act : uint8_t { None, Moved, Chosen, Go, Resume, Host, Join, Leave, Travel, StartRoom, Language, Quit };

	struct Keys { bool up = false, down = false, left = false, right = false, confirm = false, back = false, click = false, pointing = false; float x = 0, y = 0; };
	// What the menu shows but does not own.
	struct View {
		const Career* career = nullptr;
		std::function<std::string(const std::string&)> text;   // key -> text in the current language
		bool online = false, host = false, guest = false;
	};

	Page page = Page::Top;
	Mode mode = Mode::Cup;
	int course = 0, grade = 0, car = 0;

	// Going back to the top keeps the line that was chosen there.
	void Open(Page next) {
		if(page == Page::Top) m_topLine = m_line;
		page = next;
		m_line = next == Page::Top ? m_topLine : 0;
	}

	Act Step(const Keys& keys, const View& view) {
		const std::vector<Item> items = Items(view);
		if(m_line >= static_cast<int>(items.size())) m_line = 0;
		if(keys.pointing) for(int i = 0; i < static_cast<int>(items.size()); ++i) if(Over(i, keys)) m_line = i;
		const int count = static_cast<int>(items.size());
		if(keys.up) { m_line = (m_line + count - 1) % count; return Act::Moved; }
		if(keys.down) { m_line = (m_line + 1) % count; return Act::Moved; }
		const Item& item = items[static_cast<size_t>(m_line)];
		if((keys.left || keys.right) && item.turn) { item.turn(keys.right ? 1 : -1); return Act::Moved; }
		if(keys.back) return Back(view);
		const bool clicked = keys.click && Over(m_line, keys);
		if(clicked && item.turn && item.act == Act::None) { item.turn(1); return Act::Moved; }
		if((keys.confirm || clicked) && item.open) {
			if(item.run) item.run();
			return item.act == Act::None ? Act::Chosen : item.act;
		}
		return Act::None;
	}

	void Draw(const DemoHud& hud, const View& view, float time) {
		const auto& t = view.text;
		const Career& career = *view.career;
		const D2D1::ColorF accent = Rgba(1.0f, 0.22f, 0.32f), cyan = Rgba(0.35f, 0.9f, 1.0f), soft = Rgba(0.72f, 0.78f, 0.88f), gold = Rgba(1.0f, 0.82f, 0.25f);
		hud.Panel(0, 0, kWidth, hud.H(), Rgba(0.012f, 0.016f, 0.04f, 0.84f));
		hud.Panel(kWidth, 0, 3.0f, hud.H(), accent);
		hud.Text("NIGHT APEX", kLeft, 44.0f, 58.0f, Rgba(1, 1, 1));
		hud.Text(page == Page::Top ? t("title.tagline") : t(std::string("page.") + PageName()), kLeft, 114.0f, 21.0f, accent);

		const std::vector<Item> items = Items(view);
		for(int i = 0; i < static_cast<int>(items.size()); ++i) {
			const Item& item = items[static_cast<size_t>(i)];
			const float y = LineY(i);
			const bool chosen = i == m_line;
			if(chosen) {
				hud.Panel(kLeft - 14.0f, y, kWidth - kLeft * 2.0f + 28.0f, kLine - 6.0f, Rgba(1.0f, 0.22f, 0.32f, 0.20f + 0.07f * std::sin(time * 5.0f)));
				hud.Panel(kLeft - 14.0f, y, 4.0f, kLine - 6.0f, accent);
			}
			const D2D1::ColorF color = !item.open ? Rgba(0.42f, 0.46f, 0.55f) : chosen ? Rgba(1, 1, 1) : Rgba(0.82f, 0.86f, 0.94f);
			hud.Text(item.text, kLeft, y + 7.0f, 23.0f, color);
			const std::string value = item.turn && chosen ? "<  " + item.value + "  >" : item.value;
			if(!value.empty()) hud.TextRight(value, kWidth - kLeft, y + 8.0f, 20.0f, item.turn ? cyan : item.open ? soft : color);
		}

		// what the choice means
		float y = LineY(static_cast<int>(items.size())) + 18.0f;
		if(page == Page::Car) {
			const CarSpec& spec = kCarSpecs[static_cast<size_t>(car)];
			hud.Text(t(std::string("car.") + spec.id + ".about"), kLeft, y, 17.0f, soft);
			const std::pair<const char*, float> bars[] = {{"spec.power", spec.power}, {"spec.top", spec.top}, {"spec.grip", spec.grip}, {"spec.slide", 1.0f + (spec.slide - 1.0f) * 0.25f}};
			for(const auto& [name, value] : bars) {
				y += 34.0f;
				hud.Text(t(name), kLeft, y, 17.0f);
				hud.Bar(kLeft + 150.0f, y + 8.0f, kWidth - kLeft * 2.0f - 150.0f, 9.0f, 0.55f + (value - 1.0f) * 3.4f, Rgba(spec.glow[0], spec.glow[1], spec.glow[2]));
			}
		} else if(page == Page::Course || page == Page::Room) {
			const CourseRecord& record = career.records[static_cast<size_t>(course)];
			hud.Text(t(std::string("course.") + Courses()[static_cast<size_t>(course)].id + ".about"), kLeft, y, 17.0f, soft);
			if(page == Page::Course) {
				hud.Text(t("record.lap") + "   " + FormatTime(record.lap), kLeft, y + 32.0f, 18.0f, cyan);
				hud.Text(t("record.race") + "   " + FormatTime(record.race), kLeft, y + 58.0f, 18.0f, cyan);
				Outline(hud, course, kWidth + 60.0f, hud.H() - 330.0f, 360.0f, 270.0f);
			}
		} else if(page == Page::Grade) {
			hud.Text(t(mode == Mode::Cup ? "grade.about_cup" : "grade.about"), kLeft, y, 17.0f, soft);
			if(!career.Open(kGrades - 1)) hud.Text(t("grade.locked"), kLeft, y + 28.0f, 17.0f, gold);
		} else if(page == Page::Records) {
			for(int i = 0; i < kCourses; ++i) {
				const CourseRecord& record = career.records[static_cast<size_t>(i)];
				hud.Text(t(std::string("course.") + Courses()[static_cast<size_t>(i)].id + ".name"), kLeft, y, 20.0f, Rgba(1, 1, 1));
				hud.Text(t("record.lap") + "  " + FormatTime(record.lap), kLeft, y + 27.0f, 16.0f, cyan);
				hud.TextRight(t("record.race") + "  " + FormatTime(record.race), kWidth - kLeft, y + 27.0f, 16.0f, cyan);
				y += 66.0f;
			}
			for(int i = 0; i < kGrades; ++i) {
				const int place = career.best[static_cast<size_t>(i)];
				hud.Text(t(std::string("grade.") + kGradeList[static_cast<size_t>(i)].id), kLeft, y, 18.0f);
				hud.TextRight(t(place ? "place." + std::to_string(place) : std::string("place.none")), kWidth - kLeft, y, 18.0f, place == 1 ? gold : soft);
				y += 28.0f;
			}
		}
	}

private:
	static constexpr float kWidth = 500.0f, kLeft = 46.0f, kTop = 166.0f, kLine = 48.0f;

	struct Item {
		std::string text, value;
		Act act = Act::None;
		std::function<void()> run;             // changes the page
		std::function<void(int)> turn;         // left / right
		bool open = true;
	};

	static float LineY(int i) { return kTop + kLine * static_cast<float>(i); }
	static bool Over(int i, const Keys& keys) { return keys.x > kLeft - 14.0f && keys.x < kWidth - kLeft + 14.0f && keys.y >= LineY(i) && keys.y < LineY(i) + kLine; }
	const char* PageName() const {
		static constexpr const char* names[] = {"top", "course", "grade", "car", "records", "room"};
		return page == Page::Course && mode == Mode::TimeAttack ? "time" : names[static_cast<size_t>(page)];
	}

	Act Back(const View& view) {
		if(page == Page::Top) return Act::None;
		if(page == Page::Room && (view.host || view.guest)) return Act::Leave;
		if(page == Page::Car && mode != Mode::TimeAttack) Open(Page::Grade);
		else if((page == Page::Car || page == Page::Grade) && mode != Mode::Cup) Open(Page::Course);
		else Open(Page::Top);
		return Act::Chosen;
	}

	std::vector<Item> Items(const View& view) {
		const auto& t = view.text;
		const Career& career = *view.career;
		const auto open = [this](Page next) { return [this, next] { Open(next); }; };
		const auto turner = [](int& value, int count) { return [&value, count](int by) { value = (value + by + count) % count; }; };
		std::vector<Item> items;
		switch(page) {
		case Page::Top:
			if(career.cup.running) items.push_back({.text = t("top.resume"), .value = std::to_string(career.cup.race + 1) + " / " + std::to_string(kCourses), .act = Act::Resume});
			items.push_back({.text = t("top.cup"), .run = [this] { mode = Mode::Cup; Open(Page::Grade); }});
			items.push_back({.text = t("top.single"), .run = [this] { mode = Mode::Single; Open(Page::Course); }});
			items.push_back({.text = t("top.time"), .run = [this] { mode = Mode::TimeAttack; Open(Page::Course); }});
			items.push_back({.text = t("top.friends"), .run = open(Page::Room)});
			items.push_back({.text = t("top.records"), .run = open(Page::Records)});
			items.push_back({.text = t("top.language"), .value = t("top.language_name"), .act = Act::Language});
			items.push_back({.text = t("top.quit"), .act = Act::Quit});
			break;
		case Page::Course:
			items.push_back({.text = t("page.course"), .value = t(std::string("course.") + Courses()[static_cast<size_t>(course)].id + ".name"),
				.run = open(mode == Mode::TimeAttack ? Page::Car : Page::Grade), .turn = turner(course, kCourses)});
			items.push_back({.text = t("menu.next"), .run = open(mode == Mode::TimeAttack ? Page::Car : Page::Grade)});
			break;
		case Page::Grade:
			for(int i = 0; i < kGrades; ++i) {
				const int place = career.best[static_cast<size_t>(i)];
				const bool available = career.Open(i);
				items.push_back({.text = t(std::string("grade.") + kGradeList[static_cast<size_t>(i)].id),
					.value = !available ? t("grade.closed") : mode == Mode::Cup && place ? t("place." + std::to_string(place)) : std::string(),
					.run = [this, i] { grade = i; Open(Page::Car); }, .open = available});
			}
			break;
		case Page::Car:
			items.push_back({.text = t(std::string("car.") + kCarSpecs[static_cast<size_t>(car)].id + ".name"), .value = std::to_string(car + 1) + " / " + std::to_string(kCars),
				.act = Act::Go, .turn = turner(car, kCars)});
			items.push_back({.text = t(mode == Mode::Cup ? "car.enter" : "car.go"), .act = Act::Go});
			break;
		case Page::Records: break;
		case Page::Room:
			if(view.host) {
				items.push_back({.text = t("room.start"), .act = Act::StartRoom});
				items.push_back({.text = t("page.course"), .value = t(std::string("course.") + Courses()[static_cast<size_t>(course)].id + ".name"), .act = Act::Travel, .turn = turner(course, kCourses)});
				items.push_back({.text = t("room.leave"), .act = Act::Leave});
			} else if(view.guest || view.online) {
				items.push_back({.text = t("room.leave"), .act = Act::Leave});
			} else {
				items.push_back({.text = t("room.host"), .act = Act::Host});
				items.push_back({.text = t("room.join"), .act = Act::Join});
			}
			break;
		}
		if(page != Page::Top && !(page == Page::Room && (view.host || view.guest || view.online)))
			items.push_back({.text = t("menu.back"), .run = [this, view] { Back(view); }});
		return items;
	}

	// The shape of a course, drawn from its centre line.
	void Outline(const DemoHud& hud, int index, float x, float y, float w, float h) {
		std::vector<CoursePoint>& points = m_outlines[index];
		if(points.empty()) points = SampleCourse(Courses()[static_cast<size_t>(index)], 4.0);
		double lowX = 1e9, highX = -1e9, lowZ = 1e9, highZ = -1e9;
		for(const CoursePoint& p : points) { lowX = (std::min)(lowX, p.x); highX = (std::max)(highX, p.x); lowZ = (std::min)(lowZ, p.z); highZ = (std::max)(highZ, p.z); }
		const double scale = (std::min)((w - 48.0) / (highX - lowX), (h - 48.0) / (highZ - lowZ));
		hud.Panel(x, y, w, h, Rgba(0.012f, 0.016f, 0.04f, 0.8f));
		const auto at = [&](const CoursePoint& p, float size, D2D1::ColorF color) {
			hud.Dot(static_cast<float>(x + w * 0.5 + (p.x - (lowX + highX) * 0.5) * scale), static_cast<float>(y + h * 0.5 - (p.z - (lowZ + highZ) * 0.5) * scale), size, color);
		};
		for(const CoursePoint& p : points) at(p, 7.0f, Rgba(0.35f, 0.9f, 1.0f, 0.9f));
		at(points.front(), 13.0f, Rgba(1, 1, 1));
	}

	int m_line = 0;
	int m_topLine = 0;
	std::map<int, std::vector<CoursePoint>> m_outlines;
};

} // namespace DemoGames::NightApex
