#pragma once

// 雛形「Multiplayer」のルール: 決まった時間の間に、一番多くコインを拾った人が勝ち。
// 点と時間は Host が決めて NetAPI::SetValue で配る。どの人の画面も、その値を読んで表示するだけ。

#include "Net/NetScriptAPI.h"
#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <map>
#include <string>
#include <vector>

class CoinRush : public IScriptComponent {

	const char* GetScriptName() const override { return "CoinRush"; }

	BEGIN_SCRIPT_REFLECT(CoinRush)
		SCRIPT_REFLECT_FIELD(std::string, coinPrefab, "Asset/Prefab/Coin.prefab", ScriptTooltip("Needs a NetworkComponent"))
		SCRIPT_REFLECT_FIELD(int, coins, 10, ScriptRange(1, 60), ScriptTooltip("Coins on the field at a time"))
		SCRIPT_REFLECT_FIELD(float, roundTime, 90.0f, ScriptRange(10.0f, 900.0f))
		SCRIPT_REFLECT_FIELD(float, breakTime, 8.0f, ScriptRange(1.0f, 60.0f), ScriptTooltip("The result stays this long"))
		SCRIPT_REFLECT_FIELD(float, reach, 0.9f, ScriptRange(0.2f, 5.0f))
		SCRIPT_REFLECT_FIELD(std::vector<Vector3>, spots, {}, ScriptTooltip("Places where coins appear"))
		SCRIPT_REFLECT_FIELD(bool, logPositions, false, ScriptHeader("Check"))

public:
	CoinRush(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	static constexpr int kRows = 8;           // 得点の行と名札の数

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;

private:
	NetAPI Net() const { return NetAPI(GetModuleTable<ScriptNetAPI>(), ref); }
	void Referee(const NetAPI& net);
	void StartRound(const NetAPI& net);
	void Show(const NetAPI& net, float dt);
	void ShowTags(const NetAPI& net);
	void Say(const std::string& text) const;

	std::map<uint32_t, uint32_t> m_coins;     // Host: 出ているコイン → 場所の番号
	uint64_t m_picked = 0, m_joined = 0, m_left = 0;
	std::string m_feed;
	float m_feedTime = 0.0f;
	double m_nextLog = 0.0;
	uint32_t m_random = 7;
};
REGISTER_SCRIPT("CoinRush", CoinRush)
