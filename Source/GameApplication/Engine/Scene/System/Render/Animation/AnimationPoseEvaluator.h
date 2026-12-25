#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>
#include <DirectXMath.h>
#include "Resources/Data/modelData.h"

namespace AnimationPoseEvaluator {
inline float Dot(const aiQuaternion& a, const aiQuaternion& b){
	return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;
}
// time を含む区間の始まり。time <= keys[i + 1] になる最初の i (無ければ最後のキー)。
template<typename Key>
inline uint32_t KeyBefore(float time,const Key* keys,uint32_t count){
	uint32_t low=1,high=count;
	while(low<high){
		const uint32_t middle=low+(high-low)/2;
		if(time>static_cast<float>(keys[middle].mTime)) low=middle+1; else high=middle;
	}
	return low-1;
}
inline aiQuaternion Rotation(float time, const aiNodeAnim* channel){
	if(!channel || channel->mNumRotationKeys==0) return aiQuaternion();
	if(channel->mNumRotationKeys==1) return channel->mRotationKeys[0].mValue;
	const uint32_t index=KeyBefore(time,channel->mRotationKeys,channel->mNumRotationKeys);
	const uint32_t next=index+1;
	if(next>=channel->mNumRotationKeys) return channel->mRotationKeys[index].mValue;
	const float start=static_cast<float>(channel->mRotationKeys[index].mTime);
	const float end=static_cast<float>(channel->mRotationKeys[next].mTime);
	const float factor=end>start ? (time-start)/(end-start) : 0.0f;
	aiQuaternion result;
	aiQuaternion::Interpolate(result,channel->mRotationKeys[index].mValue,channel->mRotationKeys[next].mValue,factor);
	result.Normalize();
	return result;
}
inline aiVector3D Position(float time, const aiNodeAnim* channel){
	if(!channel || channel->mNumPositionKeys==0) return aiVector3D(0,0,0);
	if(channel->mNumPositionKeys==1) return channel->mPositionKeys[0].mValue;
	const uint32_t index=KeyBefore(time,channel->mPositionKeys,channel->mNumPositionKeys);
	const uint32_t next=index+1;
	if(next>=channel->mNumPositionKeys) return channel->mPositionKeys[index].mValue;
	const float start=static_cast<float>(channel->mPositionKeys[index].mTime);
	const float end=static_cast<float>(channel->mPositionKeys[next].mTime);
	const float factor=end>start ? (time-start)/(end-start) : 0.0f;
	return channel->mPositionKeys[index].mValue*(1.0f-factor)+channel->mPositionKeys[next].mValue*factor;
}
// aiNode::FindNode は Assimp Library 側の実装なので、Header 単体で使えるよう同じ探索をここで行う。
inline const aiNode* FindNodeByName(const aiNode* node,const std::string& name){
	if(!node) return nullptr;
	if(name==node->mName.C_Str()) return node;
	for(uint32_t i=0;i<node->mNumChildren;++i){
		if(const aiNode* found=FindNodeByName(node->mChildren[i],name)) return found;
	}
	return nullptr;
}
inline void UpdateMatrices(const ModelData& model,const ModelPoseCache& cache,const aiMatrix4x4& root,std::vector<BONE>& bones){
	// Bone に対応しない Node (と、enableRootMotion でない時の Scene Root) は、親の変換をそのまま子へ渡す。
	thread_local std::vector<aiMatrix4x4> world;
	world.resize(cache.nodes.size());
	for(size_t i=0;i<cache.nodes.size();++i){
		const ModelPoseCache::Node& node=cache.nodes[i];
		const aiMatrix4x4& parent=node.parent<0 ? root : world[node.parent];
		if(node.bone<0 || (node.parent<0 && !model.enableRootMotion)){
			world[i]=parent;
			continue;
		}
		BONE& bone=bones[node.bone];
		world[i]=parent*bone.AnimationMatrix;
		bone.WorldMatrix=world[i];
		bone.Matrix=world[i]*bone.OffsetMatrix;
	}
}
// Clip に Channel が無い Skin Bone (例: Mixamo Clip の指先) は、その Blend の重み分だけ Bind 時の Local 変換を使う。
// 以前は Identity 回転・Translation 0 として扱い、その Bone が親の原点へ潰れていた。
// m_BoneIndexMap は FBX Pivot の補助 Node ($AssimpFbx$_*) も含む。それらは Clip の Channel 側に変換が含まれるため
// 従来どおり Identity のままにする (Bind 変換を入れると二重に掛かる)。
struct SkinBindPose {
	std::vector<bool> isSkinBone;
	std::vector<aiQuaternion> rotations;
	std::vector<aiVector3D> positions;
};
inline void BuildSkinBindPose(const ModelData& model,size_t count,SkinBindPose& out){
	out.isSkinBone.assign(count,false);
	out.rotations.assign(count,aiQuaternion());
	out.positions.assign(count,aiVector3D(0,0,0));
	for(unsigned int meshIndex=0;meshIndex<model.AiScene->mNumMeshes;++meshIndex){
		const aiMesh* mesh=model.AiScene->mMeshes[meshIndex];
		if(!mesh) continue;
		for(unsigned int b=0;b<mesh->mNumBones;++b){
			const auto found=model.m_BoneIndexMap.find(mesh->mBones[b]->mName.C_Str());
			if(found!=model.m_BoneIndexMap.end() && found->second<count) out.isSkinBone[found->second]=true;
		}
	}
	for(const auto& [boneName,boneIndex]:model.m_BoneIndexMap){
		if(boneIndex>=count || !out.isSkinBone[boneIndex]) continue;
		const aiNode* node=FindNodeByName(model.AiScene->mRootNode,boneName);
		if(node){
			aiVector3D scale;
			node->mTransformation.Decompose(scale,out.rotations[boneIndex],out.positions[boneIndex]);
		}
	}
}
inline void CollectNodes(const ModelData& model,const aiNode* node,int32_t parent,ModelPoseCache& cache){
	if(!node) return;
	const auto found=model.m_BoneIndexMap.find(node->mName.C_Str());
	const int32_t bone=found!=model.m_BoneIndexMap.end() && found->second<cache.boneCount ? static_cast<int32_t>(found->second) : -1;
	if(bone>=0 && !cache.boneNodes[bone]) cache.boneNodes[bone]=node;
	const int32_t index=static_cast<int32_t>(cache.nodes.size());
	cache.nodes.push_back({parent,bone});
	for(uint32_t i=0;i<node->mNumChildren;++i) CollectNodes(model,node->mChildren[i],index,cache);
}
inline const ModelPoseCache& PoseCache(const ModelData& model){
	ModelPoseCache& cache=model.m_poseCache;
	if(cache.scene==model.AiScene && cache.boneCount==model.m_Bones.size()) return cache;
	cache={};
	cache.scene=model.AiScene;
	cache.boneCount=model.m_Bones.size();
	cache.boneNodes.assign(cache.boneCount,nullptr);
	CollectNodes(model,model.AiScene->mRootNode,-1,cache);
	SkinBindPose bind;
	BuildSkinBindPose(model,cache.boneCount,bind);
	cache.isSkinBone=std::move(bind.isSkinBone);
	cache.bindRotations=std::move(bind.rotations);
	cache.bindPositions=std::move(bind.positions);
	return cache;
}
inline const std::vector<int32_t>& ChannelBones(const ModelData& model,const AnimationData& data){
	if(data.BoundAnimation!=data.Animation || data.ChannelBones.size()!=data.Animation->mNumChannels){
		data.BoundAnimation=data.Animation;
		data.ChannelBones.assign(data.Animation->mNumChannels,-1);
		for(uint32_t c=0;c<data.Animation->mNumChannels;++c){
			const aiNodeAnim* channel=data.Animation->mChannels[c];
			const auto found=channel ? model.m_BoneIndexMap.find(channel->mNodeName.C_Str()) : model.m_BoneIndexMap.end();
			if(found!=model.m_BoneIndexMap.end()) data.ChannelBones[c]=static_cast<int32_t>(found->second);
		}
	}
	return data.ChannelBones;
}
// Bone ごとの Local 変換 (正規化済み回転と位置)。hasRotation は「どれかの Blend が値を入れた」Bone。
struct LocalPose {
	std::vector<aiQuaternion> rotations;
	std::vector<aiVector3D> positions;
	std::vector<bool> hasRotation;
};
// blends を重み付きで合成した Local Pose。正の重みが 1 つも無ければ false。
inline bool AccumulateLocalPose(const ModelData& model,const std::vector<AnimationBlend>& blends,float frame,
	const ModelPoseCache& bind,size_t count,LocalPose& pose){
	float totalWeight=0.0f;
	for(const auto& blend:blends) if(blend.weight>0.0f) totalWeight+=blend.weight;
	if(totalWeight<=0.0f) return false;
	pose.rotations.assign(count,aiQuaternion(0,0,0,0));
	pose.positions.assign(count,aiVector3D(0,0,0));
	pose.hasRotation.assign(count,false);
	std::vector<bool> animatedInBlend(count,false);
	auto accumulate=[&](size_t index,aiQuaternion rotation,const aiVector3D& position,float weight){
		if(pose.hasRotation[index] && Dot(pose.rotations[index],rotation)<0.0f){
			rotation.w=-rotation.w; rotation.x=-rotation.x; rotation.y=-rotation.y; rotation.z=-rotation.z;
		}
		pose.rotations[index].x+=rotation.x*weight;
		pose.rotations[index].y+=rotation.y*weight;
		pose.rotations[index].z+=rotation.z*weight;
		pose.rotations[index].w+=rotation.w*weight;
		pose.hasRotation[index]=true;
		pose.positions[index]+=position*weight;
	};
	for(const auto& blend:blends){
		if(blend.weight<=0.0f) continue;
		const auto animationIt=model.m_Animation.find(blend.name);
		if(animationIt==model.m_Animation.end()) continue;
		const aiAnimation* animation=animationIt->second.Animation;
		if(!animation || animation->mDuration<=0.0) continue;
		const float duration=static_cast<float>(animation->mDuration);
		const float source=frame+blend.animationStartTime;
		const float time=blend.isLoop ? std::fmod(source,duration) : std::clamp(source,0.0f,duration);
		const float weight=blend.weight/totalWeight;
		const std::vector<int32_t>& channelBones=ChannelBones(model,animationIt->second);
		std::fill(animatedInBlend.begin(),animatedInBlend.end(),false);
		for(uint32_t c=0;c<animation->mNumChannels;++c){
			const aiNodeAnim* channel=animation->mChannels[c];
			if(!channel) continue;
			if(channelBones[c]<0 || static_cast<size_t>(channelBones[c])>=count) continue;
			const size_t index=static_cast<size_t>(channelBones[c]);
			// 位置の Key が無い Channel (modelData.cpp の DropRestPositionKeys) は、モデル自身の骨の長さを使う。
			const bool ownLength=channel->mNumPositionKeys==0 && bind.isSkinBone[index];
			accumulate(index,Rotation(time,channel),ownLength ? bind.bindPositions[index] : Position(time,channel),weight);
			animatedInBlend[index]=true;
		}
		for(size_t index=0;index<count;++index){
			if(bind.isSkinBone[index] && !animatedInBlend[index]) accumulate(index,bind.bindRotations[index],bind.bindPositions[index],weight);
		}
	}
	for(size_t i=0;i<count;++i){
		if(pose.hasRotation[i]) pose.rotations[i].Normalize(); else pose.rotations[i]=aiQuaternion();
	}
	return true;
}
inline void ComposeBones(const ModelData& model,const LocalPose& pose,std::vector<BONE>& outBones){
	outBones=model.m_Bones;
	const size_t count=outBones.size();
	for(size_t i=0;i<count;++i){
		outBones[i].AnimationMatrix=aiMatrix4x4(aiVector3D(1,1,1),pose.rotations[i],pose.positions[i]);
	}
	const aiMatrix4x4 root(aiVector3D(1,1,1),aiQuaternion(DirectX::XM_PI,0,0),aiVector3D(0,0,0));
	UpdateMatrices(model,PoseCache(model),root,outBones);
}
inline bool Evaluate(const ModelData& model,const std::vector<AnimationBlend>& blends,float frame,std::vector<BONE>& outBones){
	if(!model.AiScene || blends.empty() || model.m_Bones.empty()){
		outBones.clear();
		return false;
	}
	const size_t count=model.m_Bones.size();
	const ModelPoseCache& bind=PoseCache(model);
	LocalPose pose;
	if(!AccumulateLocalPose(model,blends,frame,bind,count,pose)){ outBones.clear(); return false; }
	ComposeBones(model,pose,outBones);
	return true;
}

// ---- Animator (ISSUE-060) ----------------------------------------------------------------

inline const std::string* FindBoneName(const ModelData& model,size_t boneIndex){
	for(const auto& [name,index]:model.m_BoneIndexMap) if(index==boneIndex) return &name;
	return nullptr;
}
// Bone の親までの Model 空間変換 (Animation Root の 180° yaw を含む)。localOf(boneIndex) が祖先 Bone の Local 行列を返す。
// UpdateMatrices と同じ規則 (Bone Map に無い Node は掛けない、Scene Root は enableRootMotion の時だけ)。
template<typename LocalOf>
inline aiMatrix4x4 ParentChain(const ModelData& model,const aiNode* node,LocalOf&& localOf){
	std::vector<const aiNode*> ancestors;
	for(const aiNode* parent=node ? node->mParent : nullptr;parent;parent=parent->mParent) ancestors.push_back(parent);
	aiMatrix4x4 chain(aiVector3D(1,1,1),aiQuaternion(DirectX::XM_PI,0,0),aiVector3D(0,0,0));
	for(auto it=ancestors.rbegin();it!=ancestors.rend();++it){
		const aiNode* ancestor=*it;
		const auto found=model.m_BoneIndexMap.find(ancestor->mName.C_Str());
		if(found==model.m_BoneIndexMap.end()) continue;
		if(!model.enableRootMotion && ancestor==model.AiScene->mRootNode) continue;
		chain=chain*localOf(found->second);
	}
	return chain;
}
// Root Motion 用: Clip の Channel を持たない祖先を Evaluate と同じ規則 (Skin Bone は Bind、他は Identity) で並べた親変換。
inline aiMatrix4x4 BindParentChain(const ModelData& model,size_t boneIndex){
	if(!model.AiScene) return aiMatrix4x4();
	const std::string* name=FindBoneName(model,boneIndex);
	const aiNode* node=name ? FindNodeByName(model.AiScene->mRootNode,*name) : nullptr;
	if(!node) return aiMatrix4x4();
	SkinBindPose bind;
	BuildSkinBindPose(model,model.m_Bones.size(),bind);
	return ParentChain(model,node,[&](uint32_t index){
		if(index<bind.isSkinBone.size() && bind.isSkinBone[index]){
			return aiMatrix4x4(aiVector3D(1,1,1),bind.rotations[index],bind.positions[index]);
		}
		return aiMatrix4x4();
	});
}
// lockBone の Model 空間での水平位置 (x, z) を Bind 位置に揃える。高さ (y) と回転はそのまま。
inline void LockRootMotionBone(const ModelData& model,int32_t lockBone,LocalPose& pose){
	if(lockBone<0 || static_cast<size_t>(lockBone)>=pose.positions.size()) return;
	const aiNode* node=PoseCache(model).boneNodes[lockBone];
	if(!node) return;
	const aiMatrix4x4 chain=ParentChain(model,node,[&](uint32_t index){
		return aiMatrix4x4(aiVector3D(1,1,1),pose.rotations[index],pose.positions[index]);
	});
	aiVector3D scale; aiQuaternion bindRotation; aiVector3D bindPosition;
	node->mTransformation.Decompose(scale,bindRotation,bindPosition);
	const aiVector3D current=chain*pose.positions[lockBone];
	const aiVector3D bindModel=chain*bindPosition;
	aiMatrix4x4 inverse=chain;
	inverse.Inverse();
	pose.positions[lockBone]=inverse*aiVector3D(bindModel.x,current.y,bindModel.z);
}
// Base Layer (blends) の上に Animator の追加 Layer を重ね、Root Motion 固定を掛けて Bone 行列を作る。
//   Override: Base を weight × mask[bone] の割合で Layer の Pose へ寄せる (Layer が値を持つ Bone だけ)。
//   Additive: Layer の Pose と「同じ Clip の 0 秒の Pose」の差分を weight × mask[bone] だけ Base に掛ける。
inline bool EvaluateLayered(const ModelData& model,const std::vector<AnimationBlend>& blends,float frame,
	const std::vector<AnimationLayerBlend>& layers,int32_t rootMotionLockBone,std::vector<BONE>& outBones){
	if(!model.AiScene || blends.empty() || model.m_Bones.empty()){
		outBones.clear();
		return false;
	}
	const size_t count=model.m_Bones.size();
	const ModelPoseCache& bind=PoseCache(model);
	LocalPose pose;
	if(!AccumulateLocalPose(model,blends,frame,bind,count,pose)){ outBones.clear(); return false; }
	LocalPose layerPose;
	LocalPose referencePose;
	for(const AnimationLayerBlend& layer:layers){
		if(layer.weight<=0.0f || layer.blends.empty()) continue;
		if(!AccumulateLocalPose(model,layer.blends,0.0f,bind,count,layerPose)) continue;
		if(layer.additive){
			std::vector<AnimationBlend> reference=layer.blends;
			for(AnimationBlend& blend:reference) blend.animationStartTime=0.0f;
			if(!AccumulateLocalPose(model,reference,0.0f,bind,count,referencePose)) continue;
		}
		for(size_t i=0;i<count;++i){
			if(!layerPose.hasRotation[i]) continue;
			const float mask=layer.boneMask.empty() ? 1.0f : (i<layer.boneMask.size() ? layer.boneMask[i] : 0.0f);
			const float weight=std::clamp(layer.weight*mask,0.0f,1.0f);
			if(weight<=0.0f) continue;
			if(layer.additive){
				aiQuaternion inverseReference=referencePose.rotations[i];
				inverseReference.Conjugate();
				const aiQuaternion delta=inverseReference*layerPose.rotations[i];
				aiQuaternion weighted;
				aiQuaternion::Interpolate(weighted,aiQuaternion(),delta,weight);
				pose.rotations[i]=pose.rotations[i]*weighted;
				pose.rotations[i].Normalize();
				pose.positions[i]+=(layerPose.positions[i]-referencePose.positions[i])*weight;
			} else {
				aiQuaternion blended;
				aiQuaternion::Interpolate(blended,pose.rotations[i],layerPose.rotations[i],weight);
				blended.Normalize();
				pose.rotations[i]=blended;
				pose.positions[i]=pose.positions[i]*(1.0f-weight)+layerPose.positions[i]*weight;
			}
			pose.hasRotation[i]=true;
		}
	}
	LockRootMotionBone(model,rootMotionLockBone,pose);
	ComposeBones(model,pose,outBones);
	return true;
}

// 今の姿勢での Bone の Model 空間の変換。物を持たせる (FollowComponent)、骨に当たり判定を付ける (ColliderComponent) 時に使う。
// evaluated は ModelRendererComponent::evaluatedBones。空 (停止中など) なら初期姿勢を返す。
inline bool BoneTransform(const ModelData& model,const std::vector<BONE>& evaluated,const std::string& name,aiMatrix4x4& out){
	const auto found=model.m_BoneIndexMap.find(name);
	if(found==model.m_BoneIndexMap.end() || found->second>=model.m_Bones.size()) return false;
	if(evaluated.size()==model.m_Bones.size()){
		out=evaluated[found->second].WorldMatrix;
		return true;
	}
	// 頂点に付いた骨は Offset の逆、それ以外は Node の並びから。どちらも、表示と同じく向きを 180 度直す。
	const aiMatrix4x4 root(aiVector3D(1,1,1),aiQuaternion(DirectX::XM_PI,0,0),aiVector3D(0,0,0));
	if(!model.AiScene) return false;
	for(unsigned int m=0;m<model.AiScene->mNumMeshes;++m){
		const aiMesh* mesh=model.AiScene->mMeshes[m];
		for(unsigned int b=0;mesh && b<mesh->mNumBones;++b){
			if(name!=mesh->mBones[b]->mName.C_Str()) continue;
			aiMatrix4x4 bind=mesh->mBones[b]->mOffsetMatrix;
			out=root*bind.Inverse();
			return true;
		}
	}
	aiMatrix4x4 chain;
	for(const aiNode* node=FindNodeByName(model.AiScene->mRootNode,name);node && node!=model.AiScene->mRootNode;node=node->mParent) chain=node->mTransformation*chain;
	out=root*chain;
	return true;
}

inline bool SkinCPU(const ModelData& model,const std::vector<BONE>& bones,std::vector<std::vector<VERTEX_3D>>& output){
	if(!model.AiScene || !model.m_DeformVertex || bones.empty()){
		output.clear();
		return false;
	}
	output.clear();
	output.resize(model.AiScene->mNumMeshes);
	for(uint32_t meshIndex=0;meshIndex<model.AiScene->mNumMeshes;++meshIndex){
		const aiMesh* mesh=model.AiScene->mMeshes[meshIndex];
		if(!mesh) continue;
		const auto& deformVertices=model.m_DeformVertex[meshIndex];
		if(deformVertices.size()<mesh->mNumVertices) return false;
		auto& vertices=output[meshIndex];
		vertices.resize(mesh->mNumVertices);
		for(uint32_t vertexIndex=0;vertexIndex<mesh->mNumVertices;++vertexIndex){
			const DEFORM_VERTEX& deform=deformVertices[vertexIndex];
			aiVector3D position(0,0,0),normal(0,0,0);
			for(uint32_t influence=0;influence<4;++influence){
				const float weight=deform.BoneWeight[influence];
				const uint32_t boneIndex=deform.BoneIndex[influence];
				if(weight<=0.0f || boneIndex>=bones.size()) continue;
				const aiMatrix4x4& matrix=bones[boneIndex].Matrix;
				aiVector3D p=mesh->mVertices[vertexIndex]; p*=matrix; position+=p*weight;
				if(mesh->mNormals){
					aiMatrix3x3 normalMatrix(matrix); normalMatrix=normalMatrix.Inverse().Transpose();
					aiVector3D n=mesh->mNormals[vertexIndex]; n*=normalMatrix; normal+=n*weight;
				}
			}
			if(normal.SquareLength()>0.0f) normal.Normalize();
			VERTEX_3D& vertex=vertices[vertexIndex];
			vertex.Position={position.x,position.y,position.z};
			vertex.Normal={normal.x,normal.y,normal.z};
			vertex.Tangent=mesh->mTangents ? DirectX::XMFLOAT3{mesh->mTangents[vertexIndex].x,mesh->mTangents[vertexIndex].y,mesh->mTangents[vertexIndex].z} : DirectX::XMFLOAT3{0,1,0};
			vertex.TexCoord=mesh->HasTextureCoords(0) ? DirectX::XMFLOAT2{mesh->mTextureCoords[0][vertexIndex].x,mesh->mTextureCoords[0][vertexIndex].y} : DirectX::XMFLOAT2{0,0};
			vertex.Diffuse=MeshVertexColor(*mesh,vertexIndex);
		}
	}
	return true;
}
}
