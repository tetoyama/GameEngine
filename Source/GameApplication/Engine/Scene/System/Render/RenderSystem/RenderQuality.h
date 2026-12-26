#pragma once

// 遊ぶ人が選ぶ画質。Scene の設定は変えず、描く時の重さだけを変える。
// GameAPI の SetOption("GraphicsQuality", 0〜3) か、起動引数 --graphics-quality low|medium|high|ultra で選ぶ。

#include <algorithm>

namespace render {

enum class QualityLevel : int { Low, Medium, High, Ultra, Count };

struct Quality {
	float renderScale = 1.0f;      // 3D を描く大きさ (画面の縦横に掛ける)。UI は常に画面の大きさ
	int shadowAtlasSize = 4096;    // 影の画像 1 枚の縦横
	int maxCascades = 4;           // 太陽の影を分ける数の上限
	bool ambientOcclusion = true;
	bool fogLight = true;          // 霧に差す光
	bool indirectLight = true;     // 画面内の間接光
	bool worldLight = true;        // 場面全体の間接光

	static constexpr Quality For(QualityLevel level){
		switch(level){
		case QualityLevel::Low: return { 0.67f, 2048, 3, false, false, false, false };
		case QualityLevel::Medium: return { 0.8f, 2048, 4, true, true, false, false };
		case QualityLevel::Ultra: return { 1.0f, 8192, 4, true, true };
		default: return {};
		}
	}
};

// 既定は High。描画と設定は同じスレッドで動く。
struct QualityState {
	QualityLevel level = QualityLevel::High;
	int launchOverride = -1;       // 起動引数で決めた時は、設定より優先する

	static QualityState& Instance(){ static QualityState state; return state; }
	void Set(int value){ level = static_cast<QualityLevel>((std::clamp)(value, 0, static_cast<int>(QualityLevel::Count) - 1)); }
};

inline Quality CurrentQuality(){
	const QualityState& state = QualityState::Instance();
	return Quality::For(state.launchOverride >= 0 ? static_cast<QualityLevel>(state.launchOverride) : state.level);
}

} // namespace render
