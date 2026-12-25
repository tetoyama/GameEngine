// =======================================================================
//
// AnimatorRuntime.h
//
// AnimatorController (ISSUE-060) の評価器。Parameter を受け、State Machine を固定の dt で進め、
// Layer ごとの「Clip・重み・Clip 内時刻」と、この Update で発火した Animation Event を出す。
// Bone の Pose は作らない (それは AnimationPoseEvaluator::EvaluateLayered が Render Worker で行う)。
// Assimp / ECS に依存しないので、Smoke Test から単体で使える。
//
// 決まり:
//   - Update(dt) の順序: 各 State の時間を進める → Crossfade 完了判定 → Transition 判定 (1 Layer 1 本まで)
//     → Event 判定 → 出力。同じ入力列なら出力は常に同じ (乱数・壁時計を使わない)。
//   - Transition は Any State からのもの (asset 順) → 現在 State からのもの (asset 順) の順で調べ、最初に成立したものを使う。
//     使った Trigger はそこで消費される。
//   - Crossfade は「開始時点の見た目の重み」を固定して、新しい State の重み p (0→1) に対し旧 State 群を (1 - p) 倍する。
//     割り込みが来たら、その時点の重みを固定し直して次の Crossfade を始める (Pose が飛ばない)。
//   - Event は主 State (遷移中は遷移先) と、重みが残っている遷移元 State について、正規化時間が
//     (前回, 今回] を跨いだときに発火する。State に入った Update だけは開始位置ちょうども含む。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "System/Animation/AnimatorController.h"

namespace animator {

struct ClipInfo {
	float durationSeconds = 0.0f;
	bool valid = false;
};

// Clip 名 (Asset の clip 文字列) → 長さ。見つからない Clip は valid=false (時間の進行には 1 秒として扱い、出力しない)。
using ClipInfoFunction = std::function<ClipInfo(const std::string& clip)>;

struct ClipSample {
	std::string clip;
	float weight = 0.0f;
	// Clip 内の時刻 (秒)。ループ State なら折り返し済み、非ループなら 0..duration に収まる。
	float time = 0.0f;
	// 前回 Update での Clip 内時刻 (Root Motion の差分用)。
	float previousTime = 0.0f;
	// 前回→今回で Clip の終端を跨いだ回数 (ループ時)。
	int32_t wraps = 0;
	float duration = 0.0f;
	bool valid = false;
};

struct LayerOutput {
	float weight = 1.0f;
	LayerBlending blending = LayerBlending::Override;
	std::vector<ClipSample> clips;
};

struct FiredEvent {
	uint64_t sequence = 0;
	int32_t layer = 0;
	std::string state;
	Event event;
	// 発火した State の正規化時間 (Update 後の値)。
	float normalizedTime = 0.0f;
};

struct TransitionRecord {
	int32_t layer = 0;
	std::string from;
	std::string to;
	// 遷移中の割り込みで始まったか。
	bool interrupted = false;
	// Any State からの Transition か。
	bool fromAnyState = false;
};

class Runtime {
public:
	// asset はコピーして持つ。clipInfo は Initialize 中と Update 中に呼ばれる。
	bool Initialize(const ControllerAsset& asset, ClipInfoFunction clipInfo, std::string* error = nullptr);
	bool IsInitialized() const { return m_initialized; }
	const ControllerAsset& Asset() const { return m_asset; }

	// ---- Parameter ------------------------------------------------------
	bool HasParameter(std::string_view name) const { return FindParameterIndex(name) >= 0; }
	bool SetFloat(std::string_view name, float value);
	bool SetInt(std::string_view name, int32_t value);
	bool SetBool(std::string_view name, bool value);
	bool SetTrigger(std::string_view name);
	bool ResetTrigger(std::string_view name);
	float GetFloat(std::string_view name) const;
	int32_t GetInt(std::string_view name) const;
	bool GetBool(std::string_view name) const;
	// Asset 順の生の値 (Int / Bool / Trigger も float)。Editor 表示用。
	const std::vector<float>& ParameterValues() const { return m_values; }
	bool SetParameterValue(size_t index, float value);

	// ---- 再生 -----------------------------------------------------------
	void Update(float deltaSeconds);
	// State を即座に / Crossfade で再生する (Transition 条件を無視)。
	bool Play(std::string_view state, int32_t layer = 0, float normalizedTime = 0.0f);
	bool CrossFade(std::string_view state, float durationSeconds, int32_t layer = 0, float normalizedTime = 0.0f);
	bool SetLayerWeight(int32_t layer, float weight);
	float GetLayerWeight(int32_t layer) const;

	// ---- 出力 / 状態 ----------------------------------------------------
	const std::vector<LayerOutput>& Output() const { return m_output; }
	// 直前の Update で発火した Event / 開始した Transition。
	const std::vector<FiredEvent>& Events() const { return m_events; }
	const std::vector<TransitionRecord>& StartedTransitions() const { return m_startedTransitions; }

	int32_t LayerCount() const { return static_cast<int32_t>(m_layers.size()); }
	// 主 State (遷移中は遷移先)。
	int32_t CurrentStateIndex(int32_t layer) const;
	std::string_view CurrentStateName(int32_t layer) const;
	// 遷移中なら遷移元 State 名 (空 = 遷移中でない)。
	std::string_view TransitionSourceName(int32_t layer) const;
	bool IsInTransition(int32_t layer) const;
	// 0..1 (遷移中でなければ 0)。
	float TransitionProgress(int32_t layer) const;
	// 遷移中の Transition の asset index (-1 = 遷移中でない / Play・CrossFade による遷移)。
	int32_t ActiveTransitionIndex(int32_t layer) const;
	float CurrentNormalizedTime(int32_t layer) const;
	// State の重み (Crossfade 込み、Layer 重みは含まない)。
	float StateWeight(int32_t layer, int32_t state) const;
	uint64_t EventSequence() const { return m_eventSequence; }

	// ---- Blend Tree の重み (Test から直接使う) ----------------------------
	// thresholds は任意順。out は thresholds と同じ並び。
	static void BlendWeights1D(const std::vector<float>& thresholds, float value, std::vector<float>& out);
	// Freeform Directional (Gradient Band Interpolation、極座標)。positions は (x, y)。
	static void BlendWeights2DFreeformDirectional(
		const std::vector<std::pair<float, float>>& positions, float x, float y, std::vector<float>& out);

private:
	struct ActiveState {
		int32_t state = -1;
		float normalized = 0.0f;
		float previousNormalized = 0.0f;
		// 遷移開始時点で固定した重み (主 State 以外)。
		float fade = 1.0f;
		bool entered = true;
	};

	struct LayerRuntime {
		// 末尾が主 State。
		std::vector<ActiveState> active;
		int32_t transition = -1;
		bool transitioning = false;
		float elapsed = 0.0f;
		float duration = 0.0f;
		int32_t sourceState = -1;
		float weight = 1.0f;
	};

	int FindParameterIndex(std::string_view name) const;
	bool EvaluateConditions(const Transition& transition) const;
	bool CheckExitTime(const Transition& transition, const ActiveState* state, bool loop) const;
	void ConsumeTriggers(const Transition& transition);
	float MotionDuration(const State& state) const;
	void MotionWeights(const State& state, std::vector<float>& weights) const;
	float StateSpeed(const State& state) const;
	const ActiveState* FindActive(const LayerRuntime& runtime, int32_t state) const;
	void StartTransition(int32_t layerIndex, int32_t destination, float duration, float offset, int32_t transitionIndex,
		bool fromAnyState);
	void EnterImmediately(int32_t layerIndex, int32_t state, float normalizedTime);
	float EffectiveWeight(const LayerRuntime& runtime, size_t activeIndex) const;
	void AdvanceLayer(int32_t layerIndex, float deltaSeconds);
	void FollowTimeParameter(int32_t layerIndex);
	void EvaluateTransitions(int32_t layerIndex);
	void FireEvents(int32_t layerIndex);
	void BuildOutput(int32_t layerIndex);
	ClipInfo QueryClip(const std::string& clip) const;

	ControllerAsset m_asset;
	ClipInfoFunction m_clipInfo;
	std::vector<float> m_values;
	std::vector<LayerRuntime> m_layers;
	std::vector<LayerOutput> m_output;
	std::vector<FiredEvent> m_events;
	std::vector<TransitionRecord> m_startedTransitions;
	uint64_t m_eventSequence = 0;
	bool m_initialized = false;
};

} // namespace animator
