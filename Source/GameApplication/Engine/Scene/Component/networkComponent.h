// =======================================================================
//
// networkComponent.h
//
// マルチプレイで、みんなの画面に同じ姿を見せる物に付ける。
//
//   NetworkComponent      この Entity の位置・向きと Animator の値を、動かしている人から全員へ送る。
//   NetworkRoomComponent  Scene に 1 つ。入って来た人ごとに Player の Prefab を出す場所を決める。
//
// 動かす人 (owner) は 1 つにつき 1 人。それ以外の人の所では、届いた姿をなぞるだけになる
// (動的な Collider は Kinematic に変わる)。Script は NetAPI::IsMine() の時だけ動かす。
// 部屋に入っていない時は、どれも自分の物として動く。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "Interface/IComponent.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "scene.h"
#include "Net/NetPose.h"

struct NetworkComponent {
	float rate = 20.0f;                   // 動いている間、1 秒に送る回数
	bool syncTransform = true;
	bool syncAnimator = true;
	float snapDistance = 4.0f;            // 1 回でこれより離れたら、瞬間移動として扱う (m)

	// ---- 実行時 (保存しない) ----
	uint32_t id = 0;                      // 部屋の中での番号。0 = まだ無い
	uint32_t owner = 0;                   // 動かす人。0 = Host
	bool remote = false;                  // 他の人が動かしている
	net::PoseBuffer poses;
	net::Pose sent;                       // 最後に送った姿
	std::vector<float> sentAnimator;
	double lastSend = -1.0e9;
	bool resting = false;
	// 届いた Animator の値と Trigger。位置と同じ時刻に見せる。
	struct Cue { double time; std::vector<float> values; std::string trigger; };
	std::deque<Cue> cues;
	bool madeKinematic = false;           // 自分で動かない物に変えた。戻す時に使う

	YAML::Node encode(){
		YAML::Node node;
		node["Rate"] = rate;
		node["SyncTransform"] = syncTransform;
		node["SyncAnimator"] = syncAnimator;
		node["SnapDistance"] = snapDistance;
		return node;
	}
	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["Rate"]) rate = node["Rate"].as<float>();
		if(node["SyncTransform"]) syncTransform = node["SyncTransform"].as<bool>();
		if(node["SyncAnimator"]) syncAnimator = node["SyncAnimator"].as<bool>();
		if(node["SnapDistance"]) snapDistance = node["SnapDistance"].as<float>();
		return true;
	}
	void inspector(SceneContext*){
		ImGui::UndoCheckbox("Sync Transform", &syncTransform);
		ImGui::UndoCheckbox("Sync Animator", &syncAnimator);
		ImGui::UndoSliderFloat("Rate (per second)", &rate, 1.0f, 60.0f, "%.0f");
		ImGui::UndoSliderFloat("Snap Distance (m)", &snapDistance, 0.5f, 50.0f);
		if(id) ImGui::Text("Number %u, moved by %s%u", id, owner ? "player " : "the host ", owner ? owner : 1u);
		else ImGui::TextDisabled("Gets a number in Play mode");
	}
};

struct NetworkRoomComponent {
	std::string playerPrefab;             // 入って来た人ごとに出す Prefab。空なら出さない
	std::string spawnPoint = "Spawn";     // 名前がこれで始まる Entity を、順に出す場所に使う
	int maxPlayers = 8;
	int port = 27960;
	bool playAlone = true;                // 部屋に入っていない時も、自分の Player を出す

	YAML::Node encode(){
		YAML::Node node;
		node["PlayerPrefab"] = playerPrefab;
		node["SpawnPoint"] = spawnPoint;
		node["MaxPlayers"] = maxPlayers;
		node["Port"] = port;
		node["PlayAlone"] = playAlone;
		return node;
	}
	bool decode(SceneContext*, const YAML::Node& node){
		if(!node.IsMap()) return false;
		if(node["PlayerPrefab"]) playerPrefab = node["PlayerPrefab"].as<std::string>();
		if(node["SpawnPoint"]) spawnPoint = node["SpawnPoint"].as<std::string>();
		if(node["MaxPlayers"]) maxPlayers = node["MaxPlayers"].as<int>();
		if(node["Port"]) port = node["Port"].as<int>();
		if(node["PlayAlone"]) playAlone = node["PlayAlone"].as<bool>();
		return true;
	}
	void inspector(SceneContext*){
		ImGui::UndoInputText("Player Prefab", &playerPrefab);
		ImGui::UndoInputText("Spawn Point Name", &spawnPoint);
		ImGui::TextDisabled("Entities whose names start with this are used in turn.");
		ImGui::UndoDragInt("Max Players", &maxPlayers, 0.1f, 2, 64);
		ImGui::UndoDragInt("Port", &port, 1.0f, 1024, 65535);
		ImGui::UndoCheckbox("Play Alone", &playAlone);
	}
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<NetworkComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Network";
	desc.description = "Shows the entity at the same place for every player of a multiplayer room: its owner (the host, or one player) moves it and "
		"everyone else follows. Scripts should act on it only while NetAPI::IsMine is true. Without a room everything is yours.";
	desc.Add({
		sc::Float("Rate", "Updates per second while it moves. Nothing is sent at rest.").Range(1, 60),
		sc::Bool("SyncTransform", "Send position and rotation (not scale)."),
		sc::Bool("SyncAnimator", "Send the parameters and triggers of the AnimatorComponent on the same entity."),
		sc::Float("SnapDistance", "A longer move between two updates is shown as a jump instead of a slide.").Min(0).Units("m"),
	});
}
inline void DescribeComponentSchema(schema::Tag<NetworkRoomComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Network";
	desc.description = "Multiplayer settings of the scene (one per scene): the prefab given to each player who joins and where it appears.";
	desc.Add({
		sc::String("PlayerPrefab", "Prefab spawned for each player, with a NetworkComponent on its root. Empty = none."),
		sc::String("SpawnPoint", "Entities whose names start with this are used in turn as places to appear."),
		sc::Int("MaxPlayers", "Including the host.").Range(2, 64),
		sc::Int("Port", "UDP port the host listens on.").Range(1024, 65535),
		sc::Bool("PlayAlone", "Also spawn your own player while not in a room."),
	});
}
