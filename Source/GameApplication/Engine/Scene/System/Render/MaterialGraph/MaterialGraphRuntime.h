// =======================================================================
//
// MaterialGraphRuntime.h
//
// 材質グラフ (.matgraph) を読み、材質の Shader に差し込んで描く。
//
//   ・同じファイルは 1 つだけ読み、使う材質で共有する。エディタの編集は保存前でもすぐ全部に映る。
//   ・Shader は描画の種類 (GBuffer / StaticBatch / Shadow / Forward) ごとに作る。
//     最初の 1 回だけその場で作り、編集中の作り直しは裏で行って、できるまでは前の絵を保つ。
//   ・値と画像は描くたびに渡すので、変えても作り直さない。
//
// =======================================================================
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "Scene/Component/materialGraphSettings.h"
#include "Scene/MaterialGraph/MaterialGraph.h"
#include "System/Render/GeneratedShaderLibrary.h"

class GraphicsContext;
class ResourceService;
struct SceneManagerContext;
struct TextureData;

struct MaterialGraphAsset {
	// 1 つの描画の種類で、今使っている Shader とその値の並び。
	struct Variant {
		std::string key;
		std::shared_ptr<const matgraph::Program> program;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;   // WorldOffset があるグラフだけ
		std::vector<std::array<float, 4>> values;
		std::vector<std::shared_ptr<TextureData>> images;
		std::uint64_t revision = 0;       // values / images を作った時の revision
		std::uint64_t generation = 0;     // shader を探した時の世代
	};
	std::string path;
	std::filesystem::path file;
	std::filesystem::file_time_type written{};
	matgraph::Graph graph;
	std::shared_ptr<const matgraph::Program> program;
	std::map<std::string, Variant> variants;
	std::uint64_t revision = 1;           // graph が変わるたびに増える
	std::string error;                    // 読めない・つなぎ方の間違い・HLSL のエラー
	std::string reported;                 // ログへ出した error
	int errorNode = -1;
	bool editing = false;                 // エディタに未保存の変更がある (ファイルの変化で上書きしない)
};

// 差し込む先の Shader (Source/Shader からの相対、拡張子なし)。
namespace materialgraphbase {
inline const std::string GBuffer = "GBufferPS";
inline const std::string StaticBatch = "StaticBatchGBufferPS";
inline const std::string Shadow = "shadowPS";
inline const std::string Forward = "AutoGen/ForwardRenderingPS_";   // + 材質の番号
inline const std::string Vertex = "commonVS";       // StaticBatch 以外で共通
}

class MaterialGraphRuntime {
public:
	static MaterialGraphRuntime& Instance();

	// Frame の先頭で 1 回。
	void Update(SceneManagerContext& context);
	void Release();
	void SourceChanged(){ m_library.SourceChanged(); }

	std::shared_ptr<MaterialGraphAsset> Load(const std::string& path);
	// エディタから。保存していない変更もその場で絵に出す。
	void Edit(MaterialGraphAsset& asset, const matgraph::Graph& graph);
	bool Save(MaterialGraphAsset& asset);
	void Reload(MaterialGraphAsset& asset);

	// グラフの Shader・値・画像を PS に渡す。使えなければ何もせず false (元の Shader のまま描く)。
	bool Bind(GraphicsContext& graphics, MaterialGraphSettings& settings, const std::string& base);
	// 描き終えた後に呼ぶ。頂点の Shader を差し替えていれば元へ戻す (PS は呼び出し側が戻す)。
	void Unbind(ID3D11DeviceContext& context);

	std::string Source(const MaterialGraphAsset& asset, const std::string& base) const;
	std::shared_ptr<TextureData> LoadImageFile(const std::string& path);

private:
	void Compile(MaterialGraphAsset& asset);
	void RefreshValues(MaterialGraphAsset& asset, MaterialGraphAsset::Variant& variant);
	MaterialGraphAsset::Variant* Prepare(MaterialGraphAsset& asset, const std::string& base);
	bool Upload(ID3D11Device& device, ID3D11DeviceContext& context, const MaterialGraphAsset::Variant& variant, const MaterialGraphSettings& settings);
	ID3D11ShaderResourceView* Fallback(ID3D11Device& device, bool normal);

	std::unordered_map<std::string, std::shared_ptr<MaterialGraphAsset>> m_assets;
	GeneratedShaderLibrary m_library{L"MaterialGraph", "Material graph"};
	Microsoft::WRL::ComPtr<ID3D11Buffer> m_constants;
	Microsoft::WRL::ComPtr<ID3D11VertexShader> m_previousVertex;
	bool m_vertexReplaced = false;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_fallback[2];
	ResourceService* m_resources = nullptr;
	std::uint64_t m_generation = 1;
	std::uint32_t m_frame = 0;
	float m_time = 0.0f;
};

// 半透明を描く途中の画面の写し。Scene Color を使う材質が最初に来た時に、1 回だけ写す
// (それより奥の物まで写る。Scene Color を使う物どうしは、互いの後ろに写らない)。
class SceneColorCopy {
public:
	void Bind(GraphicsContext& graphics, ID3D11ShaderResourceView* scene);
	void End(ID3D11DeviceContext& context);
	void Release(){ m_view.Reset(); m_texture.Reset(); m_taken = false; }

private:
	Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_view;
	bool m_taken = false;
};

struct MaterialGraphExportResult {
	int graphs = 0;
	int shaders = 0;
	std::vector<std::string> errors;
};
// 書き出し用。files の中の .matgraph の Shader を全部作って cache へ置く。
MaterialGraphExportResult ExportMaterialGraphShaders(const std::vector<std::filesystem::path>& files, const std::filesystem::path& cache);
