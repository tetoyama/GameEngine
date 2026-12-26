// =======================================================================
//
// AnimatorComponent.h
//
// ISSUE-060: `.animator` Asset (State Machine / Blend Tree / Layer / Event) を再生する Component。
// 同じ Entity の ModelRendererComponent に、Fixed Step ごとに Clip の重みと Clip 内時刻を書く
// (Base Layer は blendedAnimations、追加 Layer は animatorLayers)。Pose は従来どおり Render Worker が作る。
//
// - Play 中だけ動く (CustomScriptComponent の Fixed Update、SystemPhase::Late)。同じ Step で他の Script が
//   SetFloat / SetTrigger したものはその Step の判定に入る。
// - Animation Event は同じ Entity の CustomScriptComponent::OnAnimationEvent へ発火順に配る。
//   Script DLL からは IScriptComponent::PollAnimationEvent (直近 64 件の履歴)。
// - Root Motion (Asset の ApplyRootMotion): RootMotionBone の水平移動を Pose から抜き (Bind 位置に固定)、
//   同じ量を Entity の移動に回す。動的 Collider があれば水平速度として、無ければ Transform を直接動かす。
// - logActivity: 遷移・Event・Root Motion を "[animator] ..." でログへ出す (--play の検証用)。
//
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Component/CustomScriptComponent.h"
#include "Component/modelRendererComponent.h"
#include "Component/transformComponent.h"
#include "Component/ColliderComponent.h"
#include "System/Animation/AnimatorRuntime.h"
#include "System/Script/ScriptModuleAPI.h"

struct aiAnimation;

class AnimatorComponent : public CustomScriptComponent {
	BEGIN_REFLECT(AnimatorComponent)
		REFLECT_FIELD(std::string, controller, std::string(""))
		REFLECT_FIELD(float, playbackSpeed, 1.0f)
		REFLECT_FIELD(bool, logActivity, false)

public:
	static constexpr size_t kEventHistory = 64;

	YAML::Node encode() override;
	bool decode(SceneContext* context, const YAML::Node& node) override;
	void inspector(SceneContext* context) override;

	void OnStart() override;
	void OnFixedUpdate(float dt) override;
	void OnStop() override;

	// ---- Script API -----------------------------------------------------
	// Animator の準備 (Model と Clip の読み込み) 前に呼んだ Set 系は保留し、準備できた時に順に適用する。
	bool SetFloat(std::string_view name, float value);
	bool SetInt(std::string_view name, int32_t value);
	bool SetBool(std::string_view name, bool value);
	bool SetTrigger(std::string_view name);
	bool ResetTrigger(std::string_view name);
	float GetFloat(std::string_view name) const;
	int32_t GetInt(std::string_view name) const;
	bool GetBool(std::string_view name) const;
	bool Play(std::string_view state, int32_t layer = 0, float normalizedTime = 0.0f);
	bool CrossFade(std::string_view state, float durationSeconds, int32_t layer = 0, float normalizedTime = 0.0f);
	bool SetLayerWeight(int32_t layer, float weight);

	std::string_view GetCurrentStateName(int32_t layer = 0) const;
	bool IsInTransition(int32_t layer = 0) const;
	float GetTransitionProgress(int32_t layer = 0) const;
	float GetNormalizedTime(int32_t layer = 0) const;

	// 送る側 (NetworkSystem) が、この間に押された Trigger を集める。recordTriggers が true の間だけ溜まる。
	bool recordTriggers = false;
	std::vector<std::string> recordedTriggers;

	bool IsReady() const { return m_ready; }
	const animator::Runtime& GetRuntime() const { return m_runtime; }
	animator::Runtime& GetRuntime() { return m_runtime; }
	// Animator の経過時間 (Fixed Step の dt の合計、playbackSpeed を掛ける前)。
	float GetTime() const { return m_time; }
	const std::deque<AnimationEventInfo>& GetRecentEvents() const { return m_recentEvents; }
	// sequence > after の最も古い Event (無ければ nullptr)。
	const AnimationEventInfo* FindEventAfter(uint64_t after) const;
	// 直前の Step で Entity に加えた Root Motion (World 空間、水平) と累計距離。
	Vector3 GetLastRootMotion() const { return m_lastRootMotion; }
	float GetRootMotionDistance() const { return m_rootMotionDistance; }
	// controller の解決済みパス (Editor が同じ Asset を開いているかの判定用)。
	const std::string& GetResolvedControllerPath() const { return m_resolvedPath; }
	// Asset を読み直して Runtime を作り直す (Editor の保存後)。Parameter の値は名前が同じなら引き継ぐ。
	void RequestReload() { m_reloadRequested = true; }

	// Scene::Initialize が SceneContext::scriptAnimator に設定する C ABI (owner = SceneContext*)。
	static ScriptAnimatorAPI MakeScriptAPI(SceneContext* context);

private:
	struct ClipEntry {
		std::string key;
		const aiAnimation* animation = nullptr;
		float ticksPerSecond = 60.0f;
		float durationSeconds = 0.0f;
	};

	enum class PendingOp : uint8_t { Float, Int, Bool, Trigger, ResetTrigger, Play, CrossFade, LayerWeight };
	struct Pending {
		PendingOp op = PendingOp::Float;
		std::string name;
		float value = 0.0f;
		int32_t layer = 0;
		float extra = 0.0f;
	};

	bool LoadAsset(animator::ControllerAsset& out);
	bool TryInitialize();
	void ApplyPending();
	void WriteRendererOutput(ModelRendererComponent& renderer);
	void ApplyRootMotion(float dt);
	const aiNodeAnim* FindRootChannel(const aiAnimation* animation) const;
	void PublishEvents();
	void LogTransitions();
	void Log(const std::string& message) const;
	void LogProblem(const std::string& message) const;   // 設定や素材の不足。Warning で出す
	std::string EntityLabel() const;
	void ResetRendererOutput();

	animator::Runtime m_runtime;
	ComponentRef<ModelRendererComponent> m_model;
	ComponentRef<TransformComponent> m_transform;
	ComponentRef<ColliderComponent> m_collider;
	std::unordered_map<std::string, ClipEntry> m_clips;
	std::vector<std::vector<float>> m_layerMasks;
	std::vector<Pending> m_pending;
	std::deque<AnimationEventInfo> m_recentEvents;
	std::string m_resolvedPath;
	std::string m_rootMotionNode;
	std::string m_rootMotionNodeAlternate;
	int32_t m_rootMotionBone = -1;
	float m_rootChain[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
	Vector3 m_lastRootMotion = Vector3(0.0f, 0.0f, 0.0f);
	float m_rootMotionDistance = 0.0f;
	float m_nextRootMotionLog = 0.5f;
	float m_time = 0.0f;
	bool m_ready = false;
	bool m_assetFailed = false;
	bool m_reloadRequested = false;
};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<AnimatorComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Animation";
	desc.description = "Plays an .animator asset (state machine / blend tree / layers) on the entity's ModelRenderer.";
	desc.Annotate("controller", "Animator asset (.animator).").type = sc::FieldType::AssetRef;
	desc.Annotate("controller").assetKind = "animator";
	desc.Annotate("playbackSpeed", "Playback speed multiplier.");
	desc.Annotate("logActivity", "Log transitions, events and root motion as [animator] lines.");
}
