#include "FootIKSystem.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include <DirectXMath.h>

#include "DebugTools/debugSystem.h"
#include "Resources/Data/modelData.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/footIKComponent.h"
#include "Scene/Component/springBoneComponent.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Component/poseAdjustComponent.h"
#include "Scene/System/Animation/FootIKMath.h"
#include "Scene/System/Animation/PoseAdjust.h"
#include "Scene/System/Animation/SpringBone.h"
#include "Scene/System/Animation/PoseTransforms.h"
#include "Scene/System/Physic/physicSystem.h"
#include "Scene/System/Render/Animation/AnimationPoseEvaluator.h"

namespace {

using footik::V3;
using posetools::FromRowMajor;
using posetools::IndexOf;
using posetools::IsHelper;
using posetools::Move;
using posetools::ParentBone;
using Foot = FootIKComponent::Foot;

const aiNode* FirstChildBone(const aiNode* node){
	for(unsigned int i = 0; node && i < node->mNumChildren; ++i){
		const aiNode* child = node->mChildren[i];
		if(!IsHelper(child)) return child;
		if(const aiNode* below = FirstChildBone(child)) return below;
	}
	return nullptr;
}


// 足首らしい名前 (LeftFoot, foot_l, L_Ankle, Foot.L ...)。IK 用の制御骨やつま先は除く。
bool IsAnkleName(std::string name, bool left){
	for(char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	const size_t space = name.rfind(':');
	if(space != std::string::npos) name.erase(0, space + 1);
	if(name.find("ik") != std::string::npos || name.find("toe") != std::string::npos || name.find("_end") != std::string::npos) return false;
	size_t part = name.find("foot");
	size_t length = 4;
	if(part == std::string::npos){ part = name.find("ankle"); length = 5; }
	if(part == std::string::npos) return false;
	if(name.find(left ? "left" : "right") != std::string::npos) return true;
	if(name.find(left ? "right" : "left") != std::string::npos) return false;
	const std::string rest = name.substr(0, part) + "|" + name.substr(part + length);
	const char side = left ? 'l' : 'r';
	for(size_t i = 0; i < rest.size(); ++i){
		const auto letter = [&](size_t at){ return at < rest.size() && std::isalpha(static_cast<unsigned char>(rest[at])); };
		if(rest[i] == side && !letter(i + 1) && (i == 0 || !letter(i - 1))) return true;
	}
	return false;
}
const aiNode* FindAnkle(const aiNode* node, bool left){
	if(!node) return nullptr;
	if(!IsHelper(node) && IsAnkleName(node->mName.C_Str(), left)) return node;
	for(unsigned int i = 0; i < node->mNumChildren; ++i) if(const aiNode* found = FindAnkle(node->mChildren[i], left)) return found;
	return nullptr;
}

void MarkRegions(const ModelData& model, const aiNode* node, uint8_t region, FootIKComponent& ik){
	const int index = IndexOf(model, node);
	for(int side = 0; side < 2; ++side){
		const Foot& foot = ik.feet[side];
		if(foot.ankle < 0 || index < 0) continue;
		const uint8_t first = static_cast<uint8_t>(side * 3);
		if(index == foot.hip) region = first + 1;
		if(index == foot.knee) region = first + 2;
		if(index == foot.ankle) region = first + 3;
	}
	if(index >= 0 && static_cast<size_t>(index) < ik.regions.size()) ik.regions[index] = region;
	for(unsigned int i = 0; i < node->mNumChildren; ++i) MarkRegions(model, node->mChildren[i], region, ik);
}

// 足に付いて動く頂点のうち、外側の物だけを覚える。どう傾いても、床に一番近いのはこのどれか。
void FindSoles(const ModelData& model, FootIKComponent& ik){
	if(!model.m_DeformVertex) return;
	for(int side = 0; side < 2; ++side){
		Foot& foot = ik.feet[side];
		if(foot.ankle < 0) continue;
		Foot::Sole best[26];
		float furthest[26];
		std::fill(std::begin(furthest), std::end(furthest), -1.0e30f);
		for(unsigned int m = 0; m < model.AiScene->mNumMeshes; ++m){
			const aiMesh* mesh = model.AiScene->mMeshes[m];
			const auto& deform = model.m_DeformVertex[m];
			if(!mesh || deform.size() < mesh->mNumVertices) continue;
			for(unsigned int v = 0; v < mesh->mNumVertices; ++v){
				int bone = -1;
				for(int i = 0; i < 4; ++i) if(deform[v].BoneWeight[i] > 0.6f) bone = static_cast<int>(deform[v].BoneIndex[i]);
				if(bone < 0 || static_cast<size_t>(bone) >= ik.regions.size() || ik.regions[bone] != side * 3 + 3) continue;
				const aiVector3D& p = mesh->mVertices[v];
				int way = 0;
				for(int x = -1; x <= 1; ++x) for(int y = -1; y <= 1; ++y) for(int z = -1; z <= 1; ++z){
					if(!x && !y && !z) continue;
					const float along = (p.x * x + p.y * y + p.z * z) / std::sqrt(static_cast<float>(x * x + y * y + z * z));
					if(along > furthest[way]){ furthest[way] = along; best[way] = { bone, { p.x, p.y, p.z } }; }
					++way;
				}
			}
		}
		for(const Foot::Sole& point : best){
			const bool known = std::any_of(foot.sole.begin(), foot.sole.end(), [&](const Foot::Sole& other){ return std::equal(point.at, point.at + 3, other.at); });
			if(point.bone >= 0 && !known) foot.sole.push_back(point);
		}
	}
}

// 骨を探して、どの骨がどの関節に付いて動くかを覚える。モデルか名前が変わった時だけ。
void Resolve(const ModelData& model, FootIKComponent& ik, const std::string& label, DebugLogService* debug){
	const std::string names = ik.leftFoot + "|" + ik.rightFoot;
	if(ik.model == &model && ik.resolvedNames == names && ik.regions.size() == model.m_Bones.size()) return;
	ik.model = &model;
	ik.resolvedNames = names;
	ik.regions.assign(model.m_Bones.size(), 0);
	ik.started = false;
	const aiNode* root = model.AiScene->mRootNode;
	for(int side = 0; side < 2; ++side){
		const std::string& name = side == 0 ? ik.leftFoot : ik.rightFoot;
		const aiNode* ankle = name.empty() ? FindAnkle(root, side == 0) : AnimationPoseEvaluator::FindNodeByName(root, name);
		const aiNode* knee = ParentBone(ankle);
		const aiNode* hip = ParentBone(knee);
		Foot foot;
		foot.ankle = IndexOf(model, ankle);
		foot.knee = IndexOf(model, knee);
		foot.hip = IndexOf(model, hip);
		foot.toe = IndexOf(model, FirstChildBone(ankle));
		if(foot.ankle < 0 || foot.knee < 0 || foot.hip < 0){
			foot = {};
			if(debug) debug->LOG_WARNING("[foot-ik] " + label + ": the " + (side == 0 ? "left" : "right") + " foot bone " + (name.empty() ? "" : "'" + name + "' ") +
				"was not found; set LeftFoot / RightFoot");
		}
		ik.feet[side] = foot;
	}
	MarkRegions(model, root, 0, ik);
	FindSoles(model, ik);
}

// 着いた足を、触れた所に留める。離れるか、離れすぎたら諦めて、ずれを滑らかに消す。
void HoldFoot(const FootIKComponent& ik, Foot& foot, V3 ankle, bool planted, float deltaTime){
	V3 shift{ foot.shift[0], 0, foot.shift[2] };
	if(!planted) foot.released = foot.locked = false;
	if(planted && !foot.locked && !foot.released){
		foot.locked = true;
		foot.lock[0] = ankle.x + shift.x;
		foot.lock[2] = ankle.z + shift.z;
	}
	const V3 wanted{ foot.lock[0] - ankle.x, 0, foot.lock[2] - ankle.z };
	if(foot.locked && footik::Length(wanted) > ik.lockSlip){
		foot.locked = false;
		foot.released = true;
	}
	shift = foot.locked ? wanted : shift * (1.0f - footik::Follow(18.0f, deltaTime));
	foot.shift[0] = shift.x;
	foot.shift[2] = shift.z;
}

struct Ground { bool hit = false; float height = 0; V3 normal{ 0, 1, 0 }; };
Ground Probe(const PhysicSystem& physics, const PhysicsQueryFilter& filter, V3 at, float base, float range){
	const PhysicsQueryHit hit = physics.Raycast(Vector3(at.x, base + range, at.z), Vector3(0.0f, -1.0f, 0.0f), range * 2.0f, filter);
	if(!hit.hit || hit.normal.y < 0.4f) return {};   // 壁や急な面には足を置かない
	return { true, hit.point.y, { hit.normal.x, hit.normal.y, hit.normal.z } };
}

// 骨を動かしたら true。
bool SolveEntity(const PhysicSystem& physics, const PhysicsQueryFilter& filter, const DirectX::XMMATRIX& entityMatrix, const std::string& label,
	float deltaTime, DebugLogService* debug, FootIKComponent& ik, ModelRendererComponent& renderer){
	std::vector<BONE>& bones = renderer.evaluatedBones;
	if(ik.regions.size() != bones.size() || ik.feet[0].ankle < 0 || ik.feet[1].ankle < 0) return false;
	const aiMatrix4x4 toWorld = FromRowMajor(entityMatrix);
	if(std::fabs(toWorld.Determinant()) < 1.0e-12f) return false;
	aiMatrix4x4 toModel = toWorld;
	toModel.Inverse();
	const auto position = [&](int bone) -> V3 {
		const aiMatrix4x4& m = bones[bone].WorldMatrix;
		const aiVector3D p = toWorld * aiVector3D(m.a4, m.b4, m.c4);
		return { p.x, p.y, p.z };
	};
	const V3 origin{ toWorld.a4, toWorld.b4, toWorld.c4 };
	const float range = (std::max)(ik.maxStep, 0.01f);

	struct Target { footik::Leg leg; V3 forward, floorAt; float rest = 0, lift = 0, offset = 0, floor = 0; bool hit = false; V3 normal{ 0, 1, 0 }; };
	Target targets[2];
	const Ground center = Probe(physics, filter, origin, origin.y, range);
	float highest = center.hit ? center.height : origin.y - range * 2.0f;
	for(int side = 0; side < 2; ++side){
		const Foot& foot = ik.feet[side];
		Target& target = targets[side];
		target.leg = { position(foot.hip), position(foot.knee), position(foot.ankle) };
		const V3 ankle = target.leg.ankle;
		const V3 toe = foot.toe >= 0 ? position(foot.toe) : ankle;
		target.forward = footik::Unit({ toe.x - ankle.x, 0, toe.z - ankle.z }, { 0, 0, 1 });
		// 立っている時の足首の高さは、脚の長さの 1 割強。これより上がっている分は、踏み出している途中。
		target.rest = 0.12f * (footik::Length(target.leg.knee - target.leg.hip) + footik::Length(ankle - target.leg.knee));
		target.lift = std::clamp((ankle.y - origin.y - target.rest) / 0.15f, 0.0f, 1.0f);
		Ground ground = Probe(physics, filter, ankle, origin.y, range);
		target.floorAt = ankle;
		if(foot.toe >= 0){
			// つま先だけが段に掛かる時は、段の上へ。
			const Ground front = Probe(physics, filter, toe, origin.y, range);
			const float plane = ground.hit ? ground.height - (ground.normal.x * (toe.x - ankle.x) + ground.normal.z * (toe.z - ankle.z)) / ground.normal.y : 0.0f;
			if(front.hit && (!ground.hit || front.height > plane + 0.04f)){ ground = front; target.floorAt = toe; }
		}
		if(!ground.hit) continue;
		highest = (std::max)(highest, ground.height);
		target.hit = true;
		target.floor = ground.height;
		target.normal = ik.maxFootAngle > 0.0f ? footik::LimitTilt(ground.normal, ik.maxFootAngle) : V3{ 0, 1, 0 };
		// 面が傾くほど、足の裏から足首までの真上の距離は長くなる。
		target.offset = std::clamp(ground.height - origin.y + target.rest * (1.0f / target.normal.y - 1.0f), -ik.maxStep, ik.maxStep);
	}
	// 足場から離れるほど弱める。階段を下りる時の 1 段分では弱めない。
	const float air = origin.y - highest, fade = (std::max)(range - 0.2f, 0.05f);
	const float grounded = 1.0f - std::clamp((air - 0.2f) / fade, 0.0f, 1.0f);
	const float follow = ik.started ? footik::Follow(ik.followSpeed, deltaTime) : 1.0f;
	ik.started = true;
	ik.grounded += (grounded - ik.grounded) * follow;
	for(int side = 0; side < 2; ++side){
		Foot& foot = ik.feet[side];
		foot.offset += (targets[side].offset - foot.offset) * follow;
		const float normal[3] = { targets[side].normal.x, targets[side].normal.y, targets[side].normal.z };
		for(int i = 0; i < 3; ++i) foot.normal[i] += (normal[i] - foot.normal[i]) * follow;
	}
	ik.pelvis = (std::min)(ik.feet[0].offset, ik.feet[1].offset);   // すでに滑らか
	const float weight = std::clamp(ik.weight, 0.0f, 1.0f) * ik.grounded, drop = (std::max)(ik.drop, 0.0f);
	for(int side = 0; side < 2; ++side){
		Foot& foot = ik.feet[side];
		const V3 ankle = targets[side].leg.ankle;
		const float height = ankle.y - origin.y - targets[side].rest;
		HoldFoot(ik, foot, ankle, ik.lockFeet && weight > 0.5f && targets[side].hit && height < 0.035f, deltaTime);
		const aiVector3D local = toModel * aiVector3D(ankle.x, ankle.y, ankle.z);
		foot.position[0] = local.x; foot.position[1] = local.y; foot.position[2] = local.z;
		foot.supported = targets[side].hit;
		foot.lift = height + origin.y - targets[side].floor;
	}
	const bool holding = std::fabs(ik.feet[0].shift[0]) + std::fabs(ik.feet[0].shift[2]) + std::fabs(ik.feet[1].shift[0]) + std::fabs(ik.feet[1].shift[2]) > 1.0e-4f;

	ik.time += deltaTime;
	if(ik.logActivity && debug && ik.time + 1.0e-4 >= ik.nextLog){
		ik.nextLog += 0.5;
		char line[200];
		std::snprintf(line, sizeof(line), " t=%.2f left=%+.3f right=%+.3f pelvis=%+.3f weight=%.2f", ik.time, ik.feet[0].offset, ik.feet[1].offset, ik.pelvis, weight);
		debug->LOG_INFO("[foot-ik] " + label + line);
	}
	if(weight <= 0.001f && drop <= 1.0e-4f && !holding) return false;

	// 靴底が床より下へ出る分だけ、足首を上げる。
	const auto sunk = [&](const Foot& foot, const Target& target, V3 goal, footik::Q turn){
		float deepest = 0.0f;
		if(!target.hit) return deepest;
		// 段差へ足を掛ける途中は、滑らかに上がっている面に合わせる。
		const float floor = (std::min)(target.floor, origin.y + foot.offset + 0.12f);
		for(const Foot::Sole& point : foot.sole){
			const aiVector3D posed = toWorld * (bones[point.bone].Matrix * aiVector3D(point.at[0], point.at[1], point.at[2]));
			const V3 at = goal + footik::Rotate(turn, V3{ posed.x, posed.y, posed.z } - target.leg.ankle);
			const float plane = floor - (foot.normal[0] * (at.x - target.floorAt.x) + foot.normal[2] * (at.z - target.floorAt.z)) / (std::max)(foot.normal[1], 0.3f);
			deepest = (std::max)(deepest, plane - at.y);
		}
		return (std::min)(deepest, ik.maxStep);
	};
	aiMatrix4x4 deltas[7];
	const V3 down{ 0, ik.pelvis * weight - drop, 0 };
	deltas[0] = Move({}, {}, down);
	for(int side = 0; side < 2; ++side){
		const Foot& foot = ik.feet[side];
		const Target& target = targets[side];
		const footik::Leg leg{ target.leg.hip + down, target.leg.knee + down, target.leg.ankle + down };
		const float tilt = weight * (1.0f - target.lift);
		const V3 normal = footik::Unit(V3{ 0, 1, 0 } * (1.0f - tilt) + V3{ foot.normal[0], foot.normal[1], foot.normal[2] } * tilt);
		V3 goal = target.leg.ankle + V3{ foot.shift[0], foot.offset * weight, foot.shift[2] };
		goal.y += sunk(foot, target, goal, footik::Arc({ 0, 1, 0 }, normal)) * weight;
		const footik::LegResult solved = footik::SolveLeg(leg, goal, target.forward, {}, 0.0f, true);
		deltas[side * 3 + 1] = Move(solved.thigh, target.leg.hip, leg.hip);
		deltas[side * 3 + 2] = Move(solved.shin, target.leg.knee, solved.knee);
		deltas[side * 3 + 3] = Move(footik::Arc({ 0, 1, 0 }, normal), target.leg.ankle, solved.ankle);
	}
	for(aiMatrix4x4& delta : deltas) delta = toModel * delta * toWorld;
	for(size_t i = 0; i < bones.size(); ++i){
		const aiMatrix4x4& delta = deltas[ik.regions[i]];
		bones[i].WorldMatrix = delta * bones[i].WorldMatrix;
		bones[i].Matrix = delta * bones[i].Matrix;
	}
	return true;
}

} // namespace

void FootIKSystem::RegisterTasks(SystemScheduleBuilder& builder){
	SystemAccess access;
	access
		.WriteComponent<ModelRendererComponent>()
		.WriteComponent<FootIKComponent>()
		.WriteComponent<PoseAdjustComponent>()
		.WriteComponent<SpringBoneComponent>()
		.ReadComponent<TransformComponent>()
		.ReadComponent<NameComponent>()
		.ReadResource<SceneManager>()
		.ReadResource<ModelData>()
		.ReadResource<PhysicsSceneQueryResource>();
	// RenderSystem.Animation.Pose.Calculate (Earliest, 0) の後、Animation.Upload (Early) の前。
	builder.AddTask("FootIKSystem.Solve", SystemTaskDomain::Editor, SystemPhase::Earliest, 1, std::move(access), ThreadAffinity::AnyWorker,
		[this](const SystemTaskContext& context){ Solve(context.deltaTime); });
}

void FootIKSystem::Solve(float deltaTime){
	SceneManager* manager = m_context ? m_context->sceneManager : nullptr;
	if(!manager || manager->State == SceneManagerState::Stopped || !m_context->systemRegistry) return;
	const PhysicSystem* physics = m_context->systemRegistry->GetSystem<PhysicSystem>();
	const bool physicsReady = physics && physics->GetScene();
	if(manager->State != SceneManagerState::Playing) deltaTime = 0.0f;   // 一時停止中は、姿勢を保つためだけに解く
	for(auto& [name, scene] : manager->GetActiveScenes()){
		(void)name;
		SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
		if(!context || !context->component) continue;
		ComponentRegistry& components = *context->component;
		const auto each = [&](Entity entity, auto&& solve){
			ModelRendererComponent* renderer = components.GetComponent<ModelRendererComponent>(entity);
			const TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
			if(!renderer || !transform || !renderer->animationPoseReady || !renderer->model || !renderer->model->AiScene || components.HasComponent<DisabledComponent>(entity)) return;
			const NameComponent* label = components.GetComponent<NameComponent>(entity);
			if(solve(*renderer, transform->CalculateWorldMatrix(transform, &components), label ? label->name : std::string("entity")) && renderer->cpuSkinningReady &&
				!AnimationPoseEvaluator::SkinCPU(*renderer->model, renderer->evaluatedBones, renderer->cpuSkinnedVertices)) renderer->cpuSkinningReady = false;
		};
		// 先に姿勢を直し、足はその後で地面に合わせる。
		for(const Entity entity : components.FindEntitiesWithComponent<PoseAdjustComponent>()){
			PoseAdjustComponent* adjust = components.GetComponent<PoseAdjustComponent>(entity);
			if(adjust && adjust->enabled) each(entity, [&](ModelRendererComponent& renderer, const DirectX::XMMATRIX& matrix, const std::string& title){
				return ApplyPoseAdjust(matrix, title, deltaTime, m_context->debug, *adjust, renderer);
			});
		}
		for(const Entity entity : components.FindEntitiesWithComponent<FootIKComponent>()){
			FootIKComponent* ik = components.GetComponent<FootIKComponent>(entity);
			if(physicsReady && ik && ik->enabled) each(entity, [&](ModelRendererComponent& renderer, const DirectX::XMMATRIX& matrix, const std::string& title){
				Resolve(*renderer.model, *ik, title, m_context->debug);
				PhysicsQueryFilter filter;
				filter.TryIgnore(entity, context->contextID);
				return SolveEntity(*physics, filter, matrix, title, deltaTime, m_context->debug, *ik, renderer);
			});
		}
		// 髪や服は、姿勢が決まった後。
		for(const Entity entity : components.FindEntitiesWithComponent<SpringBoneComponent>()){
			SpringBoneComponent* spring = components.GetComponent<SpringBoneComponent>(entity);
			if(spring && spring->enabled) each(entity, [&](ModelRendererComponent& renderer, const DirectX::XMMATRIX& matrix, const std::string& title){
				return ApplySpringBone(matrix, title, deltaTime, m_context->debug, *spring, renderer);
			});
		}
	}
}
