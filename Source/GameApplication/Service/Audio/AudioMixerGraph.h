// =======================================================================
//
// AudioMixerGraph.h
//
// Mixer Group の木と音量チェーン (ISSUE-061)。デバイス非依存。
//
//   - Group 0 は常に "Master" (木の根)。親の無い / 不明な親の Group は Master の子になる。
//   - 各 Group は volume / mute / solo を持つ。Group の LocalGain = volume * duck
//     (mute か solo で外れたら 0)。実効音量は根までの LocalGain の積。
//   - Solo: どれかが solo なら、solo の Group とその祖先・子孫だけが鳴る。
//   - Ducking: trigger Group (子孫含む) に鳴っている Voice がある間、target Group を
//     duckVolume まで attack 秒で下げ、止んだら release 秒で戻す。
//
// Backend (IMixerBackend) は Group ごとの Bus を持つ。XAudio2 は Submix Voice
// (AudioContext)、Null Backend はデバイス無しの検証・--disable-module 時に使う。
// Bus の音量には LocalGain を入れる (チェーンは Bus の接続で掛かる)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace audio {

inline constexpr const char* kMasterGroup = "Master";
inline constexpr float kMaxGroupVolume = 2.0f;

struct MixerGroupDesc {
	std::string name;
	std::string parent;        // 空 = Master
	float volume = 1.0f;
	bool mute = false;
	bool solo = false;
};

struct DuckRule {
	std::string target;        // 下げる Group (例: BGM)
	std::string trigger;       // 鳴っている間 target を下げる Group (例: Voice)
	float duckVolume = 0.3f;   // 下げきった時の倍率
	float attack = 0.08f;      // 1 → duckVolume にかける秒数
	float release = 0.6f;      // duckVolume → 1 にかける秒数
};

struct MixerDesc {
	std::vector<MixerGroupDesc> groups;
	std::vector<DuckRule> ducking;
};

// 既定: Master / BGM / SE。
inline MixerDesc DefaultMixerDesc(){
	MixerDesc desc;
	desc.groups.push_back({ kMasterGroup, "", 1.0f, false, false });
	desc.groups.push_back({ "BGM", kMasterGroup, 1.0f, false, false });
	desc.groups.push_back({ "SE", kMasterGroup, 1.0f, false, false });
	return desc;
}

class MixerGraph {
public:
	struct Group {
		std::string name;
		int parent = -1;
		float volume = 1.0f;
		bool mute = false;
		bool solo = false;
		uint32_t activeVoices = 0;   // この Frame に報告された、この Group へ直接出ている Voice 数
		float duck = 1.0f;           // Ducking の倍率
	};
	struct Duck {
		int target = -1;
		int trigger = -1;
		float duckVolume = 0.3f;
		float attack = 0.08f;
		float release = 0.6f;
		float envelope = 1.0f;
	};

	MixerGraph(){ Build(DefaultMixerDesc()); }

	// warnings には読み替えた箇所を ';' 区切りで返す (失敗はしない)。
	void Build(const MixerDesc& desc, std::string* warnings = nullptr){
		std::string notes;
		auto note = [&](const std::string& text){ if(!notes.empty()) notes += "; "; notes += text; };
		m_groups.clear();
		m_ducks.clear();

		Group master;
		master.name = kMasterGroup;
		m_groups.push_back(master);
		std::vector<std::string> parents{ std::string{} };
		for(const MixerGroupDesc& group : desc.groups){
			if(group.name.empty()){ note("group without a name skipped"); continue; }
			if(group.name == kMasterGroup){
				m_groups[0].volume = ClampVolume(group.volume);
				m_groups[0].mute = group.mute;
				m_groups[0].solo = group.solo;
				continue;
			}
			if(Find(group.name) >= 0){ note("duplicate group '" + group.name + "' skipped"); continue; }
			Group entry;
			entry.name = group.name;
			entry.volume = ClampVolume(group.volume);
			entry.mute = group.mute;
			entry.solo = group.solo;
			m_groups.push_back(entry);
			parents.push_back(group.parent);
		}
		for(size_t i = 1; i < m_groups.size(); ++i){
			int parent = parents[i].empty() ? 0 : Find(parents[i]);
			if(parent < 0){ note("group '" + m_groups[i].name + "': unknown parent '" + parents[i] + "', using Master"); parent = 0; }
			if(parent == static_cast<int>(i)){ note("group '" + m_groups[i].name + "' is its own parent, using Master"); parent = 0; }
			m_groups[i].parent = parent;
		}
		// 循環を断つ (根に届かない Group は Master へ付け替える)。
		for(size_t i = 1; i < m_groups.size(); ++i){
			int cursor = static_cast<int>(i);
			size_t steps = 0;
			while(cursor > 0 && steps <= m_groups.size()){ cursor = m_groups[cursor].parent; ++steps; }
			if(cursor != 0){ note("group '" + m_groups[i].name + "' is in a parent cycle, using Master"); m_groups[i].parent = 0; }
		}
		SetDuckRules(desc.ducking, &notes);
		if(warnings) *warnings = notes;
	}

	// Ducking だけを差し替える (Group の木と Bus はそのまま。同じ target/trigger の Envelope は引き継ぐ)。
	void SetDuckRules(const std::vector<DuckRule>& rules, std::string* notes = nullptr){
		auto note = [&](const std::string& text){ if(!notes) return; if(!notes->empty()) *notes += "; "; *notes += text; };
		const std::vector<Duck> previous = m_ducks;
		m_ducks.clear();
		for(const DuckRule& rule : rules){
			Duck duck;
			duck.target = Find(rule.target);
			duck.trigger = Find(rule.trigger);
			if(duck.target < 0 || duck.trigger < 0){ note("ducking rule " + rule.target + " <- " + rule.trigger + " skipped (unknown group)"); continue; }
			if(duck.target == duck.trigger){ note("ducking rule on '" + rule.target + "' skipped (target == trigger)"); continue; }
			duck.duckVolume = std::clamp(rule.duckVolume, 0.0f, 1.0f);
			duck.attack = (std::max)(rule.attack, 0.0f);
			duck.release = (std::max)(rule.release, 0.0f);
			for(const Duck& old : previous){
				if(old.target == duck.target && old.trigger == duck.trigger) duck.envelope = (std::max)(old.envelope, duck.duckVolume);
			}
			m_ducks.push_back(duck);
		}
		for(Group& group : m_groups) group.duck = 1.0f;
		for(const Duck& duck : m_ducks) m_groups[duck.target].duck *= duck.envelope;
	}

	MixerDesc ToDesc() const{
		MixerDesc desc;
		for(const Group& group : m_groups){
			desc.groups.push_back({ group.name, group.parent >= 0 ? m_groups[group.parent].name : std::string{},
				group.volume, group.mute, group.solo });
		}
		for(const Duck& duck : m_ducks){
			desc.ducking.push_back({ m_groups[duck.target].name, m_groups[duck.trigger].name, duck.duckVolume, duck.attack, duck.release });
		}
		return desc;
	}

	int Find(std::string_view name) const{
		for(size_t i = 0; i < m_groups.size(); ++i){
			if(m_groups[i].name == name) return static_cast<int>(i);
		}
		return -1;
	}
	// 見つからなければ Master (0)。
	int Resolve(std::string_view name) const{
		const int index = Find(name);
		return index >= 0 ? index : 0;
	}

	size_t Count() const{ return m_groups.size(); }
	const Group& At(size_t index) const{ return m_groups[index]; }
	const std::vector<Group>& Groups() const{ return m_groups; }
	const std::vector<Duck>& Ducks() const{ return m_ducks; }
	bool Valid(int index) const{ return index >= 0 && index < static_cast<int>(m_groups.size()); }

	int Depth(int index) const{
		int depth = 0;
		while(Valid(index) && m_groups[index].parent >= 0){ index = m_groups[index].parent; ++depth; }
		return depth;
	}
	int MaxDepth() const{
		int result = 0;
		for(size_t i = 0; i < m_groups.size(); ++i) result = (std::max)(result, Depth(static_cast<int>(i)));
		return result;
	}
	bool IsAncestor(int ancestor, int index) const{
		if(!Valid(ancestor) || !Valid(index)) return false;
		for(int cursor = m_groups[index].parent; cursor >= 0; cursor = m_groups[cursor].parent){
			if(cursor == ancestor) return true;
		}
		return false;
	}
	// 親が子より前に来る順序 (Bus の生成順)。
	std::vector<int> CreationOrder() const{
		std::vector<int> order(m_groups.size());
		for(size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
		std::stable_sort(order.begin(), order.end(), [this](int a, int b){ return Depth(a) < Depth(b); });
		return order;
	}

	void SetVolume(int index, float volume){ if(Valid(index)) m_groups[index].volume = ClampVolume(volume); }
	void SetMute(int index, bool mute){ if(Valid(index)) m_groups[index].mute = mute; }
	void SetSolo(int index, bool solo){ if(Valid(index)) m_groups[index].solo = solo; }

	// ---- Voice 数の報告と Ducking ----
	void ClearActiveVoices(){ for(Group& group : m_groups) group.activeVoices = 0; }
	void AddActiveVoices(int index, uint32_t count = 1){ if(Valid(index)) m_groups[index].activeVoices += count; }
	uint32_t SubtreeActiveVoices(int index) const{
		if(!Valid(index)) return 0;
		uint32_t total = 0;
		for(size_t i = 0; i < m_groups.size(); ++i){
			if(static_cast<int>(i) == index || IsAncestor(index, static_cast<int>(i))) total += m_groups[i].activeVoices;
		}
		return total;
	}

	// Ducking の Envelope を dt 秒進め、各 Group の duck を更新する。
	void Update(float deltaTime){
		const float dt = (std::max)(deltaTime, 0.0f);
		for(Duck& duck : m_ducks){
			const bool active = SubtreeActiveVoices(duck.trigger) > 0;
			const float goal = active ? duck.duckVolume : 1.0f;
			const float range = (std::max)(1.0f - duck.duckVolume, 1e-4f);
			const float seconds = active ? duck.attack : duck.release;
			if(seconds <= 0.0f){ duck.envelope = goal; continue; }
			const float step = range / seconds * dt;
			if(duck.envelope > goal) duck.envelope = (std::max)(goal, duck.envelope - step);
			else duck.envelope = (std::min)(goal, duck.envelope + step);
		}
		for(Group& group : m_groups) group.duck = 1.0f;
		for(const Duck& duck : m_ducks) m_groups[duck.target].duck *= duck.envelope;
	}

	bool AnySolo() const{
		for(const Group& group : m_groups) if(group.solo) return true;
		return false;
	}
	// Solo によって外れているか (solo の Group、その祖先・子孫は外れない)。
	bool IsSoloSuppressed(int index) const{
		if(!Valid(index) || !AnySolo()) return false;
		for(size_t i = 0; i < m_groups.size(); ++i){
			if(!m_groups[i].solo) continue;
			const int solo = static_cast<int>(i);
			if(solo == index || IsAncestor(solo, index) || IsAncestor(index, solo)) return false;
		}
		return true;
	}

	float LocalGain(int index) const{
		if(!Valid(index)) return 0.0f;
		const Group& group = m_groups[index];
		if(group.mute || IsSoloSuppressed(index)) return 0.0f;
		return group.volume * group.duck;
	}
	// 根までの LocalGain の積。
	float EffectiveVolume(int index) const{
		if(!Valid(index)) return 0.0f;
		float volume = 1.0f;
		for(int cursor = index; cursor >= 0; cursor = m_groups[cursor].parent) volume *= LocalGain(cursor);
		return volume;
	}

private:
	static float ClampVolume(float volume){ return std::clamp(volume, 0.0f, kMaxGroupVolume); }

	std::vector<Group> m_groups;
	std::vector<Duck> m_ducks;
};

// Group ごとの出力 Bus。
class IMixerBackend {
public:
	virtual ~IMixerBackend() = default;
	virtual const char* Name() const = 0;
	// graph の Group ごとに Bus を作り直す (既存の Bus は解放)。
	virtual bool BuildBuses(const MixerGraph& graph) = 0;
	virtual void SetBusVolume(int index, float volume) = 0;
	virtual void ReleaseBuses() = 0;
};

// 各 Bus に LocalGain を入れる (チェーンは Bus の接続で掛かる)。
inline void ApplyMixerVolumes(const MixerGraph& graph, IMixerBackend& backend){
	for(size_t i = 0; i < graph.Count(); ++i) backend.SetBusVolume(static_cast<int>(i), graph.LocalGain(static_cast<int>(i)));
}

// デバイスの無い Backend。Bus の接続と音量だけを覚え、チェーンの積を計算できる。
class NullMixerBackend final : public IMixerBackend {
public:
	const char* Name() const override{ return "null"; }
	bool BuildBuses(const MixerGraph& graph) override{
		m_parents.clear();
		m_volumes.clear();
		m_names.clear();
		for(const MixerGraph::Group& group : graph.Groups()){
			m_parents.push_back(group.parent);
			m_volumes.push_back(1.0f);
			m_names.push_back(group.name);
		}
		++m_builds;
		return true;
	}
	void SetBusVolume(int index, float volume) override{
		if(index >= 0 && index < static_cast<int>(m_volumes.size())) m_volumes[index] = volume;
	}
	void ReleaseBuses() override{ m_parents.clear(); m_volumes.clear(); m_names.clear(); }

	size_t BusCount() const{ return m_volumes.size(); }
	float BusVolume(int index) const{ return index >= 0 && index < static_cast<int>(m_volumes.size()) ? m_volumes[index] : 0.0f; }
	// Bus を出力まで辿った音量の積 (XAudio2 の Submix チェーンと同じ掛かり方)。
	float ChainVolume(int index) const{
		float volume = 1.0f;
		size_t steps = 0;
		for(int cursor = index; cursor >= 0 && cursor < static_cast<int>(m_volumes.size()) && steps <= m_volumes.size(); cursor = m_parents[cursor], ++steps){
			volume *= m_volumes[cursor];
		}
		return volume;
	}
	int Builds() const{ return m_builds; }

private:
	std::vector<int> m_parents;
	std::vector<float> m_volumes;
	std::vector<std::string> m_names;
	int m_builds = 0;
};

} // namespace audio
