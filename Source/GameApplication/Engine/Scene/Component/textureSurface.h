// =======================================================================
//
// textureSurface.h
//
// TextureComponent が持つ、色以外のマップと重ね貼り (マルチテクスチャ)。
//
//   ・マップ: 法線 / 高さ / 粗さ / 金属 / AO / ORM / 発光。欄が空なら、色の画像 X.png の隣の
//     X_normal.png / X_orm.png / X_emissive.png を使う (SurfaceMapBinding.h)。
//   ・重ね: 最大 3 枚。下から順に重ねる。重ねの画像にも隣の _normal / _orm が効く。
//     重ねの UV はモデルの元の UV を Tiling 倍したもの (下地の UV Slice の影響を受けない)。
//
// 数値は CbSurface (common.hlsl) で GPU へ渡り、Shader 側は Material/SurfaceMaps.hlsli。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Scene/Schema/ComponentSchema.h"
#include "Backends/ImGuiFunc.h"
#include "Backends/YAMLConverters.h"
#include "Resources/Data/TextureData.h"
#include "Resources/Loader/textureLoader.h"
#include "Resources/resourceService.h"
#include "Shader/common.hlsl"
#include "scene.h"
#include "sceneManager.h"

struct TextureLayer {
	static constexpr const char* kBlendNames[] = { "Mix", "Multiply", "Add", "Overlay" };       // SURFACE_LAYER_BLEND_*
	static constexpr const char* kMaskNames[] = { "Whole", "MaskTexture", "UpFacing" };         // SURFACE_LAYER_MASK_*

	std::shared_ptr<TextureData> texture;
	float tiling[2] = { 1.0f, 1.0f };
	float offset[2] = { 0.0f, 0.0f };
	float tint[3] = { 1.0f, 1.0f, 1.0f };
	float opacity = 1.0f;
	int blend = 0;
	int mask = 0;
	float upFacing = 0.7f;   // UpFacing: 上向きの度合い (1 = 真上) がこれを超えた面に乗る
	float breakup = 0.0f;    // 境目を画像の明暗で崩す強さ
};

struct TextureSurface {
	static constexpr std::size_t kMaxLayers = SURFACE_LAYER_MAX;

	std::shared_ptr<TextureData> normal, height, roughness, metallic, occlusion, orm, emissive;
	std::shared_ptr<TextureData> layerMask;   // R / G / B = 1 / 2 / 3 枚目の重ねの濃さ
	float normalStrength = 1.0f;
	float emissiveStrength = 1.0f;
	std::vector<TextureLayer> layers;

	struct Slot { const char* key; const char* label; std::shared_ptr<TextureData> TextureSurface::* data; };
	static constexpr Slot kSlots[] = {
		{ "NormalMap", "Normal", &TextureSurface::normal },
		{ "HeightMap", "Height", &TextureSurface::height },
		{ "RoughnessMap", "Roughness", &TextureSurface::roughness },
		{ "MetallicMap", "Metallic", &TextureSurface::metallic },
		{ "OcclusionMap", "AO", &TextureSurface::occlusion },
		{ "ORMMap", "AO/Rough/Metal", &TextureSurface::orm },
		{ "EmissiveMap", "Emissive", &TextureSurface::emissive },
	};

	bool Any() const noexcept {
		if(!layers.empty() || normalStrength != 1.0f || emissiveStrength != 1.0f) return true;
		return std::any_of(std::begin(kSlots), std::end(kSlots), [this](const Slot& slot){ return (this->*slot.data) != nullptr; });
	}

	// 絵が変わる値をすべて混ぜた値。何も使っていなければ 0。StaticBatch の Group 分けと、変更の検知に使う。
	std::uint64_t Key() const noexcept {
		if(!Any()) return 0;
		std::uint64_t hash = 0x53555246414345ull;
		const auto add = [&hash](std::uint64_t value){ hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2); };
		const auto number = [&add](float value){ add(std::bit_cast<std::uint32_t>(value)); };
		const auto image = [&add](const std::shared_ptr<TextureData>& data){
			add(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data.get())));
			add(data ? static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data->pTexture.Get())) : 0);
		};
		for(const Slot& slot : kSlots) image(this->*slot.data);
		number(normalStrength);
		number(emissiveStrength);
		image(layerMask);
		for(const TextureLayer& layer : layers){
			image(layer.texture);
			for(const float value : { layer.tiling[0], layer.tiling[1], layer.offset[0], layer.offset[1], layer.tint[0], layer.tint[1], layer.tint[2],
				layer.opacity, layer.upFacing, layer.breakup }) number(value);
			add(static_cast<std::uint64_t>(layer.blend * 16 + layer.mask));
		}
		return hash == 0 ? 1 : hash;
	}

	// 既定のままの値は書かない (Texture だけの Scene は今までと同じ内容で保存される)。
	void Encode(YAML::Node& node) const {
		for(const Slot& slot : kSlots) if(const auto& data = this->*slot.data) node[slot.key] = data->FilePath;
		if(normalStrength != 1.0f) node["NormalStrength"] = normalStrength;
		if(emissiveStrength != 1.0f) node["EmissiveStrength"] = emissiveStrength;
		if(layerMask) node["LayerMask"] = layerMask->FilePath;
		for(const TextureLayer& layer : layers){
			YAML::Node item;
			if(layer.texture) item["FilePath"] = layer.texture->FilePath;
			item["Tiling"] = Pair(layer.tiling);
			item["Offset"] = Pair(layer.offset);
			YAML::Node tint;
			for(const float value : layer.tint) tint.push_back(value);
			tint.SetStyle(YAML::EmitterStyle::Flow);
			item["Tint"] = tint;
			item["Opacity"] = layer.opacity;
			item["Blend"] = TextureLayer::kBlendNames[layer.blend];
			item["Mask"] = TextureLayer::kMaskNames[layer.mask];
			item["UpFacing"] = layer.upFacing;
			item["Breakup"] = layer.breakup;
			node["Layers"].push_back(item);
		}
	}

	void Decode(SceneContext* context, const YAML::Node& node){
		ResourceService* resources = context && context->manager ? context->manager->resource : nullptr;
		const auto load = [resources](const YAML::Node& path) -> std::shared_ptr<TextureData> {
			const std::string text = path ? path.as<std::string>() : std::string();
			return resources && !text.empty() ? resources->Load<TextureData>(text) : nullptr;
		};
		for(const Slot& slot : kSlots) if(node[slot.key]) this->*slot.data = load(node[slot.key]);
		if(node["NormalStrength"]) normalStrength = node["NormalStrength"].as<float>();
		if(node["EmissiveStrength"]) emissiveStrength = node["EmissiveStrength"].as<float>();
		if(node["LayerMask"]) layerMask = load(node["LayerMask"]);
		if(const YAML::Node list = node["Layers"]; list && list.IsSequence()){
			layers.clear();
			for(const YAML::Node& item : list){
				if(layers.size() >= kMaxLayers || !item.IsMap()) continue;
				TextureLayer layer;
				layer.texture = load(item["FilePath"]);
				Read(item["Tiling"], layer.tiling);
				Read(item["Offset"], layer.offset);
				Read(item["Tint"], layer.tint);
				if(item["Opacity"]) layer.opacity = item["Opacity"].as<float>();
				if(item["Blend"]) layer.blend = Index(TextureLayer::kBlendNames, item["Blend"].as<std::string>());
				if(item["Mask"]) layer.mask = Index(TextureLayer::kMaskNames, item["Mask"].as<std::string>());
				if(item["UpFacing"]) layer.upFacing = item["UpFacing"].as<float>();
				if(item["Breakup"]) layer.breakup = item["Breakup"].as<float>();
				layers.push_back(std::move(layer));
			}
		}
	}

	void Inspector(SceneContext* context){
		if(ImGui::TreeNodeEx("Surface Maps", std::any_of(std::begin(kSlots), std::end(kSlots), [this](const Slot& slot){ return (this->*slot.data) != nullptr; }) ? ImGuiTreeNodeFlags_DefaultOpen : 0)){
			for(const Slot& slot : kSlots) ImageField(context, slot.label, this->*slot.data);
			ImGui::UndoSliderFloat("Normal Strength", &normalStrength, 0.0f, 3.0f);
			ImGui::UndoDragFloat("Emissive Strength", &emissiveStrength, 0.05f, 0.0f, 100.0f);
			ImGui::TextDisabled("Empty = X_normal / X_orm / X_emissive next to the picture X.");
			ImGui::TreePop();
		}
		if(ImGui::TreeNodeEx("Layers", layers.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen)){
			std::size_t remove = layers.size(), raise = layers.size();
			bool usesMask = false;
			for(std::size_t i = 0; i < layers.size(); ++i){
				TextureLayer& layer = layers[i];
				ImGui::PushID(static_cast<int>(i));
				ImGui::Separator();
				ImGui::Text("Layer %d", static_cast<int>(i) + 1);
				ImGui::SameLine();
				if(i > 0 && ImGui::SmallButton("Up")) raise = i;
				if(i > 0) ImGui::SameLine();
				if(ImGui::SmallButton("Remove")) remove = i;
				ImageField(context, "Picture", layer.texture);
				ImGui::Combo("Blend", &layer.blend, TextureLayer::kBlendNames, static_cast<int>(std::size(TextureLayer::kBlendNames)));
				ImGui::Combo("Where", &layer.mask, "Whole surface\0Mask texture\0Faces looking up\0");
				usesMask |= layer.mask == SURFACE_LAYER_MASK_TEXTURE;
				if(layer.mask == SURFACE_LAYER_MASK_UP_FACING) ImGui::UndoSliderFloat("Up Facing", &layer.upFacing, 0.0f, 1.0f);
				ImGui::UndoSliderFloat("Opacity", &layer.opacity, 0.0f, 1.0f);
				ImGui::UndoSliderFloat("Breakup", &layer.breakup, 0.0f, 1.0f);
				ImGui::UndoDragFloat2("Tiling", layer.tiling, 0.05f, 0.001f, 1000.0f);
				ImGui::UndoDragFloat2("Offset", layer.offset, 0.01f, -100.0f, 100.0f);
				ImGui::ColorEdit3("Tint", layer.tint);
				ImGui::PopID();
			}
			if(usesMask) ImageField(context, "Mask (R/G/B = 1/2/3)", layerMask);
			if(raise < layers.size()) std::swap(layers[raise], layers[raise - 1]);
			else if(remove < layers.size()) layers.erase(layers.begin() + static_cast<std::ptrdiff_t>(remove));
			ImGui::BeginDisabled(layers.size() >= kMaxLayers);
			if(ImGui::Button("Add Layer")) layers.emplace_back();
			ImGui::EndDisabled();
			ImGui::TreePop();
		}
	}

	static void Describe(schema::ComponentDesc& desc){
		namespace sc = schema;
		desc.Add({
			sc::AssetRef("NormalMap", "texture", "Normal map, +Y = up in the picture. Empty = X_normal.png next to the picture X.png.").Conditional(),
			sc::AssetRef("HeightMap", "texture", "Black and white height, used as bumps when there is no normal map.").Conditional(),
			sc::AssetRef("RoughnessMap", "texture", "G channel (or black and white); multiplies the material's Roughness.").Conditional(),
			sc::AssetRef("MetallicMap", "texture", "B channel (or black and white); multiplies the material's Metallic.").Conditional(),
			sc::AssetRef("OcclusionMap", "texture", "R channel (or black and white): ambient occlusion.").Conditional(),
			sc::AssetRef("ORMMap", "texture", "R = occlusion, G = roughness, B = metallic. Empty = X_orm.png.").Conditional(),
			sc::AssetRef("EmissiveMap", "texture", "Glowing parts. Multiplies the material's emission, or glows by itself (EmissiveStrength) when the material has none. "
				"Empty = X_emissive.png, which only shows when the material has emission.").Conditional(),
			sc::Float("NormalStrength", "Bump strength; 1 = as painted.").Min(0).Conditional(),
			sc::Float("EmissiveStrength", "Multiplies the glow.").Min(0).Conditional(),
			sc::AssetRef("LayerMask", "texture", "Where layers with Mask MaskTexture appear: R / G / B = layer 1 / 2 / 3. Uses the model's own UV.").Conditional(),
			sc::Array("Layers", sc::ItemObject({
				sc::AssetRef("FilePath", "texture", "Picture; its alpha also hides. X_normal.png / X_orm.png next to it are used.").Conditional(),
				sc::FloatArray("Tiling", 2, "Repeats over the model's own UV."),
				sc::FloatArray("Offset", 2, "UV offset."),
				sc::FloatArray("Tint", 3, "Multiplies the picture (RGB)."),
				sc::Float("Opacity").Range(0, 1),
				sc::NameEnum("Blend", { "Mix", "Multiply", "Add", "Overlay" }, "Mix covers the surface; Overlay adds fine detail (gray = no change)."),
				sc::NameEnum("Mask", { "Whole", "MaskTexture", "UpFacing" }, "Where the layer appears. UpFacing = snow, sand or moss on top."),
				sc::Float("UpFacing", "UpFacing: smallest upward tilt (1 = straight up).").Range(0, 1),
				sc::Float("Breakup", "Breaks the edge up along the picture's bright and dark parts.").Range(0, 1),
			}), "Pictures laid over the base, bottom first (up to 3).").Conditional(),
		});
	}

	static void ImageField(SceneContext* context, const char* label, std::shared_ptr<TextureData>& data){
		ImGui::PushID(label);
		ResourceService* resources = context && context->manager ? context->manager->resource : nullptr;
		const ImVec2 size(36.0f, 36.0f);
		if(data && data->pTexture) ImGui::Image((ImTextureID)data->pTexture.Get(), size);
		else ImGui::Button("##Empty", size);
		std::string dropped;
		const auto accept = [&dropped]{
			if(!ImGui::BeginDragDropTarget()) return;
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) dropped = static_cast<const char*>(payload->Data);
			ImGui::EndDragDropTarget();
		};
		accept();
		ImGui::SameLine();
		ImGui::BeginGroup();
		ImGui::TextUnformatted(label);
		if(data){ ImGui::SameLine(); if(ImGui::SmallButton("x")) data = nullptr; }
		char path[260] = "";
		if(data) strncpy_s(path, sizeof(path), data->FilePath.c_str(), _TRUNCATE);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if(ImGui::InputTextWithHint("##Path", "drop a texture", path, sizeof(path), ImGuiInputTextFlags_EnterReturnsTrue)) dropped = path;
		accept();
		ImGui::EndGroup();
		if(!dropped.empty() && resources) if(std::shared_ptr<TextureData> loaded = resources->Load<TextureData>(dropped)) data = std::move(loaded);
		ImGui::PopID();
	}

private:
	static YAML::Node Pair(const float (&value)[2]){
		YAML::Node node;
		node.push_back(value[0]);
		node.push_back(value[1]);
		node.SetStyle(YAML::EmitterStyle::Flow);
		return node;
	}
	template<std::size_t N> static void Read(const YAML::Node& node, float (&value)[N]){
		if(node && node.IsSequence() && node.size() == N) for(std::size_t i = 0; i < N; ++i) value[i] = node[i].as<float>();
	}
	template<std::size_t N> static int Index(const char* const (&names)[N], std::string_view name){
		for(std::size_t i = 0; i < N; ++i) if(name == names[i]) return static_cast<int>(i);
		return 0;
	}
};
