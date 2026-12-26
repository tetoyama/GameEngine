// =======================================================================
//
// VoxelRenderer.h
//
// 1 つのブロックの世界の GPU 側: 画像の配列、立方体の面、遠景、水。
// 立方体は 2 × 4 × 2 個 (32 × 64 × 32 m) を 1 つの Batch にまとめ、描く回数を減らす。
// 作るのは VoxelSystem、描くのは VoxelFeature (GBuffer と水) と ShadowMapPass (影)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <DirectXMath.h>
#include <d3d11.h>
#include <wrl/client.h>

#include "Voxel/VoxelStreamer.h"

struct PixelShaderData;
struct VertexShaderData;
struct RenderPassContext;
struct SceneManagerContext;
struct VoxelWorldComponent;

class VoxelRenderer {
public:
	// Voxel.hlsli の CbVoxelView。
	struct ViewConstants {
		DirectX::XMFLOAT4X4 viewProjection, inverse;
		DirectX::XMFLOAT4 camera, wind, screen;
		DirectX::XMUINT4 object;
		DirectX::XMFLOAT4 water, waterColor, look;
	};

	// Script が 1 Frame ごとに並べる箱と札 (VoxelScriptAPI.h の ScriptVoxelProp)。VoxelItemVS.hlsl の VoxelProp と同じ並び。
	struct Prop {
		DirectX::XMFLOAT3 position; float yaw;
		DirectX::XMFLOAT3 size; float pitch;
		std::uint32_t surface, flags; float light, cut;
		DirectX::XMFLOAT4 color;
	};
	std::vector<Prop> props;
	// 画像の名前 → 番号。無ければ -1。
	int LayerOf(const std::string& name) const { const auto found = m_layers.find(name); return found == m_layers.end() ? -1 : found->second; }
	// 雨の当たる高さを、見る場所の周りから少しずつ調べる。
	void UpdateRain(const voxel::Streamer& streamer, const DirectX::XMFLOAT4& camera);

	VoxelRenderer(SceneManagerContext* context, const voxel::Rules& rules);
	~VoxelRenderer();

	bool EnsureResources();
	bool HasColumn(int x, int z) const { return m_columns.contains({x, z}); }
	void OriginChanged(){ m_originChanged = true; }
	// できた物を受け取る。all = false なら 1 Frame に送る量を抑える。
	void Upload(voxel::Streamer& streamer, int originX, int originY, int originZ, bool all);

	ViewConstants MakeConstants(const RenderPassContext& view, const VoxelWorldComponent& settings, std::uint32_t contextID, std::uint32_t entity,
		std::uint32_t width, std::uint32_t height, const voxel::Streamer& streamer) const;
	bool HasWater() const { return m_anyWater; }

	void DrawGBuffer(ID3D11DeviceContext* dc, const ViewConstants& constants);
	void DrawShadow(ID3D11DeviceContext* dc, const RenderPassContext& light, const VoxelWorldComponent& settings, bool perspective);
	// 水面。b7 / t25 / t27 (SceneLook) は呼ぶ側が用意する。
	void DrawWater(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* position);
	void DrawRain(ID3D11DeviceContext* dc, const ViewConstants& constants);
	void DrawUnderwater(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* depth);

private:
	template<typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
	struct Box { DirectX::XMFLOAT3 low, high; };
	struct Range { UINT start = 0, count = 0; };
	struct Batch {
		ComPtr<ID3D11Buffer> buffer, constants;
		ComPtr<ID3D11ShaderResourceView> view;
		Range opaque, dark, leaves, cards, water;
		Box lit{}, all{};
		std::map<voxel::CubeKey, std::shared_ptr<const voxel::ChunkMesh>> cubes;      // 面のある立方体だけ
		std::array<std::array<float, 3>, 4> grass{}, foliage{};
	};
	struct Far {
		ComPtr<ID3D11Buffer> buffer, constants;
		ComPtr<ID3D11ShaderResourceView> view;
		Box box{};
		bool water = false;
		ComPtr<ID3D11Buffer> treeBuffer;
		ComPtr<ID3D11ShaderResourceView> trees;
		UINT treeCount = 0;
		int step = 0;
	};
	struct Pixels;                                       // 読み終えた画像
	enum Shader { SolidVS, CardVS, FarVS, WaterVS, FarWaterVS, ScreenVS, FarTreeVS, ItemVS, RainVS, kVertexShaders };
	enum PixelShader { SolidPS, LeafPS, CardPS, FarPS, WaterPS, UnderwaterPS, ShadowPS, FarTreePS, ItemPS, RainPS, kPixelShaders };

	bool CreateTextures(Pixels& pixels);
	void EnsureIndices(UINT quads);
	void BuildBatch(const voxel::CubeKey& key, Batch& batch);
	void UploadFar(voxel::FarResult&& result);
	void WriteBatchConstants(const voxel::CubeKey& key, Batch& batch);
	void WriteFarConstants(const voxel::FarKey& key, Far& tile);
	void UpdateMask(ID3D11DeviceContext* dc);
	void CollectFar(const voxel::FarKey& key, const DirectX::XMFLOAT4& camera, const DirectX::XMMATRIX& matrix, std::vector<const Far*>& out) const;
	bool FarReady(const voxel::FarKey& key) const;
	void Bind(ID3D11DeviceContext* dc, const ViewConstants& constants);
	void Use(ID3D11DeviceContext* dc, Shader vertex, int pixel) const;
	void DrawProps(ID3D11DeviceContext* dc, bool shadow);
	void DrawRange(ID3D11DeviceContext* dc, const Batch& batch, const Range& range, UINT perQuad = 1) const;

	SceneManagerContext* m_context;
	const voxel::Rules& m_rules;
	int m_originX = 0, m_originY = 0, m_originZ = 0;
	bool m_originChanged = true, m_ready = false, m_failed = false, m_anyWater = false, m_maskChanged = true;

	std::map<voxel::CubeKey, Batch> m_batches;
	std::set<voxel::ColumnKey> m_columns;                // 外から見える立方体が全部そろった列。遠景はここを抜く
	std::map<voxel::FarKey, Far> m_far;
	std::vector<voxel::CubeResult> m_waiting;
	std::vector<voxel::FarResult> m_waitingFar;

	std::future<std::unique_ptr<Pixels>> m_loading;
	std::vector<std::shared_ptr<VertexShaderData>> m_vertexShaders;
	std::vector<std::shared_ptr<PixelShaderData>> m_pixelShaders;
	ComPtr<ID3D11ShaderResourceView> m_colors, m_details, m_surfaces, m_mask, m_treeShapes;
	ComPtr<ID3D11Texture2D> m_maskTexture;
	std::vector<std::uint8_t> m_maskPixels;
	ComPtr<ID3D11Buffer> m_viewBuffer, m_indices, m_farIndices;
	ComPtr<ID3D11Buffer> m_propBuffer;
	ComPtr<ID3D11ShaderResourceView> m_propView, m_rainFloor;
	ComPtr<ID3D11Texture2D> m_rainTexture;
	std::vector<float> m_rainHeights;
	int m_rainNext = 0;
	bool m_rainReady = false;
	std::unordered_map<std::string, int> m_layers;
	UINT m_indexQuads = 0, m_farIndexCount = 0;
	ComPtr<ID3D11SamplerState> m_sampler, m_clamp, m_wrap;
	ComPtr<ID3D11DepthStencilState> m_depthWrite, m_depthRead, m_depthOff;
	ComPtr<ID3D11RasterizerState> m_cull, m_twoSided;
	ComPtr<ID3D11BlendState> m_overlay;
};
