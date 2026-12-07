// =======================================================================
//
// AnimationEventInfo.h
//
// AnimatorComponent (ISSUE-060) が同じ Entity の CustomScriptComponent::OnAnimationEvent へ渡す Event。
// Script DLL (IScriptComponent) へは ScriptModuleAPI.h の ScriptAnimationEventData (POD) で渡す。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <string>

struct AnimationEventInfo {
	// Animator 内で単調増加する番号 (1 から)。
	uint64_t sequence = 0;
	int32_t layer = 0;
	std::string name;
	std::string state;
	float floatValue = 0.0f;
	int32_t intValue = 0;
	std::string stringValue;
	// 発火した State の正規化時間。
	float normalizedTime = 0.0f;
};
