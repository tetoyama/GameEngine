#include "SequenceCurveEditor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "Backends/ImGui/imgui.h"

namespace {

constexpr float kRuler = 20.0f, kHandle = 56.0f, kReach = 8.0f;
constexpr ImU32 kColors[4] = { IM_COL32(240, 95, 85, 255), IM_COL32(110, 205, 95, 255), IM_COL32(90, 150, 250, 255), IM_COL32(205, 205, 205, 255) };

// 目盛りの間隔。least 以上で 1, 2, 5 × 10^n の最も小さいもの。
float NiceStep(float least){
	const float base = std::pow(10.0f, std::floor(std::log10((std::max)(least, 1.0e-6f))));
	for(const float scale : { 1.0f, 2.0f, 5.0f }) if(base * scale >= least) return base * scale;
	return base * 10.0f;
}

} // namespace

void SequenceCurveEditor::Reset(){
	m_chosen.clear();
	m_before.clear();
	m_hidden = 0;
	m_drag = Drag::None;
	m_fit = true;
}

void SequenceCurveEditor::Fit(const Target& target){
	m_fit = false;
	m_time0 = 0.0f;
	m_time1 = (std::max)(target.length, 0.1f);
	float low = 0.0f, high = 0.0f;
	bool any = false;
	for(int i = 0; i <= 200; ++i){
		const sequence::Value value = sequence::Evaluate(*target.keys, m_time1 * i / 200.0f);
		for(int c = 0; c < target.channelCount; ++c){
			if(m_hidden & (1 << c)) continue;
			low = any ? (std::min)(low, value[c]) : value[c];
			high = any ? (std::max)(high, value[c]) : value[c];
			any = true;
		}
	}
	const float middle = (low + high) * 0.5f, half = (std::max)({ (high - low) * 0.6f, std::fabs(middle) * 0.05f, 0.05f });
	m_value0 = middle - half;
	m_value1 = middle + half;
	const float margin = m_time1 * 0.05f;
	m_time0 -= margin;
	m_time1 += margin;
}

bool SequenceCurveEditor::Toolbar(const Target& target, int& selected){
	std::vector<sequence::Key>& keys = *target.keys;
	bool changed = false;
	for(int c = 0; c < target.channelCount; ++c){
		bool shown = !(m_hidden & (1 << c));
		ImGui::PushStyleColor(ImGuiCol_Text, kColors[target.channelCount == 1 ? 3 : c]);
		if(ImGui::Checkbox(target.channels[c], &shown)) m_hidden ^= static_cast<unsigned char>(1 << c);
		ImGui::PopStyleColor();
		ImGui::SameLine();
	}
	if(ImGui::Button("Fit")) m_fit = true;
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Show the whole curve (F)");

	int count = 0, first = -1;
	for(size_t i = 0; i < m_chosen.size(); ++i) if(m_chosen[i]){ ++count; if(first < 0) first = static_cast<int>(i); }
	ImGui::SameLine();
	ImGui::BeginDisabled(count == 0);
	int ease = first >= 0 ? static_cast<int>(keys[first].ease) : 0;
	ImGui::SetNextItemWidth(120.0f);
	if(ImGui::Combo("##Ease", &ease, sequence::kEaseNames, static_cast<int>(std::size(sequence::kEaseNames)))){
		for(size_t i = 0; i < keys.size(); ++i){
			if(!m_chosen[i]) continue;
			if(static_cast<sequence::Ease>(ease) == sequence::Ease::Curve) sequence::MakeCurve(keys, i);
			else keys[i].ease = static_cast<sequence::Ease>(ease);
		}
		changed = true;
	}
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("How the value moves from the selected keys to the next ones.\nCurve shows handles to bend it by hand.");

	// 選んだ Key の傾き。前後が Curve でなければ、そうしてから決める。
	const auto slopes = [&](bool flat){
		for(size_t i = 0; i < keys.size(); ++i){
			if(!m_chosen[i]) continue;
			if(i > 0) sequence::MakeCurve(keys, i - 1);
			sequence::MakeCurve(keys, i);
			for(int c = 0; c < target.channelCount; ++c)
				if(m_chosen[i] & (1 << c)) keys[i].in[c] = keys[i].out[c] = flat ? 0.0f : sequence::SmoothSlope(keys, i, c);
		}
		changed = true;
	};
	ImGui::SameLine();
	if(ImGui::Button("Smooth")) slopes(false);
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Pass through the selected keys without a corner");
	ImGui::SameLine();
	if(ImGui::Button("Flat")) slopes(true);
	if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Stop for a moment at the selected keys");
	ImGui::SameLine();
	const bool remove = ImGui::Button("Delete") || (count > 0 && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)
		&& !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Delete, false));
	ImGui::EndDisabled();
	if(remove){
		for(size_t i = keys.size(); i-- > 0;) if(m_chosen[i]) keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(i));
		m_chosen.assign(keys.size(), 0);
		selected = -1;
		changed = true;
	}
	return changed;
}

bool SequenceCurveEditor::Canvas(const Target& target, int& selected, float& time, bool& scrubbed){
	std::vector<sequence::Key>& keys = *target.keys;
	const ImGuiIO& io = ImGui::GetIO();
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImVec2 available = ImGui::GetContentRegionAvail(), origin = ImGui::GetCursorScreenPos();
	const ImVec2 size((std::max)(available.x, 160.0f), (std::max)(available.y, 120.0f));
	const ImVec2 corner(origin.x + size.x, origin.y + size.y);
	const float top = origin.y + kRuler, height = size.y - kRuler;
	bool changed = false;

	const auto toX = [&](float t){ return origin.x + (t - m_time0) / (m_time1 - m_time0) * size.x; };
	const auto toY = [&](float v){ return corner.y - (v - m_value0) / (m_value1 - m_value0) * height; };
	const auto toTime = [&](float x){ return m_time0 + (x - origin.x) / size.x * (m_time1 - m_time0); };
	const auto toValue = [&](float y){ return m_value0 + (corner.y - y) / height * (m_value1 - m_value0); };
	const auto visible = [&](int c){ return !(m_hidden & (1 << c)); };
	// 傾き (毎秒) の向きへ、画面で決まった長さだけ離れた取っ手の位置。
	const auto handleAt = [&](const sequence::Key& key, int c, bool out){
		const float dx = size.x / (m_time1 - m_time0), dy = -(out ? key.out[c] : key.in[c]) * height / (m_value1 - m_value0);
		const float scale = (out ? kHandle : -kHandle) / std::sqrt(dx * dx + dy * dy);
		return ImVec2(toX(key.time) + dx * scale, toY(key.value[c]) + dy * scale);
	};
	const auto hasIn = [&](size_t i){ return i > 0 && keys[i - 1].ease == sequence::Ease::Curve; };
	const auto hasOut = [&](size_t i){ return i + 1 < keys.size() && keys[i].ease == sequence::Ease::Curve; };

	// ---- 目盛り ----
	ImGui::InvisibleButton("##Ruler", ImVec2(size.x, kRuler));
	if(target.canScrub && ImGui::IsItemActive() && ImGui::IsMousePosValid()){
		time = (std::clamp)(std::round(toTime(io.MousePos.x) * 100.0f) / 100.0f, 0.0f, target.length);
		scrubbed = true;
	}
	ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
	ImGui::InvisibleButton("##Curves", ImVec2(size.x, height), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
	const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive(), pressed = ImGui::IsItemActivated();
	const ImVec2 mouse = io.MousePos;

	// ---- 拡大縮小 ----
	if(hovered && io.MouseWheel != 0.0f){
		const float scale = std::pow(0.85f, io.MouseWheel), t = toTime(mouse.x), v = toValue(mouse.y);
		if(!io.KeyShift && (m_time1 - m_time0) * scale > 0.02f && (m_time1 - m_time0) * scale < 36000.0f){
			m_time0 = t + (m_time0 - t) * scale;
			m_time1 = t + (m_time1 - t) * scale;
		}
		if(!io.KeyCtrl && (m_value1 - m_value0) * scale > 1.0e-4f && (m_value1 - m_value0) * scale < 1.0e7f){
			m_value0 = v + (m_value0 - v) * scale;
			m_value1 = v + (m_value1 - v) * scale;
		}
	}
	if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F, false)) m_fit = true;

	// ---- 押した所にある物 ----
	int hitKey = -1, hitChannel = 0;
	Drag hit = Drag::None;
	if(hovered || pressed){
		float nearest = kReach * kReach;
		const auto offer = [&](const ImVec2& at, size_t key, int c, Drag kind){
			const float dx = at.x - mouse.x, dy = at.y - mouse.y, distance = dx * dx + dy * dy;
			if(distance < nearest){ nearest = distance; hitKey = static_cast<int>(key); hitChannel = c; hit = kind; }
		};
		for(size_t i = 0; i < keys.size(); ++i) for(int c = 0; c < target.channelCount; ++c){
			if(!visible(c)) continue;
			offer(ImVec2(toX(keys[i].time), toY(keys[i].value[c])), i, c, Drag::Keys);
			if(!(m_chosen[i] & (1 << c))) continue;
			if(hasIn(i)) offer(handleAt(keys[i], c, false), i, c, Drag::InHandle);
			if(hasOut(i)) offer(handleAt(keys[i], c, true), i, c, Drag::OutHandle);
		}
		// 重なった Key では、選んである方を続けてつかむ。
		if(hit == Drag::Keys && !(m_chosen[hitKey] & (1 << hitChannel))) for(int c = 0; c < target.channelCount; ++c)
			if(visible(c) && (m_chosen[hitKey] & (1 << c)) && std::fabs(toY(keys[hitKey].value[c]) - toY(keys[hitKey].value[hitChannel])) < 2.0f) hitChannel = c;
	}

	if(pressed){
		m_pressTime = toTime(mouse.x);
		m_pressValue = toValue(mouse.y);
		m_before = keys;
		if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_drag = Drag::Pan;
		else if(hit == Drag::None && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){
			const int added = static_cast<int>(sequence::InsertKey(keys, (std::max)(std::round(m_pressTime * 100.0f) / 100.0f, 0.0f)));
			unsigned char all = 0;
			for(int c = 0; c < target.channelCount; ++c) if(visible(c)) all |= static_cast<unsigned char>(1 << c);
			m_chosen.assign(keys.size(), 0);
			m_chosen[added] = all;
			selected = added;
			m_drag = Drag::None;
			changed = true;
		} else if(hit == Drag::None){
			m_drag = Drag::Box;
			if(!io.KeyShift && !io.KeyCtrl) m_chosen.assign(keys.size(), 0);
		} else{
			m_drag = hit;
			m_dragKey = hitKey;
			m_dragChannel = hitChannel;
			const unsigned char bit = static_cast<unsigned char>(1 << hitChannel);
			if(hit == Drag::Keys){
				if(io.KeyShift || io.KeyCtrl) m_chosen[hitKey] ^= bit;
				else if(!(m_chosen[hitKey] & bit)){ m_chosen.assign(keys.size(), 0); m_chosen[hitKey] = bit; }
				selected = hitKey;
			} else{
				const sequence::Key& key = keys[hitKey];
				m_joined = !hasIn(hitKey) || !hasOut(hitKey) || std::fabs(key.in[hitChannel] - key.out[hitChannel]) <= 1.0e-3f * (1.0f + std::fabs(key.out[hitChannel]));
			}
		}
	}

	// ---- ドラッグ ----
	if(!active) {
		if(m_drag == Drag::Box){
			const float t0 = (std::min)(m_pressTime, toTime(mouse.x)), t1 = (std::max)(m_pressTime, toTime(mouse.x));
			const float v0 = (std::min)(m_pressValue, toValue(mouse.y)), v1 = (std::max)(m_pressValue, toValue(mouse.y));
			for(size_t i = 0; i < keys.size(); ++i) for(int c = 0; c < target.channelCount; ++c){
				if(!visible(c) || keys[i].time < t0 || keys[i].time > t1 || keys[i].value[c] < v0 || keys[i].value[c] > v1) continue;
				m_chosen[i] |= static_cast<unsigned char>(1 << c);
				selected = static_cast<int>(i);
			}
		}
		m_drag = Drag::None;
	} else if(m_drag == Drag::Pan){
		const float dt = io.MouseDelta.x / size.x * (m_time1 - m_time0), dv = io.MouseDelta.y / height * (m_value1 - m_value0);
		m_time0 -= dt; m_time1 -= dt;
		m_value0 += dv; m_value1 += dv;
	} else if(m_drag == Drag::Keys && m_before.size() == keys.size() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)){
		float dt = toTime(mouse.x) - m_pressTime, dv = toValue(mouse.y) - m_pressValue;
		if(io.KeyShift){
			if(std::fabs(dt) / (m_time1 - m_time0) * size.x > std::fabs(dv) / (m_value1 - m_value0) * height) dv = 0.0f;
			else dt = 0.0f;
		}
		const float start = m_before[m_dragKey].time;
		std::vector<bool> chosen(keys.size());
		for(size_t i = 0; i < keys.size(); ++i) chosen[i] = m_chosen[i] != 0;
		dt = sequence::ClampMove(m_before, chosen, std::round((start + dt) * 100.0f) / 100.0f - start);
		for(size_t i = 0; i < keys.size(); ++i){
			if(!chosen[i]) continue;
			keys[i].time = m_before[i].time + dt;
			for(int c = 0; c < target.channelCount; ++c) if(m_chosen[i] & (1 << c)) keys[i].value[c] = m_before[i].value[c] + dv;
		}
		changed = true;
	} else if((m_drag == Drag::InHandle || m_drag == Drag::OutHandle) && m_dragKey < static_cast<int>(keys.size()) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)){
		sequence::Key& key = keys[m_dragKey];
		const bool out = m_drag == Drag::OutHandle;
		// 取っ手は時刻をさかのぼれない。真上に近い向きまでで止める。
		const float least = 2.0f / size.x * (m_time1 - m_time0), dt = toTime(mouse.x) - key.time;
		const float slope = (toValue(mouse.y) - key.value[m_dragChannel]) / (out ? (std::max)(dt, least) : (std::min)(dt, -least));
		if(out || (m_joined && !io.KeyAlt)) key.out[m_dragChannel] = slope;
		if(!out || (m_joined && !io.KeyAlt)) key.in[m_dragChannel] = slope;
		if(io.KeyAlt) m_joined = false;
		changed = true;
	}

	// ---- 描く ----
	const ImU32 line = ImGui::GetColorU32(ImGuiCol_Border), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled), bright = ImGui::GetColorU32(ImGuiCol_Text);
	draw->AddRectFilled(origin, corner, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);
	draw->PushClipRect(origin, corner, true);
	char label[24];
	const float timeStep = NiceStep(60.0f / size.x * (m_time1 - m_time0)), valueStep = NiceStep(32.0f / height * (m_value1 - m_value0));
	for(float n = std::ceil(m_value0 / valueStep) + 0.0f; n * valueStep <= m_value1; ++n){
		const float y = toY(n * valueStep);
		if(y < top) continue;
		draw->AddLine(ImVec2(origin.x, y), ImVec2(corner.x, y), n == 0.0f ? dim : line);
		std::snprintf(label, sizeof(label), "%g", n * valueStep + 0.0f);
		draw->AddText(ImVec2(origin.x + 4.0f, y - ImGui::GetTextLineHeight()), dim, label);
	}
	for(float n = std::ceil(m_time0 / timeStep) + 0.0f; n * timeStep <= m_time1; ++n){
		const float x = toX(n * timeStep);
		draw->AddLine(ImVec2(x, top), ImVec2(x, corner.y), n == 0.0f ? dim : line);
		std::snprintf(label, sizeof(label), "%g", n * timeStep + 0.0f);
		draw->AddText(ImVec2(x + 3.0f, origin.y + 2.0f), dim, label);
	}
	draw->PushClipRect(ImVec2(origin.x, top), corner, true);
	std::vector<ImVec2> points[4];
	for(float x = origin.x; x <= corner.x + 2.0f; x += 2.0f){
		const sequence::Value value = sequence::Evaluate(keys, toTime(x));
		for(int c = 0; c < target.channelCount; ++c) if(visible(c)) points[c].push_back(ImVec2(x, toY(value[c])));
	}
	for(int c = 0; c < target.channelCount; ++c){
		if(!visible(c)) continue;
		const ImU32 color = kColors[target.channelCount == 1 ? 3 : c];
		draw->AddPolyline(points[c].data(), static_cast<int>(points[c].size()), color, 0, 1.8f);
		for(size_t i = 0; i < keys.size(); ++i){
			const ImVec2 at(toX(keys[i].time), toY(keys[i].value[c]));
			const bool chosen = m_chosen[i] & (1 << c), under = hit == Drag::Keys && hitKey == static_cast<int>(i) && hitChannel == c;
			if(chosen) for(const bool out : { false, true }){
				if(!(out ? hasOut(i) : hasIn(i))) continue;
				const ImVec2 end = handleAt(keys[i], c, out);
				draw->AddLine(at, end, dim, 1.2f);
				draw->AddCircleFilled(end, 4.0f, bright);
			}
			const float r = chosen || under ? 5.5f : 4.0f;
			draw->AddRectFilled(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r), chosen ? bright : color, 1.5f);
			if(chosen) draw->AddRect(ImVec2(at.x - r, at.y - r), ImVec2(at.x + r, at.y + r), color, 1.5f, 0, 2.0f);
		}
	}
	if(m_drag == Drag::Box && active){
		const ImVec2 from(toX(m_pressTime), toY(m_pressValue));
		const ImVec2 low((std::min)(from.x, mouse.x), (std::min)(from.y, mouse.y)), high((std::max)(from.x, mouse.x), (std::max)(from.y, mouse.y));
		draw->AddRectFilled(low, high, ImGui::GetColorU32(ImGuiCol_CheckMark, 0.15f));
		draw->AddRect(low, high, ImGui::GetColorU32(ImGuiCol_CheckMark));
	}
	draw->PopClipRect();
	draw->AddLine(ImVec2(toX(time), origin.y), ImVec2(toX(time), corner.y), IM_COL32(235, 90, 80, 255), 1.5f);
	draw->PopClipRect();
	if(hit == Drag::Keys && m_drag != Drag::Box) ImGui::SetTooltip("%s  %.2f s  %.3f", target.channels[hitChannel], keys[hitKey].time, keys[hitKey].value[hitChannel]);
	return changed;
}

bool SequenceCurveEditor::Draw(const Target& target, int& selected, float& time, bool& scrubbed){
	scrubbed = false;
	if(!open || !target.keys) return false;
	bool changed = false;
	ImGui::SetNextWindowSize(ImVec2(760.0f, 380.0f), ImGuiCond_FirstUseEver);
	if(ImGui::Begin("Curves", &open, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar)){
		// Inspector で足したり消したりした分に合わせる。
		if(m_chosen.size() != target.keys->size()){
			m_chosen.assign(target.keys->size(), 0);
			m_drag = Drag::None;
		}
		if(m_fit) Fit(target);
		ImGui::TextUnformatted(target.title);
		changed |= Toolbar(target, selected);
		changed |= Canvas(target, selected, time, scrubbed);
	}
	ImGui::End();
	return changed;
}
