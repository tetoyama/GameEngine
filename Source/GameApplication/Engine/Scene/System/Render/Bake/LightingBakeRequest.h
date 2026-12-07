// =======================================================================
//
// LightingBakeRequest.h
//
// ISSUE-064: Bake の要求窓口 (Inspector のボタン / Settings / --bake-lighting)。
// 要求は RenderSystem::Draw の先頭で LightingBaker が処理する (描画 Thread の外から呼んでよい)。
//
// =======================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace LightingBakeRequest {

enum class Scope : std::uint32_t {
	None = 0,
	LightProbes = 1,
	ReflectionProbes = 2,
	All = 3
};

struct State {
	std::atomic<std::uint32_t> pending{0};
	// 最後の結果 (UI 表示用、Main Thread だけが書く)。
	std::string lastMessage;
	std::uint64_t completedCount = 0;
	// Bake 中は Probe の適用を止める (自分自身を照らさない)。
	bool baking = false;
};

inline State& Instance(){
	static State state;
	return state;
}

inline void Request(Scope scope){
	Instance().pending.fetch_or(static_cast<std::uint32_t>(scope));
}

inline Scope Take(){
	return static_cast<Scope>(Instance().pending.exchange(0));
}

inline bool IsBaking(){
	return Instance().baking;
}

} // namespace LightingBakeRequest
