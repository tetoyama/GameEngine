#pragma once

// サンプル「Pixel Platformer」のプレイヤー。横から見た 2D のアクション。
// CharacterControllerComponent と SpriteAnimatorComponent (Idle / Run / Jump / Fall) を持つ Entity に付ける。
// コイン・とげ・ゴールは Entity ではなく、タイルマップのタイル番号で見分ける。

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>
#include <vector>

struct TilemapComponent;

class PixelPlatformer : public IScriptComponent {

	const char* GetScriptName() const override { return "PixelPlatformer"; }

	BEGIN_SCRIPT_REFLECT(PixelPlatformer)
		SCRIPT_REFLECT_FIELD(float, runSpeed, 7.0f, ScriptHeader("Move"), ScriptRange(1.0f, 20.0f), ScriptTooltip("m/s"))
		SCRIPT_REFLECT_FIELD(float, acceleration, 60.0f, ScriptRange(5.0f, 200.0f))
		SCRIPT_REFLECT_FIELD(float, airAcceleration, 40.0f, ScriptRange(5.0f, 200.0f))
		SCRIPT_REFLECT_FIELD(float, jumpHeight, 3.4f, ScriptHeader("Jump"), ScriptRange(0.5f, 10.0f), ScriptTooltip("Height of a full jump (m)"))
		SCRIPT_REFLECT_FIELD(float, gravity, 42.0f, ScriptRange(5.0f, 100.0f))
		SCRIPT_REFLECT_FIELD(float, fallMultiplier, 1.35f, ScriptRange(1.0f, 4.0f), ScriptTooltip("Falls this much faster than it rises"))
		SCRIPT_REFLECT_FIELD(float, coyoteTime, 0.09f, ScriptRange(0.0f, 0.5f), ScriptTooltip("Can still jump this long after leaving a ledge"))
		SCRIPT_REFLECT_FIELD(float, jumpBuffer, 0.12f, ScriptRange(0.0f, 0.5f), ScriptTooltip("A jump pressed this long before landing still counts"))
		SCRIPT_REFLECT_FIELD(int, coinTile, 8, ScriptHeader("Tiles"))
		SCRIPT_REFLECT_FIELD(int, spikeTile, 9)
		SCRIPT_REFLECT_FIELD(int, goalTile, 11)
		SCRIPT_REFLECT_FIELD(bool, autopilot, false, ScriptHeader("Check"), ScriptTooltip("Plays by itself (used by the automatic check)"))

public:
	PixelPlatformer(){ SCRIPT_INSPECTOR_FIELDS(); }

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;
	void OnFixedUpdate(float dt) override;

private:
	TilemapComponent* Map() const;
	void TouchTiles();
	void Respawn();
	void FollowCamera(float dt);
	bool PilotJumps() const;
	void Say(const std::string& message) const;

	struct Layer { Entity entity{}; float home = 0.0f, follow = 0.0f; };

	Entity m_map{}, m_camera{};
	std::vector<Layer> m_layers;
	std::vector<int> m_startTiles;          // やり直す時にコインを戻す
	Vector3 m_home;
	float m_move = 0.0f, m_vx = 0.0f, m_vy = 0.0f;
	float m_sinceGround = 1.0f, m_sinceJump = 1.0f;
	float m_time = 0.0f, m_cameraX = 0.0f, m_cameraY = 0.0f;
	int m_coins = 0, m_total = 0, m_deaths = 0;
	bool m_grounded = false, m_jumpHeld = false, m_won = false;
};
REGISTER_SCRIPT("PixelPlatformer", PixelPlatformer)
