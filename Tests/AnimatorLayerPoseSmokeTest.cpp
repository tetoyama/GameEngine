// ISSUE-060: AnimationPoseEvaluator::EvaluateLayered (Animator の Layer: Bone Mask 付き Override / Additive、
// Root Motion の水平固定) と、追加 Layer を含む AnimationInputRevision の Smoke Test。
// 手作りの Assimp Fixture だけを使い、Assimp Library はリンクしない (AnimationPoseIsolationSmokeTest と同じ契約)。
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "Engine/Scene/System/Render/Animation/AnimationInputRevision.h"
#include "Engine/Scene/System/Render/Animation/AnimationPoseEvaluator.h"

void ModelData::Release(){}

aiNode::aiNode()
	: mName(),
	  mTransformation(),
	  mParent(nullptr),
	  mNumChildren(0),
	  mChildren(nullptr),
	  mNumMeshes(0),
	  mMeshes(nullptr),
	  mMetaData(nullptr){}

aiScene::aiScene()
	: mFlags(0),
	  mRootNode(nullptr),
	  mNumMeshes(0),
	  mMeshes(nullptr),
	  mNumMaterials(0),
	  mMaterials(nullptr),
	  mNumAnimations(0),
	  mAnimations(nullptr),
	  mNumTextures(0),
	  mTextures(nullptr),
	  mNumLights(0),
	  mLights(nullptr),
	  mNumCameras(0),
	  mCameras(nullptr),
	  mMetaData(nullptr),
	  mName(),
	  mNumSkeletons(0),
	  mSkeletons(nullptr),
	  mPrivate(nullptr){}

namespace {

constexpr float kHalfPi = 1.57079632679f;

bool Near(float a, float b, float epsilon = 1.0e-3f){
	return std::fabs(a - b) <= epsilon;
}

aiNode* AddChild(aiNode* parent, const char* name){
	auto* node = new aiNode();
	node->mName = aiString(name);
	node->mParent = parent;
	aiNode** children = new aiNode*[parent->mNumChildren + 1];
	for(unsigned int i = 0; i < parent->mNumChildren; ++i) children[i] = parent->mChildren[i];
	children[parent->mNumChildren] = node;
	parent->mChildren = children;
	++parent->mNumChildren;
	return node;
}

struct Key {
	double time;
	aiVector3D position;
	aiQuaternion rotation;
};

aiNodeAnim* MakeChannel(const char* node, const std::vector<Key>& keys){
	auto* channel = new aiNodeAnim();
	channel->mNodeName = aiString(node);
	channel->mNumPositionKeys = static_cast<unsigned int>(keys.size());
	channel->mPositionKeys = new aiVectorKey[keys.size()];
	channel->mNumRotationKeys = static_cast<unsigned int>(keys.size());
	channel->mRotationKeys = new aiQuatKey[keys.size()];
	for(size_t i = 0; i < keys.size(); ++i){
		channel->mPositionKeys[i].mTime = keys[i].time;
		channel->mPositionKeys[i].mValue = keys[i].position;
		channel->mRotationKeys[i].mTime = keys[i].time;
		channel->mRotationKeys[i].mValue = keys[i].rotation;
	}
	return channel;
}

void AddClip(ModelData& model, const char* name, std::vector<aiNodeAnim*> channels){
	auto* animation = new aiAnimation();
	animation->mDuration = 1.0;
	animation->mTicksPerSecond = 1.0;
	animation->mNumChannels = static_cast<unsigned int>(channels.size());
	animation->mChannels = new aiNodeAnim*[channels.size()];
	for(size_t i = 0; i < channels.size(); ++i) animation->mChannels[i] = channels[i];
	AnimationData data;
	data.Animation = animation;
	data.isImported = false;
	model.m_Animation.emplace(name, data);
}

aiVector3D Translation(const aiMatrix4x4& matrix){
	return aiVector3D(matrix.a4, matrix.b4, matrix.c4);
}

// Bone の Local 回転 (AnimationMatrix から) を取り出す。
aiQuaternion LocalRotation(const BONE& bone){
	aiVector3D scale, position;
	aiQuaternion rotation;
	bone.AnimationMatrix.Decompose(scale, rotation, position);
	return rotation;
}

float AngleBetween(const aiQuaternion& a, const aiQuaternion& b){
	const float dot = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
	return 2.0f * std::acos((std::min)(1.0f, dot));
}

} // namespace

int main(){
	// Root ─ Hips ─ Spine ─ Arm。Hips の Bind 位置は (0, 1, 0)。
	ModelData model;
	auto* scene = new aiScene();
	auto* root = new aiNode();
	root->mName = aiString("Root");
	scene->mRootNode = root;
	aiNode* hips = AddChild(root, "Hips");
	hips->mTransformation = aiMatrix4x4(aiVector3D(1, 1, 1), aiQuaternion(), aiVector3D(0, 1, 0));
	aiNode* spine = AddChild(hips, "Spine");
	AddChild(spine, "Arm");
	model.AiScene = scene;
	model.enableRootMotion = false;
	model.m_BoneIndexMap.emplace("Hips", 0u);
	model.m_BoneIndexMap.emplace("Spine", 1u);
	model.m_BoneIndexMap.emplace("Arm", 2u);
	model.m_Bones.resize(3);

	const aiQuaternion identity;
	const aiQuaternion zQuarter(aiVector3D(0, 0, 1), kHalfPi);
	const aiQuaternion xSixth(aiVector3D(1, 0, 0), kHalfPi / 3.0f);
	AddClip(model, "base", {
		MakeChannel("Hips", {{0.0, aiVector3D(3, 1, 2), identity}}),
		MakeChannel("Spine", {{0.0, aiVector3D(0, 1, 0), identity}}),
		MakeChannel("Arm", {{0.0, aiVector3D(0, 1, 0), identity}})});
	AddClip(model, "wave", {
		MakeChannel("Hips", {{0.0, aiVector3D(9, 9, 9), zQuarter}}),
		MakeChannel("Spine", {{0.0, aiVector3D(0, 1, 0), zQuarter}}),
		MakeChannel("Arm", {{0.0, aiVector3D(0, 1, 0), zQuarter}})});
	// 0 秒は Identity、1 秒で X 30 度 (Additive の差分)。
	AddClip(model, "nod", {
		MakeChannel("Spine", {{0.0, aiVector3D(0, 1, 0), identity}, {1.0, aiVector3D(0, 1.5f, 0), xSixth}})});

	const std::vector<AnimationBlend> base{{"base", 1.0f, 0.0f, false}};
	std::vector<BONE> plain;
	std::vector<BONE> layered;

	// 追加 Layer 無し・固定無しなら従来の Evaluate と同じ行列。
	assert(AnimationPoseEvaluator::Evaluate(model, base, 0.0f, plain));
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {}, -1, layered));
	for(size_t i = 0; i < plain.size(); ++i){
		for(int r = 0; r < 4; ++r) for(int c = 0; c < 4; ++c) assert(Near(plain[i].Matrix[r][c], layered[i].Matrix[r][c], 1.0e-6f));
	}
	std::puts("layered without layers == evaluate: ok");

	// Override + Mask (Spine 以下): Hips は Base のまま、Spine / Arm は wave の回転。
	AnimationLayerBlend upper;
	upper.blends = {{"wave", 1.0f, 0.0f, false}};
	upper.weight = 1.0f;
	upper.additive = false;
	upper.boneMask = {0.0f, 1.0f, 1.0f};
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {upper}, -1, layered));
	assert(Near(AngleBetween(LocalRotation(layered[0]), identity), 0.0f));
	assert(Near(Translation(layered[0].AnimationMatrix).x, 3.0f));
	assert(Near(AngleBetween(LocalRotation(layered[1]), zQuarter), 0.0f));
	assert(Near(AngleBetween(LocalRotation(layered[2]), zQuarter), 0.0f));
	// 重み 0.5 なら半分 (45 度)。
	upper.weight = 0.5f;
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {upper}, -1, layered));
	assert(Near(AngleBetween(LocalRotation(layered[1]), identity), kHalfPi * 0.5f));
	// Mask 無し (全 Bone) なら Hips も動く。
	upper.weight = 1.0f;
	upper.boneMask.clear();
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {upper}, -1, layered));
	assert(Near(Translation(layered[0].AnimationMatrix).x, 9.0f));
	std::puts("override layer with bone mask: ok");

	// Additive: nod の 1 秒 (Clip 内 Tick 1) と 0 秒の差分 (X 30 度、位置 +0.5) を Base に足す。
	AnimationLayerBlend nod;
	nod.blends = {{"nod", 1.0f, 1.0f, false}};
	nod.weight = 1.0f;
	nod.additive = true;
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {nod}, -1, layered));
	assert(Near(AngleBetween(LocalRotation(layered[1]), xSixth), 0.0f));
	assert(Near(Translation(layered[1].AnimationMatrix).y, 1.5f));
	// 0 秒なら差分 0 (Base のまま)。
	nod.blends[0].animationStartTime = 0.0f;
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {nod}, -1, layered));
	assert(Near(AngleBetween(LocalRotation(layered[1]), identity), 0.0f));
	// 重み 0.5 で半分。
	nod.blends[0].animationStartTime = 1.0f;
	nod.weight = 0.5f;
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {nod}, -1, layered));
	assert(Near(AngleBetween(LocalRotation(layered[1]), identity), kHalfPi / 6.0f));
	std::puts("additive layer: ok");

	// Root Motion 固定: Hips の Model 空間の水平位置は Bind (0, *, 0) へ、高さ (1) はそのまま。
	assert(AnimationPoseEvaluator::EvaluateLayered(model, base, 0.0f, {}, 0, layered));
	const aiVector3D hipsModel = Translation(layered[0].WorldMatrix);
	assert(Near(hipsModel.x, 0.0f) && Near(hipsModel.z, 0.0f) && Near(hipsModel.y, 1.0f));
	assert(AnimationPoseEvaluator::Evaluate(model, base, 0.0f, plain));
	const aiVector3D freeModel = Translation(plain[0].WorldMatrix);
	// 固定しなければ (3, 1, 2) が Animation Root の 180 度 yaw で (-3, 1, -2)。
	assert(Near(freeModel.x, -3.0f) && Near(freeModel.z, -2.0f) && Near(freeModel.y, 1.0f));
	// 親の変換 (Bind) は Animation Root の yaw だけ: Local の +x は Model の -x。
	const aiMatrix3x3 chain(AnimationPoseEvaluator::BindParentChain(model, 0));
	const aiVector3D mapped = chain * aiVector3D(1, 0, 0);
	assert(Near(mapped.x, -1.0f) && Near(mapped.z, 0.0f));
	std::puts("root motion lock / parent chain: ok");

	// Input Revision: 追加 Layer が無ければ従来値、Layer の重み・Mask・Blend・固定 Bone で変わる。
	const std::uint64_t legacy = AnimationInputRevision::Compute(base, 0.0f);
	assert(legacy == AnimationInputRevision::Compute(base, 0.0f, std::span<const AnimationLayerBlend>{}, -1));
	upper.boneMask = {0.0f, 1.0f, 1.0f};
	const std::vector<AnimationLayerBlend> layers{upper};
	const std::uint64_t withLayer = AnimationInputRevision::Compute(base, 0.0f, layers, -1);
	assert(withLayer != legacy);
	std::vector<AnimationLayerBlend> changed = layers;
	changed[0].weight = 0.25f;
	assert(AnimationInputRevision::Compute(base, 0.0f, changed, -1) != withLayer);
	changed = layers;
	changed[0].boneMask[0] = 1.0f;
	assert(AnimationInputRevision::Compute(base, 0.0f, changed, -1) != withLayer);
	changed = layers;
	changed[0].blends[0].animationStartTime = 0.5f;
	assert(AnimationInputRevision::Compute(base, 0.0f, changed, -1) != withLayer);
	assert(AnimationInputRevision::Compute(base, 0.0f, layers, 0) != withLayer);
	std::puts("input revision with layers: ok");

	model.AiScene = nullptr;
	std::puts("AnimatorLayerPoseSmokeTest: all passed");
	return 0;
}
