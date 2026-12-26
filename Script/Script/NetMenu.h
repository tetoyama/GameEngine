#pragma once

// マルチプレイの入口の画面。部屋を開く、同じ LAN の部屋を選ぶ、住所を打って入る。ほかは GameMenu と同じ。
// 雛形「Multiplayer」の Title UI で使う名前:
//   Net Host / Net Join / Net Name / Net Address (Button)、Net Room 1 〜 4 (Button)、Net Message (Text)
//   Pause Address (Text): 開いた人に、友達へ伝える住所を見せる
// 文字は Player.inputactions の Map "Type" で読む。

#include "GameMenu.h"
#include "Net/NetScriptAPI.h"
#include "ScriptRegistry.h"

class NetMenu : public GameMenu {

	const char* GetScriptName() const override { return "NetMenu"; }

	BEGIN_SCRIPT_REFLECT(NetMenu)
		SCRIPT_REFLECT_FIELD(int, roomRows, 4, ScriptTooltip("Number of Net Room buttons in the scene"))

public:
	NetMenu(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnGameStart() override {}
	void OnGameUpdate(float dt) override;
	void OnMenuUpdate(float dt) override;
	bool LocksCursor() const override { return true; }
	const char* LogName() const override { return "net-menu"; }

private:
	enum class Field { Name, Address };
	NetAPI Net() const { return NetAPI(GetModuleTable<ScriptNetAPI>(), ref); }
	void Type(float dt);
	void Edit(Field field);
	void ShowFields();
	void ShowRooms();
	void Message(const std::string& text);
	void Remember();

	std::string m_name, m_address, m_message, m_help;
	Field m_field = Field::Address;
	Screen m_before = Screen::Title;
	NetState m_state = NetState::Offline;
	float m_erase = 0.0f, m_refresh = 0.0f;
	bool m_typing = false;
};
REGISTER_SCRIPT("NetMenu", NetMenu)
