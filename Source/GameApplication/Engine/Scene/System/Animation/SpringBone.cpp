#include "SpringBone.h"

#include <cmath>
#include <vector>

#include "DebugTools/debugSystem.h"
#include "Resources/Data/modelData.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/springBoneComponent.h"
#include "Scene/System/Animation/PoseTransforms.h"

namespace {

using footik::Q;
using footik::V3;

struct Tree {
	std::vector<int> order, parents;      // 親から順。parents は骨ごと (-1 = なし)
	void Collect(const ModelData& model, const aiNode* node, int parent){
		const int index = posetools::IndexOf(model, node);
		if(index >= 0 && static_cast<size_t>(index) < parents.size()){
			order.push_back(index);
			parents[index] = parent;
			if(!posetools::IsHelper(node)) parent = index;
		}
		for(unsigned int i = 0; i < node->mNumChildren; ++i) Collect(model, node->mChildren[i], parent);
	}
};

// 揺らす骨の並びを作る。モデルか名前が変わった時だけ。
void Resolve(const ModelData& model, SpringBoneComponent& spring, const std::string& label, DebugLogService* debug){
	std::string names;
	for(const auto& chain : spring.chains) names += chain.bone + "|";
	for(const auto& collider : spring.colliders) names += collider.from + "|" + collider.to + "|";
	if(spring.model == &model && spring.resolvedNames == names) return;
	spring.model = &model;
	spring.resolvedNames = std::move(names);
	spring.joints.clear();
	const size_t count = model.m_Bones.size();
	Tree tree;
	tree.parents.assign(count, -1);
	tree.Collect(model, model.AiScene->mRootNode, -1);
	std::vector<std::string> titles(count);
	for(const auto& [name, index] : model.m_BoneIndexMap) if(index < count) titles[index] = name;
	const auto missing = [&](const std::string& name){
		if(debug && !name.empty()) debug->LOG_WARNING("[spring-bone] " + label + ": the bone '" + name + "' was not found");
	};
	std::vector<int> owner(count, -1);    // 揺らす Chain
	for(size_t i = 0; i < spring.chains.size(); ++i){
		const std::string& wanted = spring.chains[i].bone;
		const bool prefix = !wanted.empty() && wanted.back() == '*';
		bool found = false;
		for(const int bone : tree.order){
			if(titles[bone].empty() || !(prefix ? titles[bone].compare(0, wanted.size() - 1, wanted, 0, wanted.size() - 1) == 0 : titles[bone] == wanted)) continue;
			owner[bone] = static_cast<int>(i);
			found = true;
		}
		if(!found) missing(wanted);
	}
	std::vector<int> made(count, -1);
	for(const int bone : tree.order){
		const int parent = tree.parents[bone];
		if(owner[bone] < 0 && parent >= 0) owner[bone] = owner[parent];
		if(owner[bone] < 0 || titles[bone].find("_$AssimpFbx$_") != std::string::npos) continue;
		SpringBoneComponent::Joint joint;
		joint.bone = bone;
		joint.chain = owner[bone];
		joint.parent = parent;
		std::vector<uint8_t> below(count, 0);
		for(const int other : tree.order){
			const int above = tree.parents[other];
			if(other != bone && (above < 0 || !below[above])) continue;
			below[other] = 1;
			joint.below.push_back(other);
			if(joint.next < 0 && above == bone && titles[other].find("_$AssimpFbx$_") == std::string::npos) joint.next = other;
		}
		spring.joints.push_back(std::move(joint));
	}
	const auto find = [&](const std::string& name){
		const auto found = model.m_BoneIndexMap.find(name);
		if(found != model.m_BoneIndexMap.end()) return static_cast<int>(found->second);
		missing(name);
		return -1;
	};
	for(auto& collider : spring.colliders){
		collider.fromIndex = find(collider.from);
		collider.toIndex = find(collider.to);
	}
}

Q RotationOf(const aiMatrix4x4& matrix){
	aiVector3D scale, at;
	aiQuaternion q;
	matrix.Decompose(scale, q, at);
	return { q.x, q.y, q.z, q.w };
}

} // namespace

bool ApplySpringBone(const DirectX::XMMATRIX& entityMatrix, const std::string& label, float deltaTime, DebugLogService* debug,
	SpringBoneComponent& spring, ModelRendererComponent& renderer){
	const ModelData& model = *renderer.model;
	std::vector<BONE>& bones = renderer.evaluatedBones;
	Resolve(model, spring, label, debug);
	if(spring.joints.empty() || bones.size() != model.m_Bones.size()) return false;
	const aiMatrix4x4 toWorld = posetools::FromRowMajor(entityMatrix);
	if(std::fabs(toWorld.Determinant()) < 1.0e-12f) return false;
	aiMatrix4x4 toModel = toWorld;
	toModel.Inverse();
	const auto world = [&](int bone) -> V3 {
		const aiVector3D at = toWorld * aiVector3D(bones[bone].WorldMatrix.a4, bones[bone].WorldMatrix.b4, bones[bone].WorldMatrix.c4);
		return { at.x, at.y, at.z };
	};
	thread_local std::vector<springbone::Capsule> capsules;
	capsules.clear();
	for(const auto& collider : spring.colliders){
		if(collider.fromIndex < 0) continue;
		const auto place = [&](int bone){
			return world(bone) + footik::Rotate(RotationOf(toWorld * bones[bone].Matrix), { collider.offset.x, collider.offset.y, collider.offset.z });
		};
		const V3 from = place(collider.fromIndex);
		capsules.push_back({ from, collider.toIndex >= 0 ? place(collider.toIndex) : from, collider.radius });
	}
	const float weight = (std::clamp)(spring.weight, 0.0f, 1.0f);
	for(auto& joint : spring.joints){
		const auto& chain = spring.chains[joint.chain];
		const V3 head = world(joint.bone);
		// 末端の骨は、親からの向きへ同じ長さだけ伸びているとみなす。
		const V3 goal = joint.next >= 0 ? world(joint.next) : joint.parent >= 0 ? head + (head - world(joint.parent)) : head;
		const springbone::Settings settings{ chain.frequency, chain.damping, chain.gravity, chain.drag, chain.maxAngle, chain.radius,
			{ spring.wind.x, spring.wind.y, spring.wind.z } };
		const V3 tip = springbone::Step(joint.state, head, goal, deltaTime, settings, capsules);
		const V3 way = springbone::Mix(footik::Unit(goal - head), footik::Unit(tip - head), weight);
		if(footik::Length(goal - head) < 1.0e-5f || footik::Length(way) < 1.0e-3f) continue;
		const aiMatrix4x4 delta = toModel * posetools::Move(footik::Arc(goal - head, way), head, head) * toWorld;
		for(const int bone : joint.below){
			bones[bone].WorldMatrix = delta * bones[bone].WorldMatrix;
			bones[bone].Matrix = delta * bones[bone].Matrix;
		}
	}
	return true;
}
