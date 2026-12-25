// =======================================================================
// 
// D2DRenderer.cpp
// 
// =======================================================================
#include "D2DRenderer.h"
#include "GraphicsContext.h"
#include <d2d1effects.h>
#include <d2d1helper.h>
#include <d2d1_1helper.h>
#include <dwrite.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "Backends/DirectX11/DirectXTex.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dxguid.lib")

#define SAFE_RELEASE(p) if(p){ p->Release(); p = nullptr;}

D2DRenderer::D2DRenderer(GraphicsContext* context, HWND hwnd)
	: m_graphicsContext(context), m_hwnd(hwnd){
	Initialize2DResources();
}

D2DRenderer::~D2DRenderer(){
	ReleaseTextureDraw();
	SAFE_RELEASE(m_d2dRenderTarget);
	SAFE_RELEASE(m_dwriteFactory);
	SAFE_RELEASE(m_fontBrush);
	SAFE_RELEASE(m_textFormat);
}

void D2DRenderer::Initialize2DResources(){
	// DXGIサーフェス取得
	Microsoft::WRL::ComPtr<IDXGISurface> dxgiSurface;

	HRESULT hr = m_graphicsContext->GetSwapChain()->GetBuffer(0, IID_PPV_ARGS(&dxgiSurface));
	if(FAILED(hr)){
		OutputDebugStringA("DXGIサーフェスの取得に失敗しました。\n");
		return;
	}

	ID2D1Factory* d2dFactory = m_graphicsContext->GetD2DFactory();
	if(!d2dFactory){
		OutputDebugStringA("D2Dファクトリの取得に失敗しました。\n");
		return;
	}

	// DPI取得
	FLOAT dpi = static_cast<FLOAT>(GetDpiForWindow(m_hwnd));

	// RenderTarget作成
	D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
		D2D1_RENDER_TARGET_TYPE_DEFAULT,
		D2D1::PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
		dpi, dpi
	);
	hr = d2dFactory->CreateDxgiSurfaceRenderTarget(dxgiSurface.Get(), &props, &m_d2dRenderTarget);
	if(FAILED(hr)){
		OutputDebugStringA("D2Dレンダーターゲットの作成に失敗しました。\n");
		return;
	}

	hr = m_d2dRenderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &m_fontBrush);
	if(FAILED(hr)){
		OutputDebugStringA("SolidColorBrushの作成に失敗しました。\n");
		return;
	}

	hr = DWriteCreateFactory(
		DWRITE_FACTORY_TYPE_SHARED,
		__uuidof(IDWriteFactory),
		reinterpret_cast<IUnknown**>(&m_dwriteFactory)
	);
	if(FAILED(hr)){
		OutputDebugStringA("DirectWriteファクトリの作成に失敗しました。\n");
		return;
	}

	ReloadTextFormat();
}

void D2DRenderer::BeginDraw(){
	if(m_d2dRenderTarget){
		m_d2dRenderTarget->BeginDraw();
	}
}

void D2DRenderer::EndDraw(){
	if(m_d2dRenderTarget){
		m_d2dRenderTarget->EndDraw();
	}
}

void D2DRenderer::ReleaseTextureDraw(){
	m_panelImages.clear();
	m_backdrop.Reset();
	m_blurEffect.Reset();
	m_tintEffect.Reset();
	m_textureBrush.Reset();
	m_textureRenderTarget.Reset();
	m_textureDrawActive = false;
}

// 画像の Bitmap と効果は Device に属するので、Context は作り直さずに使い続ける。
bool D2DRenderer::EnsureTextureContext(){
	if(m_textureRenderTarget && m_textureBrush) return true;
	ReleaseTextureDraw();
	ID2D1Factory* d2dFactory = m_graphicsContext->GetD2DFactory();
	Microsoft::WRL::ComPtr<ID2D1Factory1> factory;
	Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
	Microsoft::WRL::ComPtr<ID2D1Device> device;
	if(!d2dFactory || FAILED(d2dFactory->QueryInterface(IID_PPV_ARGS(factory.GetAddressOf()))) ||
		FAILED(m_graphicsContext->GetDevice()->QueryInterface(IID_PPV_ARGS(dxgiDevice.GetAddressOf()))) ||
		FAILED(factory->CreateDevice(dxgiDevice.Get(), device.GetAddressOf())) ||
		FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, m_textureRenderTarget.GetAddressOf())) ||
		FAILED(m_textureRenderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), m_textureBrush.GetAddressOf()))){
		OutputDebugStringA("UI 用の Direct2D Context を作れませんでした。\n");
		ReleaseTextureDraw();
		return false;
	}
	return true;
}

bool D2DRenderer::BeginTextureDraw(ID3D11Texture2D* texture, ID3D11ShaderResourceView* backdrop){
	m_textureDrawActive = false;

	if(!texture || !m_graphicsContext || !m_dwriteFactory || !EnsureTextureContext()){
		return false;
	}

	D3D11_TEXTURE2D_DESC textureDesc{};
	texture->GetDesc(&textureDesc);
	if(textureDesc.Width == 0 || textureDesc.Height == 0 ||
		textureDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM){
		return false;
	}

	Microsoft::WRL::ComPtr<IDXGISurface> dxgiSurface;
	HRESULT hr = texture->QueryInterface(IID_PPV_ARGS(dxgiSurface.GetAddressOf()));
	if(FAILED(hr) || !dxgiSurface){
		return false;
	}

	const FLOAT dpi = static_cast<FLOAT>(GetDpiForWindow(m_hwnd));
	Microsoft::WRL::ComPtr<ID2D1Bitmap1> target;
	hr = m_textureRenderTarget->CreateBitmapFromDxgiSurface(
		dxgiSurface.Get(),
		D2D1::BitmapProperties1(
			D2D1_BITMAP_OPTIONS_TARGET,
			D2D1::PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
			dpi,
			dpi
		),
		target.GetAddressOf()
	);
	if(FAILED(hr) || !target){
		return false;
	}
	m_textureRenderTarget->SetDpi(dpi, dpi);
	m_textureRenderTarget->SetTarget(target.Get());

	m_backdrop.Reset();
	if(backdrop){
		Microsoft::WRL::ComPtr<ID3D11Resource> resource;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> source;
		Microsoft::WRL::ComPtr<IDXGISurface> surface;
		backdrop->GetResource(resource.GetAddressOf());
		if(SUCCEEDED(resource.As(&source)) && SUCCEEDED(source.As(&surface))){
			D3D11_TEXTURE2D_DESC desc{};
			source->GetDesc(&desc);
			// 画面の a は不透明度ではないので読まない。
			hr = m_textureRenderTarget->CreateBitmapFromDxgiSurface(
				surface.Get(),
				D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(desc.Format, D2D1_ALPHA_MODE_IGNORE), dpi, dpi),
				m_backdrop.GetAddressOf()
			);
			if(FAILED(hr)) OutputDebugStringA("UI のぼかしに使う画面を読めませんでした。\n");
		}
	}

	// しばらく使っていない画像を手放す。
	++m_textureDrawSerial;
	std::erase_if(m_panelImages, [this](const auto& entry){ return entry.second.used + 600 < m_textureDrawSerial; });

	m_textureRenderTarget->BeginDraw();
	m_textureRenderTarget->SetTransform(D2D1::Matrix3x2F::Identity());
	m_textureRenderTarget->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
	m_textureDrawActive = true;
	return true;
}

// Texture を一度だけ CPU へ読み戻し、縮小した段ごとの Bitmap にする (形式を問わず使えるように)。
const D2DRenderer::PanelImage* D2DRenderer::FindPanelImage(ID3D11ShaderResourceView* view){
	PanelImage& image = m_panelImages[view];
	image.used = m_textureDrawSerial;
	if(image.source) return image.levels.empty() ? nullptr : &image;
	image.source = view;

	Microsoft::WRL::ComPtr<ID3D11Resource> resource;
	view->GetResource(resource.GetAddressOf());
	DirectX::ScratchImage pixels;
	if(FAILED(DirectX::CaptureTexture(m_graphicsContext->GetDevice(), m_graphicsContext->GetDeviceContext(), resource.Get(), pixels))) return nullptr;
	const auto replace = [&pixels](auto&& make){
		DirectX::ScratchImage next;
		if(FAILED(make(next))) return false;
		pixels = std::move(next);
		return true;
	};
	if(DirectX::IsCompressed(pixels.GetMetadata().format) && !replace([&](DirectX::ScratchImage& next){
		return DirectX::Decompress(pixels.GetImages(), pixels.GetImageCount(), pixels.GetMetadata(), DXGI_FORMAT_UNKNOWN, next);
	})) return nullptr;
	// 色の値はそのまま使う (sRGB の印で明るさを変えない)。
	if(DirectX::IsSRGB(pixels.GetMetadata().format)){
		pixels.OverrideFormat(DirectX::MakeTypelessUNORM(DirectX::MakeTypeless(pixels.GetMetadata().format)));
	}
	if(pixels.GetMetadata().format != DXGI_FORMAT_R8G8B8A8_UNORM && !replace([&](DirectX::ScratchImage& next){
		return DirectX::Convert(pixels.GetImages(), pixels.GetImageCount(), pixels.GetMetadata(), DXGI_FORMAT_R8G8B8A8_UNORM,
			DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, next);
	})) return nullptr;
	if(!pixels.IsAlphaAllOpaque() && !replace([&](DirectX::ScratchImage& next){
		return DirectX::PremultiplyAlpha(pixels.GetImages(), pixels.GetImageCount(), pixels.GetMetadata(), DirectX::TEX_PMALPHA_IGNORE_SRGB, next);
	})) return nullptr;

	for(std::size_t level = 0; level < pixels.GetMetadata().mipLevels; ++level){
		const DirectX::Image* source = pixels.GetImage(level, 0, 0);
		Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
		if(!source || FAILED(m_textureRenderTarget->CreateBitmap(
			D2D1::SizeU(static_cast<UINT32>(source->width), static_cast<UINT32>(source->height)),
			source->pixels, static_cast<UINT32>(source->rowPitch),
			D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
			bitmap.GetAddressOf()))) break;
		image.levels.push_back(std::move(bitmap));
	}
	return image.levels.empty() ? nullptr : &image;
}

void D2DRenderer::DrawPanelBackdrop(const D2D1_RECT_F& rect, float blur){
	if(!m_blurEffect && FAILED(m_textureRenderTarget->CreateEffect(CLSID_D2D1GaussianBlur, m_blurEffect.GetAddressOf()))) return;
	m_blurEffect->SetInput(0, m_backdrop.Get());
	m_blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, (std::min)(blur * 0.5f, 100.0f));
	m_blurEffect->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
	m_textureRenderTarget->DrawImage(m_blurEffect.Get(), D2D1::Point2F(rect.left, rect.top), rect);
}

void D2DRenderer::DrawPanelImage(const Panel2D& panel, const PanelImage& image){
	const D2D1_SIZE_F full = image.levels.front()->GetSize();
	const float slice = (std::clamp)(panel.slice, 0.0f, (std::min)(full.width, full.height) * 0.5f);
	std::size_t level = 0;
	if(slice <= 0.0f){
		// 小さく描く時は、縮小済みの段から読んでちらつきを防ぐ。
		const float ratio = (std::min)(full.width / panel.width, full.height / panel.height);
		if(ratio > 1.0f) level = (std::min)(static_cast<std::size_t>(std::log2(ratio)), image.levels.size() - 1);
	}
	ID2D1Bitmap1* bitmap = image.levels[level].Get();
	const D2D1_SIZE_F size = bitmap->GetSize();

	const bool tinted = panel.color.r < 1.0f || panel.color.g < 1.0f || panel.color.b < 1.0f;
	if(tinted){
		if(!m_tintEffect && FAILED(m_textureRenderTarget->CreateEffect(CLSID_D2D1ColorMatrix, m_tintEffect.GetAddressOf()))) return;
		m_tintEffect->SetInput(0, bitmap);
		m_tintEffect->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, D2D1::Matrix5x4F(
			panel.color.r, 0, 0, 0, 0, panel.color.g, 0, 0, 0, 0, panel.color.b, 0, 0, 0, 0, panel.color.a, 0, 0, 0, 0));
	}
	const auto draw = [&](const D2D1_RECT_F& to, const D2D1_RECT_F& from){
		const float width = to.right - to.left, height = to.bottom - to.top;
		const float sourceWidth = from.right - from.left, sourceHeight = from.bottom - from.top;
		if(width <= 0.0f || height <= 0.0f || sourceWidth <= 0.0f || sourceHeight <= 0.0f) return;
		if(!tinted){
			m_textureRenderTarget->DrawBitmap(bitmap, to, panel.color.a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, from);
			return;
		}
		m_textureRenderTarget->SetTransform(D2D1::Matrix3x2F::Scale(width / sourceWidth, height / sourceHeight) *
			D2D1::Matrix3x2F::Translation(to.left, to.top));
		m_textureRenderTarget->DrawImage(m_tintEffect.Get(), D2D1::Point2F(0.0f, 0.0f), from, D2D1_INTERPOLATION_MODE_LINEAR);
		m_textureRenderTarget->SetTransform(D2D1::Matrix3x2F::Identity());
	};
	const float right = panel.x + panel.width, bottom = panel.y + panel.height;
	if(slice <= 0.0f){
		draw(D2D1::RectF(panel.x, panel.y, right, bottom), D2D1::RectF(0.0f, 0.0f, size.width, size.height));
		return;
	}
	// 9 つに分けて、角はそのまま、辺は 1 方向、中は両方向に伸ばす。つなぎ目が透けないよう、画素の境で分ける。
	const float edge = (std::min)(slice * panel.sliceScale, (std::min)(panel.width, panel.height) * 0.5f);
	const float toX[4] = {panel.x, std::round(panel.x + edge), std::round(right - edge), right};
	const float toY[4] = {panel.y, std::round(panel.y + edge), std::round(bottom - edge), bottom};
	const float fromX[4] = {0.0f, slice, size.width - slice, size.width};
	const float fromY[4] = {0.0f, slice, size.height - slice, size.height};
	for(int row = 0; row < 3; ++row){
		for(int column = 0; column < 3; ++column){
			draw(D2D1::RectF(toX[column], toY[row], toX[column + 1], toY[row + 1]),
				D2D1::RectF(fromX[column], fromY[row], fromX[column + 1], fromY[row + 1]));
		}
	}
}

void D2DRenderer::DrawPanelToTexture(const Panel2D& panel){
	if(!m_textureDrawActive || panel.width <= 0.0f || panel.height <= 0.0f || panel.color.a <= 0.0f) return;
	const D2D1_RECT_F rect = D2D1::RectF(panel.x, panel.y, panel.x + panel.width, panel.y + panel.height);
	const float radius = (std::clamp)(panel.radius, 0.0f, (std::min)(panel.width, panel.height) * 0.5f);
	const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(rect, radius, radius);
	if(panel.clipped) m_textureRenderTarget->PushAxisAlignedClip(panel.clip, D2D1_ANTIALIAS_MODE_ALIASED);
	m_textureBrush->SetColor(panel.color);

	if(panel.outline > 0.0f){
		m_textureRenderTarget->DrawRoundedRectangle(rounded, m_textureBrush.Get(), panel.outline);
	}else{
		const PanelImage* image = panel.image ? FindPanelImage(panel.image.Get()) : nullptr;
		const bool blurred = panel.blur > 0.0f && m_backdrop;
		if(image || blurred){
			Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> mask;
			if(radius > 0.0f) (void)m_graphicsContext->GetD2DFactory()->CreateRoundedRectangleGeometry(rounded, mask.GetAddressOf());
			if(mask) m_textureRenderTarget->PushLayer(D2D1::LayerParameters1(rect, mask.Get()), nullptr);
			else m_textureRenderTarget->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
			if(blurred) DrawPanelBackdrop(rect, panel.blur);
			if(image) DrawPanelImage(panel, *image);
			if(mask) m_textureRenderTarget->PopLayer();
			else m_textureRenderTarget->PopAxisAlignedClip();
		}
		if(!image){
			if(radius > 0.0f) m_textureRenderTarget->FillRoundedRectangle(rounded, m_textureBrush.Get());
			else m_textureRenderTarget->FillRectangle(rect, m_textureBrush.Get());
		}
	}
	if(panel.clipped) m_textureRenderTarget->PopAxisAlignedClip();
}

void D2DRenderer::DrawTextToTexture(
	const std::wstring& text,
	float x,
	float y,
	float fontSize,
	D2D1::ColorF color
){
	if(!m_textureDrawActive || !m_textureRenderTarget || !m_textureBrush ||
		!m_dwriteFactory || text.empty()){
		return;
	}

	m_textureBrush->SetColor(color);

	Microsoft::WRL::ComPtr<IDWriteTextFormat> textFormat;
	HRESULT hr = m_dwriteFactory->CreateTextFormat(
		L"メイリオ",
		nullptr,
		DWRITE_FONT_WEIGHT_NORMAL,
		DWRITE_FONT_STYLE_NORMAL,
		DWRITE_FONT_STRETCH_NORMAL,
		fontSize,
		L"ja-jp",
		textFormat.GetAddressOf()
	);
	if(FAILED(hr) || !textFormat){
		return;
	}

	const D2D1_SIZE_F targetSize = m_textureRenderTarget->GetSize();
	m_textureRenderTarget->DrawTextW(
		text.c_str(),
		static_cast<UINT32>(text.length()),
		textFormat.Get(),
		D2D1::RectF(x, y, targetSize.width, targetSize.height),
		m_textureBrush.Get()
	);
}

void D2DRenderer::FillRectToTexture(
	float x,
	float y,
	float width,
	float height,
	D2D1::ColorF color
){
	if(!m_textureDrawActive || !m_textureRenderTarget || !m_textureBrush ||
		width <= 0.0f || height <= 0.0f){
		return;
	}

	m_textureBrush->SetColor(color);
	m_textureRenderTarget->FillRectangle(
		D2D1::RectF(x, y, x + width, y + height),
		m_textureBrush.Get()
	);
}

bool D2DRenderer::EndTextureDraw(){
	if(!m_textureDrawActive) return false;

	const HRESULT hr = m_textureRenderTarget->EndDraw();
	m_textureDrawActive = false;
	// 描いた画面を持ち続けると、画面の大きさを変えられない。
	m_textureRenderTarget->SetTarget(nullptr);
	if(m_blurEffect) m_blurEffect->SetInput(0, nullptr);
	m_backdrop.Reset();
	if(FAILED(hr)) ReleaseTextureDraw();   // Device が失われた時は次の Frame で作り直す
	return SUCCEEDED(hr);
}

void D2DRenderer::DrawText2D(const std::wstring& text, float x, float y, float fontSize, D2D1::ColorF color){
	if(!m_d2dRenderTarget || !m_fontBrush || !m_dwriteFactory) return;

	m_fontBrush->SetColor(color);

	Microsoft::WRL::ComPtr<IDWriteTextFormat> textFormat;
	m_dwriteFactory->CreateTextFormat(
		L"メイリオ", nullptr,
		DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
		fontSize, L"ja-jp", &textFormat);

	D2D1_SIZE_F rtSize = m_d2dRenderTarget->GetSize();
	D2D1_RECT_F layoutRect = D2D1::RectF(x, y, rtSize.width, rtSize.height);

	BeginDraw();
	m_d2dRenderTarget->DrawTextW(
		text.c_str(), (UINT32)text.length(),
		textFormat.Get(), layoutRect, m_fontBrush
	);
	EndDraw();
}

void D2DRenderer::FillRect2D(
	float x,
	float y,
	float width,
	float height,
	D2D1::ColorF color
){
	if(!m_d2dRenderTarget || !m_fontBrush || width <= 0.0f || height <= 0.0f){
		return;
	}

	m_fontBrush->SetColor(color);
	BeginDraw();
	m_d2dRenderTarget->FillRectangle(
		D2D1::RectF(x, y, x + width, y + height),
		m_fontBrush
	);
	EndDraw();
}

// テキストフォーマットの再生成
void D2DRenderer::ReloadTextFormat(){
	if(m_textFormat){
		m_textFormat->Release();
	}

	m_graphicsContext->GetDWriteFactory()->CreateTextFormat(
		m_fontName.c_str(),
		nullptr,
		m_fontWeight,
		m_fontStyle,
		m_fontStretch,
		m_fontSize,
		L"ja-jp",
		&m_textFormat
	);
}

// テキストレイアウトの作成
Microsoft::WRL::ComPtr<IDWriteTextLayout> D2DRenderer::CreateTextLayout(const std::wstring& text){
	D2D1_SIZE_F size = m_d2dRenderTarget->GetSize();
	Microsoft::WRL::ComPtr<IDWriteTextLayout> textLayout;
	m_graphicsContext->GetDWriteFactory()->CreateTextLayout(
		text.c_str(),
		(UINT32)text.length(),
		m_textFormat,
		size.width,
		size.height,
		&textLayout
	);
	return textLayout;
}

// テキストレイアウト描画
void D2DRenderer::DrawTextLayout(
	IDWriteTextLayout* textLayout,
	const DirectX::XMFLOAT2& pos,
	const DirectX::XMFLOAT4& color
){
	Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
	m_d2dRenderTarget->CreateSolidColorBrush(
		D2D1::ColorF(color.x, color.y, color.z, color.w),
		&brush
	);
	m_d2dRenderTarget->BeginDraw();
	m_d2dRenderTarget->DrawTextLayout(
		D2D1::Point2F(pos.x, pos.y),
		textLayout,
		brush.Get()
	);
	m_d2dRenderTarget->EndDraw();
}

// テキスト描画（レイアウト生成＋描画）
void D2DRenderer::RenderText(
	const std::wstring& text,
	const DirectX::XMFLOAT2& pos,
	const DirectX::XMFLOAT4& color
){
	auto textLayout = CreateTextLayout(text);
	if(textLayout){
		DrawTextLayout(textLayout.Get(), pos, color);
	}
}

// フォント設定
void D2DRenderer::SetTextSize(float size, bool reload){
	m_fontSize = size;
	if(reload) ReloadTextFormat();
}

void D2DRenderer::SetTextFont(const std::wstring& name, bool reload){
	m_fontName = name;
	if(reload) ReloadTextFormat();
}

void D2DRenderer::SetTextWeight(DWRITE_FONT_WEIGHT weight, bool reload){
	m_fontWeight = weight;
	if(reload) ReloadTextFormat();
}

void D2DRenderer::SetTextStyle(DWRITE_FONT_STYLE style, bool reload){
	m_fontStyle = style;
	if(reload) ReloadTextFormat();
}

void D2DRenderer::SetTextStretch(DWRITE_FONT_STRETCH stretch, bool reload){
	m_fontStretch = stretch;
	if(reload) ReloadTextFormat();
}
