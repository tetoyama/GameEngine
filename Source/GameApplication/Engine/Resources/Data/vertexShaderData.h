// =======================================================================
// 
// vertexShaderData.h
// 
// =======================================================================
#pragma once
#include <string>
#include <d3d11.h>
#include <wrl/client.h> 
class GraphicsContext;

// 頂点シェーダーデータを保持する構造体
struct VertexShaderData
{
public:
	VertexShaderData(){
		OutputDebugStringA("Created VertexShaderData\n");
	}
	~VertexShaderData(){
		OutputDebugStringA(("Destroyed VertexShaderData: " + FilePath + "\n").c_str());
	}

	std::string FilePath = "Asset\\Shader\\CommonVS.cso";

	Microsoft::WRL::ComPtr<ID3D11VertexShader> m_VertexShader;
	Microsoft::WRL::ComPtr<ID3D11InputLayout> m_VertexLayout;

	// ISSUE-054 Hot Reload: 読み直した Shader と Input Layout を入れ替える (FilePath は保つ)。
	void HotReloadSwap(VertexShaderData& fresh){
		m_VertexShader.Swap(fresh.m_VertexShader);
		m_VertexLayout.Swap(fresh.m_VertexLayout);
	}
};
