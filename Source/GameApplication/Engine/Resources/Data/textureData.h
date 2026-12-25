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
		pNormal.Reset();
		pSurface.Reset();
		pEmissive.Reset();
	}
	std::string FilePath;
	Microsoft::WRL::ComPtr <ID3D11ShaderResourceView> pTexture;	//ポインター
	// 付属マップ。Brick.png なら同じフォルダの Brick_normal.png と Brick_orm.png (R = AO, G = 粗さ, B = 金属)、
	// Brick_emissive.png (材質の発光の色に掛ける。材質の発光が 0 なら光らない)。無ければ null。
	Microsoft::WRL::ComPtr <ID3D11ShaderResourceView> pNormal;
	Microsoft::WRL::ComPtr <ID3D11ShaderResourceView> pSurface;
	Microsoft::WRL::ComPtr <ID3D11ShaderResourceView> pEmissive;
	bool linear = false;	// 値がリニアの画像 (.hdr など)
	int Width = 0;
	int Height = 0;

	// ISSUE-054 Hot Reload: 読み直した SRV を入れ替える (FilePath は保つ)。
	// 古い SRV は fresh と一緒に破棄される。
	void HotReloadSwap(TextureData& fresh){
		pTexture.Swap(fresh.pTexture);
		pNormal.Swap(fresh.pNormal);
		pSurface.Swap(fresh.pSurface);
		pEmissive.Swap(fresh.pEmissive);
		std::swap(linear, fresh.linear);
		std::swap(Width, fresh.Width);
		std::swap(Height, fresh.Height);
	}
};
