// =======================================================================
// 
// PhysXDebugPass.cpp
// 
// =======================================================================
#include "PhysXDebugPass.h"
#include "System/Render/RenderSystem/renderSystem.h"
#include "sceneManager.h"
#include "../RenderPassContext.h"
#include "../../renderPhase.h"
#include "Component/CameraComponent.h"
#include "System/Render/RenderSystem/renderLayer.h"
#include "Registry/systemRegistry.h"
#include <System/Physic/physicSystem.h>

#include <cmath>

namespace {

// Editor View の地面グリッド (ISSUE-055)。y = 0 の XZ 平面、カメラ付近 (半径 halfLines 本分) だけ。
void AppendEditorGrid(
	const RenderPassContext& ctx,
	float spacing,
	std::vector<VERTEX_3D>& vertices
){
	if(!(spacing > 0.0f)) return;
	constexpr int halfLines = 50;
	constexpr int majorEvery = 10;
	// グリッドの中心を major 間隔に合わせて動かす (カメラが動いても線が揺れない)。
	const float majorSpacing = spacing * majorEvery;
	const float centerX = std::floor(ctx.CameraPosition.x / majorSpacing) * majorSpacing;
	const float centerZ = std::floor(ctx.CameraPosition.z / majorSpacing) * majorSpacing;
	const float extent = spacing * halfLines;

	const DirectX::XMFLOAT4 minorColor(0.30f, 0.30f, 0.32f, 1.0f);
	const DirectX::XMFLOAT4 majorColor(0.45f, 0.45f, 0.48f, 1.0f);
	const DirectX::XMFLOAT4 axisXColor(0.75f, 0.28f, 0.28f, 1.0f); // X 軸 (z = 0)
	const DirectX::XMFLOAT4 axisZColor(0.28f, 0.42f, 0.80f, 1.0f); // Z 軸 (x = 0)

	auto addLine = [&vertices](const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, const DirectX::XMFLOAT4& color){
		VERTEX_3D v0{};
		v0.Position = from;
		v0.Diffuse = color;
		VERTEX_3D v1{};
		v1.Position = to;
		v1.Diffuse = color;
		vertices.push_back(v0);
		vertices.push_back(v1);
	};

	vertices.reserve(vertices.size() + static_cast<size_t>(halfLines * 2 + 1) * 4);
	for(int index = -halfLines; index <= halfLines; ++index){
		const float offset = static_cast<float>(index) * spacing;
		const float x = centerX + offset;
		const float z = centerZ + offset;
		const long long lineX = std::llround(x / spacing);
		const long long lineZ = std::llround(z / spacing);

		const DirectX::XMFLOAT4& colorAlongZ = lineX == 0
			? axisZColor
			: (lineX % majorEvery == 0 ? majorColor : minorColor);
		addLine({ x, 0.0f, centerZ - extent }, { x, 0.0f, centerZ + extent }, colorAlongZ);

		const DirectX::XMFLOAT4& colorAlongX = lineZ == 0
			? axisXColor
			: (lineZ % majorEvery == 0 ? majorColor : minorColor);
		addLine({ centerX - extent, 0.0f, z }, { centerX + extent, 0.0f, z }, colorAlongX);
	}
}

} // namespace

void PhysXDebugPass::Initialize(RenderSystem* renderSystem, SceneManagerContext* context){

	m_context = context;

	m_LineVertexShader = m_context->resource->Load<VertexShaderData>("Asset\\Shader\\DebugLineVS.cso");
	m_LinePixelShader = m_context->resource->Load<PixelShaderData>("Asset\\Shader\\DebugLinePS.cso");

	D3D11_BUFFER_DESC bd{};
	bd.Usage = D3D11_USAGE_DYNAMIC;
	bd.ByteWidth = sizeof(VERTEX_3D) * maxLineCount * 2;
	bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

	HRESULT hr = context->graphics->GetDevice()->CreateBuffer(&bd, nullptr, &pPhysicsDebugLineVB);
	if(FAILED(hr)){
		throw std::runtime_error("Failed to create physics debug line vertex buffer.");
	}
}

void PhysXDebugPass::Finalize(){

	pPhysicsDebugLineVB->Release();
	pPhysicsDebugLineVB = nullptr;

	m_LinePixelShader.reset();
	m_LineVertexShader.reset();
}

void PhysXDebugPass::Execute(const RenderPassContext& ctx){
	if (!m_LineVertexShader || !m_LinePixelShader) return;

	auto graphicsContext = m_context->graphics;
	//graphicsContext->SetDepthMode(DepthMode::Disable);

	std::vector<VERTEX_3D> vertices;
	if(showEditorGrid){
		AppendEditorGrid(ctx, editorGridSpacing, vertices);
	}

	if(ctx.renderLayerVisibility[(int)RenderLayer::Debug]){

		//return;

		auto physics = m_context->systemRegistry->GetSystem<PhysicSystem>();
		const physx::PxRenderBuffer& rb = physics->GetRenderBuffer();

		// 色変換関数
		auto ConvertColor = [](physx::PxU32 c) {
			float a = ((c >> 24) & 0xFF) / 255.0f;
			float r = ((c >> 16) & 0xFF) / 255.0f;
			float g = ((c >> 8) & 0xFF) / 255.0f;
			float b = ((c >> 0) & 0xFF) / 255.0f;
			return DirectX::XMFLOAT4(r, g, b, a);
		};

		// 停止中は計算が進まず、最後に再生した時の線が残っている。
		const bool simulated = m_context->sceneManager->State != SceneManagerState::Stopped;
		for (physx::PxU32 i = 0; simulated && i < rb.getNbLines(); i++) {
			const physx::PxDebugLine& line = rb.getLines()[i];

			VERTEX_3D v0;
			v0.Position = DirectX::XMFLOAT3(line.pos0.x, line.pos0.y, line.pos0.z);
			v0.Diffuse = ConvertColor(line.color0);

			VERTEX_3D v1;
			v1.Position = DirectX::XMFLOAT3(line.pos1.x, line.pos1.y, line.pos1.z);
			v1.Diffuse = ConvertColor(line.color1);

			vertices.push_back(v0);
			vertices.push_back(v1);
		}
	
		// Joint / character controller gizmos (ISSUE-062). Built from component settings,
		// so they also show in Edit mode before any PxJoint exists.
		std::vector<PhysicsGizmoLine> gizmos;
		physics->CollectGizmoLines(gizmos);
		for (const PhysicsGizmoLine& line : gizmos) {
			VERTEX_3D v0{};
			v0.Position = DirectX::XMFLOAT3(line.from.x, line.from.y, line.from.z);
			v0.Diffuse = ConvertColor(line.color);
			VERTEX_3D v1 = v0;
			v1.Position = DirectX::XMFLOAT3(line.to.x, line.to.y, line.to.z);
			vertices.push_back(v0);
			vertices.push_back(v1);
		}
	}

	if (vertices.empty() || vertices.size() >= static_cast<size_t>(maxLineCount)) return;
	{

		ID3D11Device* device = graphicsContext->GetDevice();
		ID3D11DeviceContext* deviceContext = graphicsContext->GetDeviceContext();

		// 頂点バッファ更新
		D3D11_MAPPED_SUBRESOURCE mapped;
		deviceContext->Map(pPhysicsDebugLineVB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
		memcpy(mapped.pData, vertices.data(), sizeof(VERTEX_3D) * vertices.size());
		deviceContext->Unmap(pPhysicsDebugLineVB, 0);

		graphicsContext->SetWorldMatrix(DirectX::XMMatrixIdentity());

		UINT stride = sizeof(VERTEX_3D);
		UINT offset = 0;
		deviceContext->IASetVertexBuffers(0, 1, &pPhysicsDebugLineVB, &stride, &offset);
		deviceContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);

		// シェーダーをセット（通常のカラー付き頂点用のものを使用）
		deviceContext->VSSetShader(m_LineVertexShader->m_VertexShader.Get(), nullptr, 0);
		deviceContext->PSSetShader(m_LinePixelShader->m_PixelShader.Get(), nullptr, 0);

		// 描画
		deviceContext->Draw(static_cast<UINT>(vertices.size()), 0);
	}

	//graphicsContext->SetDepthMode(DepthMode::Write);
}
