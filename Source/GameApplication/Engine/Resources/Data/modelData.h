// =======================================================================
// 
// modelData.h
// 
// =======================================================================
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <d3d11.h>
#include <DirectXMath.h>
#include "Shader/Common.hlsl"

#include "assimp/cimport.h"
#include "assimp/scene.h"
#include "assimp/postprocess.h"
#include "assimp/matrix4x4.h"

#include "Scene/System/Render/Lod/MeshLod.h"
#include "modelMaterialTypes.h"
#include "modelAssimpMaterialPropertyNormalization.h"

class GraphicsContext;
struct aiScene;

struct SKINNING_INPUT_VERTEX {
	DirectX::XMFLOAT3 Position;
	DirectX::XMFLOAT3 Normal;
	DirectX::XMFLOAT2 TexCoord;
	uint32_t BoneIndex[4];
	float BoneWeight[4];
	DirectX::XMFLOAT4 Diffuse;
};

// 頂点カラー。持たない Mesh は白。
inline DirectX::XMFLOAT4 MeshVertexColor(const aiMesh& mesh, unsigned int vertex){
	if(!mesh.HasVertexColors(0)) return {1.0f, 1.0f, 1.0f, 1.0f};
	const aiColor4D& color = mesh.mColors[0][vertex];
	return {color.r, color.g, color.b, color.a};
}

struct DEFORM_VERTEX {
	aiVector3D Position;
	aiVector3D Normal;
	uint32_t BoneIndex[4];
	float BoneWeight[4];
};

struct BONE {
	aiMatrix4x4 Matrix;
	aiMatrix4x4 AnimationMatrix;
	aiMatrix4x4 OffsetMatrix;
	aiMatrix4x4 WorldMatrix;
};

struct AnimationBlend {
	std::string name;
	float weight = 0.0f;
	float animationStartTime = 0.0f;
	bool isLoop = true;
};

// Animator (ISSUE-060) の追加 Layer。Base Layer は ModelRendererComponent::blendedAnimations。
// AnimationPoseEvaluator::EvaluateLayered が Base の局所 Pose の上に順に重ねる。
struct AnimationLayerBlend {
	std::vector<AnimationBlend> blends;
	float weight = 1.0f;
	// false: Override (Base を weight × mask で置き換える)。true: Additive (Clip の 0 秒からの差分を足す)。
	bool additive = false;
	// Bone Index → 0..1。空なら全 Bone 1。
	std::vector<float> boneMask;
};

// 姿勢の計算 (AnimationPoseEvaluator) が Model ごとに一度だけ調べる、骨の対応。中身は Model から決まる値だけ。
// 作って使うのは Pose.Calculate の Task だけなので、排他はしない。
struct ModelPoseCache {
	struct Node {
		std::int32_t parent = -1;   // nodes の中の番号 (親は必ず前にある)
		std::int32_t bone = -1;
	};
	const aiScene* scene = nullptr;
	std::size_t boneCount = 0;
	std::vector<Node> nodes;
	std::vector<const aiNode*> boneNodes;   // Bone 番号 → Node
	std::vector<bool> isSkinBone;
	std::vector<aiQuaternion> bindRotations;
	std::vector<aiVector3D> bindPositions;
};

namespace clipedit { struct ClipEdit; class BakedClip; }

struct AnimationData {
	std::string FilePath;
	const aiScene* Scene = nullptr;
	aiAnimation* Animation = nullptr;
	bool isImported = true;

	// `.clip` (ClipEdit.h) の時だけ。Animation は Baked の中を指し、EditSource は Scene の中の元の動き (無ければ null)。
	std::shared_ptr<clipedit::BakedClip> Baked;
	const aiAnimation* EditSource = nullptr;
	std::string EditSourceName;
	long long EditStamp = 0;             // 読んだ File の更新時刻

	// Channel ごとの Bone 番号 (-1 = この Model に無い)。AnimationPoseEvaluator が最初の計算で作る。
	mutable const aiAnimation* BoundAnimation = nullptr;
	mutable std::vector<std::int32_t> ChannelBones;

	void Release(){
		if(Baked){
			Animation = nullptr;
			EditSource = nullptr;
			Baked.reset();
		}
		if(isImported && Scene){
			aiReleaseImport(Scene);
			Scene = nullptr;
			Animation = nullptr;
		}
	}
};

// Assimp Meshから抽出したBackend非依存の共有Geometry Source。
// 移行中は既存D3D11 Buffer生成にも使用し、次工程でRenderSystem/RHI側の
// Model Geometry Runtime生成元へ切り替える。
struct ModelMeshGeometryCpuData {
	std::vector<VERTEX_3D> vertices;
	std::vector<std::uint32_t> indices;
	bool skinned = false;                      // 骨で変形する (塊に分けない)

	// 三角形を減らした段 (BuildModelLods)。bufferIndices は indices の後ろに各段を続けたもの。段が無ければ空。
	MeshLodTable lods;
	std::vector<std::uint32_t> bufferIndices;

	const std::vector<std::uint32_t>& BufferIndices() const noexcept {
		return bufferIndices.empty() ? indices : bufferIndices;
	}

	bool IsValid() const noexcept {
		return !vertices.empty() && !indices.empty();
	}
};

struct ModelData {
public:
	ModelData(){
		OutputDebugStringA(("Created ModelData " + FilePath + "\n").c_str());
	}

	~ModelData(){
		OutputDebugStringA(("Destroyed ModelData " + FilePath + "\n").c_str());
		Release();
	}

	void Release();

	std::string FilePath = "";
	bool isBlender = false;
	bool SetTexture = false;
	const aiScene* AiScene = nullptr;

	// Backend非依存CPU Geometry。Native Bufferと寿命を分離し、RHI移行時の
	// 再生成元として保持する。
	std::vector<ModelMeshGeometryCpuData> MeshGeometry;

	// MeshGeometryの内容・並び・Vertex Layout解釈が変化した場合に必ず進める。
	// 要素数が同一の頂点差し替えもRuntime再生成対象にするため、Pointerや
	// vector sizeだけを変更判定へ使用しない。
	std::uint64_t GetGeometryRevision() const noexcept {
		return m_geometryRevision;
	}

	std::uint64_t MarkGeometryDirty() noexcept {
		++m_geometryRevision;
		if(m_geometryRevision == 0){
			++m_geometryRevision;
		}
		return m_geometryRevision;
	}

	// Import時に正規化されたAsset-local定義。配列IndexはRuntime走査用、
	// IDはScene保存とReimport追従用として分離する。
	std::vector<ModelSubMeshDefinition> SubMeshes;
	std::vector<ImportedMaterialDefinition> ImportedMaterials;
	std::vector<ModelMaterialImportDiagnostic> MaterialImportDiagnostics;

	// Loader分割中の移行Bridge。既に明示定義が与えられている場合は保持し、
	// 未正規化のAssimp Sceneだけを最初のRender Extraction前に変換する。
	// AdapterはaiMaterialPropertyを直接読み、Assimp実装Libraryへ依存しない。
	bool EnsureMaterialDefinitionsNormalized(){
		if(m_materialDefinitionsNormalized){
			return true;
		}
		if(!SubMeshes.empty() || !ImportedMaterials.empty()){
			m_materialDefinitionsNormalized = true;
			return true;
		}
		if(!AiScene){
			return false;
		}
		m_materialDefinitionsNormalized =
			ModelAssimpMaterialNormalization::Normalize(
				AiScene,
				ImportedMaterials,
				SubMeshes,
				MaterialImportDiagnostics
			);
		return m_materialDefinitionsNormalized;
	}

	void InvalidateMaterialDefinitions() noexcept {
		SubMeshes.clear();
		ImportedMaterials.clear();
		MaterialImportDiagnostics.clear();
		m_materialDefinitionsNormalized = false;
	}

	bool AreMaterialDefinitionsNormalized() const noexcept {
		return m_materialDefinitionsNormalized;
	}

	std::size_t ResolvedSubMeshCount() const noexcept {
		return SubMeshes.empty() ? MeshGeometry.size() : SubMeshes.size();
	}

	const ModelSubMeshDefinition* FindSubMesh(
		ModelSubMeshID id
	) const noexcept {
		if(id == InvalidModelSubMeshID){
			return nullptr;
		}
		for(const ModelSubMeshDefinition& subMesh : SubMeshes){
			if(subMesh.id == id){
				return &subMesh;
			}
		}
		return nullptr;
	}

	const ImportedMaterialDefinition* FindImportedMaterial(
		ImportedMaterialID id
	) const noexcept {
		if(id == InvalidImportedMaterialID){
			return nullptr;
		}
		for(const ImportedMaterialDefinition& material : ImportedMaterials){
			if(material.id == id){
				return &material;
			}
		}
		return nullptr;
	}

	// Legacy通常描画互換。生成・所有は段階的にRenderSystem/RHIへ移す。
	std::vector<ID3D11Buffer*> VertexBuffer;
	std::vector<ID3D11Buffer*> IndexBuffer;
	std::unordered_map<std::string, ID3D11ShaderResourceView*> m_Texture;

	std::vector<BONE> m_Bones;
	std::unordered_map<std::string, uint32_t> m_BoneIndexMap;
	bool enableRootMotion = false;

	std::unordered_map<std::string, AnimationData> m_Animation;
	mutable ModelPoseCache m_poseCache;
	std::vector<DEFORM_VERTEX>* m_DeformVertex = nullptr;

	std::vector<ID3D11Buffer*> m_SkinInputBuffer;
	std::vector<ID3D11ShaderResourceView*> m_SkinInputSRV;
	std::vector<ID3D11Buffer*> m_SkinOutputUAVBuffer;
	std::vector<ID3D11UnorderedAccessView*> m_SkinOutputUAV;
	std::vector<ID3D11Buffer*> m_SkinOutputVB;

	ID3D11Buffer* m_BoneCB = nullptr;
	ID3D11Buffer* m_InfoCB = nullptr;

	void CreateSkinningBuffers(GraphicsContext* ctx);
	void UpdateAndDispatchSkinning(
		GraphicsContext* ctx,
		std::vector<ID3D11Buffer*>& dynamicVertexBuffers
	);

	void CreateBone(aiNode* Node);
	void UpdateBoneMatrix(aiNode* Node, aiMatrix4x4 Parent);

	void LoadAnimation(const char* FileName, const char* Name);

	// Clip FileをFile単位の共有Keyで1回だけImportし、そのKeyを返す (失敗時は空)。
	// Keyは解決済みPathから決まるため、同じModelの別Instanceが別Clipを選んでも衝突しない。
	// 各InstanceはこのKeyを自分のAnimationBlend::nameに入れる (旧来の固定名 "Idle" 等は共有ModelData上で
	// 最初のInstanceのClipに固定されていた)。
	std::string AcquireAnimationClip(const char* fileName);

	// edit を焼き込んで key の動きにする。既にあれば中身だけ替えるので、再生中の物にもそのまま映る。
	// 元の動きの File が読めない時は false (その場合も、初期姿勢からの動きとして使える)。
	bool SetClipEdit(const std::string& key, const clipedit::ClipEdit& edit, const std::string& filePath);
	static std::string ClipKey(const std::string& fileName);
	void MarkClipSaved(const std::string& key);          // 今の中身が File と同じになった
	void ReloadClip(const std::string& key);             // File の中身へ戻す
	bool BindPose(const std::string& bone, aiQuaternion& rotation, aiVector3D& position) const;   // Skin の骨でなければ false

	bool HasImportedAnimationSource(const std::string& filePath) const;

	// 共有ModelDataへ同じSource Pathを重複Importしない公開入口。
	void LoadAnimationSource(const char* fileName, const char* name){
		if(!fileName || !name || fileName[0] == '\0' || name[0] == '\0'){
			return;
		}
		if(HasImportedAnimationSource(fileName)){
			return;
		}
		LoadAnimation(fileName, name);
	}

	void RemoveAnimation(const std::string& name){
		auto it = m_Animation.find(name);
		if(it != m_Animation.end()){
			it->second.Release();
			m_Animation.erase(it);
		}
	}

	void UpdateBoneAnimation(
		const std::vector<AnimationBlend>& anims,
		float frame
	);

	void CPU_Skinning(
		const std::vector<DEFORM_VERTEX>& deformVertices,
		const aiMesh* mesh,
		VERTEX_3D* outVertex
	) const;

private:
	std::uint64_t m_geometryRevision = 1;
	bool m_materialDefinitionsNormalized = false;
};