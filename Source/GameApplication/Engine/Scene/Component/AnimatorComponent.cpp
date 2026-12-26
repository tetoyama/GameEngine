// =======================================================================
//
// AnimatorComponent.cpp
//
// =======================================================================
#include "Component/AnimatorComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>

#include <DirectXMath.h>

#include "Backends/PhysX/PxPhysicsAPI.h"
#include "Component/entityNameComponent.h"
#include "DebugTools/DebugSystem.h"
#include "Editor/UI/AnimatorEditorPanel.h"
#include "Project/ProjectAssetPaths.h"
#include "Registry/componentRegistry.h"
#include "SceneManager.h"
#include "System/Animation/AnimatorControllerYaml.h"
#include "System/Render/Animation/AnimationPoseEvaluator.h"

namespace {

constexpr const char* kDefaultRootMotionBone = "mixamorig:Hips";

void CollectClips(const animator::ControllerAsset& asset, std::vector<std::string>& clips){
	auto add = [&](const std::string& clip){
		if(!clip.empty() && std::find(clips.begin(), clips.end(), clip) == clips.end()) clips.push_back(clip);
	};
	for(const animator::Layer& layer : asset.layers){
		for(const animator::State& state : layer.states){
			add(state.motion.clip);
			for(const animator::BlendChild& child : state.motion.children) add(child.clip);
		}
	}
}

void MarkSubtree(const ModelData& model, const aiNode* node, std::vector<float>& mask){
	if(!node) return;
	const auto found = model.m_BoneIndexMap.find(node->mName.C_Str());
	if(found != model.m_BoneIndexMap.end() && found->second < mask.size()) mask[found->second] = 1.0f;
	for(uint32_t i = 0; i < node->mNumChildren; ++i) MarkSubtree(model, node->mChildren[i], mask);
}

// Bone 名 (とその子孫) から Bone Index ごとの重み。FBX Pivot の補助 Node (<bone>_$AssimpFbx$_*) も含める
// (Clip の Channel がそちらに付いていることがあるため)。
std::vector<float> BuildBoneMask(const ModelData& model, const std::vector<std::string>& bones){
	std::vector<float> mask;
	if(bones.empty() || !model.AiScene) return mask;
	mask.assign(model.m_Bones.size(), 0.0f);
	for(const std::string& bone : bones){
		MarkSubtree(model, AnimationPoseEvaluator::FindNodeByName(model.AiScene->mRootNode, bone), mask);
		const std::string helperPrefix = bone + "_$AssimpFbx$_";
		for(const auto& [name, index] : model.m_BoneIndexMap){
			if(index < mask.size() && name.rfind(helperPrefix, 0) == 0) mask[index] = 1.0f;
		}
	}
	return mask;
}

const aiNodeAnim* FindChannel(const aiAnimation* animation, const std::string& node){
	if(!animation) return nullptr;
	for(uint32_t c = 0; c < animation->mNumChannels; ++c){
		const aiNodeAnim* channel = animation->mChannels[c];
		if(channel && node == channel->mNodeName.C_Str()) return channel;
	}
	return nullptr;
}

AnimatorComponent* FindAnimator(void* owner, Entity entity){
	auto* context = static_cast<SceneContext*>(owner);
	if(!context || !context->component || !entity) return nullptr;
	return context->component->GetComponent<AnimatorComponent>(entity);
}

uint8_t ScriptSetFloat(void* owner, Entity entity, const char* name, float value){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	return animator && name && animator->SetFloat(name, value) ? 1 : 0;
}
uint8_t ScriptSetInt(void* owner, Entity entity, const char* name, int32_t value){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	return animator && name && animator->SetInt(name, value) ? 1 : 0;
}
uint8_t ScriptSetBool(void* owner, Entity entity, const char* name, uint8_t value){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	return animator && name && animator->SetBool(name, value != 0) ? 1 : 0;
}
uint8_t ScriptSetTrigger(void* owner, Entity entity, const char* name){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	return animator && name && animator->SetTrigger(name) ? 1 : 0;
}
uint8_t ScriptResetTrigger(void* owner, Entity entity, const char* name){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	return animator && name && animator->ResetTrigger(name) ? 1 : 0;
}
uint8_t ScriptGetParameter(void* owner, Entity entity, const char* name, float* value){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	if(!animator || !name || !animator->GetRuntime().HasParameter(name)) return 0;
	if(value) *value = animator->GetFloat(name);
	return 1;
}
size_t ScriptGetCurrentState(void* owner, Entity entity, int32_t layer, char* buffer, size_t size){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	if(!animator || !buffer || size == 0) return 0;
	const std::string_view state = animator->GetCurrentStateName(layer);
	const size_t length = (std::min)(state.size(), size - 1);
	std::memcpy(buffer, state.data(), length);
	buffer[length] = '\0';
	return length;
}
uint8_t ScriptGetTransition(void* owner, Entity entity, int32_t layer, float* progress, float* normalizedTime){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	if(!animator) return 0;
	if(progress) *progress = animator->GetTransitionProgress(layer);
	if(normalizedTime) *normalizedTime = animator->GetNormalizedTime(layer);
	return animator->IsInTransition(layer) ? 1 : 0;
}
uint8_t ScriptPollEvent(void* owner, Entity entity, uint64_t after, ScriptAnimationEventData* out){
	AnimatorComponent* animator = FindAnimator(owner, entity);
	const AnimationEventInfo* event = animator ? animator->FindEventAfter(after) : nullptr;
	if(!event || !out) return 0;
	out->sequence = event->sequence;
	out->layer = event->layer;
	out->name = event->name.c_str();
	out->state = event->state.c_str();
	out->floatValue = event->floatValue;
	out->intValue = event->intValue;
	out->stringValue = event->stringValue.c_str();
	out->normalizedTime = event->normalizedTime;
	return 1;
}

} // namespace

ScriptAnimatorAPI AnimatorComponent::MakeScriptAPI(SceneContext* context){
	ScriptAnimatorAPI api;
	api.owner = context;
	api.setFloat = &ScriptSetFloat;
	api.setInt = &ScriptSetInt;
	api.setBool = &ScriptSetBool;
	api.setTrigger = &ScriptSetTrigger;
	api.resetTrigger = &ScriptResetTrigger;
	api.getParameter = &ScriptGetParameter;
	api.getCurrentState = &ScriptGetCurrentState;
	api.getTransition = &ScriptGetTransition;
	api.pollEvent = &ScriptPollEvent;
	return api;
}

// ---------------------------------------------------------------- serialization / inspector

YAML::Node AnimatorComponent::encode(){
	YAML::Node node;
	ENCODE_FIELDS(node);
	return node;
}

bool AnimatorComponent::decode(SceneContext*, const YAML::Node& node){
	DECODE_FIELDS(node);
	return true;
}

void AnimatorComponent::inspector(SceneContext* context){
	ImGui::TextUnformatted("Animator");
	INSPECTOR_FIELDS();
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
			const char* dropped = static_cast<const char*>(payload->Data);
			if(dropped) controller = dropped;
		}
		ImGui::EndDragDropTarget();
	}
	if(ImGui::Button("Open Animator Editor")){
		AnimatorEditorPanel::Open(controller, context, m_ref.GetEntityID());
	}
	if(!m_ready){
		ImGui::TextDisabled(IsInitialized() ? (m_assetFailed ? "Controller failed to load (see log)" : "Waiting for model...")
			: "Runs in Play mode");
		return;
	}
	ImGui::Text("Time %.2f s", m_time);
	for(int32_t layer = 0; layer < m_runtime.LayerCount(); ++layer){
		const std::string state(m_runtime.CurrentStateName(layer));
		ImGui::Text("[%s] %s  %.2f", m_runtime.Asset().layers[layer].name.c_str(), state.c_str(),
			m_runtime.CurrentNormalizedTime(layer));
		if(m_runtime.IsInTransition(layer)){
			const std::string source(m_runtime.TransitionSourceName(layer));
			ImGui::ProgressBar(m_runtime.TransitionProgress(layer), ImVec2(-1.0f, 0.0f),
				(source + " -> " + state).c_str());
		}
	}
	const auto& parameters = m_runtime.Asset().parameters;
	for(size_t index = 0; index < parameters.size(); ++index){
		float value = m_runtime.ParameterValues()[index];
		ImGui::PushID(static_cast<int>(index));
		switch(parameters[index].type){
		case animator::ParameterType::Float:
			if(ImGui::DragFloat(parameters[index].name.c_str(), &value, 0.01f)) m_runtime.SetParameterValue(index, value);
			break;
		case animator::ParameterType::Int: {
			int integer = static_cast<int>(value);
			if(ImGui::DragInt(parameters[index].name.c_str(), &integer)) m_runtime.SetParameterValue(index, static_cast<float>(integer));
			break;
		}
		case animator::ParameterType::Bool: {
			bool flag = value != 0.0f;
			if(ImGui::Checkbox(parameters[index].name.c_str(), &flag)) m_runtime.SetParameterValue(index, flag ? 1.0f : 0.0f);
			break;
		}
		case animator::ParameterType::Trigger:
			if(ImGui::Button(parameters[index].name.c_str())) m_runtime.SetParameterValue(index, 1.0f);
			ImGui::SameLine();
			ImGui::TextDisabled(value != 0.0f ? "(set)" : "(trigger)");
			break;
		}
		ImGui::PopID();
	}
}

// ---------------------------------------------------------------- lifecycle

void AnimatorComponent::OnStart(){
	SetExecutionOrder(SystemTaskDomain::Fixed, SystemPhase::Late, 0);
	m_model = GetComponentRef<ModelRendererComponent>();
	m_transform = GetComponentRef<TransformComponent>();
	m_collider = GetComponentRef<ColliderComponent>();
	m_ready = false;
	m_assetFailed = false;
	m_reloadRequested = false;
	m_time = 0.0f;
	m_rootMotionDistance = 0.0f;
	m_nextRootMotionLog = 0.5f;
	m_lastRootMotion = Vector3(0.0f, 0.0f, 0.0f);
	m_recentEvents.clear();
}

void AnimatorComponent::OnStop(){
	ResetRendererOutput();
	m_ready = false;
	m_pending.clear();
}

void AnimatorComponent::ResetRendererOutput(){
	if(auto* renderer = m_model.TryGet()){
		renderer->animatorDriven = false;
		renderer->animatorLayers.clear();
		renderer->rootMotionLockBone = -1;
	}
}

bool AnimatorComponent::LoadAsset(animator::ControllerAsset& out){
	if(controller.empty()){
		if(!m_assetFailed) LogProblem(EntityLabel() + " has no controller");
		return false;
	}
	m_resolvedPath = project::ResolveAssetPathWithFallback(controller);
	std::string error;
	const std::filesystem::path assetPath(std::u8string(reinterpret_cast<const char8_t*>(m_resolvedPath.data()), m_resolvedPath.size()));
	if(!animator::LoadAnimatorFile(assetPath, out, &error)){
		if(!m_assetFailed) LogProblem(EntityLabel() + " failed to load controller: " + error);
		return false;
	}
	const std::string problems = animator::ValidateAnimator(out);
	if(!problems.empty()) LogProblem(EntityLabel() + " controller warnings: " + problems);
	return true;
}

bool AnimatorComponent::TryInitialize(){
	auto* renderer = m_model.TryGet();
	if(!renderer || !renderer->model || !renderer->model->AiScene) return false;
	animator::ControllerAsset asset;
	if(!LoadAsset(asset)){
		m_assetFailed = true;
		return false;
	}
	ModelData& data = *renderer->model;

	// 前の Runtime の Parameter 値を名前で引き継ぐ (Editor からの Reload)。
	std::vector<std::pair<std::string, float>> previousValues;
	if(m_runtime.IsInitialized()){
		for(size_t index = 0; index < m_runtime.Asset().parameters.size(); ++index){
			previousValues.emplace_back(m_runtime.Asset().parameters[index].name, m_runtime.ParameterValues()[index]);
		}
	}

	m_clips.clear();
	std::vector<std::string> clips;
	CollectClips(asset, clips);
	for(const std::string& clip : clips){
		ClipEntry entry;
		entry.key = data.AcquireAnimationClip(clip.c_str());
		const auto found = entry.key.empty() ? data.m_Animation.end() : data.m_Animation.find(entry.key);
		if(found != data.m_Animation.end() && found->second.Animation){
			entry.animation = found->second.Animation;
			entry.ticksPerSecond = entry.animation->mTicksPerSecond > 0.0
				? static_cast<float>(entry.animation->mTicksPerSecond) : 60.0f;
			entry.durationSeconds = static_cast<float>(entry.animation->mDuration) / entry.ticksPerSecond;
		} else {
			LogProblem(EntityLabel() + " clip not found: " + clip);
		}
		m_clips.emplace(clip, std::move(entry));
	}

	std::string error;
	if(!m_runtime.Initialize(asset, [this](const std::string& clip){
		animator::ClipInfo info;
		const auto found = m_clips.find(clip);
		if(found != m_clips.end() && found->second.animation){
			info.durationSeconds = found->second.durationSeconds;
			info.valid = info.durationSeconds > 0.0f;
		}
		return info;
	}, &error)){
		LogProblem(EntityLabel() + " controller error: " + error);
		m_assetFailed = true;
		return false;
	}
	for(const auto& [name, value] : previousValues){
		for(size_t index = 0; index < asset.parameters.size(); ++index){
			if(asset.parameters[index].name == name &&
				asset.parameters[index].type != animator::ParameterType::Trigger){
				m_runtime.SetParameterValue(index, value);
			}
		}
	}

	m_layerMasks.clear();
	for(const animator::Layer& layer : asset.layers) m_layerMasks.push_back(BuildBoneMask(data, layer.mask));

	// Root Motion Node: Bone 本体を優先し、無ければ FBX Pivot の Translation 補助 Node。
	// (別 File の Clip は Pivot を保持しない Import なので Channel は Bone 本体に付く。Channel 検索は両方の名前を試す。)
	m_rootMotionBone = -1;
	m_rootMotionNode.clear();
	m_rootMotionNodeAlternate.clear();
	if(asset.applyRootMotion){
		const std::string bone = asset.rootMotionBone.empty() ? std::string(kDefaultRootMotionBone) : asset.rootMotionBone;
		const std::string helper = bone + "_$AssimpFbx$_Translation";
		for(const std::string& candidate : {bone, helper}){
			const auto found = data.m_BoneIndexMap.find(candidate);
			if(found != data.m_BoneIndexMap.end()){
				m_rootMotionNode = candidate;
				m_rootMotionBone = static_cast<int32_t>(found->second);
				break;
			}
		}
		m_rootMotionNodeAlternate = m_rootMotionNode == bone ? helper : bone;
		if(m_rootMotionBone < 0){
			LogProblem(EntityLabel() + " root motion bone not found: " + bone);
		} else {
			const aiMatrix4x4 chain = AnimationPoseEvaluator::BindParentChain(data, static_cast<size_t>(m_rootMotionBone));
			const aiMatrix3x3 linear(chain);
			const float values[9] = {linear.a1, linear.a2, linear.a3, linear.b1, linear.b2, linear.b3, linear.c1, linear.c2, linear.c3};
			std::copy(values, values + 9, m_rootChain);
			if(logActivity){
				int withChannel = 0;
				for(const auto& [name, entry] : m_clips) if(FindRootChannel(entry.animation)) ++withChannel;
				Log("[animator] " + EntityLabel() + " root motion node=" + m_rootMotionNode +
					" clips with channel=" + std::to_string(withChannel) + "/" + std::to_string(m_clips.size()));
			}
		}
	}

	m_ready = true;
	m_assetFailed = false;
	ApplyPending();
	if(logActivity){
		std::string states;
		for(int32_t layer = 0; layer < m_runtime.LayerCount(); ++layer){
			if(layer > 0) states += " ";
			states += std::string(m_runtime.CurrentStateName(layer));
		}
		char line[160];
		std::snprintf(line, sizeof(line), " t=%.2f ready layers=%d parameters=%d clips=%d state=",
			m_time, m_runtime.LayerCount(), static_cast<int>(asset.parameters.size()), static_cast<int>(m_clips.size()));
		Log("[animator] " + EntityLabel() + line + states);
	}
	WriteRendererOutput(*renderer);
	return true;
}

void AnimatorComponent::ApplyPending(){
	for(const Pending& pending : m_pending){
		switch(pending.op){
		case PendingOp::Float: m_runtime.SetFloat(pending.name, pending.value); break;
		case PendingOp::Int: m_runtime.SetInt(pending.name, static_cast<int32_t>(pending.value)); break;
		case PendingOp::Bool: m_runtime.SetBool(pending.name, pending.value != 0.0f); break;
		case PendingOp::Trigger: m_runtime.SetTrigger(pending.name); break;
		case PendingOp::ResetTrigger: m_runtime.ResetTrigger(pending.name); break;
		case PendingOp::Play: m_runtime.Play(pending.name, pending.layer, pending.value); break;
		case PendingOp::CrossFade: m_runtime.CrossFade(pending.name, pending.extra, pending.layer, pending.value); break;
		case PendingOp::LayerWeight: m_runtime.SetLayerWeight(pending.layer, pending.value); break;
		}
	}
	m_pending.clear();
}

void AnimatorComponent::OnFixedUpdate(float dt){
	// 経過時間は Model の読み込み待ちの間も進める (同じ Entity の他 Script の Step 数と揃える)。
	m_time += dt;
	if(m_reloadRequested && m_ready){
		m_reloadRequested = false;
		m_ready = false;
		m_assetFailed = false;
	}
	if(!m_ready){
		if(m_assetFailed) return;
		if(!TryInitialize()) return;
	}
	auto* renderer = m_model.TryGet();
	if(!renderer || !renderer->model) return;

	const float step = (std::max)(0.0f, dt) * (std::max)(0.0f, playbackSpeed);
	m_runtime.Update(step);
	LogTransitions();
	WriteRendererOutput(*renderer);
	ApplyRootMotion(dt);
	PublishEvents();
}

// ---------------------------------------------------------------- output

void AnimatorComponent::WriteRendererOutput(ModelRendererComponent& renderer){
	const auto& output = m_runtime.Output();
	renderer.animatorDriven = true;
	renderer.animationTime = 0.0f;
	auto toBlends = [this](const animator::LayerOutput& layer, std::vector<AnimationBlend>& blends){
		blends.clear();
		for(const animator::ClipSample& sample : layer.clips){
			if(!sample.valid || sample.weight <= 0.0f) continue;
			const auto found = m_clips.find(sample.clip);
			if(found == m_clips.end() || found->second.key.empty()) continue;
			// 時刻は Animator が決めるので、Clip 内 Tick を animationStartTime に入れ、ループは Animator 側で折り返し済み。
			blends.push_back({found->second.key, sample.weight, sample.time * found->second.ticksPerSecond, false});
		}
	};
	if(!output.empty()) toBlends(output[0], renderer.blendedAnimations);
	else renderer.blendedAnimations.clear();
	const size_t extra = output.size() > 1 ? output.size() - 1 : 0;
	renderer.animatorLayers.resize(extra);
	for(size_t index = 0; index < extra; ++index){
		AnimationLayerBlend& layer = renderer.animatorLayers[index];
		toBlends(output[index + 1], layer.blends);
		layer.weight = output[index + 1].weight;
		layer.additive = output[index + 1].blending == animator::LayerBlending::Additive;
		layer.boneMask = index + 1 < m_layerMasks.size() ? m_layerMasks[index + 1] : std::vector<float>{};
	}
	renderer.rootMotionLockBone = m_runtime.Asset().applyRootMotion ? m_rootMotionBone : -1;
}

const aiNodeAnim* AnimatorComponent::FindRootChannel(const aiAnimation* animation) const{
	if(const aiNodeAnim* channel = FindChannel(animation, m_rootMotionNode)) return channel;
	return m_rootMotionNodeAlternate.empty() ? nullptr : FindChannel(animation, m_rootMotionNodeAlternate);
}

void AnimatorComponent::ApplyRootMotion(float dt){
	m_lastRootMotion = Vector3(0.0f, 0.0f, 0.0f);
	if(!m_runtime.Asset().applyRootMotion || m_rootMotionBone < 0 || m_runtime.Output().empty()) return;
	aiVector3D local(0.0f, 0.0f, 0.0f);
	float totalWeight = 0.0f;
	for(const animator::ClipSample& sample : m_runtime.Output()[0].clips){
		if(!sample.valid || sample.weight <= 0.0f) continue;
		const auto found = m_clips.find(sample.clip);
		if(found == m_clips.end()) continue;
		const aiNodeAnim* channel = FindRootChannel(found->second.animation);
		totalWeight += sample.weight;
		if(!channel) continue;
		const float tps = found->second.ticksPerSecond;
		auto at = [&](float seconds){ return AnimationPoseEvaluator::Position(seconds * tps, channel); };
		aiVector3D delta;
		if(sample.wraps <= 0){
			delta = at(sample.time) - at(sample.previousTime);
		} else {
			const aiVector3D start = at(0.0f);
			const aiVector3D end = at(sample.duration);
			delta = (end - at(sample.previousTime)) + (end - start) * static_cast<float>(sample.wraps - 1) + (at(sample.time) - start);
		}
		local += delta * sample.weight;
	}
	if(totalWeight <= 0.0f) return;
	local /= totalWeight;
	const aiMatrix3x3 chain(m_rootChain[0], m_rootChain[1], m_rootChain[2], m_rootChain[3], m_rootChain[4], m_rootChain[5],
		m_rootChain[6], m_rootChain[7], m_rootChain[8]);
	const aiVector3D model = chain * local;

	auto* transform = m_transform.TryGet();
	if(!transform) return;
	using namespace DirectX;
	const XMVECTOR scaled = XMVectorSet(model.x * transform->scale.x, model.y * transform->scale.y, model.z * transform->scale.z, 0.0f);
	const XMVECTOR rotated = XMVector3Rotate(scaled, transform->rotationVector());
	XMFLOAT3 world;
	XMStoreFloat3(&world, rotated);
	const Vector3 horizontal(world.x, 0.0f, world.z);
	m_lastRootMotion = horizontal;
	m_rootMotionDistance += horizontal.length();

	ColliderComponent* collider = m_collider.TryGet();
	physx::PxRigidDynamic* rigid = collider ? collider->pRigidbodyDynamic : nullptr;
	if(rigid && dt > 0.0f){
		const physx::PxVec3 velocity = rigid->getLinearVelocity();
		rigid->setLinearVelocity(physx::PxVec3(horizontal.x / dt, velocity.y, horizontal.z / dt));
		rigid->wakeUp();
	} else {
		transform->position += horizontal;
	}
	if(logActivity && m_time + 1.0e-4f >= m_nextRootMotionLog){
		m_nextRootMotionLog += 0.5f;
		char line[192];
		std::snprintf(line, sizeof(line), " t=%.2f rootmotion distance=%.3f pos=(%.2f %.2f %.2f)",
			m_time, m_rootMotionDistance, transform->position.x, transform->position.y, transform->position.z);
		Log("[animator] " + EntityLabel() + line);
	}
}

void AnimatorComponent::LogTransitions(){
	if(!logActivity) return;
	for(const animator::TransitionRecord& record : m_runtime.StartedTransitions()){
		char line[64];
		std::snprintf(line, sizeof(line), " t=%.2f layer=%d transition ", m_time, record.layer);
		Log("[animator] " + EntityLabel() + line + (record.fromAnyState ? std::string("AnyState(") + record.from + ")" : record.from) +
			" -> " + record.to + (record.interrupted ? " interrupted" : ""));
	}
}

void AnimatorComponent::PublishEvents(){
	const auto& fired = m_runtime.Events();
	if(fired.empty()) return;
	std::vector<CustomScriptComponent*> scripts;
	SceneContext* context = m_ref.GetScene();
	if(context && context->component){
		const Entity self = m_ref.GetEntityID();
		for(auto& [owner, script] : context->component->GetAllBaseComponents<CustomScriptComponent>()){
			if(owner == self && script && script != this && script->IsInitialized()) scripts.push_back(script);
		}
	}
	for(const animator::FiredEvent& event : fired){
		AnimationEventInfo info;
		info.sequence = event.sequence;
		info.layer = event.layer;
		info.name = event.event.name;
		info.state = event.state;
		info.floatValue = event.event.floatValue;
		info.intValue = event.event.intValue;
		info.stringValue = event.event.stringValue;
		info.normalizedTime = event.normalizedTime;
		if(logActivity){
			char line[96];
			std::snprintf(line, sizeof(line), " t=%.2f layer=%d event ", m_time, event.layer);
			Log("[animator] " + EntityLabel() + line + info.name + " state=" + info.state);
		}
		m_recentEvents.push_back(info);
		while(m_recentEvents.size() > kEventHistory) m_recentEvents.pop_front();
		for(CustomScriptComponent* script : scripts) script->AnimationEvent(info);
	}
}

const AnimationEventInfo* AnimatorComponent::FindEventAfter(uint64_t after) const {
	for(const AnimationEventInfo& event : m_recentEvents){
		if(event.sequence > after) return &event;
	}
	return nullptr;
}

void AnimatorComponent::Log(const std::string& message) const {
	SceneContext* context = m_ref.GetScene();
	if(!context || !context->manager || !context->manager->debug) return;
	context->manager->debug->LOG_INFO(message);
}

void AnimatorComponent::LogProblem(const std::string& message) const {
	SceneContext* context = m_ref.GetScene();
	if(!context || !context->manager || !context->manager->debug) return;
	context->manager->debug->LOG_WARNING("[animator] " + message);
}

std::string AnimatorComponent::EntityLabel() const {
	SceneContext* context = m_ref.GetScene();
	if(context && context->component){
		if(const NameComponent* name = context->component->GetComponent<NameComponent>(m_ref.GetEntityID())){
			if(!name->name.empty()) return "'" + name->name + "'";
		}
	}
	return "entity " + std::to_string(m_ref.GetEntityID().GetIndex());
}

// ---------------------------------------------------------------- script API

bool AnimatorComponent::SetFloat(std::string_view name, float value){
	if(!m_ready){ m_pending.push_back({PendingOp::Float, std::string(name), value}); return true; }
	return m_runtime.SetFloat(name, value);
}

bool AnimatorComponent::SetInt(std::string_view name, int32_t value){
	if(!m_ready){ m_pending.push_back({PendingOp::Int, std::string(name), static_cast<float>(value)}); return true; }
	return m_runtime.SetInt(name, value);
}

bool AnimatorComponent::SetBool(std::string_view name, bool value){
	if(!m_ready){ m_pending.push_back({PendingOp::Bool, std::string(name), value ? 1.0f : 0.0f}); return true; }
	return m_runtime.SetBool(name, value);
}

bool AnimatorComponent::SetTrigger(std::string_view name){
	if(recordTriggers && recordedTriggers.size() < 16) recordedTriggers.emplace_back(name);
	if(!m_ready){ m_pending.push_back({PendingOp::Trigger, std::string(name)}); return true; }
	return m_runtime.SetTrigger(name);
}

bool AnimatorComponent::ResetTrigger(std::string_view name){
	if(!m_ready){ m_pending.push_back({PendingOp::ResetTrigger, std::string(name)}); return true; }
	return m_runtime.ResetTrigger(name);
}

float AnimatorComponent::GetFloat(std::string_view name) const { return m_runtime.GetFloat(name); }
int32_t AnimatorComponent::GetInt(std::string_view name) const { return m_runtime.GetInt(name); }
bool AnimatorComponent::GetBool(std::string_view name) const { return m_runtime.GetBool(name); }

bool AnimatorComponent::Play(std::string_view state, int32_t layer, float normalizedTime){
	if(!m_ready){ m_pending.push_back({PendingOp::Play, std::string(state), normalizedTime, layer}); return true; }
	return m_runtime.Play(state, layer, normalizedTime);
}

bool AnimatorComponent::CrossFade(std::string_view state, float durationSeconds, int32_t layer, float normalizedTime){
	if(!m_ready){
		m_pending.push_back({PendingOp::CrossFade, std::string(state), normalizedTime, layer, durationSeconds});
		return true;
	}
	return m_runtime.CrossFade(state, durationSeconds, layer, normalizedTime);
}

bool AnimatorComponent::SetLayerWeight(int32_t layer, float weight){
	if(!m_ready){ m_pending.push_back({PendingOp::LayerWeight, std::string(), weight, layer}); return true; }
	return m_runtime.SetLayerWeight(layer, weight);
}

std::string_view AnimatorComponent::GetCurrentStateName(int32_t layer) const {
	return m_ready ? m_runtime.CurrentStateName(layer) : std::string_view{};
}

bool AnimatorComponent::IsInTransition(int32_t layer) const {
	return m_ready && m_runtime.IsInTransition(layer);
}

float AnimatorComponent::GetTransitionProgress(int32_t layer) const {
	return m_ready ? m_runtime.TransitionProgress(layer) : 0.0f;
}

float AnimatorComponent::GetNormalizedTime(int32_t layer) const {
	return m_ready ? m_runtime.CurrentNormalizedTime(layer) : 0.0f;
}
