// =======================================================================
//
// GameScriptAPI.h
//
// 製品に必要な機能 (セーブ / 設定 / 多言語 / 実績 / 終了 / 振動 / 時間 / 操作の割り当て) のスクリプト API Table。
// 表は POD 関数だけ (DLL 境界で std::string を渡さない)。Script からは下の GameAPI を使う:
//
//   #include "GameRuntime/GameScriptAPI.h"
//   GameAPI game(GetModuleTable<ScriptGameAPI>());
//   game.Save("slot1", yamlText);
//   if(auto text = game.Load("slot1")) ...
//   game.UnlockAchievement("FIRST_CLEAR");
//
// 拡張は末尾への追加だけ。追加したら kTableVersion を上げる。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ScriptGameAPI {
	uint32_t structSize;

	// ---- セーブ。slot は [A-Za-z0-9_-] 1〜64 文字。
	uint8_t (*saveWrite)(const char* slot, const void* data, uint64_t size);
	// buffer へ capacity まで書き、全体のバイト数を返す。無い / 壊れているときは -1。
	int64_t (*saveRead)(const char* slot, void* buffer, uint64_t capacity);
	uint8_t (*saveExists)(const char* slot);
	uint8_t (*saveDelete)(const char* slot);
	// 新しい順の index 番目。範囲外は 0。slot は slotCapacity (65 以上) へ NUL 終端で書く。
	uint8_t (*saveSlotAt)(uint32_t index, char* slot, uint32_t slotCapacity, int64_t* modifiedUnixSeconds, uint64_t* size);

	// ---- アプリケーション
	uint8_t (*isShippedGame)();           // 1 = 書き出したゲーム / --game、0 = Editor
	void (*quit)();                       // ゲームモード: 終了。Editor: 再生を止める。

	// ---- 設定 (UserData/Settings.yaml へ保存される)
	uint8_t (*setDisplay)(int32_t width, int32_t height, uint8_t fullscreen, uint8_t vsync);
	void (*getDisplay)(int32_t* width, int32_t* height, uint8_t* fullscreen, uint8_t* vsync);
	uint8_t (*displayModeAt)(uint32_t index, int32_t* width, int32_t* height); // 小さい順。範囲外は 0
	uint8_t (*setVolume)(const char* group, float volume);  // Mixer Group ("Master" / "BGM" / "SE" ...)、0..1
	float (*getVolume)(const char* group);

	// ---- 多言語 (Asset/Localization/<言語>.yaml)
	// 次の setLanguage / 表の読み直しまで有効な文字列を返す。キーが無ければ key 自身。
	const char* (*translate)(const char* key);
	const char* (*language)();
	uint8_t (*setLanguage)(const char* code);
	uint8_t (*languageAt)(uint32_t index, const char** code, const char** name);

	// ---- 実績 / 統計 (Steam が無くても UserData に記録し、次に Steam で起動したとき送る)
	uint8_t (*unlockAchievement)(const char* id);
	uint8_t (*isAchievementUnlocked)(const char* id);
	uint8_t (*setStat)(const char* id, int32_t value);
	int32_t (*getStat)(const char* id);
	const char* (*playerName)();          // Steam の表示名。無ければ空

	// ---- 振動。seconds 後に自動で止まる (最大 10 秒)。
	void (*rumble)(int32_t gamepad, float low, float high, float seconds);

	// ---- 表 2 から。カーソルを隠して留める。動かした量は Input Action の <Mouse>/delta で読む。
	void (*setCursorLocked)(uint8_t locked);
	uint8_t (*isCursorLocked)();          // 実際に留まっているか (前面でない間は 0)

	// ---- 表 3 から。ゲームの時間の速さ。0 = 止める (OnFixedUpdate は呼ばれず、OnUpdate の dt は 0)、1 = 普通。最大 10。
	void (*setTimeScale)(float scale);
	float (*getTimeScale)();
	float (*unscaledDeltaTime)();         // この Frame の実際の長さ (秒)。時間を止めていても進む
	uint8_t (*isFocused)();               // ゲームのウィンドウが前面にあるか

	// ゲームが決める設定。Settings.yaml の Options に保存される。name は [A-Za-z0-9_.-] 1〜64 文字。
	// "Vibration" (0〜1) は Engine が振動の強さに掛ける。
	// "GraphicsQuality" は 0 = 低、1 = 中、2 = 高 (Scene の設定どおり)、3 = 最高。描く大きさ、影の細かさ、接地の陰が変わる。
	uint8_t (*setOption)(const char* name, float value);
	float (*getOption)(const char* name, float fallback);

	// 操作の割り当て。index は Asset に書いた順で、変えられない物は出ない。範囲外は 0。
	// id は "Map/Action" か "Map/Action/Up" など。文字列は NUL 終端で、入りきらなければ切る。
	uint8_t (*controlAt)(uint32_t index, char* id, uint32_t idCapacity, char* keyboard, uint32_t keyboardCapacity, char* gamepad, uint32_t gamepadCapacity);
	uint8_t (*startRebind)(const char* id); // 次に押された物を割り当てる。Escape で取り消し
	void (*cancelRebind)();
	uint8_t (*isRebinding)();             // 待っている間と、押した物を離すまで 1
	void (*resetControls)();              // すべて元の割り当てに戻す
	uint8_t (*usingGamepad)();            // 最後に触ったのがパッドなら 1

	static constexpr const char* kTableId = "engine.game";
	static constexpr uint32_t kTableVersion = 3;
};

// Table が無いとき (古い Engine など) も落ちず、何もしない。
class GameAPI {
public:
	explicit GameAPI(const ScriptGameAPI* table) : m(table) {}
	explicit operator bool() const { return m != nullptr; }

	bool Save(const char* slot, std::string_view data) const { return m && m->saveWrite(slot, data.data(), data.size()); }
	std::optional<std::string> Load(const char* slot) const {
		if(!m) return std::nullopt;
		const int64_t size = m->saveRead(slot, nullptr, 0);
		if(size < 0) return std::nullopt;
		std::string data(static_cast<size_t>(size), '\0');
		if(m->saveRead(slot, data.data(), data.size()) != size) return std::nullopt;
		return data;
	}
	bool HasSave(const char* slot) const { return m && m->saveExists(slot); }
	bool DeleteSave(const char* slot) const { return m && m->saveDelete(slot); }

	bool IsShippedGame() const { return m && m->isShippedGame(); }
	void Quit() const { if(m) m->quit(); }

	std::string Text(const char* key) const { return m ? m->translate(key) : key; }
	std::string Language() const { return m ? m->language() : ""; }
	bool SetLanguage(const char* code) const { return m && m->setLanguage(code); }

	bool SetVolume(const char* group, float volume) const { return m && m->setVolume(group, volume); }
	float Volume(const char* group) const { return m ? m->getVolume(group) : 1.0f; }

	bool UnlockAchievement(const char* id) const { return m && m->unlockAchievement(id); }
	bool IsAchievementUnlocked(const char* id) const { return m && m->isAchievementUnlocked(id); }
	bool SetStat(const char* id, int32_t value) const { return m && m->setStat(id, value); }
	int32_t Stat(const char* id) const { return m ? m->getStat(id) : 0; }

	void Rumble(float low, float high, float seconds, int32_t gamepad = 0) const { if(m) m->rumble(gamepad, low, high, seconds); }

	// 視点をマウスで回す間だけ true にする。メニューを出すときは false に戻す。
	void SetCursorLocked(bool locked) const { if(m) m->setCursorLocked(locked ? 1 : 0); }
	bool IsCursorLocked() const { return m && m->isCursorLocked(); }

	// 0 で止める。メニューは止まっている間も動く (GameMenu はポーズで自動的に止める)。
	void SetTimeScale(float scale) const { if(m) m->setTimeScale(scale); }
	float TimeScale() const { return m ? m->getTimeScale() : 1.0f; }
	float UnscaledDeltaTime() const { return m ? m->unscaledDeltaTime() : 0.0f; }
	bool IsFocused() const { return m && m->isFocused(); }

	bool SetOption(const char* name, float value) const { return m && m->setOption(name, value); }
	float Option(const char* name, float fallback) const { return m ? m->getOption(name, fallback) : fallback; }

	struct Control { std::string id, keyboard, gamepad; };
	std::vector<Control> Controls() const {
		std::vector<Control> list;
		char id[160], keyboard[64], gamepad[64];
		while(m && m->controlAt(static_cast<uint32_t>(list.size()), id, sizeof(id), keyboard, sizeof(keyboard), gamepad, sizeof(gamepad))) list.push_back({ id, keyboard, gamepad });
		return list;
	}
	// 今の割り当ての名前 ("Space" や "A")。最後に触った方のデバイスで返す。操作の説明に使う。
	std::string ControlText(std::string_view id) const {
		for(const Control& control : Controls()){
			if(control.id != id) continue;
			const bool pad = m->usingGamepad() != 0;
			const std::string& first = pad ? control.gamepad : control.keyboard;
			return first.empty() ? (pad ? control.keyboard : control.gamepad) : first;
		}
		return {};
	}
	bool StartRebind(const char* id) const { return m && m->startRebind(id); }
	void CancelRebind() const { if(m) m->cancelRebind(); }
	bool IsRebinding() const { return m && m->isRebinding(); }
	void ResetControls() const { if(m) m->resetControls(); }

	const ScriptGameAPI* Table() const { return m; }

private:
	const ScriptGameAPI* m;
};
