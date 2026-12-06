// =======================================================================
// 
// PhysXDebugPass.h
// 
// =======================================================================
#pragma once
#include "../IRenderPass.h"
#include <d3d11.h>
#include <vector>
#include <memory>

struct PixelShaderData;
struct VertexShaderData;

class CameraComponent;

// PhysXデバッグライン描画パス
class PhysXDebugPass: public IRenderPass {
public:
	void Initialize(RenderSystem* renderSystem, SceneManagerContext* context) override;
	void Finalize() override;
	void Execute(const RenderPassContext& ctx) override;

	ID3D11Buffer* pPhysicsDebugLineVB = nullptr;
	std::shared_ptr<PixelShaderData> m_LinePixelShader;
	std::shared_ptr<VertexShaderData> m_LineVertexShader;

	ID3D11ShaderResourceView* result = nullptr;

	int maxLineCount = 999999;

	// Editor View の地面グリッド (ISSUE-055)。ViewWindow が毎 Frame 設定する。
	// y = 0 の XZ 平面に、カメラの近くだけ描く。10 本ごとに少し明るい線。
	bool showEditorGrid = false;
	float editorGridSpacing = 1.0f;
};
