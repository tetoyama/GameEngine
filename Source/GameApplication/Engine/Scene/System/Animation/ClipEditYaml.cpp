// =======================================================================
//
// ClipEditYaml.cpp
//
// =======================================================================
#include "ClipEditYaml.h"

#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>

#include <yaml-cpp/yaml.h>

namespace clipedit {
namespace {

constexpr int kFormatVersion = 1;

void WriteValue(YAML::Emitter& out, const sequence::Value& value){
	out << YAML::Flow << YAML::BeginSeq << value[0] << value[1] << value[2] << YAML::EndSeq;
}

void WriteKeys(YAML::Emitter& out, const char* name, const std::vector<sequence::Key>& keys){
	if(keys.empty()) return;
	out << YAML::Key << name << YAML::Value << YAML::BeginSeq;
	for(size_t i = 0; i < keys.size(); ++i){
		const sequence::Key& key = keys[i];
		out << YAML::Flow << YAML::BeginMap << YAML::Key << "Time" << YAML::Value << key.time << YAML::Key << "Value" << YAML::Value;
		WriteValue(out, key.value);
		out << YAML::Key << "Ease" << YAML::Value << sequence::kEaseNames[static_cast<int>(key.ease)];
		if(i > 0 && keys[i - 1].ease == sequence::Ease::Curve){ out << YAML::Key << "In" << YAML::Value; WriteValue(out, key.in); }
		if(key.ease == sequence::Ease::Curve){ out << YAML::Key << "Out" << YAML::Value; WriteValue(out, key.out); }
		out << YAML::EndMap;
	}
	out << YAML::EndSeq;
}

sequence::Value ReadValue(const YAML::Node& node){
	sequence::Value value{};
	if(node && node.IsSequence()) for(size_t i = 0; i < 3 && i < node.size(); ++i) value[i] = node[i].as<float>(0.0f);
	for(float& v : value) if(!std::isfinite(v)) v = 0.0f;
	return value;
}

std::vector<sequence::Key> ReadKeys(const YAML::Node& list){
	std::vector<sequence::Key> keys;
	if(!list || !list.IsSequence()) return keys;
	for(const YAML::Node& item : list){
		if(!item.IsMap()) continue;
		sequence::Key key;
		key.time = item["Time"].as<float>(0.0f);
		if(!std::isfinite(key.time) || key.time < 0.0f) key.time = 0.0f;
		key.value = ReadValue(item["Value"]);
		key.in = ReadValue(item["In"]);
		key.out = ReadValue(item["Out"]);
		const std::string ease = item["Ease"].as<std::string>("");
		for(size_t i = 0; i < std::size(sequence::kEaseNames); ++i) if(ease == sequence::kEaseNames[i]) key.ease = static_cast<sequence::Ease>(i);
		keys.push_back(key);
	}
	std::stable_sort(keys.begin(), keys.end(), [](const sequence::Key& a, const sequence::Key& b){ return a.time < b.time; });
	return keys;
}

} // namespace

bool IsClipFile(const std::filesystem::path& path){
	std::string extension = path.extension().string();
	for(char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return extension == kExtension;
}

std::string ToYaml(const ClipEdit& edit){
	YAML::Emitter out;
	out.SetFloatPrecision(6);
	out << YAML::BeginMap << YAML::Key << "FormatVersion" << YAML::Value << kFormatVersion;
	if(!edit.source.empty()) out << YAML::Key << "Source" << YAML::Value << edit.source;
	if(!edit.sourceClip.empty()) out << YAML::Key << "SourceClip" << YAML::Value << edit.sourceClip;
	out << YAML::Key << "Start" << YAML::Value << edit.start << YAML::Key << "End" << YAML::Value << edit.end;
	out << YAML::Key << "Speed" << YAML::Value << edit.speed;
	if(edit.source.empty()) out << YAML::Key << "Length" << YAML::Value << edit.length;
	out << YAML::Key << "LoopBlend" << YAML::Value << edit.loopBlend;
	out << YAML::Key << "Bones" << YAML::Value << YAML::BeginSeq;
	for(const BoneTrack& track : edit.bones){
		if(track.rotation.empty() && track.position.empty()) continue;
		out << YAML::BeginMap << YAML::Key << "Bone" << YAML::Value << track.bone;
		WriteKeys(out, "Rotation", track.rotation);
		WriteKeys(out, "Position", track.position);
		out << YAML::EndMap;
	}
	out << YAML::EndSeq << YAML::EndMap;
	return std::string(out.c_str()) + "\n";
}

bool FromYaml(const std::string& text, ClipEdit& out, std::string* error){
	const auto fail = [&](const std::string& message){ if(error) *error = message; return false; };
	try{
		const YAML::Node root = YAML::Load(text);
		if(!root.IsMap()) return fail("not a clip file");
		if(root["FormatVersion"].as<int>(1) > kFormatVersion) return fail("made by a newer version of the engine");
		ClipEdit edit;
		const auto number = [&](const char* name, float& value, float low){
			const float read = root[name].as<float>(value);
			if(std::isfinite(read)) value = (std::max)(read, low);
		};
		edit.source = root["Source"].as<std::string>("");
		edit.sourceClip = root["SourceClip"].as<std::string>("");
		number("Start", edit.start, 0.0f);
		number("End", edit.end, 0.0f);
		number("Speed", edit.speed, 0.05f);
		number("Length", edit.length, 1.0f / kRate);
		number("LoopBlend", edit.loopBlend, 0.0f);
		if(const YAML::Node bones = root["Bones"]; bones && bones.IsSequence()){
			for(const YAML::Node& item : bones){
				if(!item.IsMap()) continue;
				const std::string bone = item["Bone"].as<std::string>("");
				if(bone.empty() || edit.Find(bone)) continue;
				edit.bones.push_back({ bone, ReadKeys(item["Rotation"]), ReadKeys(item["Position"]) });
			}
		}
		out = std::move(edit);
		return true;
	} catch(const YAML::Exception& exception){
		return fail(exception.what());
	}
}

bool Load(const std::filesystem::path& path, ClipEdit& out, std::string* error){
	std::ifstream file(path, std::ios::binary);
	if(!file){
		if(error) *error = "file not found";
		return false;
	}
	std::ostringstream text;
	text << file.rdbuf();
	return FromYaml(text.str(), out, error);
}

bool Save(const std::filesystem::path& path, const ClipEdit& edit, std::string* error){
	std::error_code code;
	if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), code);
	// 途中で止まっても前の内容が残るように、別の名前へ書いてから入れ替える。
	std::filesystem::path temporary = path;
	temporary += ".tmp";
	{
		std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
		file << ToYaml(edit);
		if(!file.flush()){
			if(error) *error = "could not write the file";
			return false;
		}
	}
	std::filesystem::rename(temporary, path, code);
	if(!code) return true;
	if(error) *error = code.message();
	std::filesystem::remove(temporary, code);
	return false;
}

} // namespace clipedit
