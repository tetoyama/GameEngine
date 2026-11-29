// =======================================================================
// 
// renderEffectSystem.cpp
// 
// =======================================================================
#include "buildSetting.h"
#include "renderEffectSystem.h"
#include "graphicsContext.h"
#include "Project/ProjectPaths.h"

// Effekseer は Source/GameApplication/Backends/Effekseer/Effekseer.vcxproj（ソースからビルド）をProjectReferenceでリンクする。

bool RenderEffectSystem::Initialize(ID3D11Device* device, ID3D11DeviceContext* context) {

    manager = nullptr; //エフェクトの管理クラス
    renderer = nullptr;  //エフェクトの描画クラス

    //Effekseerのレンダラーとマネージャーを作成
    manager = Effekseer::Manager::Create(9999);
    auto graphicsDevice = ::EffekseerRendererDX11::CreateGraphicsDevice(device, context);
    renderer = EffekseerRendererDX11::Renderer::Create(graphicsDevice, 9999);

    if (manager == nullptr) {
        if(project::IsInteractiveLaunch()) MessageBox(NULL, L"マネージャーがNULLです", L"エラー", MB_OK);
        else OutputDebugStringW(L"Effekseer: マネージャーがNULLです\n");
        return false;
    }


    //描画モジュールの設定
    manager->SetSpriteRenderer(renderer->CreateSpriteRenderer());
    manager->SetRibbonRenderer(renderer->CreateRibbonRenderer());
    manager->SetRingRenderer(renderer->CreateRingRenderer());
    manager->SetTrackRenderer(renderer->CreateTrackRenderer());
    manager->SetModelRenderer(renderer->CreateModelRenderer());

    //テクスチャ、モデル、カーブ、マテリアルローダーの設定
    manager->SetTextureLoader(renderer->CreateTextureLoader());
    manager->SetModelLoader(renderer->CreateModelLoader());
    manager->SetMaterialLoader(renderer->CreateMaterialLoader());
    manager->SetCurveLoader(Effekseer::MakeRefPtr<Effekseer::CurveLoader>());

	return true;
}

void RenderEffectSystem::Shutdown() {

	renderer = nullptr;
	manager.Reset();
}
