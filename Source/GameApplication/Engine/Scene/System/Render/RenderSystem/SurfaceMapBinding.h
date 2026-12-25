// =======================================================================
//
// SurfaceMapBinding.h
//
// TextureComponent の色以外のマップと重ね貼りを PS へ渡す。
// 欄で選んだマップが優先で、無ければ名前の規約 (Brick.png に対する Brick_normal.png / _orm.png / _emissive.png)。
// 読み込みは textureLoader.h、Shader 側は Material/SurfaceMaps.hlsli。
//
// =======================================================================
#pragma once

#include <cstdint>

#include <d3d11.h>

#include "Graphics/graphicsContext.h"
#include "Resources/Data/textureData.h"
#include "Scene/Component/textureComponent.h"
#include "Shader/commonDefine.h"

namespace surfacemap {

// 1 回の描画に要る物一式。SRV は所有しない (TextureComponent / TextureData が Frame の間生きている)。
struct Bindings {
	ID3D11ShaderResourceView* maps[TextureSlot_EmissiveMap + 1] = {};           // t1 .. t6 (0 番は使わない)
	ID3D11ShaderResourceView* layers[TextureSlot_SurfaceLayerCount] = {};       // 色 x3, 法線 x3, ORM x3, 重ねのマスク
	CbSurface constants{};
	std::uint32_t flags = 0;

	void Apply(GraphicsContext& graphics) const {
		if(flags == 0) return;
		ID3D11DeviceContext& context = *graphics.GetDeviceContext();
		for(UINT slot = TextureSlot_Normal; slot <= TextureSlot_EmissiveMap; ++slot){
			if(maps[slot]) context.PSSetShaderResources(slot, 1, &maps[slot]);
		}
		if((flags & MATERIAL_FLAG_USE_SURFACE_LAYERS) == 0) return;
		context.PSSetShaderResources(TextureSlot_SurfaceLayer, TextureSlot_SurfaceLayerCount, layers);
		graphics.SetSurfaceConstants(constants);
	}
};

// material の Flag と発光も合わせる。useCompanions は、色の画像が TextureComponent の物である時だけ true。
inline Bindings Resolve(const TextureComponent& component, MATERIAL& material){
	Bindings result;
	const TextureSurface& surface = component.surface;
	const TextureData* base = component.m_TextureData.get();
	const auto view = [](const std::shared_ptr<TextureData>& data){ return data ? data->pTexture.Get() : nullptr; };
	const auto map = [&result](UINT slot, ID3D11ShaderResourceView* texture, std::uint32_t flag){
		if(!texture) return false;
		result.maps[slot] = texture;
		result.flags |= flag;
		return true;
	};

	if(!map(TextureSlot_Normal, view(surface.normal), MATERIAL_FLAG_USE_NORMAL_TEXTURE) &&
		!map(TextureSlot_Normal, view(surface.height), MATERIAL_FLAG_USE_BUMP_TEXTURE) && base){
		map(TextureSlot_Normal, base->pNormal.Get(), MATERIAL_FLAG_USE_NORMAL_TEXTURE);
	}
	const bool separate = surface.roughness || surface.metallic || surface.occlusion;
	map(TextureSlot_Roughness, view(surface.roughness), MATERIAL_FLAG_USE_ROUGHNESS_TEXTURE);
	map(TextureSlot_Metallic, view(surface.metallic), MATERIAL_FLAG_USE_METALLIC_TEXTURE);
	map(TextureSlot_AO, view(surface.occlusion), MATERIAL_FLAG_USE_AO_TEXTURE);
	// 個別のマップを選んだら、隣の _orm は使わない (二重に掛かる)。
	if(!map(TextureSlot_HeightMap, view(surface.orm), MATERIAL_FLAG_USE_ORM_TEXTURE) && base && !separate){
		map(TextureSlot_HeightMap, base->pSurface.Get(), MATERIAL_FLAG_USE_ORM_TEXTURE);
	}
	if(map(TextureSlot_EmissiveMap, view(surface.emissive), MATERIAL_FLAG_USE_EMISSIVE_TEXTURE)){
		// 材質が光っていなければ、画像の色そのままで光らせる。
		const float3& color = material.EmissiveColor;
		if(material.EmissiveIntensity <= 0.0f || color.x + color.y + color.z <= 0.0f){
			material.EmissiveColor = float3(1.0f, 1.0f, 1.0f);
			material.EmissiveIntensity = 1.0f;
		}
	}else if(base){
		map(TextureSlot_EmissiveMap, base->pEmissive.Get(), MATERIAL_FLAG_USE_EMISSIVE_TEXTURE);
	}
	material.EmissiveIntensity *= surface.emissiveStrength;

	CbSurface& constants = result.constants;
	constants.SurfaceNormalStrength = surface.normalStrength;
	for(const TextureLayer& layer : surface.layers){
		const std::uint32_t index = constants.SurfaceLayerCount;
		if(index >= SURFACE_LAYER_MAX) break;
		if(!layer.texture || !layer.texture->pTexture || layer.opacity <= 0.0f) continue;
		ID3D11ShaderResourceView* normal = layer.texture->pNormal.Get();
		ID3D11ShaderResourceView* orm = layer.texture->pSurface.Get();
		result.layers[index] = layer.texture->pTexture.Get();
		result.layers[SURFACE_LAYER_MAX + index] = normal;
		result.layers[SURFACE_LAYER_MAX * 2 + index] = orm;
		const std::uint32_t channel = static_cast<std::uint32_t>(&layer - surface.layers.data());
		constants.SurfaceLayerUV[index] = float4(layer.tiling[0], layer.tiling[1], layer.offset[0], layer.offset[1]);
		constants.SurfaceLayerTint[index] = float4(layer.tint[0], layer.tint[1], layer.tint[2], layer.opacity);
		constants.SurfaceLayerMode[index] = uint4(static_cast<std::uint32_t>(layer.blend), static_cast<std::uint32_t>(layer.mask),
			(normal ? SURFACE_LAYER_HAS_NORMAL : 0u) | (orm ? SURFACE_LAYER_HAS_ORM : 0u), channel);
		constants.SurfaceLayerShape[index] = float4(layer.breakup, layer.upFacing, 0.0f, 0.0f);
		++constants.SurfaceLayerCount;
	}
	result.layers[SURFACE_LAYER_MAX * 3] = view(surface.layerMask);
	if(constants.SurfaceLayerCount > 0 || surface.normalStrength != 1.0f) result.flags |= MATERIAL_FLAG_USE_SURFACE_LAYERS;

	// 同じ Slot の別の形式 (法線と高さ) と ORM は置き換え、残りは足す。
	if(result.maps[TextureSlot_Normal]) material.MaterialFlags &= ~static_cast<std::uint32_t>(MATERIAL_FLAG_USE_NORMAL_TEXTURE | MATERIAL_FLAG_USE_BUMP_TEXTURE);
	material.MaterialFlags |= result.flags;
	return result;
}

} // namespace surfacemap
