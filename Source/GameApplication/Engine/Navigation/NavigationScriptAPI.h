// =======================================================================
//
// NavigationScriptAPI.h
//
// 経路探索のスクリプト API Table (Module "engine.navigation") と、それを使って歩く NavAgent。
//
//   #include "Navigation/NavigationScriptAPI.h"
//
//   // Scene に 1 つ (当たり判定ができた後、Start か最初の Update)
//   if(const auto* nav = GetModuleTable<ScriptNavigationAPI>()){
//       ScriptNavBuildDesc desc;                 // 既定は人間くらいの大きさ
//       desc.SetBounds(-50, -5, -50, 50, 20, 50);
//       nav->build(&desc);
//   }
//   // 敵の Update
//   m_agent.SetTarget(player.x, player.y, player.z);
//   auto move = m_agent.Update(GetModuleTable<ScriptNavigationAPI>(), x, y, z, speed, deltaTime);
//   // move.x / move.z を CharacterController や速度へ渡す
//
// 拡張は末尾への追加だけ。追加したら kTableVersion を上げる。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

struct ScriptNavBuildDesc {
	uint32_t structSize = sizeof(ScriptNavBuildDesc);
	float min[3] = { -50.0f, -10.0f, -50.0f };
	float max[3] = { 50.0f, 50.0f, 50.0f };
	float cellSize = 0.4f;       // 細かいほど狭い道を正確に通るが、作るのが遅い
	float agentRadius = 0.4f;
	float agentHeight = 1.8f;
	float maxStep = 0.4f;
	float maxSlopeDegrees = 45.0f;
	uint32_t layerMask = 0xFFFFFFFFu; // 床・壁として見る物理 Layer。動かない (Static) Collider だけを見る

	void SetBounds(float minX, float minY, float minZ, float maxX, float maxY, float maxZ){
		min[0] = minX; min[1] = minY; min[2] = minZ;
		max[0] = maxX; max[1] = maxY; max[2] = maxZ;
	}
};

struct ScriptNavigationAPI {
	uint32_t structSize;
	// 今の Scene の当たり判定から作り直す。歩ける格子点の数 (0 = 失敗)。
	uint32_t (*build)(const ScriptNavBuildDesc* desc);
	void (*clear)();
	uint8_t (*ready)();
	// points へ x,y,z を capacity 点まで書き、count に全体の点数。0 = 無い、1 = 途中まで、2 = 着く。
	uint8_t (*findPath)(const float* from, const float* to, float* points, uint32_t capacity, uint32_t* count);
	uint8_t (*nearest)(const float* position, float range, float* out);
	// まっすぐ歩けるか。歩けなければ hit に止まる点。
	uint8_t (*walkStraight)(const float* from, const float* to, float* hit);
	uint8_t (*randomPoint)(const float* center, float radius, float* out);
	// 動く物で塞ぐ (扉・置いた塔)。id は自由に決めてよい (EntityID など)。
	void (*setBlocker)(uint64_t id, const float* center, float radius, float height);
	void (*removeBlocker)(uint64_t id);

	static constexpr const char* kTableId = "engine.navigation";
	static constexpr uint32_t kTableVersion = 1;
};

// 目的地へ歩く。Script が 1 体に 1 つ持つ。動かすのは呼び出し側 (速度を返すだけ)。
class NavAgent {
public:
	struct Move { float x = 0.0f, z = 0.0f; bool arrived = false; };

	float stopDistance = 0.3f;
	float repathInterval = 0.5f; // 動く目的地を追うとき、探し直す間隔 (秒)

	void SetTarget(float x, float y, float z){
		m_target = { x, y, z };
		if(!m_hasTarget) m_repath = 0.0f;
		// 毎 Frame 少しずつ動く目的地も拾えるよう、最後に道を探したときの場所と比べる。
		m_moved = !m_hasTarget || std::hypot(x - m_searched[0], y - m_searched[1], z - m_searched[2]) > 0.1f;
		m_hasTarget = true;
	}
	void Stop(){
		m_hasTarget = false;
		m_path.clear();
		m_next = 0;
	}
	bool HasTarget() const { return m_hasTarget; }
	// 目的地まで着く道があるか (最後に探した結果)。
	bool Reachable() const { return m_status == 2; }
	const std::vector<std::array<float, 3>>& Path() const { return m_path; }

	Move Update(const ScriptNavigationAPI* navigation, float x, float y, float z, float speed, float deltaTime){
		Move move;
		if(!m_hasTarget || !navigation || !navigation->ready() || deltaTime <= 0.0f) return move;
		m_repath -= deltaTime;

		// 押されて動けないまま 1 秒たったら探し直す。
		m_stuck = std::hypot(x - m_last[0], z - m_last[1]) < speed * deltaTime * 0.1f ? m_stuck + deltaTime : 0.0f;
		m_last = { x, z };
		const bool stuck = m_stuck > 1.0f;
		if((m_repath <= 0.0f && (m_path.empty() || m_moved || m_truncated)) || stuck){
			FindPath(navigation, x, y, z);
			m_repath = repathInterval;
			m_moved = false;
			m_stuck = 0.0f;
		}

		while(m_next < m_path.size()){
			const float dx = m_path[m_next][0] - x, dz = m_path[m_next][2] - z;
			const float distance = std::hypot(dx, dz);
			const bool last = m_next + 1 == m_path.size();
			if(distance <= (last ? stopDistance : (std::max)(0.15f, speed * deltaTime))){
				++m_next;
				continue;
			}
			// 最後の点を通り過ぎない。
			const float wanted = last ? (std::min)(speed, distance / deltaTime) : speed;
			move.x = dx / distance * wanted;
			move.z = dz / distance * wanted;
			return move;
		}
		m_stuck = 0.0f;
		move.arrived = !m_path.empty() && m_status == 2 && !m_moved && !m_truncated;
		return move;
	}

private:
	void FindPath(const ScriptNavigationAPI* navigation, float x, float y, float z){
		const float from[3] = { x, y, z };
		std::array<float, 3 * 64> points;
		uint32_t count = 0;
		m_status = navigation->findPath(from, m_target.data(), points.data(), 64, &count);
		m_searched = m_target;
		m_path.clear();
		m_next = 0;
		for(uint32_t i = 0; i < (std::min)(count, 64u); ++i) m_path.push_back({ points[i * 3], points[i * 3 + 1], points[i * 3 + 2] });
		m_truncated = count > 64; // 長い道は歩きながら続きを探す
	}

	std::array<float, 3> m_target{};
	std::array<float, 3> m_searched{};
	std::array<float, 2> m_last{};
	std::vector<std::array<float, 3>> m_path;
	size_t m_next = 0;
	float m_repath = 0.0f;
	float m_stuck = 0.0f;
	uint8_t m_status = 0;
	bool m_hasTarget = false;
	bool m_moved = false;
	bool m_truncated = false;
};
