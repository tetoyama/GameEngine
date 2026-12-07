// =======================================================================
// 
// textureData.h
// 
// =======================================================================
#pragma once
#include <string>
#include <utility>
#include <d3d11.h>
#include <wrl/client.h> 

// テクスチャリソースのデータを保持する構造体
struct TextureData {
	TextureData(){
		OutputDebugStringA("Created TextureData\n");
	}
	~TextureData(){
		OutputDebugStringA(("Destroyed TextureData: " + FilePath + "\n").c_str());
		pTexture.Reset();
	}
	std::string FilePath;
	Microsoft::WRL::ComPtr <ID3D11ShaderResourceView> pTexture;	//ポインター
	int Width = 0;
	int Height = 0;

	// ISSUE-054 Hot Reload: 読み直した SRV を入れ替える (FilePath は保つ)。
	// 古い SRV は fresh と一緒に破棄される。
	void HotReloadSwap(TextureData& fresh){
		pTexture.Swap(fresh.pTexture);
		std::swap(Width, fresh.Width);
		std::swap(Height, fresh.Height);
	}
};
