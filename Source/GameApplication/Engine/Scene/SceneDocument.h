// =======================================================================
//
// SceneDocument.h
//
// Scene ファイルを読み、Entity を作れる状態 (GUID を解決し、Prefab を展開した YAML) にする。
// ECS にも画面にも触らないので、どの Thread からでも呼べる。
// Entity を作るのは Scene::LoadSceneFromYAML (Main Thread)。
//
// =======================================================================
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "Backends/yaml-cpp/yaml.h"
#include "Scene/Prefab/PrefabDocument.h"

struct SceneDocument {
	enum class Level { Info, Warning, Error };
	struct Message {
		Level level;
		std::string text;
	};
	// 同じ引数で ResourceService::Load を呼べば、読み込み済みの物が返る。
	struct Asset {
		enum class Type { Texture, Model, Audio };
		Type type;
		std::string path;
		bool isBlender = false;   // Model だけ
	};

	std::string path;                                // UTF-8
	YAML::Node root;
	bool valid = false;                              // false なら root を使わない。理由は messages
	std::vector<Message> messages;                   // Main Thread で Log へ出す
	std::vector<std::shared_ptr<void>> resources;    // 先に読んだ資産。Scene が閉じるまで持ち続ける

	static std::shared_ptr<SceneDocument> Read(const std::string& path, const prefab::DocumentLoader& prefabs);

	// Scene が Entity を作る時に読む資産 (重複なし)。
	std::vector<Asset> CollectAssets() const;
};
