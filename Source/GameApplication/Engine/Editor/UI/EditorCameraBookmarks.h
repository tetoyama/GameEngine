// =======================================================================
//
// EditorCameraBookmarks.h
//
// Editor View のカメラの記憶。Scene ごとに、1〜9 の場所と、最後に見ていた場所を
// <Project>/Library/EditorCameras.yaml へ残す (Library は生成物で、共有しない)。
// 最後の場所へ戻すのは人が開いた時だけ。検証や自動操作は、いつも同じ場所から始まる。
//
// =======================================================================
#pragma once

#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <string>

#include <Backends/myVector3.h>

class EditorCameraBookmarks {
public:
	static constexpr int kSlots = 9;

	struct Pose {
		Vector3 position;
		Vector3 rotation;   // ラジアン
	};

	// 開いている Scene と今のカメラを渡す。Scene が変わって、覚えた場所があれば pose を書き換えて true。
	bool Update(const std::string& scenePath, Pose* pose);

	void Store(int slot, const Pose& pose);
	const Pose* Find(int slot) const;

private:
	struct SceneCameras {
		std::optional<Pose> last;
		std::array<std::optional<Pose>, kSlots + 1> slots;   // 0 は使わない
	};

	void Load();
	void Save() const;

	bool m_loaded = false;
	std::string m_scene;
	std::map<std::string, SceneCameras> m_scenes;
	Pose m_seen{};
	bool m_dirty = false;
	std::chrono::steady_clock::time_point m_moved{};
};
