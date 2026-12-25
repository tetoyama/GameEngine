// =======================================================================
// 
// D2DRenderer.h
// 
// =======================================================================
#pragma once
#include <d2d1_1.h>
#include <dwrite.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include <DirectXMath.h>

// GraphicsContext クラスの前方宣言
class GraphicsContext;

// UI の板。下から順に、ぼかした背景 → 画像か塗り → 枠線 を描く。長さはすべて物理ピクセル。
struct Panel2D {
	float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
	D2D1::ColorF color = D2D1::ColorF(D2D1::ColorF::White);   // 塗りの色。画像がある時は画像に掛ける
	float radius = 0.0f;                                      // 角の丸み。短い辺の半分まで
	float blur = 0.0f;                                        // 後ろの画面をぼかす半径。0 = ぼかさない
	float outline = 0.0f;                                     // 0 より大きければ、塗らずにこの太さの枠線だけを描く
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> image;
	float slice = 0.0f;                                       // 画像の端のこの幅 (画像のピクセル) は伸ばさない
	float sliceScale = 1.0f;                                  // 伸ばさない端を画面に描く倍率
	bool clipped = false;
	D2D1_RECT_F clip{};
};

// Direct2D を用いた2Dテキスト描画クラス
class D2DRenderer {
public:
	D2DRenderer(GraphicsContext* context, HWND hwnd);
	~D2DRenderer();

	void DrawText2D(const std::wstring& text, float x, float y, float fontSize, D2D1::ColorF color);
	void FillRect2D(float x, float y, float width, float height, D2D1::ColorF color);
	void BeginDraw();
	void EndDraw();

	// PlayerPass用の透明Textureへ複数UI Commandをまとめて描画する。
	// BeginTextureDraw / EndTextureDrawの間ではBeginDraw/EndDrawを個別に呼ばない。
	// backdrop は Panel2D::blur がぼかす画面 (texture と同じ大きさ)。無ければ blur は効かない。
	bool BeginTextureDraw(ID3D11Texture2D* texture, ID3D11ShaderResourceView* backdrop = nullptr);
	void DrawPanelToTexture(const Panel2D& panel);
	void DrawTextToTexture(
		const std::wstring& text,
		float x,
		float y,
		float fontSize,
		D2D1::ColorF color
	);
	void FillRectToTexture(
		float x,
		float y,
		float width,
		float height,
		D2D1::ColorF color
	);
	bool EndTextureDraw();

	void ReloadTextFormat();
	Microsoft::WRL::ComPtr<IDWriteTextLayout> CreateTextLayout(const std::wstring& text);
	void DrawTextLayout(IDWriteTextLayout* textLayout, const DirectX::XMFLOAT2& pos, const DirectX::XMFLOAT4& color);
	void RenderText(const std::wstring& text, const DirectX::XMFLOAT2& pos, const DirectX::XMFLOAT4& color);
	void SetTextSize(float size, bool reload = true);
	void SetTextFont(const std::wstring& name, bool reload = true);
	void SetTextWeight(DWRITE_FONT_WEIGHT weight, bool reload = true);
	void SetTextStyle(DWRITE_FONT_STYLE style, bool reload = true);
	void SetTextStretch(DWRITE_FONT_STRETCH stretch, bool reload = true);

	// D2Dリソース解放
	void OnResizeRelease(){
		ReleaseTextureDraw();

		if(m_d2dRenderTarget){
			m_d2dRenderTarget->Release();
			m_d2dRenderTarget = nullptr;
		}

		if(m_fontBrush){
			m_fontBrush->Release();
			m_fontBrush = nullptr;
		}

		if(m_dwriteFactory){
			m_dwriteFactory->Release();
			m_dwriteFactory = nullptr;
		}
	}

	// D2Dリソース再生成
	void OnResizeRecreate(){
		Initialize2DResources();
	}
private:
	// 画像 1 枚分の、縮小した段ごとの D2D Bitmap。
	struct PanelImage {
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> source;   // 持っている間は、同じ番地が別の画像に使われない
		std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap1>> levels;
		std::uint64_t used = 0;
	};

	void Initialize2DResources();
	bool EnsureTextureContext();
	void ReleaseTextureDraw();
	const PanelImage* FindPanelImage(ID3D11ShaderResourceView* view);
	void DrawPanelBackdrop(const D2D1_RECT_F& rect, float blur);
	void DrawPanelImage(const Panel2D& panel, const PanelImage& image);

	GraphicsContext* m_graphicsContext = nullptr;
	HWND m_hwnd;

	ID2D1RenderTarget* m_d2dRenderTarget = nullptr;
	ID2D1SolidColorBrush* m_fontBrush = nullptr;
	IDWriteFactory* m_dwriteFactory = nullptr;
	IDWriteTextFormat* m_textFormat = nullptr;

	Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_textureRenderTarget;
	Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_textureBrush;
	Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_backdrop;
	Microsoft::WRL::ComPtr<ID2D1Effect> m_blurEffect;
	Microsoft::WRL::ComPtr<ID2D1Effect> m_tintEffect;
	std::unordered_map<ID3D11ShaderResourceView*, PanelImage> m_panelImages;
	std::uint64_t m_textureDrawSerial = 0;
	bool m_textureDrawActive = false;

	std::wstring m_fontName = L"メイリオ";
	float m_fontSize = 24.0f;
	DWRITE_FONT_WEIGHT m_fontWeight = DWRITE_FONT_WEIGHT_NORMAL;
	DWRITE_FONT_STYLE m_fontStyle = DWRITE_FONT_STYLE_NORMAL;
	DWRITE_FONT_STRETCH m_fontStretch = DWRITE_FONT_STRETCH_NORMAL;
};
