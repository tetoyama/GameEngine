#pragma once

// ParkourCharacter が掴まる・乗る・ぶら下がる場所の印。形の Entity とは別に、向きだけを決める。
//   pole          鉄棒。Entity の X 軸に沿った棒で、回って勢いを付けて跳ぶ
//   verticalPole  立った棒。Y 軸に沿って登り降りする
//   rail          滑る手すり。points (Entity から見た位置) をつなぐ。空なら X 軸に沿った 1 本
//   anchor        ワイヤーを掛ける点

#include "Scene/Interface/IScriptComponent.h"
#include "ScriptRegistry.h"

#include <string>
#include <vector>

class ParkourSpot : public IScriptComponent {

	const char* GetScriptName() const override { return "ParkourSpot"; }

	BEGIN_SCRIPT_REFLECT(ParkourSpot)
		SCRIPT_REFLECT_FIELD(std::string, kind, "pole", ScriptTooltip("pole, verticalPole, rail or anchor"))
		SCRIPT_REFLECT_FIELD(float, length, 3.0f, ScriptRange(0.1f, 200.0f), ScriptTooltip("m. Along X (pole, rail) or Y (verticalPole), centred on the entity"))
		SCRIPT_REFLECT_FIELD(std::vector<Vector3>, points, {}, ScriptTooltip("rail only: corners relative to the entity, instead of a straight line"))

public:
	ParkourSpot(){ SCRIPT_INSPECTOR_FIELDS(); }
	~ParkourSpot() override;

	YAML::Node Encode() override { YAML::Node n; SCRIPT_ENCODE_FIELDS(n); return n; }
	void Decode(const YAML::Node& n) override { SCRIPT_DECODE_FIELDS(n); }

	enum class Kind { Pole, VerticalPole, Rail, Anchor };
	Kind GetKind() const { return m_kind; }
	const std::vector<Vector3>& Line() const { return m_line; }     // Scene の座標。Anchor は 1 点だけ
	static const std::vector<const ParkourSpot*>& All();

protected:
	void OnStart() override;
	void OnUpdate(float dt) override;

private:
	void Build();

	Kind m_kind = Kind::Pole;
	std::vector<Vector3> m_line;
};
REGISTER_SCRIPT("ParkourSpot", ParkourSpot)
