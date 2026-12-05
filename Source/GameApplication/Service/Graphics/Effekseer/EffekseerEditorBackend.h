// =======================================================================
// EffekseerEditorBackend.h
//
// Windows Editor (D3D11) 専用の Effekseer Glue。RenderEffectSystem（OS 非依存）へ渡す
//   - 起動引数（GetCommandLineW の --effekseer-*）
//   - RHI Device（GraphicsContext の RHI Service）
//   - 組み込み Shader（FxCompile の Asset/Shader/Effekseer/*.cso）
//   - DX11 Fallback Renderer（--effekseer-renderer dx11、EffekseerRendererDX11）
// を用意する。Portable Player は Source/Player/PlayerEffects.cpp が同じ役割を持つ。
// =======================================================================
#pragma once

#include "Service/Graphics/renderEffectSystem.h"

class GraphicsContext;

// 起動引数を RenderEffectSystem::SetLaunchOptions へ反映する。
void ApplyEditorEffekseerLaunchOptions();

EffekseerSystemDesc MakeEditorEffekseerDesc(GraphicsContext* graphics);
