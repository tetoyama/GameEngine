// =======================================================================
//
// PoseTransforms.h
//
// 計算済みの骨の姿勢 (evaluatedBones) を後から動かす処理で共有する、行列の小さな道具 (FootIKSystem、PoseAdjust)。
//
// =======================================================================
#pragma once

#include <string_view>

#include <DirectXMath.h>

#include "Resources/Data/modelData.h"
#include "Scene/System/Animation/FootIKMath.h"

namespace posetools {

// FBX Pivot の補助 Node (<bone>_$AssimpFbx$_*) は、骨として数えない。
inline bool IsHelper(const aiNode* node){ return std::string_view(node->mName.C_Str()).find("_$AssimpFbx$_") != std::string_view::npos; }
inline const aiNode* ParentBone(const aiNode* node){
	for(node = node ? node->mParent : nullptr; node && IsHelper(node); node = node->mParent){}
	return node;
}
inline int IndexOf(const ModelData& model, const aiNode* node){
	const auto found = node ? model.m_BoneIndexMap.find(node->mName.C_Str()) : model.m_BoneIndexMap.end();
	return found == model.m_BoneIndexMap.end() ? -1 : static_cast<int>(found->second);
}
inline aiMatrix4x4 FromRowMajor(const DirectX::XMMATRIX& matrix){   // DirectX は行ベクトル、Assimp は列ベクトル
	DirectX::XMFLOAT4X4 m;
	DirectX::XMStoreFloat4x4(&m, DirectX::XMMatrixTranspose(matrix));
	return aiMatrix4x4(m._11, m._12, m._13, m._14, m._21, m._22, m._23, m._24, m._31, m._32, m._33, m._34, m._41, m._42, m._43, m._44);
}
// from にある点を to へ移し、そこを中心に q で回す変換。
inline aiMatrix4x4 Move(footik::Q q, footik::V3 from, footik::V3 to){
	aiMatrix4x4 m(aiQuaternion(q.w, q.x, q.y, q.z).GetMatrix());
	const footik::V3 t = to - footik::Rotate(q, from);
	m.a4 = t.x; m.b4 = t.y; m.c4 = t.z;
	return m;
}

} // namespace posetools
