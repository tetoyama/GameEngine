#include "PixelPlatformer.h"

#include "Scene/sceneManager.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/spriteAnimatorComponent.h"
#include "Scene/Component/textureComponent.h"
#include "Scene/Component/tilemapComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Physic/PhysicsScriptAPI.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
constexpr float kAspect = 16.0f / 9.0f;
float Approach(float value, float target, float step){
	return value < target ? (std::min)(value + step, target) : (std::max)(value - step, target);
}
}

void PixelPlatformer::Say(const std::string& message) const {
	SceneContext* scene = ref.GetScene();
	if(scene && scene->manager && scene->manager->debug) scene->manager->debug->LOG_INFO("[pixel] " + message);
}

TilemapComponent* PixelPlatformer::Map() const { return GetComponent<TilemapComponent>(m_map); }

void PixelPlatformer::OnStart(){
	m_map = FindEntity("Map");
	m_camera = FindEntity("Camera");
	if(const auto* transform = GetComponent<TransformComponent>()) m_home = transform->position;
	if(const TilemapComponent* map = Map()){
		m_startTiles = map->tiles;
		m_total = static_cast<int>(std::count(map->tiles.begin(), map->tiles.end(), coinTile));
	}else Say("missing entity: Map");
	// 遠い絵ほどカメラについて動く (z = 25 で一緒に動く)。
	m_layers.clear();
	for(int i = 0; const Entity entity = FindEntity(("Backdrop " + std::to_string(i)).c_str()); ++i){
		if(const auto* transform = GetComponent<TransformComponent>(entity)) m_layers.push_back({entity, transform->position.x, std::clamp(transform->position.z / 25.0f, 0.0f, 1.0f)});
	}
	m_cameraX = m_home.x;
	m_cameraY = m_home.y;
	AudioPlay("BGM");
	Say("start coins=" + std::to_string(m_total) + " layers=" + std::to_string(m_layers.size()));
}

void PixelPlatformer::OnUpdate(float dt){
	if(dt <= 0.0f) return;      // ポーズ中。押したキーはメニューの物
	m_move = std::clamp(ReadVector2("Pixel/Move").x, -1.0f, 1.0f);
	if(WasPressed("Pixel/Jump")) m_sinceJump = 0.0f;
	m_jumpHeld = IsHeld("Pixel/Jump");
	if(autopilot && !m_won){
		m_move = 1.0f;
		m_jumpHeld = true;
	}
	if(m_won){
		m_move = 0.0f;
		if(WasPressed("Pixel/Restart") || WasPressed("Pixel/Jump")){
			if(TilemapComponent* map = Map()){
				std::copy(m_startTiles.begin(), m_startTiles.end(), map->tiles.begin());
				map->Touch();
			}
			m_won = false;
			m_coins = m_deaths = 0;
			m_time = 0.0f;
			UISetVisible("Clear", false);
			Respawn();
		}
	}else m_time += dt;

	if(auto* animator = GetComponent<SpriteAnimatorComponent>()){
		const char* clip = !m_grounded ? (m_vy > 0.0f ? "Jump" : "Fall") : std::fabs(m_vx) > 0.5f ? "Run" : "Idle";
		if(animator->clip != clip) animator->Play(clip);
	}
	if(auto* texture = GetComponent<TextureComponent>(); texture && std::fabs(m_vx) > 0.1f) texture->FlipX = m_vx < 0.0f;
	FollowCamera(dt);
	char text[64];
	std::snprintf(text, sizeof(text), "%d / %d     %.1f s", m_coins, m_total, m_time);
	UISetText("Coins", text);
}

void PixelPlatformer::OnFixedUpdate(float dt){
	const PhysicsAPI physics(GetModuleTable<ScriptPhysicsAPI>(), ref);
	const auto* transform = GetComponent<TransformComponent>();
	if(!physics || !transform || dt <= 0.0f) return;
	m_sinceGround = m_grounded ? 0.0f : m_sinceGround + dt;
	m_sinceJump += dt;
	if(autopilot && m_grounded && PilotJumps()) m_sinceJump = 0.0f;

	m_vx = Approach(m_vx, m_move * runSpeed, (m_grounded ? acceleration : airAcceleration) * dt);
	if(const auto* origin = GetComponent<TransformComponent>(m_map); origin && m_vx < 0.0f && transform->position.x < origin->position.x + 0.5f) m_vx = 0.0f;   // 左の端
	if(m_sinceJump <= jumpBuffer && m_sinceGround <= coyoteTime && !m_won){
		m_vy = std::sqrt(2.0f * gravity * jumpHeight);
		m_sinceJump = m_sinceGround = 1.0f;
		m_grounded = false;
		AudioPlay("Jump Sound");
	}
	// 早く離すほど低く跳ぶ。
	if(m_vy > 0.0f && !m_jumpHeld) m_vy = Approach(m_vy, 0.0f, gravity * 2.0f * dt);
	m_vy = (std::max)(m_vy - gravity * (m_vy < 0.0f ? fallMultiplier : 1.0f) * dt, -24.0f);
	if(m_grounded) m_vy = (std::min)(m_vy, -2.0f);     // 地面に付けておく

	const CharacterMoveResult move = physics.MoveCharacter(Vector3(m_vx * dt, m_vy * dt, 0.0f), dt);
	m_grounded = move.below && m_vy <= 0.0f;
	if(m_grounded) m_vy = 0.0f;
	if(move.above && m_vy > 0.0f) m_vy = 0.0f;
	if(move.sides) m_vx = Approach(m_vx, 0.0f, acceleration * 2.0f * dt);
	TouchTiles();
}

void PixelPlatformer::TouchTiles(){
	TilemapComponent* map = Map();
	const auto* transform = GetComponent<TransformComponent>();
	const auto* origin = GetComponent<TransformComponent>(m_map);
	if(!map || !transform || !origin || m_won) return;
	const float x = transform->position.x - origin->position.x, y = transform->position.y - origin->position.y;
	for(const auto& [dx, dy] : {std::pair{-0.3f, -0.6f}, {0.3f, -0.6f}, {0.0f, 0.0f}, {-0.3f, 0.45f}, {0.3f, 0.45f}}){
		const auto [column, row] = map->CellAt(x + dx, y + dy);
		const int tile = map->GetTile(column, row);
		if(tile == coinTile){
			map->SetTile(column, row, tilemap::kEmpty);
			++m_coins;
			AudioPlay("Coin Sound");
		}else if(tile == spikeTile && dy < 0.0f){
			++m_deaths;
			Say("hit spikes at column " + std::to_string(column));
			Respawn();
			return;
		}else if(tile == goalTile){
			m_won = true;
			AudioPlay("Clear Sound");
			UISetVisible("Clear", true);
			char text[96];
			std::snprintf(text, sizeof(text), "goal coins=%d/%d deaths=%d time=%.1f", m_coins, m_total, m_deaths, m_time);
			Say(text);
			return;
		}
	}
	if(y < -3.0f){
		++m_deaths;
		Say("fell at x=" + std::to_string(x));
		Respawn();
	}
}

void PixelPlatformer::Respawn(){
	PhysicsAPI(GetModuleTable<ScriptPhysicsAPI>(), ref).TeleportCharacter(m_home);
	m_vx = m_vy = 0.0f;
	m_grounded = false;
	AudioPlay("Hurt Sound");
}

void PixelPlatformer::FollowCamera(float dt){
	auto* transform = GetComponent<TransformComponent>(m_camera);
	const auto* lens = GetComponent<CameraComponent>(m_camera);
	const auto* player = GetComponent<TransformComponent>();
	const TilemapComponent* map = Map();
	const auto* origin = GetComponent<TransformComponent>(m_map);
	if(!transform || !lens || !player || !map || !origin) return;
	const float follow = 1.0f - std::exp(-9.0f * dt);
	m_cameraX += (player->position.x + m_vx * 0.25f - m_cameraX) * follow;
	m_cameraY += (player->position.y - m_cameraY) * follow;
	// ステージの外は映さない。
	const float halfY = lens->OrthographicSize, halfX = halfY * kAspect;
	const float width = static_cast<float>(map->columns) * map->tileSize, height = static_cast<float>(map->rows) * map->tileSize;
	const auto clamp = [](float value, float low, float high){ return low > high ? (low + high) * 0.5f : std::clamp(value, low, high); };
	const float x = clamp(m_cameraX, origin->position.x + halfX, origin->position.x + width - halfX);
	const float y = clamp(m_cameraY, origin->position.y + halfY, origin->position.y + height - halfY);
	transform->position.x = x;
	transform->position.y = y;
	for(const Layer& layer : m_layers){
		if(auto* place = GetComponent<TransformComponent>(layer.entity)) {
			place->position.x = layer.home + x * layer.follow;
			place->position.y = origin->position.y + halfY + (y - origin->position.y - halfY) * layer.follow;
		}
	}
}

// 前の壁、とげ、足場の切れ目の手前で跳ぶ。
bool PixelPlatformer::PilotJumps() const {
	const TilemapComponent* map = Map();
	const auto* transform = GetComponent<TransformComponent>();
	const auto* origin = GetComponent<TransformComponent>(m_map);
	if(!map || !transform || !origin) return false;
	const auto [column, row] = map->CellAt(transform->position.x - origin->position.x + 0.9f, transform->position.y - origin->position.y);
	const int ahead = map->GetTile(column, row);
	return map->IsSolid(column, row) || ahead == spikeTile || !map->IsSolid(column, row + 1);
}
