// =======================================================================
//
// AnimatorController.h
//
// Animator (ISSUE-060) の Asset データ。`.animator` YAML (AnimatorControllerYaml.h) がこれを読み書きし、
// AnimatorRuntime (AnimatorRuntime.h) が評価する。Assimp / D3D11 / ECS には依存しない。
//
//   Parameter  : Float / Int / Bool / Trigger
//   Layer      : 重み、Override / Additive、Bone Mask (指定 Bone とその子孫)、State Machine
//   State      : Clip 1 つか Blend Tree (1D / 2D Freeform Directional)、速度、ループ、Event
//   Transition : 条件 (全て成立で発火)、Exit Time、Crossfade 秒数、遷移先の開始位置、割り込み
//
// 時間の単位は秒。State の正規化時間 (Normalized Time) は「Motion の長さ 1 周 = 1.0」。
// Animation Event は State の正規化時間 0..1 の位置に置く (Clip ではなく State に付く。Blend Tree でも同じ扱い)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace animator {

enum class ParameterType : uint8_t {
	Float,
	Int,
	Bool,
	Trigger
};

struct Parameter {
	std::string name;
	ParameterType type = ParameterType::Float;
	// Float / Int / Bool の既定値 (Int / Bool も float で持つ。Bool は 0 / 1)。
	float defaultValue = 0.0f;
};

enum class ConditionMode : uint8_t {
	If,        // Bool / Trigger が true
	IfNot,     // Bool が false
	Greater,   // Float / Int > threshold
	Less,      // Float / Int < threshold
	Equals,    // Int == threshold
	NotEqual   // Int != threshold
};

struct Condition {
	std::string parameter;
	ConditionMode mode = ConditionMode::If;
	float threshold = 0.0f;
};

// 遷移中に、どの State から出る Transition がこの遷移を割り込めるか (Unity の Interruption Source)。
// Any State から出る Transition は常に割り込める。
enum class InterruptionSource : uint8_t {
	None,
	Source,
	Destination,
	SourceThenDestination,
	DestinationThenSource
};

// from が空なら Any State からの Transition。
struct Transition {
	std::string from;
	std::string to;
	std::vector<Condition> conditions;
	bool hasExitTime = false;
	// 正規化時間。1 未満ならループ毎に判定、1 以上なら 1 回だけ。
	float exitTime = 1.0f;
	// Crossfade 秒数 (0 なら即時切替)。
	float duration = 0.25f;
	// 遷移先の開始正規化時間。
	float offset = 0.0f;
	InterruptionSource interruption = InterruptionSource::None;
	// Any State からの Transition が、すでに遷移先にいるときも発火するか。
	bool canTransitionToSelf = false;
};

enum class MotionType : uint8_t {
	Clip,
	BlendTree1D,
	BlendTree2DFreeformDirectional
};

struct BlendChild {
	std::string clip;
	// 1D: threshold。2D: position (x, y)。
	float threshold = 0.0f;
	float positionX = 0.0f;
	float positionY = 0.0f;
	// Child 固有の再生速度倍率 (Motion 全体の長さの計算にも効く)。
	float speed = 1.0f;
};

struct Motion {
	MotionType type = MotionType::Clip;
	std::string clip;
	std::string parameterX;  // 1D / 2D の X
	std::string parameterY;  // 2D の Y
	std::vector<BlendChild> children;
};

struct Event {
	std::string name;
	// State の正規化時間 0..1。
	float time = 0.0f;
	float floatValue = 0.0f;
	int32_t intValue = 0;
	std::string stringValue;
};

struct State {
	std::string name;
	Motion motion;
	float speed = 1.0f;
	// 空でなければ Float Parameter の値を speed に掛ける。
	std::string speedParameter;
	// 空でなければ、時間では進めず、Float Parameter の値をそのまま再生位置 (0〜1) にする。
	std::string timeParameter;
	bool loop = true;
	std::vector<Event> events;
	// Editor の Node 位置 (Grid 空間)。
	float nodeX = 0.0f;
	float nodeY = 0.0f;
};

enum class LayerBlending : uint8_t {
	Override,
	Additive
};

struct Layer {
	std::string name = "Base Layer";
	float weight = 1.0f;
	LayerBlending blending = LayerBlending::Override;
	// Bone 名。指定 Bone とその子孫だけにこの Layer が効く。空なら全 Bone。
	std::vector<std::string> mask;
	// 空なら states[0]。
	std::string defaultState;
	std::vector<State> states;
	std::vector<Transition> transitions;
	// Editor の Any State / Entry Node 位置。
	float anyStateNodeX = -260.0f;
	float anyStateNodeY = 0.0f;
};

struct ControllerAsset {
	std::string name;
	std::vector<Parameter> parameters;
	std::vector<Layer> layers;
	// Root Motion: rootMotionBone (Mixamo なら mixamorig:Hips) の水平移動を Pose から抜き、Entity の移動に回す。
	bool applyRootMotion = false;
	std::string rootMotionBone;

	const Parameter* FindParameter(std::string_view parameterName) const {
		for(const Parameter& parameter : parameters) if(parameter.name == parameterName) return &parameter;
		return nullptr;
	}
};

inline int FindStateIndex(const Layer& layer, std::string_view stateName){
	for(size_t index = 0; index < layer.states.size(); ++index){
		if(layer.states[index].name == stateName) return static_cast<int>(index);
	}
	return -1;
}

inline const char* ToString(ParameterType type){
	switch(type){
	case ParameterType::Float: return "Float";
	case ParameterType::Int: return "Int";
	case ParameterType::Bool: return "Bool";
	case ParameterType::Trigger: return "Trigger";
	}
	return "Float";
}

inline const char* ToString(ConditionMode mode){
	switch(mode){
	case ConditionMode::If: return "If";
	case ConditionMode::IfNot: return "IfNot";
	case ConditionMode::Greater: return "Greater";
	case ConditionMode::Less: return "Less";
	case ConditionMode::Equals: return "Equals";
	case ConditionMode::NotEqual: return "NotEqual";
	}
	return "If";
}

inline const char* ToString(InterruptionSource source){
	switch(source){
	case InterruptionSource::None: return "None";
	case InterruptionSource::Source: return "Source";
	case InterruptionSource::Destination: return "Destination";
	case InterruptionSource::SourceThenDestination: return "SourceThenDestination";
	case InterruptionSource::DestinationThenSource: return "DestinationThenSource";
	}
	return "None";
}

inline const char* ToString(MotionType type){
	switch(type){
	case MotionType::Clip: return "Clip";
	case MotionType::BlendTree1D: return "BlendTree1D";
	case MotionType::BlendTree2DFreeformDirectional: return "BlendTree2DFreeformDirectional";
	}
	return "Clip";
}

inline const char* ToString(LayerBlending blending){
	return blending == LayerBlending::Additive ? "Additive" : "Override";
}

} // namespace animator
