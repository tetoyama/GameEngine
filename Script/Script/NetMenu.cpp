#include "NetMenu.h"

#include <random>

namespace { constexpr size_t kLongestName = 16, kLongestAddress = 48; }

void NetMenu::OnStart(){
	if(const auto saved = Game().Load("net")){
		const size_t line = saved->find('\n');
		m_name = saved->substr(0, line);
		if(line != std::string::npos) m_address = saved->substr(line + 1);
	}
	if(m_name.empty()) m_name = "Player " + std::to_string(std::random_device{}() % 900 + 100);

	const auto click = [this](const std::string& name, auto action){ SubscribeUI(name.c_str(), ScriptUIEventKind::Click, [action](const ScriptUIEvent&){ action(); }); };
	click("Net Host", [this]{ Remember(); if(Net().Host(m_name)) Message(""); });
	click("Net Join", [this]{ Remember(); if(Net().Join(m_address, m_name)) Message("@net.joining"); });
	click("Net Name", [this]{ Edit(Field::Name); });
	click("Net Address", [this]{ Edit(Field::Address); });
	for(int i = 1; i <= roomRows; ++i) click("Net Room " + std::to_string(i), [this, i]{
		const auto rooms = Net().Rooms();
		if(i > static_cast<int>(rooms.size())) return;
		m_address = rooms[i - 1].address;
		ShowFields();
		Remember();
		if(Net().Join(m_address, m_name)) Message("@net.joining");
	});
	GameMenu::OnStart();
	Message("");
	ShowFields();
	ShowRooms();
}

void NetMenu::OnUpdate(float dt){
	const Screen before = CurrentScreen();
	GameMenu::OnUpdate(dt);
	// 「タイトルへ」で部屋を抜ける。
	if(CurrentScreen() == Screen::Title && before != Screen::Title && before != Screen::Settings && m_before != Screen::Title) Net().Leave();
	const NetState state = Net().State();
	if(state != m_state){
		if(state == NetState::Host || state == NetState::Client){ Message(""); StartGame(); }
		else if(state == NetState::Offline){
			const std::string problem = Net().Problem();
			Message(problem);
			if(CurrentScreen() != Screen::Title) Show(Screen::Title);
		}
		m_state = state;
	}
	if(CurrentScreen() == Screen::Playing || CurrentScreen() == Screen::Paused || CurrentScreen() == Screen::Title) m_before = CurrentScreen();

	const bool typing = CurrentScreen() == Screen::Title;
	if(typing != m_typing){
		m_typing = typing;
		EnableActionMap("Type", typing);
		Net().Search(typing);
	}
}

void NetMenu::OnMenuUpdate(float dt){
	if(CurrentScreen() == Screen::Title) Type(dt);
	if((m_refresh -= dt) > 0.0f) return;
	m_refresh = 0.5f;
	ShowRooms();
	std::string text;
	if(Net().State() == NetState::Host) for(const std::string& address : Net().Addresses()) text += (text.empty() ? "" : "   ") + address;
	UISetText("Pause Address", text.empty() ? "" : Text("net.tell", { text }).c_str());
}

void NetMenu::OnGameUpdate(float dt){
	if((m_refresh -= dt) > 0.0f) return;
	m_refresh = 0.5f;
	const ScriptGameAPI* table = Game().Table();
	const std::string help = ControlsText(table && table->usingGamepad() ? "hud.help_pad" : "hud.help");
	if(help != m_help) UISetText("Help", (m_help = help).c_str());
}

void NetMenu::Edit(Field field){
	m_field = field;
	ShowFields();
}

void NetMenu::ShowFields(){
	UISetText("Net Name Label", (m_name + (m_field == Field::Name ? "_" : "")).c_str());
	const std::string address = m_address + (m_field == Field::Address ? "_" : "");
	UISetText("Net Address Label", m_address.empty() && m_field != Field::Address ? "@net.address" : address.c_str());
	if(m_typing) UISelect(m_field == Field::Name ? "Net Host" : "Net Join");       // WASD を打っても、選んでいるボタンが動かないように
}

void NetMenu::ShowRooms(){
	const auto rooms = Net().Rooms();
	for(int i = 1; i <= roomRows; ++i){
		const std::string name = "Net Room " + std::to_string(i);
		const bool shown = i <= static_cast<int>(rooms.size());
		UISetVisible(name.c_str(), shown);
		if(shown) UISetText((name + " Label").c_str(), (rooms[i - 1].name + "   " + std::to_string(rooms[i - 1].players) + " / " + std::to_string(rooms[i - 1].maxPlayers)).c_str());
	}
	UISetVisible("Net Searching", rooms.empty());
}

// Engine の理由は英語。よくある物は、遊ぶ人の言葉に直す。
void NetMenu::Message(const std::string& text){
	static constexpr std::pair<const char*, const char*> kKnown[] = {
		{"The host closed the room.", "@net.closed"}, {"No answer from the host.", "@net.no_answer"}, {"The host stopped answering.", "@net.no_answer"},
		{"The connection was lost.", "@net.lost"}, {"The room is full.", "@net.full"}, {"The password is wrong.", "@net.password"},
		{"That room is for another game or version.", "@net.other_game"}, {"The address was not found.", "@net.not_found"}, {"Enter the address of the host.", "@net.not_found"}};
	for(const auto& [english, key] : kKnown) if(text == english){ UISetText("Net Message", key); return; }
	UISetText("Net Message", text.c_str());
}
void NetMenu::Remember(){ Game().Save("net", m_name + "\n" + m_address); }

void NetMenu::Type(float dt){
	std::string& text = m_field == Field::Name ? m_name : m_address;
	const size_t longest = m_field == Field::Name ? kLongestName : kLongestAddress;
	const std::string before = text;
	const auto add = [&](const std::string& action, char c){ if(text.size() < longest && WasPressed(("Type/" + action).c_str())) text += c; };
	const bool shift = IsHeld("Type/Shift");
	for(char c = 'a'; c <= 'z'; ++c) add(std::string(1, static_cast<char>(c - 'a' + 'A')), shift ? static_cast<char>(c - 'a' + 'A') : c);
	for(char c = '0'; c <= '9'; ++c) add(std::string("Digit") + c, c);
	add("Minus", '-');
	add("Period", '.');
	add("Colon", ':');
	if(m_field == Field::Name && !text.empty()) add("Space", ' ');
	bool erase = WasPressed("Type/Backspace");
	if(erase) m_erase = 0.4f;
	else if(IsHeld("Type/Backspace") && (m_erase -= dt) <= 0.0f){ erase = true; m_erase = 0.05f; }
	if(erase && !text.empty()) text.pop_back();
	if(text != before) ShowFields();
}
