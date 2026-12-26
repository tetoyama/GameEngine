// キーで文字を打つ (A 〜 Z、0 〜 9、-、空白)。文字は Player.inputactions の Map "Type" で読む。
#pragma once

#include <string>

namespace craft {

// pressed / held: Action の名前を渡すと、今押したか・押しているかを返す。wait: 押し続けた時に続けて消すための時計
template<typename Pressed, typename Held>
void Type(std::string& text, std::size_t longest, float& wait, float dt, Pressed&& pressed, Held&& held){
	const auto add = [&](const std::string& action, char c){ if(text.size() < longest && pressed("Type/" + action)) text += c; };
	const bool shift = held(std::string("Type/Shift"));
	for(char c = 'a'; c <= 'z'; ++c) add(std::string(1, static_cast<char>(c - 'a' + 'A')), shift ? static_cast<char>(c - 'a' + 'A') : c);
	for(char c = '0'; c <= '9'; ++c) add(std::string("Digit") + c, c);
	add("Minus", '-');
	if(!text.empty()) add("Space", ' ');
	bool erase = pressed(std::string("Type/Backspace"));
	if(erase) wait = 0.4f;
	else if(held(std::string("Type/Backspace")) && (wait -= dt) <= 0.0f){ erase = true; wait = 0.05f; }
	if(erase && !text.empty()) text.pop_back();
}

} // namespace craft
