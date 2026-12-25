// =======================================================================
//
// materialGraphSettings.h
//
// MaterialComponent が持つ材質グラフの設定。グラフ (.matgraph) は共有し、名前を付けた値と画像だけを材質ごとに変える。
// 読み込みと描画への結び付けは System/Render/MaterialGraph/MaterialGraphRuntime.h。
//
// =======================================================================
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <map>
#include <memory>
#include <string>

struct MaterialGraphAsset;
struct TextureData;

struct MaterialGraphSettings {
	std::string path;                                     // 空 = 使わない
	std::map<std::string, std::array<float, 4>> values;   // 名前 → 値
	std::map<std::string, std::string> images;            // 名前 → 画像

	// ---- 読み込んだ物 (保存しない) ----
	std::shared_ptr<MaterialGraphAsset> asset;
	std::map<std::string, std::shared_ptr<TextureData>> loadedImages;
	bool changesShape = false;                            // 不透明度か頂点の位置を変えるグラフ。影の形も変わるので、まとめ描きしない
	bool readsScene = false;                              // 後ろの画面を読むグラフ。他を描き終えた後 (Forward) に描く

	bool Used() const noexcept { return !path.empty(); }

	void SetPath(std::string value){
		path = std::move(value);
		asset.reset();
	}

	// StaticBatch で一緒に描けるかを決める Key。0 = グラフなし。
	std::uint64_t Key() const noexcept {
		if(path.empty()) return 0;
		std::uint64_t key = 14695981039346656037ull;
		const auto text = [&key](const std::string& value){ for(const char c : value) key = (key ^ static_cast<unsigned char>(c)) * 1099511628211ull; key *= 1099511628211ull; };
		text(path);
		for(const auto& [name, value] : values){
			text(name);
			for(const float part : value) key = (key ^ std::bit_cast<std::uint32_t>(part)) * 1099511628211ull;
		}
		for(const auto& [name, image] : images){ text(name); text(image); }
		if(changesShape) key = (key ^ 1) * 1099511628211ull;
		if(readsScene) key = (key ^ 2) * 1099511628211ull;
		return key == 0 ? 1 : key;
	}
};
