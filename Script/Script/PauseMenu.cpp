#include "PauseMenu.h"
#include "Net/NetScriptAPI.h"

void PauseMenu::OnStart(){
	GameMenu::OnStart();
	Show(Screen::Playing);
}

void PauseMenu::OnGameUpdate(float dt){
	UpdateHelp();
	if(openAtStart.empty()) return;
	m_time += dt;
	if(m_time < 1.0f) return;
	Show(Screen::Paused);
	if(openAtStart != "pause") OpenSettings();
	if(openAtStart == "controls") OpenControls();
}

void PauseMenu::OnTitlePressed(){
	if(titleScene.empty()) return;
	const NetAPI net(GetModuleTable<ScriptNetAPI>(), ref);
	if(net.State() != NetState::Offline && net.State() != NetState::Host) net.Leave();
	OpenScene(titleScene);
}

// "Help" という Text があれば、操作の説明を出す (文字列表の hud.help と、パッドを触っている間は hud.help_pad)。
void PauseMenu::UpdateHelp(){
	if(m_helpIn-- > 0) return;                      // 割り当ての一覧を作るのは重いので、時々だけ
	m_helpIn = 20;
	const ScriptGameAPI* table = Game().Table();
	const std::string help = ControlsText(table && table->usingGamepad() ? "hud.help_pad" : "hud.help");
	if(help == m_help || help.starts_with("hud.help")) return;
	m_help = help;
	UISetText("Help", help.c_str());
}
