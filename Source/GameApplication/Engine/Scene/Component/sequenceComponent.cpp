#include "sequenceComponent.h"

#include <cstring>

namespace {

template<typename Enum, size_t N>
void ReadName(const YAML::Node& node, const char* const (&names)[N], Enum& value){
	if(!node) return;
	const std::string text = node.as<std::string>("");
	for(size_t i = 0; i < N; ++i) if(text == names[i]) value = static_cast<Enum>(i);
}

YAML::Node EncodeValue(const sequence::Value& value, int count){
	YAML::Node node(YAML::NodeType::Sequence);
	node.SetStyle(YAML::EmitterStyle::Flow);
	for(int i = 0; i < count; ++i) node.push_back(value[i]);
	return node;
}

void DecodeValue(const YAML::Node& node, sequence::Value& value){
	if(!node) return;
	if(node.IsSequence()) for(size_t i = 0; i < node.size() && i < value.size(); ++i) value[i] = node[i].as<float>();
	else if(node.IsScalar()) value[0] = node.as<float>();
}

} // namespace

YAML::Node SequenceComponent::encode(){
	YAML::Node node;
	node["PlayOnStart"] = playOnStart;
	node["Wrap"] = std::string(sequence::kWrapNames[static_cast<int>(wrap)]);
	node["Speed"] = speed;
	node["Duration"] = duration;
	node["NearEntity"] = nearEntity;
	node["NearDistance"] = nearDistance;
	node["ReverseWhenAway"] = reverseWhenAway;
	YAML::Node trackList(YAML::NodeType::Sequence), eventList(YAML::NodeType::Sequence);
	for(const SequenceTrack& track : tracks){
		YAML::Node item, keyList(YAML::NodeType::Sequence);
		item["Target"] = track.target;
		item["Property"] = std::string(sequence::kPropertyNames[static_cast<int>(track.property)]);
		item["Relative"] = track.relative;
		const int count = sequence::Components(track.property);
		for(size_t k = 0; k < track.keys.size(); ++k){
			const sequence::Key& key = track.keys[k];
			YAML::Node keyNode;
			keyNode["Time"] = key.time;
			keyNode["Value"] = EncodeValue(key.value, count);
			keyNode["Ease"] = std::string(sequence::kEaseNames[static_cast<int>(key.ease)]);
			if(k > 0 && track.keys[k - 1].ease == sequence::Ease::Curve) keyNode["In"] = EncodeValue(key.in, count);
			if(key.ease == sequence::Ease::Curve) keyNode["Out"] = EncodeValue(key.out, count);
			keyList.push_back(keyNode);
		}
		item["Keys"] = keyList;
		trackList.push_back(item);
	}
	for(const SequenceEvent& event : events){
		YAML::Node item;
		item["Time"] = event.time;
		item["Action"] = std::string(sequence::kActionNames[static_cast<int>(event.action)]);
		item["Name"] = event.name;
		eventList.push_back(item);
	}
	node["Tracks"] = trackList;
	node["Events"] = eventList;
	return node;
}

bool SequenceComponent::decode(SceneContext*, const YAML::Node& node){
	if(!node.IsMap()) return false;
	if(node["PlayOnStart"]) playOnStart = node["PlayOnStart"].as<bool>();
	ReadName(node["Wrap"], sequence::kWrapNames, wrap);
	if(node["Speed"]) speed = (std::max)(node["Speed"].as<float>(), 0.0f);
	if(node["Duration"]) duration = (std::max)(node["Duration"].as<float>(), 0.0f);
	if(node["NearEntity"]) nearEntity = node["NearEntity"].as<std::string>("");
	if(node["NearDistance"]) nearDistance = node["NearDistance"].as<float>();
	if(node["ReverseWhenAway"]) reverseWhenAway = node["ReverseWhenAway"].as<bool>();
	if(const YAML::Node list = node["Tracks"]; list && (list.IsSequence() || list.IsNull())){
		tracks.clear();
		for(const YAML::Node& item : list){
			SequenceTrack track;
			track.target = item["Target"] ? item["Target"].as<std::string>("") : "";
			ReadName(item["Property"], sequence::kPropertyNames, track.property);
			if(item["Relative"]) track.relative = item["Relative"].as<bool>();
			for(const YAML::Node& keyNode : item["Keys"]){
				sequence::Key key;
				key.time = keyNode["Time"] ? (std::max)(keyNode["Time"].as<float>(), 0.0f) : 0.0f;
				DecodeValue(keyNode["Value"], key.value);
				ReadName(keyNode["Ease"], sequence::kEaseNames, key.ease);
				DecodeValue(keyNode["In"], key.in);
				DecodeValue(keyNode["Out"], key.out);
				track.keys.push_back(key);
			}
			std::stable_sort(track.keys.begin(), track.keys.end(), [](const sequence::Key& a, const sequence::Key& b){ return a.time < b.time; });
			tracks.push_back(std::move(track));
		}
	}
	if(const YAML::Node list = node["Events"]; list && (list.IsSequence() || list.IsNull())){
		events.clear();
		for(const YAML::Node& item : list){
			SequenceEvent event;
			if(item["Time"]) event.time = (std::max)(item["Time"].as<float>(), 0.0f);
			ReadName(item["Action"], sequence::kActionNames, event.action);
			event.name = item["Name"] ? item["Name"].as<std::string>("") : "";
			events.push_back(std::move(event));
		}
	}
	clock = {};
	started = applyOnce = false;
	edited = true;
	signals.clear();
	return true;
}
