// =======================================================================
// 
// modelLoader.h
// 
// =======================================================================
#pragma once
#include "ResourceLoader.h"

#include <memory>
#include <string>
#include <filesystem>

#include "Resources/Data/modelData.h"
#include "Resources/Data/modelImportCache.h"
#include "Resources/Data/modelLods.h"
#include "Graphics/graphicsContext.h"

#include "Resources/Loader/textureImage.h"
#include "Backends/Assimp/material.h"
#include "Backends/Assimp/scene.h"
#include "Backends/Assimp/cimport.h"
#include "Backends/Assimp/postprocess.h"
#include "Backends/Assimp/matrix4x4.h"
#include "Backends/Assimp/config.h"
#include "Assets/AssetDatabase.h"

#pragma comment (lib, "assimp-vc143-mt.lib")

#include <cassert>

// 材質が参照する画像 (色 / 法線 / 高さ / 粗さ / 金属 / AO / 発光) を読む。
// 埋め込み (.glb / FBX) と外部ファイルの両方。Key は材質の Texture 参照 (ModelMaterialLegacyD3D11Bridge が引く) と同じ文字列。
inline void LoadModelTextures(ModelData& model, const std::string& modelPath, GraphicsContext* context){
	const aiScene* scene = model.AiScene;
	auto add = [&](const std::string& key, ID3D11ShaderResourceView* view){
		if(!view || key.empty() || model.m_Texture.contains(key)) return;
		view->AddRef();   // m_Texture が Key ごとに 1 参照を持つ
		model.m_Texture[key] = view;
		model.SetTexture = true;
	};
	auto upload = [&](textureimage::Image& image, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view){
		textureimage::GenerateMips(image);
		return SUCCEEDED(textureimage::CreateView(context->GetDevice(), image, view.GetAddressOf())) && view;
	};

	for(unsigned int i = 0; i < scene->mNumTextures; ++i){
		const aiTexture* source = scene->mTextures[i];
		if(!source || !source->pcData) continue;
		textureimage::Image image;
		HRESULT hr = E_FAIL;
		if(source->mHeight == 0){
			hr = DirectX::LoadFromWICMemory(source->pcData, source->mWidth, DirectX::WIC_FLAGS_IGNORE_SRGB, &image.metadata, image.pixels);
			if(FAILED(hr)) hr = DirectX::LoadFromTGAMemory(source->pcData, source->mWidth, &image.metadata, image.pixels);
		}else{
			// 圧縮されていない埋め込みは BGRA8 の画素列。
			DirectX::Image raw{};
			raw.width = source->mWidth;
			raw.height = source->mHeight;
			raw.format = DXGI_FORMAT_B8G8R8A8_UNORM;
			raw.rowPitch = raw.width * 4;
			raw.slicePitch = raw.rowPitch * raw.height;
			raw.pixels = const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(source->pcData));
			hr = image.pixels.InitializeFromImage(raw);
			if(SUCCEEDED(hr)) image.metadata = image.pixels.GetMetadata();
		}
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
		if(FAILED(hr) || !upload(image, view)){
			OutputDebugStringA(("Failed to load embedded texture of: " + modelPath + "\n").c_str());
			continue;
		}
		add("*" + std::to_string(i), view.Get());
		add(source->mFilename.C_Str(), view.Get());
	}

	namespace fs = std::filesystem;
	const fs::path directory = project::PathFromEngineString(modelPath).parent_path();
	static constexpr aiTextureType kTypes[] = {
		aiTextureType_BASE_COLOR, aiTextureType_DIFFUSE, aiTextureType_NORMAL_CAMERA, aiTextureType_NORMALS,
		aiTextureType_HEIGHT, aiTextureType_DIFFUSE_ROUGHNESS, aiTextureType_METALNESS,
		aiTextureType_AMBIENT_OCCLUSION, aiTextureType_LIGHTMAP, aiTextureType_EMISSION_COLOR, aiTextureType_EMISSIVE
	};
	for(unsigned int i = 0; i < scene->mNumMaterials; ++i){
		for(const aiTextureType type : kTypes){
			aiString reference;
			if(scene->mMaterials[i]->GetTexture(type, 0, &reference) != AI_SUCCESS || reference.length == 0) continue;
			const std::string key = reference.C_Str();
			if(key[0] == '*' || model.m_Texture.contains(key)) continue;
			const fs::path relative = project::PathFromEngineString(key);
			const std::string fileName = key.substr(key.find_last_of("/\\") + 1);
			if(model.m_Texture.contains(fileName)) continue;

			// 書き出した人の環境の絶対パスが入っていることが多いので、モデルの隣も探す。
			fs::path file;
			for(const fs::path& candidate : { directory / relative, directory / relative.filename(), directory / "textures" / relative.filename() }){
				std::error_code ec;
				if(fs::is_regular_file(candidate, ec)){
					file = candidate;
					break;
				}
			}
			if(file.empty()){
				OutputDebugStringA(("Texture file not found: " + key + " (" + modelPath + ")\n").c_str());
				continue;
			}
			textureimage::Image image;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
			if(!textureimage::Load(file, image) || !upload(image, view)){
				OutputDebugStringA(("Failed to load texture: " + key + " (" + modelPath + ")\n").c_str());
				continue;
			}
			add(key, view.Get());
			add(fileName, view.Get());
		}
	}
}

// ImportCache の Key に入る。サムネイルなど、同じ Cache を使う側も同じ値で読む。
inline constexpr unsigned int kModelImportFlags = aiProcessPreset_TargetRealtime_MaxQuality | aiProcess_ConvertToLeftHanded /* | aiProcess_GenBoundingBoxes */;

inline std::shared_ptr<ModelData> LoadModelFromFile(const std::string& path, bool isBlender, GraphicsContext* context){

	auto model = std::make_shared<ModelData>();

	// ISSUE-053: .meta の Import 設定。既定 (Scale 1, UpAxis Auto) は従来と同じ経路。
	assets::ModelImportSettings import;
	if(const assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		if(auto record = database->FindByPath(path)) import = assets::ModelImportSettings::From(record->meta.settings);
	}
	if(import.upAxis == "Z") isBlender = true;       // Z-up (Blender) → Y-up
	else if(import.upAxis == "Y") isBlender = false;

	model->FilePath = path;
	model->SetTexture = false;
	model->isBlender = isBlender;

	// ISSUE-096: 後処理済みの aiScene を Library/ImportCache に保存し、次回からはそれを読む (modelImportCache.h)。
	model->AiScene = model_import_cache::ImportScene(path, kModelImportFlags, import.scale);

	if(!model->AiScene){
		model.reset();
		return nullptr;
	}

	model->MeshGeometry.resize(model->AiScene->mNumMeshes);
	model->VertexBuffer.resize(model->AiScene->mNumMeshes);
	model->IndexBuffer.resize(model->AiScene->mNumMeshes);

	//変形後頂点配列生成
	model->m_DeformVertex = new std::vector<DEFORM_VERTEX>[model->AiScene->mNumMeshes];

	//再帰的にボーン生成
	model->CreateBone(model->AiScene->mRootNode);

	DirectX::XMFLOAT3 Min, Max;

	bool hasBones = false;
	for (unsigned int m = 0; m < model->AiScene->mNumMeshes; m++) {
		if (model->AiScene->mMeshes[m]->HasBones()) {
			hasBones = true;
			break;
		}
	}

	for(unsigned int m = 0; m < model->AiScene->mNumMeshes; m++){

		aiMesh* mesh = model->AiScene->mMeshes[m];
		ModelMeshGeometryCpuData& geometry = model->MeshGeometry[m];

		// Backend非依存CPU頂点を生成し、既存D3D11 Bufferと将来のRHI Runtimeで共有する。
		{
			geometry.vertices.resize(mesh->mNumVertices);
			VERTEX_3D* vertex = geometry.vertices.data();

			for(unsigned int v = 0; v < mesh->mNumVertices; v++){

				if(v == 0 && m == 0){
					Min = Max = DirectX::XMFLOAT3(mesh->mVertices[v].x, mesh->mVertices[v].y, mesh->mVertices[v].z);
				} else{

					Min.x = (std::min)(mesh->mVertices[v].x, Min.x);
					Min.y = (std::min)(mesh->mVertices[v].y, Min.y);
					Min.z = (std::min)(mesh->mVertices[v].z, Min.z);

					Max.x = (std::max)(mesh->mVertices[v].x, Max.x);
					Max.y = (std::max)(mesh->mVertices[v].y, Max.y);
					Max.z = (std::max)(mesh->mVertices[v].z, Max.z);
				}
				if(mesh->HasPositions()){
					if(isBlender){
						vertex[v].Position = DirectX::XMFLOAT3(mesh->mVertices[v].x, -mesh->mVertices[v].z, mesh->mVertices[v].y);

					} else{
						vertex[v].Position = DirectX::XMFLOAT3(mesh->mVertices[v].x, mesh->mVertices[v].y, mesh->mVertices[v].z);
					}
				} else{
					vertex[v].Position = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
				}
				if(mesh->HasNormals()){
					if(isBlender){
						vertex[v].Normal = DirectX::XMFLOAT3(mesh->mNormals[v].x, -mesh->mNormals[v].z, mesh->mNormals[v].y);
					} else{
						vertex[v].Normal = DirectX::XMFLOAT3(mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z);
					}
				} else{
					vertex[v].Normal = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
				}
				if(mesh->HasTangentsAndBitangents()){
					if(isBlender){
						vertex[v].Tangent = DirectX::XMFLOAT3(mesh->mTangents[v].x, -mesh->mTangents[v].z, mesh->mTangents[v].y);
					} else{
						vertex[v].Tangent = DirectX::XMFLOAT3(mesh->mTangents[v].x, mesh->mTangents[v].y, mesh->mTangents[v].z);
					}
				} else{
					vertex[v].Tangent = DirectX::XMFLOAT3(0.0f, 1.0f, 0.0f);
				}
				vertex[v].Diffuse = MeshVertexColor(*mesh, v);

				if(mesh->HasTextureCoords(0)){
					vertex[v].TexCoord = DirectX::XMFLOAT2(mesh->mTextureCoords[0][v].x, mesh->mTextureCoords[0][v].y);
				} else{
					vertex[v].TexCoord = DirectX::XMFLOAT2(0.0f, 0.0f);
				}

				// Skinned Mesh: AnimationPoseEvaluator は Skeleton Root に Y軸 180度 (aiQuaternion(XM_PI, 0, 0) は
				// (roty, rotz, rotx) 引数) を掛ける。Clip が無い時の Bind Pose (この静的頂点) にも同じ回転を掛け、
				// Clip の有無で向きが反転しないようにする。Skinning 入力 (生の aiMesh 頂点) は変更しない。
				if(mesh->HasBones() && !isBlender){
					vertex[v].Position = DirectX::XMFLOAT3(-vertex[v].Position.x, vertex[v].Position.y, -vertex[v].Position.z);
					vertex[v].Normal = DirectX::XMFLOAT3(-vertex[v].Normal.x, vertex[v].Normal.y, -vertex[v].Normal.z);
					vertex[v].Tangent = DirectX::XMFLOAT3(-vertex[v].Tangent.x, vertex[v].Tangent.y, -vertex[v].Tangent.z);
				}


			}

			D3D11_BUFFER_DESC bd = {};
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.ByteWidth = sizeof(VERTEX_3D) * mesh->mNumVertices;
			bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

			D3D11_SUBRESOURCE_DATA sd = {};
			sd.pSysMem = geometry.vertices.data();

			context->GetDevice()->CreateBuffer(&bd, &sd, &model->VertexBuffer[m]);
		}
		if (hasBones) {

			if (mesh->HasBones()) {

			}
		}


		// Backend非依存CPU Indexを生成し、既存D3D11 Bufferと将来のRHI Runtimeで共有する。
		{
			geometry.skinned = mesh->HasBones();
			geometry.indices.resize(static_cast<std::size_t>(mesh->mNumFaces) * 3u);
			std::uint32_t* index = geometry.indices.data();

			for (unsigned int f = 0; f < mesh->mNumFaces; f++) {
				const aiFace* face = &mesh->mFaces[f];

				// つぶれた三角形は Assimp が線や点に変える。範囲外を読まず、描かれない三角形にする。
				for (unsigned int corner = 0; corner < 3; corner++) {
					index[f * 3 + corner] = face->mNumIndices == 3 ? face->mIndices[corner] : 0u;
				}
			}

			D3D11_BUFFER_DESC bd = {};

			bd.Usage = D3D11_USAGE_DEFAULT;
			bd.ByteWidth = sizeof(std::uint32_t) * mesh->mNumFaces * 3;
			bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
			bd.CPUAccessFlags = 0;

			D3D11_SUBRESOURCE_DATA sd = {};

			sd.pSysMem = geometry.indices.data();

			context->GetDevice()->CreateBuffer(&bd, &sd, &model->IndexBuffer[m]);
		}

		//変形後頂点データ初期化
		model->m_DeformVertex[m].reserve(mesh->mNumVertices);
		for (unsigned int v = 0; v < mesh->mNumVertices; v++) {
			DEFORM_VERTEX deformVertex;
			deformVertex.Position = mesh->mVertices[v];
			deformVertex.Normal = mesh->mNormals[v];

			for (unsigned int b = 0; b < 4; b++) {
				deformVertex.BoneIndex[b] = 0;
				deformVertex.BoneWeight[b] = 0.0f;
			}

			model->m_DeformVertex[m].push_back(deformVertex);
		}


		//ボーンデータ初期化
		for(unsigned int b = 0; b < mesh->mNumBones; b++){

			aiBone* bone = mesh->mBones[b];
			const std::string boneName = bone->mName.C_Str();

			// Model全体のBoneIndexを取得
			auto it = model->m_BoneIndexMap.find(boneName);
			if(it == model->m_BoneIndexMap.end()){
				continue; // Node階層に存在しないボーンは無視
			}

			const uint32_t boneIndex = it->second;

			// OffsetMatrix 設定
			model->m_Bones[boneIndex].OffsetMatrix = bone->mOffsetMatrix;

			// Weight 登録
			for(unsigned int w = 0; w < bone->mNumWeights; w++){

				const aiVertexWeight& vw = bone->mWeights[w];
				DEFORM_VERTEX& dv = model->m_DeformVertex[m][vw.mVertexId];

				// 空いているスロットに入れる（最大4）
				for(uint32_t i = 0; i < 4; i++){
					if(dv.BoneWeight[i] == 0.0f){
						dv.BoneIndex[i] = boneIndex;
						dv.BoneWeight[i] = vw.mWeight;
						break;
					}
				}
			}
		}

	}


	BuildModelLods(model->MeshGeometry);
	LoadModelTextures(*model, path, context);
	// 動きが別ファイルにある (Mixamo の "Without Skin" など) モデルも変形するので、骨があれば必ず用意する。
	if (hasBones) {
		for (unsigned int i = 0; i < model->AiScene->mNumAnimations; i++) {

			aiAnimation* animation = model->AiScene->mAnimations[i];
			std::string animName = animation->mName.C_Str();
			if (animName == "") {
				animName = "Anim_" + std::to_string(i);
			}

			AnimationData animationData;
			animationData.FilePath = model->FilePath;
			animationData.Scene = model->AiScene;
			animationData.isImported = false;
			animationData.Animation = animation;

			model->m_Animation[animName] = animationData;
		}

		model->CreateSkinningBuffers(context);
	}
	return model;
}
template<>
inline void ResourceLoader<ModelData>::SetupLoadFunc(void* contextPtr) {
	OutputDebugStringA("SetupLoadFunc ModelData called\n");
	auto context = static_cast<GraphicsContext*>(contextPtr);

	SetLoadFunction([=](const std::string& path, std::shared_ptr<void> argsPtr) -> std::shared_ptr<ModelData> {
		bool isBlender = false;

		if (argsPtr) {
			using ArgsTuple = std::tuple<std::decay_t<bool>>;
			auto tup = static_cast<ArgsTuple*>(argsPtr.get());
			isBlender = std::get<0>(*tup);
		}

		return LoadModelFromFile(path, isBlender, context);
	});
}
