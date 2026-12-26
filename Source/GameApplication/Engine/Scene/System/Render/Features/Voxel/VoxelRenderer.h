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
		DirectX::XMFLOAT4 water, waterColor, look, drift, season, press, here, cloud;
	};

	// Script が 1 Frame ごとに並べる箱と札 (VoxelScriptAPI.h の ScriptVoxelProp)。VoxelItemVS.hlsl の VoxelProp と同じ並び。
	struct Prop {
		DirectX::XMFLOAT3 position; float yaw;
		DirectX::XMFLOAT3 size; float pitch;
		std::uint32_t surface, flags; float light, cut;
		DirectX::XMFLOAT4 color;
	};
	// 草の葉を生やす、草の面 1 m 分。VoxelBladeVS.hlsl の BladeTile と同じ並び。
	struct BladeTile { DirectX::XMFLOAT3 at; std::uint32_t info, tint; float temperature; std::uint32_t segments; float density; };
	std::vector<Prop> props;
	// 切り離されて動く物 (Scene/System/Voxel/VoxelBodies.h)。面は切り離した時の世界の座標のままで、pose が動かす。Voxel.hlsli の CbVoxelBody と同じ並び。
	struct Pose { std::array<DirectX::XMFLOAT4, 3> turn{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}}; DirectX::XMFLOAT4 pivot{}, at{}, mark{0, 0, 0, -1}; };
	void SetBody(std::uint32_t id, std::vector<std::pair<voxel::CubeKey, std::shared_ptr<const voxel::ChunkMesh>>> meshes, const voxel::Streamer& streamer);
	void MoveBody(std::uint32_t id, const Pose& pose);
	void RemoveBody(std::uint32_t id){ m_bodies.erase(id); }
	void MarkBody(std::uint32_t id, const std::array<int, 3>& cell, float progress){ m_marked = id; m_markCell = cell; m_markProgress = progress; }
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

	// Player View の縦横比。画面の上の位置を求める Script のため。
	void SetAspect(float aspect) noexcept { m_aspect = aspect; }
	float Aspect() const noexcept { return m_aspect; }
	ViewConstants MakeConstants(const RenderPassContext& view, const VoxelWorldComponent& settings, std::uint32_t contextID, std::uint32_t entity,
		std::uint32_t width, std::uint32_t height, const voxel::Streamer& streamer) const;
	bool HasWater() const { return m_anyWater; }

	void DrawGBuffer(ID3D11DeviceContext* dc, const ViewConstants& constants);
	void DrawShadow(ID3D11DeviceContext* dc, const RenderPassContext& light, const VoxelWorldComponent& settings, bool perspective);
	// 水面。b7 / t25 / t27 (SceneLook) は呼ぶ側が用意する。
	void DrawWater(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* position);
	void DrawRain(ID3D11DeviceContext* dc, const ViewConstants& constants);
	void DrawClouds(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* depth);
	// 描く物があるか。雨は、箱の中のどこかで降っていれば描く。
	static bool HasRain(const ViewConstants& constants);
	static bool HasLeaves(const ViewConstants& constants){ return constants.here.z > 0.01f; }
	static bool HasClouds(const ViewConstants& constants){ return constants.cloud.w > 0.0f || constants.season.y > 0.0f; }
	void DrawUnderwater(ID3D11DeviceContext* dc, const ViewConstants& constants, ID3D11ShaderResourceView* depth);

private:
	float m_aspect = 16.0f / 9.0f;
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
		std::array<std::array<float, 2>, 4> climate{};
		std::vector<BladeTile> blades;                       // 位置は、まとまりの角から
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
	enum Shader { SolidVS, CardVS, FarVS, WaterVS, FarWaterVS, ScreenVS, FarTreeVS, ItemVS, RainVS, BladeVS, kVertexShaders };
	enum PixelShader { SolidPS, LeafPS, CardPS, FarPS, WaterPS, UnderwaterPS, ShadowPS, FarTreePS, ItemPS, RainPS, BladePS, CloudPS, CloudMapPS, kPixelShaders };

	bool CreateTextures(Pixels& pixels);
	void EnsureIndices(UINT quads);
	void UseBody(ID3D11DeviceContext* dc, const Pose* pose);       // nullptr = 動かない物
	void BuildBatch(const voxel::CubeKey& key, Batch& batch);
	void UploadFar(voxel::FarResult&& result);
	void WriteBatchConstants(const voxel::CubeKey& key, Batch& batch);
	void WriteFarConstants(const voxel::FarKey& key, Far& tile);
	void UpdateMask(ID3D11DeviceContext* dc);
	void CollectFar(const voxel::FarKey& key, const DirectX::XMFLOAT4& camera, const DirectX::XMMATRIX& matrix, std::vector<const Far*>& out) const;
	bool FarReady(const voxel::FarKey& key) const;
	void Bind(ID3D11DeviceContext* dc, const ViewConstants& constants);
	void Use(ID3D11DeviceContext* dc, Shader vertex, int pixel) const;
	void DrawBlades(ID3D11DeviceContext* dc, const ViewConstants& constants, const DirectX::XMMATRIX& matrix);
	void DrawProps(ID3D11DeviceContext* dc, bool shadow);
	void DrawRange(ID3D11DeviceContext* dc, const Batch& batch, const Range& range, UINT perQuad = 1) const;

	SceneManagerContext* m_context;
	const voxel::Rules& m_rules;
	int m_originX = 0, m_originY = 0, m_originZ = 0;
	bool m_originChanged = true, m_ready = false, m_failed = false, m_anyWater = false, m_maskChanged = true;

	std::map<voxel::CubeKey, Batch> m_batches;
	struct Body { std::map<voxel::CubeKey, Batch> parts; Pose pose; Box box{}; };
	std::map<std::uint32_t, Body> m_bodies;
	std::uint32_t m_marked = 0;                          // 目立たせるマス
	std::array<int, 3> m_markCell{};
	float m_markProgress = 0.0f;
	ComPtr<ID3D11Buffer> m_bodyBuffer;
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
	ComPtr<ID3D11ShaderResourceView> m_propView, m_rainFloor, m_cloudMap;
	ComPtr<ID3D11RenderTargetView> m_cloudTarget;        // マスごとの雲の厚さ (VoxelCloudMapPS)
	ComPtr<ID3D11Texture2D> m_rainTexture;
	struct BladeRing { ComPtr<ID3D11Buffer> buffer; ComPtr<ID3D11ShaderResourceView> view; std::vector<BladeTile> tiles; };
	std::array<BladeRing, 3> m_blades;                   // 近い順に、1 マスの本数が半分ずつになる
	std::vector<float> m_rainHeights;                    // 高さと、葉の茂りの組
	int m_rainNext = 0;
	bool m_rainReady = false;
	std::unordered_map<std::string, int> m_layers;
	UINT m_indexQuads = 0, m_farIndexCount = 0;
	ComPtr<ID3D11SamplerState> m_sampler, m_clamp, m_wrap;
	ComPtr<ID3D11DepthStencilState> m_depthWrite, m_depthRead, m_depthOff;
	ComPtr<ID3D11RasterizerState> m_cull, m_twoSided;
	ComPtr<ID3D11BlendState> m_overlay;
};
