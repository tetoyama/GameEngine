// =======================================================================
//
// LodSelection.h
//
// ISSUE-064: LOD Group の選択計算 (Engine / D3D11 非依存の純粋関数)。
//
//   画面相対高さ h = グループのWorldサイズ / (視点距離における画面の縦の大きさ)
//     透視投影: h = size * P11 / (2 * distance)      (P11 = cot(fovY / 2))
//     平行投影: h = size * P11 / 2                   (P11 = 2 / 縦幅)
//   Level i は h >= threshold[i] の最初の i (threshold は降順)。
//   どれにも届かなければ cullBelowLastLevel なら非表示、そうでなければ最後の Level。
//
//   Cross-fade (Screen-size 帯で決まる、時間に依存しない = 決定的):
//     Level L の下側閾値 t_L の上 fadeWidth * t_L の帯で、L を被覆率 f、次の Level を 1 - f で描く。
//     f = (h - t_L) / (t_L * fadeWidth)。両者は同じ Dither パターンの補集合なので穴も重なりも出ない。
//   Hard switch (Dither を使えない経路: Static Batch / Shadow / Forward / GPU Culling) は
//     帯の中央 t_L * (1 + fadeWidth / 2) で切り替える (= f >= 0.5 の側)。
//
//   C++ (LodRuntime / Smoke Test) と HLSL (StaticBatchCullCS.hlsl) で同じ式を使う。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// LOD Level の上限 (Member の Level Mask が 8bit)。
inline constexpr std::uint32_t LodMaxLevels = 8;

// GBuffer の CbPerObject.LodFade に入れる Dither 符号。
//   0             : Fade なし (全面描画)
//   0x100 | q     : 上位 Level 側。Dither 値 n (0..1) が q/255 未満の Pixel だけ残す
//   0x200 | q     : 下位 Level 側。n >= q/255 の Pixel だけ残す (上位側の補集合)
inline constexpr std::uint32_t LodFadeKeepBelow = 0x100u;
inline constexpr std::uint32_t LodFadeKeepAbove = 0x200u;

// 視点ごとの LOD 計算入力。RenderPacketCullingView が持つ。
struct LodViewParams {
	float cameraPosition[3] = {0.0f, 0.0f, 0.0f};
	// 透視: P11 / 2、平行: P11 / 2 (どちらも h の係数)。
	float projectionScale = 0.0f;
	bool orthographic = false;
	// false の View (Camera 行列を持たない等) は常に LOD0 を描く。
	bool valid = false;
};

// 1 Group 分の選択入力。
struct LodGroupParams {
	float center[3] = {0.0f, 0.0f, 0.0f};
	float size = 1.0f;
	std::uint32_t levelCount = 0;
	float thresholds[LodMaxLevels] = {};
	float fadeWidth = 0.0f;
	bool crossFade = false;
	bool cullBelowLastLevel = true;
	// 0 以上なら常にこの Level (Editor の LOD Preview)。
	int forcedLevel = -1;
};

// 全体設定 (--lod on|off|force=N、Editor UI)。
struct LodGlobalParams {
	bool enabled = true;
	// h に掛ける倍率。大きいほど高詳細 Level を長く使う。
	float bias = 1.0f;
	// 0 以上なら全 Group をこの Level に固定。
	int forcedLevel = -1;
	// 自動で減らした形 (MeshLod.h) に許すずれ。画面の高さに対する割合。0 なら使わない (--mesh-lod、値は高さ 1080 での画素数)。
	float meshError = 0.5f / 1080.0f;
};

struct LodSelection {
	// 主 Level。levelCount と同じなら非表示 (cullBelowLastLevel の下)。
	std::uint32_t level = 0;
	// Fade 相手の Level (level + 1)。levelCount と同じなら「消えていく」側。
	std::uint32_t fadeLevel = 0;
	// 主 Level の被覆率 (0..1)。1 なら Fade していない。
	float coverage = 1.0f;
	// 画面相対高さ (Bias 込み)。Editor 表示用。
	float screenHeight = 0.0f;
	bool fading = false;

	// Hard switch で見える Level (Fade 帯の中央で切り替え)。
	std::uint32_t DominantLevel() const noexcept {
		return (fading && coverage < 0.5f) ? fadeLevel : level;
	}
};

namespace LodMath {

inline LodViewParams MakeViewParams(
	float cameraX, float cameraY, float cameraZ,
	float projection11,
	bool orthographic
) noexcept {
	LodViewParams params;
	params.cameraPosition[0] = cameraX;
	params.cameraPosition[1] = cameraY;
	params.cameraPosition[2] = cameraZ;
	params.projectionScale = std::fabs(projection11) * 0.5f;
	params.orthographic = orthographic;
	params.valid = params.projectionScale > 0.0f && std::isfinite(params.projectionScale);
	return params;
}

inline float ScreenRelativeHeight(
	const LodViewParams& view,
	const float center[3],
	float size
) noexcept {
	if(!view.valid) return 1.0e30f;
	if(view.orthographic) return size * view.projectionScale;
	const float dx = center[0] - view.cameraPosition[0];
	const float dy = center[1] - view.cameraPosition[1];
	const float dz = center[2] - view.cameraPosition[2];
	const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
	return size * view.projectionScale / (std::max)(distance, 1.0e-4f);
}

// Hard switch の閾値 (Fade 帯の中央)。
inline float HardThreshold(const LodGroupParams& group, std::uint32_t level) noexcept {
	const float threshold = group.thresholds[level];
	if(!group.crossFade || group.fadeWidth <= 0.0f) return threshold;
	return threshold * (1.0f + group.fadeWidth * 0.5f);
}

// Hard switch で Level が見える h の範囲 [minimum, maximum)。GPU Culling の Instance データ用。
inline void HardRange(
	const LodGroupParams& group,
	std::uint32_t level,
	float& minimum,
	float& maximum
) noexcept {
	maximum = level == 0 ? 3.0e38f : HardThreshold(group, level - 1);
	const bool last = level + 1 >= group.levelCount;
	minimum = (last && !group.cullBelowLastLevel) ? -1.0f : HardThreshold(group, level);
}

inline LodSelection Select(
	const LodGroupParams& group,
	const LodViewParams& view,
	const LodGlobalParams& global
) noexcept {
	LodSelection selection;
	const std::uint32_t count = (std::min)(group.levelCount, LodMaxLevels);
	if(count == 0) return selection;

	int forced = global.forcedLevel >= 0 ? global.forcedLevel : group.forcedLevel;
	if(!global.enabled && forced < 0) forced = 0;
	if(forced >= 0 || !view.valid){
		selection.level = (std::min)(static_cast<std::uint32_t>((std::max)(forced, 0)), count - 1);
		selection.fadeLevel = selection.level;
		selection.screenHeight = view.valid
			? ScreenRelativeHeight(view, group.center, group.size) * global.bias
			: 0.0f;
		return selection;
	}

	const float h = ScreenRelativeHeight(view, group.center, group.size) * global.bias;
	selection.screenHeight = h;
	std::uint32_t level = count;
	for(std::uint32_t index = 0; index < count; ++index){
		if(h >= group.thresholds[index]){
			level = index;
			break;
		}
	}
	if(level == count && !group.cullBelowLastLevel) level = count - 1;
	selection.level = level;
	selection.fadeLevel = level;
	if(level >= count) return selection;

	// 最後の Level で、下に消える先が無い (cullBelowLastLevel=false) なら Fade しない。
	const bool last = level + 1 >= count;
	if(!group.crossFade || group.fadeWidth <= 0.0f || (last && !group.cullBelowLastLevel)){
		return selection;
	}
	const float threshold = group.thresholds[level];
	if(threshold <= 0.0f) return selection;
	const float band = threshold * group.fadeWidth;
	const float t = (h - threshold) / band;
	if(t < 1.0f){
		selection.fading = true;
		selection.coverage = (std::max)(0.0f, t);
		selection.fadeLevel = level + 1;
	}
	return selection;
}

// Member (levelMask) の描画判定。
struct MemberDraw {
	bool visible = false;      // Dither 込みで1 Pixelでも描くか
	bool dominant = false;     // Hard switch で描くか
	std::uint32_t fadeCode = 0; // GBuffer へ渡す Dither 符号
};

inline MemberDraw EvaluateMember(
	const LodSelection& selection,
	std::uint32_t levelCount,
	std::uint32_t levelMask
) noexcept {
	MemberDraw draw;
	const auto has = [&](std::uint32_t level){
		return level < levelCount && level < LodMaxLevels && ((levelMask >> level) & 1u) != 0;
	};
	const bool inMain = has(selection.level);
	const bool inFade = selection.fading && has(selection.fadeLevel);
	draw.dominant = has(selection.DominantLevel());
	if(!selection.fading){
		draw.visible = inMain;
		return draw;
	}
	if(inMain && inFade){
		// 同じ Renderer が両 Level に属する: 普通に描く。
		draw.visible = true;
		return draw;
	}
	const std::uint32_t q = static_cast<std::uint32_t>(
		std::lround(std::clamp(selection.coverage, 0.0f, 1.0f) * 255.0f));
	if(inMain){
		if(q == 0) return draw;                 // 被覆 0
		draw.visible = true;
		draw.fadeCode = q >= 255 ? 0u : (LodFadeKeepBelow | q);
	}else if(inFade){
		if(q >= 255) return draw;               // 相手が全面
		draw.visible = true;
		draw.fadeCode = q == 0 ? 0u : (LodFadeKeepAbove | q);
	}
	return draw;
}

} // namespace LodMath
