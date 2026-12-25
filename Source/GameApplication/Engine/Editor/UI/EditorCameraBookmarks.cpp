// =======================================================================
//
// EditorCameraBookmarks.cpp
//
// =======================================================================
#include "EditorCameraBookmarks.h"

#include <filesystem>
#include <fstream>

#include "Backends/yaml-cpp/yaml.h"
#include "Assets/AssetDatabase.h"
#include "Project/ProjectPaths.h"
#include "Scene/SceneDocument.h"
#include "Scene/scene.h"

namespace {

std::filesystem::path FilePath(){
	const std::filesystem::path& project = project::ProjectRoot();
	std::error_code error;
	return (project.empty() ? std::filesystem::current_path(error) : project) / "Library" / "EditorCameras.yaml";
}

YAML::Node Write(const EditorCameraBookmarks::Pose& pose){
	YAML::Node node(YAML::NodeType::Sequence);
	for(const float value : { pose.position.x, pose.position.y, pose.position.z, pose.rotation.x, pose.rotation.y, pose.rotation.z }) node.push_back(value);
	node.SetStyle(YAML::EmitterStyle::Flow);
	return node;
}

std::optional<EditorCameraBookmarks::Pose> Read(const YAML::Node& node){
	if(!node || !node.IsSequence() || node.size() != 6) return std::nullopt;
	float value[6];
	for(int i = 0; i < 6; ++i){
		value[i] = node[i].as<float>();
		if(!std::isfinite(value[i])) return std::nullopt;
	}
	return EditorCameraBookmarks::Pose{ Vector3(value[0], value[1], value[2]), Vector3(value[3], value[4], value[5]) };
}

bool Same(const Vector3& a, const Vector3& b){ return a.x == b.x && a.y == b.y && a.z == b.z; }

} // namespace

bool EditorCameraBookmarks::Update(const std::string& scenePath, Pose* pose){
	const auto now = std::chrono::steady_clock::now();
	std::string scene = scenePath;
	if(!scene.empty()){
		if(const assets::AssetDatabase* database = assets::ActiveAssetDatabase()) scene = database->ToLogicalPath(scenePath).value_or(scenePath);
	}
	if(scene != m_scene){
		m_scene = scene;
		m_dirty = false;
		m_seen = *pose;
		if(scene.empty()) return false;
		if(!m_loaded) Load();
		const auto known = m_scenes.find(scene);
		if(!project::IsInteractiveLaunch() || known == m_scenes.end() || !known->second.last) return false;
		*pose = m_seen = *known->second.last;
		return true;
	}
	if(m_scene.empty() || !project::IsInteractiveLaunch()) return false;

	// 動かしている間は書かず、止まってから 1 度だけ残す。
	if(!Same(pose->position, m_seen.position) || !Same(pose->rotation, m_seen.rotation)){
		m_seen = *pose;
		m_moved = now;
		m_dirty = true;
	} else if(m_dirty && now - m_moved > std::chrono::seconds(1)){
		m_dirty = false;
		m_scenes[m_scene].last = *pose;
		Save();
	}
	return false;
}

void EditorCameraBookmarks::Store(int slot, const Pose& pose){
	if(slot < 1 || slot > kSlots) return;
	m_scenes[m_scene].slots[slot] = pose;
	if(!m_scene.empty()) Save();   // まだ保存していない Scene の分は、開いている間だけ覚える
}

const EditorCameraBookmarks::Pose* EditorCameraBookmarks::Find(int slot) const {
	const auto scene = m_scenes.find(m_scene);
	if(slot < 1 || slot > kSlots || scene == m_scenes.end() || !scene->second.slots[slot]) return nullptr;
	return &*scene->second.slots[slot];
}

void EditorCameraBookmarks::Load(){
	m_loaded = true;
	std::ifstream stream(FilePath());
	if(!stream) return;
	try {
		for(const auto& entry : YAML::Load(stream)){
			SceneCameras& cameras = m_scenes[entry.first.as<std::string>()];
			cameras.last = Read(entry.second["Last"]);
			for(int slot = 1; slot <= kSlots; ++slot) cameras.slots[slot] = Read(entry.second[std::to_string(slot)]);
		}
	}
	catch(const std::exception&){} // 読めない記憶は、無い物として扱う
}

void EditorCameraBookmarks::Save() const {
	YAML::Node root(YAML::NodeType::Map);
	for(const auto& [scene, cameras] : m_scenes){
		if(scene.empty()) continue;
		YAML::Node node(YAML::NodeType::Map);
		if(cameras.last) node["Last"] = Write(*cameras.last);
		for(int slot = 1; slot <= kSlots; ++slot) if(cameras.slots[slot]) node[std::to_string(slot)] = Write(*cameras.slots[slot]);
		root[scene] = node;
	}
	std::error_code error;
	std::filesystem::create_directories(FilePath().parent_path(), error);
	Scene::WriteFileSafely(FilePath(), root);
}
