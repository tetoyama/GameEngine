// =======================================================================
//
// cameraComponent.h
//
// =======================================================================
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <DirectXMath.h>

#include "Interface/IComponent.h"
#include "Backends/myVector2.h"
#include "Backends/myVector3.h"
#include "Resources/Data/vertexShaderData.h"
#include "Resources/Data/pixelShaderData.h"
#include "Scene/Component/cameraLook.h"
#include "Scene/PostGraph/PostNodeTypes.h"
#include "sceneManager.h"

struct TextureData;

// Inspector Preview互換用の一時・非所有Handle。
// Native D3D型も参照Countも持たず、PostEffectPassが有効期間を管理する。
struct CameraPostEffectPreviewHandle {
	std::uintptr_t value = 0;

	explicit operator bool() const noexcept {
		return value != 0;
	}

	void* Get() const noexcept {
		return reinterpret_cast<void*>(value);
	}

	void Set(const void* pointer) noexcept {
		value = reinterpret_cast<std::uintptr_t>(pointer);
	}

	void Reset() noexcept {
		value = 0;
	}
};

// PostEffect Graphの永続設定を保持する。
// Texture / RTV / SRVなどのGPU Runtime所有権はPostEffectPass側にある。
struct CameraPostEffect {
	std::shared_ptr<PixelShaderData> ps;
	std::shared_ptr<VertexShaderData> vs;
	std::string name;
	bool enabled = true;
	Vector2 nodePos{-1.0f, -1.0f};
	DirectX::XMFLOAT4 Param{0.0f, 0.0f, 0.0f, 0.0f};
	bool initialized = false;
	std::vector<int> inputPins;
	int outputPin = -1;
	float resolutionScale = 1.0f;
	int mipLevels = 1;

	// 内蔵ノードの種類と調整値。Shader (既定) は ps / vs / Param を使う。
	PostNodeKind kind = PostNodeKind::Shader;
	PostNodeValues values{};
	std::shared_ptr<TextureData> image;
	std::string imagePath;
	std::vector<int> moreOutputPins;                          // 2 つ目以降の出力 (GBuffer)
	std::map<std::string, std::vector<float>> variables;      // Shader の変数 (b10) のうち、初期値から変えた物

	// Serialization対象外。PostEffectPassが毎回更新・無効化する。
	CameraPostEffectPreviewHandle srv;
	bool inUse = true;               // 画面に影響するか (描画側が書く)
};

struct CameraPostEffectLink {
	int id = -1;
	int startNode = -1;
	int endNode = -1;
	int startAttr = -1;
	int endAttr = -1;
};

// カメラ設定とポストエフェクトGraph状態を保持するComponent。
// YAML・Graph計算・Inspector実装はOperations配下へ分離する。
class CameraComponent {
public:
	// 互換用の非所有参照。将来はOperations呼出時の引数だけに限定する。
	SceneContext* context = nullptr;

	std::vector<CameraPostEffect> postEffects;
	std::vector<CameraPostEffectLink> postEffectLinks;
	CameraPostEffect screenInputNode;
	CameraPostEffect screenOutputNode;

	int nextLinkId = 1;
	int nextPinId = 1;
	bool initialized = false;
	bool postEffectGraphDirty = true;
	float postEffectEditorZoom = 1.0f;
	float lastAppliedPostEffectEditorZoom = -1.0f;
	bool postEffectNodesInUse = false;          // 描画側が書く: 下の 2 つが有効
	int postEffectPassCount = 0;                // 直前の描画で実行した回数
	int postEffectPreviewRequest = 0;           // Inspector が開いている間だけ Preview を描く (残り Frame 数)
	enum class PostShaderState { Ready, Compiling, Failed, Separate };
	PostShaderState postEffectShaderState = PostShaderState::Ready;   // 描画側が書く: グラフから作った Shader の様子
	bool postEffectSeparate = false;            // 確認用: まとめずに 1 ノードずつ描く (保存しない)
	bool postEffectSourceRequest = false;       // 作った Shader の中身を postEffectSource に書いてもらう
	std::string postEffectSource;
	std::vector<int> cachedSortedPostEffectIndices;
	std::vector<std::vector<int>> cachedResolvedPostEffectInputs;

	bool isLock = false;
	Vector3 Target{0.0f, 0.0f, 0.0f};
	float NearClip = 0.01f;
	float FarClip = 1024.0f;
	float FOV = 1.0f;
	bool Orthographic = false;          // 平行投影 (2D や見下ろし)。遠くても大きさが変わらない
	float OrthographicSize = 5.0f;      // 平行投影で、画面の中央から上端までの高さ (m)
	DirectX::XMMATRIX viewMatrix{};
	CameraLook look;

	YAML::Node encode();
	bool decode(SceneContext* context, const YAML::Node& node);
	void inspector(SceneContext* context);

	DirectX::XMMATRIX ProjectionMatrix(float aspect) const {
		return Orthographic
			? DirectX::XMMatrixOrthographicLH(OrthographicSize * 2.0f * aspect, OrthographicSize * 2.0f, NearClip, FarClip)
			: DirectX::XMMatrixPerspectiveFovLH(FOV, aspect, NearClip, FarClip);
	}

	void InvalidatePostEffectGraphCache();
	void RebuildPostEffectGraphCache();
	const std::vector<int>& TopologicalSortPostEffects();
	const std::vector<int>& GetResolvedPostEffectInputs(int effectIndex);
};

#include "Operations/CameraPostEffectGraph.h"
#include "Operations/CameraPostEffectNodes.h"
#include "Operations/CameraComponentSerialization.h"
#include "Operations/CameraComponentInspector.h"
