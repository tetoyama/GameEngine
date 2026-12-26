#pragma once

// 置くだけのポーズ・設定・操作の割り当て画面。タイトルや結果の要らないゲームに使う (要るなら GameMenu を継承する)。
// Scene に UI (名前は GameMenu.h) と、この Script を付けた Entity を置く。見本は雛形「Third Person」。

#include "GameMenu.h"
#include "ScriptRegistry.h"

class PauseMenu : public GameMenu {

	const char* GetScriptName() const override { return "PauseMenu"; }

	BEGIN_SCRIPT_REFLECT(PauseMenu)
		SCRIPT_REFLECT_FIELD(bool, lockCursor, true, ScriptTooltip("Hide and hold the cursor while playing (games that look around with the mouse)"))
		SCRIPT_REFLECT_FIELD(std::string, titleScene, "", ScriptTooltip("Scene that the button \"Pause Title\" opens. Leaves the room when somebody else hosts it"))
		SCRIPT_REFLECT_FIELD(std::string, openAtStart, "", ScriptHeader("Check"), ScriptTooltip("Opens this screen after one second: pause, settings or controls (used by the automatic check)"))

public:
	PauseMenu(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override;
	void OnGameStart() override {}
	void OnGameUpdate(float dt) override;
	bool LocksCursor() const override { return lockCursor; }
	void OnTitlePressed() override;

private:
	void UpdateHelp();

	std::string m_help;
	int m_helpIn = 0;
	float m_time = 0.0f;
};
REGISTER_SCRIPT("PauseMenu", PauseMenu)
