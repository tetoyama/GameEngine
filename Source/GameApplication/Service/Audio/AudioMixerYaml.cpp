// =======================================================================
//
// AudioMixerYaml.cpp
//
// =======================================================================
#include "Audio/AudioMixerYaml.h"

#include <exception>

#include <yaml-cpp/yaml.h>

namespace audio {
namespace {

template<typename T>
void Read(const YAML::Node& node, const char* key, T& value){
	const YAML::Node child = node[key];
	if(!child || !child.IsScalar()) return;
	try { value = child.as<T>(); } catch(...) {}
}

} // namespace

std::optional<MixerDesc> ParseMixerYaml(std::string_view text, std::string* error){
	YAML::Node root;
	try { root = YAML::Load(std::string(text)); }
	catch(const std::exception& exception){
		if(error) *error = exception.what();
		return std::nullopt;
	}
	const YAML::Node mixer = root["AudioMixer"] ? root["AudioMixer"] : root;
	const YAML::Node groups = mixer["Groups"];
	if(!groups || !groups.IsSequence()){
		if(error) *error = "AudioMixer.Groups is missing";
		return std::nullopt;
	}
	MixerDesc desc;
	for(const YAML::Node& node : groups){
		if(!node.IsMap()) continue;
		MixerGroupDesc group;
		Read(node, "Name", group.name);
		Read(node, "Parent", group.parent);
		Read(node, "Volume", group.volume);
		Read(node, "Mute", group.mute);
		Read(node, "Solo", group.solo);
		desc.groups.push_back(group);
	}
	const YAML::Node ducking = mixer["Ducking"];
	if(ducking && ducking.IsSequence()){
		for(const YAML::Node& node : ducking){
			if(!node.IsMap()) continue;
			DuckRule rule;
			Read(node, "Target", rule.target);
			Read(node, "Trigger", rule.trigger);
			Read(node, "DuckVolume", rule.duckVolume);
			Read(node, "Attack", rule.attack);
			Read(node, "Release", rule.release);
			desc.ducking.push_back(rule);
		}
	}
	return desc;
}

std::string EmitMixerYaml(const MixerDesc& desc){
	YAML::Emitter out;
	out << YAML::BeginMap << YAML::Key << "AudioMixer" << YAML::Value << YAML::BeginMap;
	out << YAML::Key << "Groups" << YAML::Value << YAML::BeginSeq;
	for(const MixerGroupDesc& group : desc.groups){
		out << YAML::Flow << YAML::BeginMap;
		out << YAML::Key << "Name" << YAML::Value << group.name;
		if(!group.parent.empty()) out << YAML::Key << "Parent" << YAML::Value << group.parent;
		out << YAML::Key << "Volume" << YAML::Value << group.volume;
		out << YAML::Key << "Mute" << YAML::Value << group.mute;
		out << YAML::Key << "Solo" << YAML::Value << group.solo;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::Key << "Ducking" << YAML::Value << YAML::BeginSeq;
	for(const DuckRule& rule : desc.ducking){
		out << YAML::Flow << YAML::BeginMap;
		out << YAML::Key << "Target" << YAML::Value << rule.target;
		out << YAML::Key << "Trigger" << YAML::Value << rule.trigger;
		out << YAML::Key << "DuckVolume" << YAML::Value << rule.duckVolume;
		out << YAML::Key << "Attack" << YAML::Value << rule.attack;
		out << YAML::Key << "Release" << YAML::Value << rule.release;
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
	out << YAML::EndMap << YAML::EndMap;
	return std::string(out.c_str()) + "\n";
}

} // namespace audio
