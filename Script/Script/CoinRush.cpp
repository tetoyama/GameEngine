#include "CoinRush.h"

#include "DebugTools/DebugSystem.h"
#include "GameRuntime/GameScriptAPI.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/UIComponents.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/Component/transformComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
constexpr float kColors[CoinRush::kRows][3] = {{1.0f, 0.93f, 0.8f}, {0.55f, 0.8f, 1.0f}, {1.0f, 0.55f, 0.5f}, {0.6f, 1.0f, 0.6f},
	{1.0f, 0.8f, 0.3f}, {0.85f, 0.6f, 1.0f}, {0.5f, 1.0f, 0.95f}, {1.0f, 0.65f, 0.85f}};
const float* ColorOf(uint32_t peer){ return kColors[(peer - 1) % CoinRush::kRows]; }
int Score(const NetAPI& net, uint32_t peer){ return std::atoi(net.Value(("score." + std::to_string(peer)).c_str(), "0").c_str()); }
}

void CoinRush::Say(const std::string& text) const {
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug) scene->manager->debug->LOG_INFO("[coin-rush] " + text);
}

void CoinRush::OnStart(){
	m_random = static_cast<uint32_t>(Net().Time() * 1000.0) | 1u;
	for(int i = 1; i <= kRows; ++i) UISetVisible(("Tag " + std::to_string(i)).c_str(), false);
}

void CoinRush::OnUpdate(float dt){
	const NetAPI net = Net();
	if(net.State() != NetState::Host && net.State() != NetState::Client){ m_coins.clear(); return; }
	if(net.IsHost()) Referee(net);
	Show(net, dt);
	ShowTags(net);
}

// ---- 審判 (Host だけ) ----

void CoinRush::StartRound(const NetAPI& net){
	for(const auto& peer : net.Peers()) net.SetValue(("score." + std::to_string(peer.id)).c_str(), "0");
	net.SetValue("phase", "play");
	net.SetValue("until", std::to_string(net.Time() + roundTime));
	Say("round started");
}

void CoinRush::Referee(const NetAPI& net){
	const std::string phase = net.Value("phase");
	const bool over = net.Time() >= std::atof(net.Value("until", "0").c_str());
	if(phase.empty() || (phase == "result" && over)) StartRound(net);
	else if(phase == "play" && over){
		uint32_t best = 0;
		for(const auto& peer : net.Peers()) if(!best || Score(net, peer.id) > Score(net, best)) best = peer.id;
		net.SetValue("winner", std::to_string(best));
		net.SetValue("phase", "result");
		net.SetValue("until", std::to_string(net.Time() + breakTime));
		Say("round over, player " + std::to_string(best) + " wins with " + std::to_string(Score(net, best)));
	}
	if(net.Value("phase") != "play") return;

	for(auto coin = m_coins.begin(); coin != m_coins.end();){
		const Entity entity = net.EntityOf(coin->first);
		const auto* place = entity ? GetComponent<TransformComponent>(entity) : nullptr;
		uint32_t taker = 0;
		if(place) for(const auto& peer : net.Peers()){
			const auto* body = GetComponent<TransformComponent>(net.Player(peer.id));
			if(body && std::hypot(body->position.x - place->position.x, body->position.y + 0.9f - place->position.y, body->position.z - place->position.z) < reach) taker = peer.id;
		}
		if(!taker){ ++coin; continue; }
		net.Despawn(entity);
		net.SetValue(("score." + std::to_string(taker)).c_str(), std::to_string(Score(net, taker) + 1));
		net.Send("coin", std::to_string(taker));
		coin = m_coins.erase(coin);
	}
	// 空いている場所へ足す。
	const size_t wanted = (std::min)(static_cast<size_t>((std::max)(coins, 0)), spots.size());
	for(int tries = 0; m_coins.size() < wanted && tries < 200; ++tries){
		m_random = m_random * 1664525u + 1013904223u;
		const uint32_t spot = (m_random >> 8) % static_cast<uint32_t>(spots.size());
		if(std::any_of(m_coins.begin(), m_coins.end(), [&](const auto& coin){ return coin.second == spot; })) continue;
		const uint32_t id = net.Spawn(coinPrefab, spots[spot]);
		if(!id) break;
		m_coins[id] = spot;
	}
}

// ---- 画面 (全員) ----

void CoinRush::Show(const NetAPI& net, float dt){
	const auto peers = net.Peers();
	const GameAPI game(GetModuleTable<ScriptGameAPI>());
	const auto name = [&](uint32_t id) -> std::string { for(const auto& peer : peers) if(peer.id == id) return peer.name; return "?"; };
	const auto fill = [&](const char* key, const std::string& value){ std::string text = game.Text(key); if(const size_t at = text.find("{0}"); at != std::string::npos) text.replace(at, 3, value); return text; };

	while(const auto message = net.Receive("coin", m_picked)){
		const uint32_t taker = static_cast<uint32_t>(std::atoi(message->data.c_str()));
		if(taker == net.Self()) AudioPlay("Coin Sound");
	}
	while(const auto message = net.Receive("#joined", m_joined)) if(message->from != net.Self()){ m_feed = fill("net.joined", name(message->from)); m_feedTime = 4.0f; }
	while(const auto message = net.Receive("#left", m_left)){ m_feed = game.Text("net.left"); m_feedTime = 4.0f; }

	const double left = (std::max)(std::atof(net.Value("until", "0").c_str()) - net.Time(), 0.0);
	const bool result = net.Value("phase") == "result";
	char text[128];
	std::snprintf(text, sizeof(text), "%d:%02d", static_cast<int>(std::ceil(left)) / 60, static_cast<int>(std::ceil(left)) % 60);
	UISetText("Time", text);
	m_feedTime -= dt;
	const std::string winner = result ? fill("net.winner", name(static_cast<uint32_t>(std::atoi(net.Value("winner").c_str())))) : std::string();
	UISetText("Winner", winner.c_str());
	UISetText("Feed", m_feedTime > 0.0f ? m_feed.c_str() : "");

	auto order = peers;
	std::stable_sort(order.begin(), order.end(), [&](const auto& a, const auto& b){ return Score(net, a.id) > Score(net, b.id); });
	for(int i = 0; i < kRows; ++i){
		const std::string row = "Score " + std::to_string(i + 1);
		std::string line;
		if(i < static_cast<int>(order.size())){
			line = std::to_string(Score(net, order[i].id)) + "   " + order[i].name;
			if(order[i].id != net.Self() && order[i].ping > 0.0f) line += "   " + std::to_string(static_cast<int>(order[i].ping * 1000.0f + 0.5f)) + " ms";
			if(auto* label = GetComponent<UITextComponent>(FindEntity(row.c_str()))){ const float* c = ColorOf(order[i].id); label->color = {c[0], c[1], c[2], 1.0f}; }
		}
		UISetText(row.c_str(), line.c_str());
	}

	if(!logPositions || (net.Time() < m_nextLog && m_nextLog - net.Time() <= 1.0)) return;
	m_nextLog = std::floor(net.Time()) + 1.0;
	std::string log;
	for(const auto& peer : peers) if(const auto* body = GetComponent<TransformComponent>(net.Player(peer.id))){
		std::snprintf(text, sizeof(text), " p%u(%.2f %.2f %.2f)=%d", peer.id, body->position.x, body->position.y, body->position.z, Score(net, peer.id));
		log += text;
	}
	std::snprintf(text, sizeof(text), "t=%.2f", net.Time());
	Say(text + log);
}

// 頭の上の名札。自分の分は出さない。体の色も人ごとに変える。
void CoinRush::ShowTags(const NetAPI& net){
	const Entity eye = FindEntity("Camera");
	const auto* place = GetComponent<TransformComponent>(eye);
	const auto* lens = GetComponent<CameraComponent>(eye);
	const SceneContext* scene = ref.GetScene();
	if(!place || !lens || !scene || !scene->manager) return;
	const auto& screen = scene->manager->PlayerScreenSize;
	if(screen.x < 1.0f || screen.y < 1.0f) return;
	const auto cross = [](const Vector3& a, const Vector3& b){ return Vector3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); };
	const auto dot = [](const Vector3& a, const Vector3& b){ return a.x * b.x + a.y * b.y + a.z * b.z; };
	const auto unit = [&](const Vector3& v){ const float l = (std::max)(std::sqrt(dot(v, v)), 1.0e-5f); return Vector3(v.x / l, v.y / l, v.z / l); };
	const Vector3 from = place->position;
	const Vector3 forward = unit(Vector3(lens->Target.x - from.x, lens->Target.y - from.y, lens->Target.z - from.z));
	const Vector3 right = unit(cross(Vector3(0.0f, 1.0f, 0.0f), forward)), up = cross(forward, right);
	const float height = screen.y / std::sqrt(screen.x / 1280.0f * screen.y / 720.0f);      // Canvas の基準 (1280 x 720) での高さ
	int tag = 0;
	for(const auto& peer : net.Peers()){
		const Entity player = net.Player(peer.id);
		const auto* body = GetComponent<TransformComponent>(player);
		if(!body) continue;
		const float* c = ColorOf(peer.id);
		if(auto* material = GetComponent<MaterialComponent>(player)){ material->Material.BaseColor.x = c[0]; material->Material.BaseColor.y = c[1]; material->Material.BaseColor.z = c[2]; }
		if(peer.id == net.Self() || ++tag > kRows) continue;
		const std::string name = "Tag " + std::to_string(tag);
		const Entity label = FindEntity(name.c_str());
		auto* rect = GetComponent<UIRectComponent>(label);
		const Vector3 to(body->position.x - from.x, body->position.y + 2.05f - from.y, body->position.z - from.z);
		const float depth = dot(to, forward);
		UISetVisible(name.c_str(), depth > 0.5f && depth < 60.0f);
		if(!rect || depth <= 0.5f) continue;
		const float scale = 0.5f * height / (std::tan(lens->FOV * 0.5f) * depth);
		rect->rect.anchoredPosition.x = dot(to, right) * scale;
		rect->rect.anchoredPosition.y = -dot(to, up) * scale;
		UISetText(name.c_str(), peer.name.c_str());
		if(auto* words = GetComponent<UITextComponent>(label)) words->color = {c[0], c[1], c[2], 1.0f};
	}
	while(++tag <= kRows) UISetVisible(("Tag " + std::to_string(tag)).c_str(), false);
}
