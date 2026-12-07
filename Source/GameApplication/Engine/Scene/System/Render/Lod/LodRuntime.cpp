// =======================================================================
//
// LodRuntime.cpp
//
// =======================================================================
#include "LodRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/CullingComponent.h"
#include "Scene/Component/LODGroupComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/componentRegistry.h"

namespace LodRuntime {
namespace {

void HashCombine(std::uint64_t& hash, std::uint64_t value) noexcept {
	hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
}

std::uint64_t FloatBits(float value) noexcept {
	std::uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return bits;
}

} // namespace

void Synchronize(SceneManager& sceneManager){
	State& state = Instance();
	state.groups.clear();
	state.members.clear();

	std::uint64_t hash = 1469598103934665603ull;
	HashCombine(hash, state.settings.enabled ? 1u : 0u);
	HashCombine(hash, FloatBits(state.settings.bias));
	HashCombine(hash, static_cast<std::uint64_t>(state.settings.forcedLevel + 1));

	for(auto& [name, scene] : sceneManager.GetActiveScenes()){
		(void)name;
		if(!scene) continue;
		SceneContext* context = scene->GetSceneContext();
		if(!context || !context->component || context->contextID == 0) continue;
		ComponentRegistry& components = *context->component;

		for(const Entity owner : components.FindEntitiesWithComponent<LODGroupComponent>()){
			LODGroupComponent* component = components.GetComponent<LODGroupComponent>(owner);
			if(!component) continue;
			if(component->levels.empty()){
				component->debugLevel = -1;
				continue;
			}

			GroupRecord record;
			record.sceneContextID = context->contextID;
			record.owner = owner;
			LodGroupParams& params = record.params;
			params.levelCount = static_cast<std::uint32_t>((std::min)(component->levels.size(), static_cast<std::size_t>(LodMaxLevels)));
			float previous = 3.0e38f;
			for(std::uint32_t level = 0; level < params.levelCount; ++level){
				// 閾値は降順に揃える (Inspector で逆転しても選択が壊れない)。
				const float threshold = (std::clamp)(component->levels[level].screenRelativeHeight, 0.0f, 1.0f);
				params.thresholds[level] = (std::min)(threshold, previous);
				previous = params.thresholds[level];
			}
			params.fadeWidth = (std::clamp)(component->fadeWidth, 0.0f, 1.0f);
			params.crossFade = component->crossFade;
			params.cullBelowLastLevel = component->cullBelowLastLevel;
			params.forcedLevel = component->previewLevel;

			// 中心とサイズ。
			const TransformComponent* transform = components.GetComponent<TransformComponent>(owner);
			DirectX::XMMATRIX world = DirectX::XMMatrixIdentity();
			if(transform) world = transform->CalculateWorldMatrix(transform, &components);
			DirectX::XMFLOAT3 center{};
			DirectX::XMStoreFloat3(&center, DirectX::XMVector3TransformCoord(
				DirectX::XMVectorSet(component->localCenter.x, component->localCenter.y, component->localCenter.z, 1.0f), world));

			float boundsMin[3] = {3.0e38f, 3.0e38f, 3.0e38f};
			float boundsMax[3] = {-3.0e38f, -3.0e38f, -3.0e38f};
			bool anyBounds = false;
			for(std::uint32_t level = 0; level < params.levelCount; ++level){
				for(const Entity renderer : component->levels[level].renderers){
					const CullingComponent* culling = components.GetComponent<CullingComponent>(renderer);
					if(!culling || !culling->boundsValid || !culling->worldBounds.IsValid()) continue;
					const float mins[3] = {culling->worldBounds.min.x, culling->worldBounds.min.y, culling->worldBounds.min.z};
					const float maxs[3] = {culling->worldBounds.max.x, culling->worldBounds.max.y, culling->worldBounds.max.z};
					for(int axis = 0; axis < 3; ++axis){
						boundsMin[axis] = (std::min)(boundsMin[axis], mins[axis]);
						boundsMax[axis] = (std::max)(boundsMax[axis], maxs[axis]);
					}
					anyBounds = true;
				}
			}
			if(anyBounds){
				for(int axis = 0; axis < 3; ++axis){
					record.boundsMin[axis] = boundsMin[axis];
					record.boundsMax[axis] = boundsMax[axis];
				}
				record.boundsValid = true;
			}

			if(component->size > 0.0f){
				// 明示サイズ: Entity の World スケールの最大軸を掛ける。
				DirectX::XMVECTOR scale{}, rotation{}, translation{};
				DirectX::XMMatrixDecompose(&scale, &rotation, &translation, world);
				DirectX::XMFLOAT3 s{};
				DirectX::XMStoreFloat3(&s, scale);
				params.size = component->size * (std::max)({std::fabs(s.x), std::fabs(s.y), std::fabs(s.z), 1.0e-4f});
				params.center[0] = center.x;
				params.center[1] = center.y;
				params.center[2] = center.z;
			}else if(anyBounds){
				// 自動: Bounds の最大辺 (Unity と同じく Bounds の大きさ)、中心は Bounds 中心。
				params.size = (std::max)({boundsMax[0] - boundsMin[0], boundsMax[1] - boundsMin[1], boundsMax[2] - boundsMin[2], 1.0e-3f});
				for(int axis = 0; axis < 3; ++axis){
					params.center[axis] = (boundsMin[axis] + boundsMax[axis]) * 0.5f;
				}
			}else{
				params.size = 1.0f;
				params.center[0] = center.x;
				params.center[1] = center.y;
				params.center[2] = center.z;
			}

			const std::uint32_t groupIndex = static_cast<std::uint32_t>(state.groups.size());
			for(std::uint32_t level = 0; level < params.levelCount; ++level){
				for(const Entity renderer : component->levels[level].renderers){
					if(renderer.GetIndex() == 0) continue;
					MemberRecord& member = state.members[MemberKey(context->contextID, renderer)];
					// 複数 Group に属する Renderer は最初の Group を使う。
					if(member.levelMask != 0 && member.groupIndex != groupIndex) continue;
					member.groupIndex = groupIndex;
					member.levelMask |= 1u << level;
					HashCombine(hash, renderer.GetPackedValue());
					HashCombine(hash, level);
				}
			}

			HashCombine(hash, context->contextID);
			HashCombine(hash, owner.GetPackedValue());
			HashCombine(hash, params.levelCount);
			for(std::uint32_t level = 0; level < params.levelCount; ++level) HashCombine(hash, FloatBits(params.thresholds[level]));
			HashCombine(hash, FloatBits(params.fadeWidth));
			HashCombine(hash, (params.crossFade ? 1u : 0u) | (params.cullBelowLastLevel ? 2u : 0u));
			HashCombine(hash, static_cast<std::uint64_t>(params.forcedLevel + 1));
			for(float value : params.center) HashCombine(hash, FloatBits(value));
			HashCombine(hash, FloatBits(params.size));

			// Editor 表示 (主 View 基準)。
			const LodSelection selection = LodMath::Select(params, state.mainView, state.settings);
			component->debugLevel = selection.level < params.levelCount ? static_cast<int>(selection.DominantLevel()) : -1;
			component->debugScreenHeight = selection.screenHeight;
			component->debugCoverage = selection.coverage;
			component->debugResolvedSize = params.size;

			state.groups.push_back(record);
		}
	}

	if(state.groups.empty()) hash = 0;
	if(hash != state.contentHash){
		state.contentHash = hash;
		++state.revision;
	}
}

} // namespace LodRuntime
