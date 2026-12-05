// =======================================================================
// 
// ImGuiSystem.h
// 
// =======================================================================
#pragma once
#include <functional>
#include <memory>
#include <DirectXMath.h>
#include <Windows.h>

#include "Service/IService.h"

class GraphicsContext;
class IWindow;

// ImGuiService が上位層 (Engine / Editor) を知らずに済むよう、
// 見た目やフレーム毎の補助処理は呼び出し側が差し込む。
struct ImGuiServiceHooks
{
	// Initialize 内で、フォントと ini の設定後・プラットフォーム/レンダラーバックエンドの初期化前に1回呼ぶ。
	// テーマ (ImGuiStyle) の適用に使う。
	std::function<void()> applyStyle;
	// Begin() で毎フレーム ImGui::NewFrame() の直後に呼ぶ。
	std::function<void()> beginFrame;
};

// ImGuiの初期化・終了・描画補助を管理するサービス
class ImGuiService : public IService
{
public:
	bool Initialize(IWindow* window, GraphicsContext* graphics, ImGuiServiceHooks hooks = {});
	void Shutdown()override;

	void SetViewProjectionMatrix(const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& projection);
	DirectX::XMMATRIX RenderGizmo(const DirectX::XMMATRIX& world) const;
	DirectX::XMMATRIX RenderGizmo2D(const DirectX::XMMATRIX& world, const DirectX::XMFLOAT2& vp) const;

	void Begin();
	void End();
	void OnResize();

private:
	bool initialized_ = false;
	ImGuiServiceHooks m_hooks;
	GraphicsContext* m_GraphicsContext = nullptr;
	DirectX::XMMATRIX m_view;
	DirectX::XMMATRIX m_projection;
};
