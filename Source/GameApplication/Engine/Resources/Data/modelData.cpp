// =======================================================================
// 
// modelData.cpp
// 
// =======================================================================
#include "modelData.h"
#include "Backends/Assimp/material.h"
#include "Backends/Assimp/scene.h"
#include "Backends/Assimp/cimport.h"
#include "Backends/Assimp/postprocess.h"

#include "Graphics/graphicsContext.h"
#include "Project/ProjectAssetPaths.h"
#include "modelImportCache.h"
#include "Scene/System/Animation/ClipEditYaml.h"
#include "Scene/System/Render/Animation/AnimationPoseEvaluator.h"

aiQuaternion InterpolateRotation(
	float time,
	const aiNodeAnim* nodeAnim
){
	if(nodeAnim->mNumRotationKeys == 1)
		return nodeAnim->mRotationKeys[0].mValue;

	uint32_t index = 0;
	while(index + 1 < nodeAnim->mNumRotationKeys &&
		  time > (float)nodeAnim->mRotationKeys[index + 1].mTime){
		index++;
	}

	uint32_t nextIndex = index + 1;
	if(nextIndex >= nodeAnim->mNumRotationKeys)
		return nodeAnim->mRotationKeys[index].mValue;

	float t1 = (float)nodeAnim->mRotationKeys[index].mTime;
	float t2 = (float)nodeAnim->mRotationKeys[nextIndex].mTime;
	float factor = (time - t1) / (t2 - t1);

	aiQuaternion out;
	aiQuaternion::Interpolate(
		out,
		nodeAnim->mRotationKeys[index].mValue,
		nodeAnim->mRotationKeys[nextIndex].mValue,
		factor
	);
	out.Normalize();
	return out;
}
aiVector3D InterpolatePosition(
	float time,
	const aiNodeAnim* nodeAnim
){
	if(nodeAnim->mNumPositionKeys == 1)
		return nodeAnim->mPositionKeys[0].mValue;

	uint32_t index = 0;
	while(index + 1 < nodeAnim->mNumPositionKeys &&
		  time > (float)nodeAnim->mPositionKeys[index + 1].mTime){
		index++;
	}

	uint32_t nextIndex = index + 1;
	if(nextIndex >= nodeAnim->mNumPositionKeys)
		return nodeAnim->mPositionKeys[index].mValue;

	float t1 = (float)nodeAnim->mPositionKeys[index].mTime;
	float t2 = (float)nodeAnim->mPositionKeys[nextIndex].mTime;
	float factor = (time - t1) / (t2 - t1);

	return
		nodeAnim->mPositionKeys[index].mValue * (1.0f - factor) +
		nodeAnim->mPositionKeys[nextIndex].mValue * factor;
}

void ModelData::Release(){
	// ----------------------------
	// classic buffers
	// ----------------------------
	for(auto*& vb : VertexBuffer){
		if(vb){
			vb->Release(); vb = nullptr;
		}
	}
	for(auto*& ib : IndexBuffer){
		if(ib){
			ib->Release(); ib = nullptr;
		}
	}
	VertexBuffer.clear();
	IndexBuffer.clear();

	// ----------------------------
	// textures
	// ----------------------------
	if(SetTexture){
		for(auto& pair : m_Texture){
			if(pair.second){
				pair.second->Release();
			}
		}
		m_Texture.clear();
	}

	// ----------------------------
	// animations (imported scenes only)
	// ----------------------------
	for(auto& pair : m_Animation){
		if(pair.second.isImported && pair.second.Scene){
			aiReleaseImport(pair.second.Scene);
			pair.second.Scene = nullptr;
		}
	}
	m_Animation.clear();
	m_poseCache = {};

	// ----------------------------
	// deform data
	// ----------------------------
	delete[] m_DeformVertex;
	m_DeformVertex = nullptr;

	// ============================================================
	// GPU skinning resources
	// ============================================================

	for(auto*& b : m_SkinInputBuffer){
		if(b){
			b->Release(); b = nullptr;
		}
	}
	for(auto*& s : m_SkinInputSRV){
		if(s){
			s->Release(); s = nullptr;
		}
	}
	for(auto*& b : m_SkinOutputUAVBuffer){
		if(b){
			b->Release(); b = nullptr;
		}
	}
	for(auto*& u : m_SkinOutputUAV){
		if(u){
			u->Release(); u = nullptr;
		}
	}
	for(auto*& vb : m_SkinOutputVB){
		if(vb){
			vb->Release(); vb = nullptr;
		}
	}

	m_SkinInputBuffer.clear();
	m_SkinInputSRV.clear();
	m_SkinOutputUAVBuffer.clear();
	m_SkinOutputUAV.clear();
	m_SkinOutputVB.clear();

	// ----------------------------
	// constant buffers
	// ----------------------------
	if(m_BoneCB){
		m_BoneCB->Release();
		m_BoneCB = nullptr;
	}
	if(m_InfoCB){
		m_InfoCB->Release();
		m_InfoCB = nullptr;
	}

	// ----------------------------
	// Assimp scene
	// ----------------------------
	if(AiScene){
		aiReleaseImport(AiScene);
		AiScene = nullptr;
	}
}

void ModelData::CreateBone(aiNode* node){
	std::string name = node->mName.C_Str();

	if(m_BoneIndexMap.find(name) == m_BoneIndexMap.end()){
		uint32_t index = (uint32_t)m_Bones.size();
		m_BoneIndexMap[name] = index;
		m_Bones.push_back(BONE{});
	}

	for(uint32_t i = 0; i < node->mNumChildren; i++){
		CreateBone(node->mChildren[i]);
	}
}


void ModelData::UpdateBoneMatrix(aiNode* node, aiMatrix4x4 Matrix) {

	uint32_t index = m_BoneIndexMap[node->mName.C_Str()];
	BONE& bone = m_Bones[index];
	aiMatrix4x4 worldMatrix = Matrix;
	if(enableRootMotion || node != AiScene->mRootNode){
		worldMatrix = Matrix * bone.AnimationMatrix;
		bone.WorldMatrix = worldMatrix;
		bone.Matrix = worldMatrix * bone.OffsetMatrix;
	}
	for (unsigned int i = 0; i < node->mNumChildren; i++) {

		UpdateBoneMatrix(node->mChildren[i], worldMatrix);
	}
}

static long long FileStamp(const std::string& path){
	std::error_code error;
	const auto time = std::filesystem::last_write_time(project::PathFromEngineString(path), error);
	return error ? 0 : static_cast<long long>(time.time_since_epoch().count());
}

std::string ModelData::AcquireAnimationClip(const char* fileName){
	if(!fileName || fileName[0] == '\0'){
		return {};
	}
	const std::string key = ClipKey(fileName);
	const auto found = m_Animation.find(key);
	if(found == m_Animation.end()){
		LoadAnimation(fileName, key.c_str());
	} else if(found->second.Baked && found->second.EditStamp != FileStamp(found->second.FilePath)){
		ReloadClip(key);      // 編集画面で保存された
	}
	return m_Animation.contains(key) ? key : std::string{};
}

std::string ModelData::ClipKey(const std::string& fileName){
	return "clip:" + project::ResolveAssetPathWithFallback(fileName);
}

void ModelData::MarkClipSaved(const std::string& key){
	if(const auto found = m_Animation.find(key); found != m_Animation.end()) found->second.EditStamp = FileStamp(found->second.FilePath);
}

void ModelData::ReloadClip(const std::string& key){
	const auto found = m_Animation.find(key);
	if(found == m_Animation.end()) return;
	const std::string path = found->second.FilePath;
	LoadAnimation(path.c_str(), key.c_str());
}

bool ModelData::BindPose(const std::string& bone, aiQuaternion& rotation, aiVector3D& position) const {
	const auto index = m_BoneIndexMap.find(bone);
	if(!AiScene || index == m_BoneIndexMap.end()) return false;
	const ModelPoseCache& cache = AnimationPoseEvaluator::PoseCache(*this);
	if(index->second >= cache.isSkinBone.size() || !cache.isSkinBone[index->second]) return false;
	rotation = cache.bindRotations[index->second];
	position = cache.bindPositions[index->second];
	return true;
}

bool ModelData::HasImportedAnimationSource(const std::string& filePath) const {
	// LoadAnimation は解決済みPathを FilePath に保存するので、比較も解決済みPathで行う。
	const std::string resolved = project::ResolveAssetPathWithFallback(filePath);
	for(const auto& [name, animation] : m_Animation){
		(void)name;
		if(animation.isImported && (animation.FilePath == filePath || animation.FilePath == resolved)){
			return true;
		}
	}
	return false;
}

// glTF の Clip は、動かさない成分にも「そのファイルの骨の初期位置」の Key が 1 個入って読み込まれる。
// そのまま使うと、体格の違うモデルの骨の長さが Clip の人形の長さで上書きされる。回転だけの Channel からは外す。
static void DropRestPositionKeys(const aiScene* scene, const std::string& path){
	const size_t dot = path.rfind('.');
	std::string extension = dot == std::string::npos ? std::string() : path.substr(dot);
	for(char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	if(extension != ".glb" && extension != ".gltf") return;
	for(unsigned int a = 0; a < scene->mNumAnimations; ++a){
		const aiAnimation* animation = scene->mAnimations[a];
		for(unsigned int c = 0; animation && c < animation->mNumChannels; ++c){
			aiNodeAnim* channel = animation->mChannels[c];
			if(!channel || channel->mNumPositionKeys != 1) continue;
			const aiNode* node = AnimationPoseEvaluator::FindNodeByName(scene->mRootNode, channel->mNodeName.C_Str());
			if(!node) continue;
			const aiMatrix4x4& rest = node->mTransformation;
			if((channel->mPositionKeys[0].mValue - aiVector3D(rest.a4, rest.b4, rest.c4)).Length() < 1.0e-4f) channel->mNumPositionKeys = 0;   // 配列は Assimp が片付ける
		}
	}
}

bool ModelData::SetClipEdit(const std::string& key, const clipedit::ClipEdit& edit, const std::string& filePath){
	AnimationData& data = m_Animation[key];
	data.FilePath = filePath;
	data.isImported = true;
	const std::string wanted = edit.source.empty() ? std::string() : edit.source + "|" + edit.sourceClip;
	bool found = true;
	if(!data.Baked || data.EditSourceName != wanted){
		if(data.Scene) aiReleaseImport(data.Scene);
		data.Scene = nullptr;
		data.EditSource = nullptr;
		data.EditSourceName = wanted;
		// `.clip` を元にはできない (自分を指すと終わらない)。
		if(!edit.source.empty() && !clipedit::IsClipFile(project::PathFromEngineString(edit.source))){
			const std::string resolved = project::ResolveAssetPathWithFallback(edit.source);
			data.Scene = model_import_cache::ImportScene(resolved.c_str(), aiProcess_ConvertToLeftHanded);
			if(data.Scene){
				DropRestPositionKeys(data.Scene, resolved);
				for(unsigned int i = 0; i < data.Scene->mNumAnimations && !data.EditSource; ++i){
					if(edit.sourceClip.empty() || edit.sourceClip == data.Scene->mAnimations[i]->mName.C_Str()) data.EditSource = data.Scene->mAnimations[i];
				}
			}
		}
	}
	if(!edit.source.empty() && !data.EditSource) found = false;
	if(!data.Baked) data.Baked = std::make_shared<clipedit::BakedClip>();
	data.Baked->Bake(edit, data.EditSource, [&](const std::string& bone, clipedit::Pose& out){ return BindPose(bone, out.rotation, out.position); });
	data.Animation = &data.Baked->animation;
	data.BoundAnimation = nullptr;       // 骨の並びが変わったかもしれないので、結び直させる
	return found;
}

void ModelData::LoadAnimation(const char* FileName, const char* Name){
	if(!FileName || !Name || FileName[0] == '\0' || Name[0] == '\0'){
		return;
	}

	// 共有Cacheに同名Clipがある場合はImport自体を行わない。
	if(m_Animation.contains(Name)){
		return;
	}

	// Project起動時は相対パスを Project → Engine の順に解決する (Model本体の resourceLoader と同じ)。
	const std::string resolvedPath = project::ResolveAssetPathWithFallback(FileName);
	FileName = resolvedPath.c_str();

	if(clipedit::IsClipFile(project::PathFromEngineString(resolvedPath))){
		clipedit::ClipEdit edit;
		std::string error;
		if(!clipedit::Load(project::PathFromEngineString(resolvedPath), edit, &error)){
			OutputDebugStringA(("Failed to load clip: " + resolvedPath + ": " + error + "\n").c_str());
		} else{
			const std::string key = Name;
			if(!SetClipEdit(key, edit, resolvedPath)) OutputDebugStringA(("The source of the clip was not found: " + resolvedPath + ": " + edit.source + "\n").c_str());
			MarkClipSaved(key);
		}
		return;
	}

	const aiScene* primaryScene =
		model_import_cache::ImportScene(FileName, aiProcess_ConvertToLeftHanded);
	if(!primaryScene){
		OutputDebugStringA(
			("Failed to load animation file: " + std::string(FileName) + "\n").c_str()
		);
		return;
	}
	if(!primaryScene->HasAnimations()){
		OutputDebugStringA(
			("No animations found in file: " + std::string(FileName) + "\n").c_str()
		);
		aiReleaseImport(primaryScene);
		return;
	}

	DropRestPositionKeys(primaryScene, FileName);
	AnimationData primaryAnimation;
	primaryAnimation.FilePath = FileName;
	primaryAnimation.Scene = primaryScene;
	primaryAnimation.isImported = true;
	primaryAnimation.Animation = primaryScene->mAnimations[0];
	m_Animation.emplace(Name, primaryAnimation);

	// File内に複数Clipがある場合は、各Clipが独立してSceneを所有する。
	// 同名Keyの上書きとaiSceneの二重解放を避けるため、Native名ごとに別Importする。
	for(unsigned int index = 0; index < primaryScene->mNumAnimations; ++index){
		const aiAnimation* sourceAnimation = primaryScene->mAnimations[index];
		if(!sourceAnimation) continue;

		const std::string nativeName = sourceAnimation->mName.C_Str();
		if(nativeName.empty() || nativeName == Name ||
			m_Animation.contains(nativeName)){
			continue;
		}

		const aiScene* additionalScene =
			model_import_cache::ImportScene(FileName, aiProcess_ConvertToLeftHanded);
		if(!additionalScene || index >= additionalScene->mNumAnimations ||
			!additionalScene->mAnimations[index]){
			if(additionalScene){
				aiReleaseImport(additionalScene);
			}
			continue;
		}

		DropRestPositionKeys(additionalScene, FileName);
		AnimationData additionalAnimation;
		additionalAnimation.FilePath = FileName;
		additionalAnimation.Scene = additionalScene;
		additionalAnimation.isImported = true;
		additionalAnimation.Animation = additionalScene->mAnimations[index];
		m_Animation.emplace(nativeName, additionalAnimation);
	}
}

static float QuaternionDot(const aiQuaternion& a, const aiQuaternion& b){
	return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

void ModelData::UpdateBoneAnimation(
	const std::vector<AnimationBlend>& anims,
	float frame
){
	if(anims.empty()) return;

	float totalWeight = 0.0f;
	for(const auto& a : anims) totalWeight += a.weight;
	if(totalWeight <= 0.0f) return;

	const size_t boneCount = m_Bones.size();

	std::vector<aiQuaternion> accumRot(boneCount, aiQuaternion(0, 0, 0, 0));
	std::vector<aiVector3D>   accumPos(boneCount, aiVector3D(0, 0, 0));
	std::vector<bool>         hasRot(boneCount, false);

	for(const auto& anim : anims){
		if(anim.weight <= 0.0f) continue;

		auto itAnim = m_Animation.find(anim.name);
		if(itAnim == m_Animation.end()) continue;

		aiAnimation* animation = itAnim->second.Animation;
		if(!animation) continue;

		float time = frame + anim.animationStartTime;
		float duration = (float)animation->mDuration;

		float animTime;
		if(anim.isLoop){
			animTime = fmod(time, duration);
		} else{
			animTime = std::clamp(time, 0.0f, duration);
		}

		float w = anim.weight / totalWeight;

		for(unsigned int c = 0; c < animation->mNumChannels; c++){
			aiNodeAnim* nodeAnim = animation->mChannels[c];

			auto itBone = m_BoneIndexMap.find(nodeAnim->mNodeName.C_Str());
			if(itBone == m_BoneIndexMap.end()) continue;

			uint32_t idx = itBone->second;

			aiQuaternion rot = InterpolateRotation(animTime, nodeAnim);
			aiVector3D  pos = InterpolatePosition(animTime, nodeAnim);

			// ---- Quaternion Lerp (符号補正あり) ----
			if(hasRot[idx]){
				if(QuaternionDot(accumRot[idx], rot) < 0.0f){
					// Assimpのコンストラクタは (w, x, y, z) のため、
					// コンストラクタを使わず直接成分を反転させる
					rot.w = -rot.w;
					rot.x = -rot.x;
					rot.y = -rot.y;
					rot.z = -rot.z;
				}
			}

			accumRot[idx].x += rot.x * w;
			accumRot[idx].y += rot.y * w;
			accumRot[idx].z += rot.z * w;
			accumRot[idx].w += rot.w * w;
			hasRot[idx] = true;

			accumPos[idx] += pos * w;
		}
	}

	// 行列化
	for(size_t i = 0; i < boneCount; i++){
		aiQuaternion r = accumRot[i];
		if(hasRot[i]){
			r.Normalize();
		} else{
			r = aiQuaternion(); // identity
		}

		m_Bones[i].AnimationMatrix =
			aiMatrix4x4(aiVector3D(1, 1, 1), r, accumPos[i]);
	}

	aiMatrix4x4 rootMatrix(
		aiVector3D(1, 1, 1),
		aiQuaternion(DirectX::XM_PI, 0, 0),
		aiVector3D(0, 0, 0)
	);

	UpdateBoneMatrix(AiScene->mRootNode, rootMatrix);
}


void ModelData::CPU_Skinning(
	const std::vector<DEFORM_VERTEX>& deformVertices,
	const aiMesh* mesh,
	VERTEX_3D* outVertex
) const{
	for(unsigned int j = 0; j < mesh->mNumVertices; j++){
		const DEFORM_VERTEX& dv = deformVertices[j];

		aiVector3D blendedPos(0, 0, 0);
		aiVector3D blendedNormal(0, 0, 0);

		for(int k = 0; k < 4; k++){
			float w = dv.BoneWeight[k];
			if(w <= 0.0f) continue;

			const aiMatrix4x4& boneMat =
				m_Bones[dv.BoneIndex[k]].Matrix;

			aiVector3D p = mesh->mVertices[j];
			p *= boneMat;

			aiMatrix3x3 normalMat(boneMat);
			normalMat = normalMat.Inverse().Transpose();

			aiVector3D n = mesh->mNormals[j];
			n *= normalMat;

			blendedPos += p * w;
			blendedNormal += n * w;
		}

		blendedNormal.Normalize();

		outVertex[j].Position =
		{blendedPos.x, blendedPos.y, blendedPos.z};
		outVertex[j].Normal =
		{blendedNormal.x, blendedNormal.y, blendedNormal.z};

		if(mesh->HasTextureCoords(0)){
			outVertex[j].TexCoord =
			{
				mesh->mTextureCoords[0][j].x,
				mesh->mTextureCoords[0][j].y
			};
		} else{
			outVertex[j].TexCoord = {0.0f, 0.0f};
		}

		outVertex[j].Diffuse = MeshVertexColor(*mesh, j);
	}
}

void ModelData::CreateSkinningBuffers(GraphicsContext* ctx){
	ID3D11Device* dev = ctx->GetDevice();
	const size_t meshCount = AiScene->mNumMeshes;

	m_SkinInputBuffer.resize(meshCount);
	m_SkinInputSRV.resize(meshCount);

	m_SkinOutputUAVBuffer.resize(meshCount);
	m_SkinOutputUAV.resize(meshCount);
	m_SkinOutputVB.resize(meshCount);

	for(size_t m = 0; m < meshCount; ++m){
		aiMesh* mesh = AiScene->mMeshes[m];
		UINT vertexCount = mesh->mNumVertices;

		// ============================
		// Input StructuredBuffer (SRV)
		// ============================
		std::vector<SKINNING_INPUT_VERTEX> input(vertexCount);

		for(UINT v = 0; v < vertexCount; ++v){
			input[v].Position = {mesh->mVertices[v].x, mesh->mVertices[v].y, mesh->mVertices[v].z};
			input[v].Normal = mesh->mNormals ? DirectX::XMFLOAT3{mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z} : DirectX::XMFLOAT3{0,0,0};
			input[v].TexCoord = mesh->HasTextureCoords(0) ? DirectX::XMFLOAT2{mesh->mTextureCoords[0][v].x, mesh->mTextureCoords[0][v].y} : DirectX::XMFLOAT2{0,0};

			const DEFORM_VERTEX& dv = m_DeformVertex[m][v];
			for(int i = 0; i < 4; i++){
				input[v].BoneIndex[i] = dv.BoneIndex[i];
				input[v].BoneWeight[i] = dv.BoneWeight[i];
			}

			input[v].Diffuse = MeshVertexColor(*mesh, v);
		}

		D3D11_BUFFER_DESC inBD{};
		inBD.Usage = D3D11_USAGE_DEFAULT;
		inBD.ByteWidth = sizeof(SKINNING_INPUT_VERTEX) * vertexCount;
		inBD.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		inBD.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		inBD.StructureByteStride = sizeof(SKINNING_INPUT_VERTEX);

		D3D11_SUBRESOURCE_DATA inSD{};
		inSD.pSysMem = input.data();

		HRESULT hr = dev->CreateBuffer(&inBD, &inSD, &m_SkinInputBuffer[m]);
		assert(SUCCEEDED(hr));

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.Buffer.NumElements = vertexCount;

		hr = dev->CreateShaderResourceView(m_SkinInputBuffer[m], &srvDesc, &m_SkinInputSRV[m]);
		assert(SUCCEEDED(hr));

		// ============================
		// Output UAV Buffer
		// ============================
		D3D11_BUFFER_DESC outUAVBD{};
		outUAVBD.Usage = D3D11_USAGE_DEFAULT;
		outUAVBD.ByteWidth = sizeof(VERTEX_3D) * vertexCount;
		outUAVBD.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
		outUAVBD.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		outUAVBD.StructureByteStride = sizeof(VERTEX_3D);

		hr = dev->CreateBuffer(&outUAVBD, nullptr, &m_SkinOutputUAVBuffer[m]);
		assert(SUCCEEDED(hr));

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		uavDesc.Format = DXGI_FORMAT_UNKNOWN;
		uavDesc.Buffer.NumElements = vertexCount;

		hr = dev->CreateUnorderedAccessView(m_SkinOutputUAVBuffer[m], &uavDesc, &m_SkinOutputUAV[m]);
		assert(SUCCEEDED(hr));

		// ============================
		// VertexBuffer (描画用)
		// ============================
		D3D11_BUFFER_DESC vbBD{};
		vbBD.Usage = D3D11_USAGE_DYNAMIC;
		vbBD.ByteWidth = sizeof(VERTEX_3D) * vertexCount;
		vbBD.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		vbBD.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		hr = dev->CreateBuffer(&vbBD, nullptr, &m_SkinOutputVB[m]);
		assert(SUCCEEDED(hr));
	}

	// Bone CB
	{
		D3D11_BUFFER_DESC cbd{};
		cbd.Usage = D3D11_USAGE_DYNAMIC;
		cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		cbd.ByteWidth = sizeof(DirectX::XMMATRIX) * BONE_MAX_COUNT;
		dev->CreateBuffer(&cbd, nullptr, &m_BoneCB);
	}

	// Info CB
	{
		D3D11_BUFFER_DESC ibd{};
		ibd.Usage = D3D11_USAGE_DYNAMIC;
		ibd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		ibd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		ibd.ByteWidth = 16;
		dev->CreateBuffer(&ibd, nullptr, &m_InfoCB);
	}
}

void ModelData::UpdateAndDispatchSkinning(GraphicsContext* ctx, std::vector<ID3D11Buffer*>& dynamicVertexBuffers){
	ID3D11DeviceContext* dc = ctx->GetDeviceContext();
	const UINT MAX_BONES = BONE_MAX_COUNT;

	// 1) Bone palette
	std::vector<DirectX::XMMATRIX> bonePal(MAX_BONES, DirectX::XMMatrixIdentity());
	for(size_t i = 0; i < m_Bones.size() && i < MAX_BONES; ++i){
		const aiMatrix4x4& a = m_Bones[i].Matrix;
		DirectX::XMMATRIX m(a.a1, a.a2, a.a3, a.a4,
							a.b1, a.b2, a.b3, a.b4,
							a.c1, a.c2, a.c3, a.c4,
							a.d1, a.d2, a.d3, a.d4);
		bonePal[i] = m;
	}

	// 2) Update Bone CB
	D3D11_MAPPED_SUBRESOURCE mapped{};
	HRESULT hr = dc->Map(m_BoneCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
	assert(SUCCEEDED(hr));
	memcpy(mapped.pData, bonePal.data(), sizeof(DirectX::XMMATRIX) * MAX_BONES);
	dc->Unmap(m_BoneCB, 0);

	// 3) Dispatch per mesh
	for(size_t m = 0; m < AiScene->mNumMeshes; ++m){
		aiMesh* mesh = AiScene->mMeshes[m];
		const uint32_t vertexCount = mesh->mNumVertices;

		// Info CB
		D3D11_MAPPED_SUBRESOURCE mapInfo{};
		hr = dc->Map(m_InfoCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapInfo);
		assert(SUCCEEDED(hr));
		reinterpret_cast<uint32_t*>(mapInfo.pData)[0] = vertexCount;
		dc->Unmap(m_InfoCB, 0);

		// Bind SRV/UAV/CB
		dc->CSSetShaderResources(0, 1, &m_SkinInputSRV[m]);
		dc->CSSetUnorderedAccessViews(0, 1, &m_SkinOutputUAV[m], nullptr);
		dc->CSSetConstantBuffers(0, 1, &m_BoneCB);
		dc->CSSetConstantBuffers(1, 1, &m_InfoCB);

		// Dispatch CS
		dc->CSSetShader(ctx->GetSkinningShader(), nullptr, 0);
		uint32_t group = (vertexCount + 63) / 64;
		dc->Dispatch(group, 1, 1);

		// Unbind
		ID3D11UnorderedAccessView* nullUAV = nullptr;
		dc->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
		ID3D11ShaderResourceView* nullSRV = nullptr;
		dc->CSSetShaderResources(0, 1, &nullSRV);
		dc->CSSetShader(nullptr, nullptr, 0);

		// --- GPU 内で CopyResource して描画用 VertexBuffer に転送 ---
		dc->CopyResource(dynamicVertexBuffers[m], m_SkinOutputUAVBuffer[m]);
	}
}
