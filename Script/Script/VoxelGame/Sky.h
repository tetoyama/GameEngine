// 時刻と天気から、光・空・霧の数を決める。朝・昼・夕・夜の 4 つの重みを混ぜ、雨は後から重ねる。
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace craft {

struct SkyLook {
	std::array<float, 3> direction{0.55f, -0.62f, 0.56f};   // 光の進む向き。夜は月
	std::array<float, 3> sun{1, 1, 1}, ambient{1, 1, 1};     // 昼を 1 とした倍率
	float sky = 1, disc = 1, haze = 0.35f, cloud = 0.45f, fog = 1, fogStart = 1;
};

// time: 0 = 日の出、0.25 = 正午、0.5 = 日の入り、0.75 = 真夜中。rain: 0..1
inline SkyLook LookOf(float time, float rain){
	constexpr float turn = 6.2831853f;
	const float height = std::sin(time * turn);              // 太陽の高さ (-1..1)
	const auto smooth = [](float low, float high, float x){ x = std::clamp((x - low) / (high - low), 0.0f, 1.0f); return x * x * (3 - 2 * x); };
	// 4 つの重み。足すと 1。
	const float day = smooth(0.08f, 0.42f, height), night = smooth(0.06f, -0.18f, height), low = 1 - day - night, morning = time < 0.25f || time > 0.75f ? low : 0.0f, evening = low - morning;
	const auto blend = [&](float m, float n, float e, float d){ return m * morning + n * day + e * evening + d * night; };

	SkyLook look;
	const bool moon = height < -0.02f;
	const float angle = (moon ? time - 0.5f : time) * turn, up = (std::max)(std::sin(angle), 0.06f), along = std::cos(angle);
	const float length = std::sqrt(along * along + up * up + 0.12f);
	look.direction = {-along / length, -up / length, 0.3464f / length};
	// 太陽と月が入れ替わる時は、どちらも光を落としておく。影の向きが急に変わるのが見えない。
	const float shown = moon ? smooth(-0.04f, -0.2f, height) * 0.055f : smooth(0.0f, 0.2f, height);
	const float cover = 1 - 0.82f * rain;
	look.sun = {shown * cover * blend(0.9f, 0.62f, 1.0f, 0.75f), shown * cover * blend(0.7f, 0.66f, 0.6f, 1.0f), shown * cover * blend(0.52f, 0.74f, 0.36f, 1.7f)};
	look.ambient = {blend(0.62f, 1.3f, 0.62f, 0.13f), blend(0.60f, 1.3f, 0.54f, 0.17f), blend(0.70f, 1.3f, 0.62f, 0.30f)};
	look.sky = blend(0.62f, 1.0f, 0.60f, 0.045f) * (1 - 0.45f * rain);
	for(float& channel : look.ambient) channel *= 1 - 0.25f * rain;
	look.disc = moon ? 0.0f : 1 - rain;
	look.haze = blend(0.55f, 0.35f, 0.6f, 0.3f) + 0.6f * rain;
	look.cloud = 0.45f + 0.55f * rain;
	look.fog = blend(3.2f, 1.0f, 1.7f, 1.6f) + 9.0f * rain;           // 朝は、もやが残る
	look.fogStart = blend(0.35f, 1.0f, 0.7f, 0.6f) * (1 - 0.8f * rain);
	return look;
}

// 天気。穏やかな日と荒れた日が、長さの違う組で交互に来る。どこで降るかは、流れる雲が決める (Engine の Voxel/VoxelWeather.h)。
struct Rain {
	float amount = 0, left = 300;           // amount: 0 = 穏やか, 1 = 荒れている
	float here = 0, cloud = 0, wet = 0;     // 今いる所の雨、雲、地面のぬれ具合
	bool snow = false;
	float Storm() const { return 0.2f + 0.8f * amount; }          // 穏やかな日も、狭い所では降る
	void Feel(float dt, float rain, float cover, bool snowing){
		snow = snowing;
		here += std::clamp(rain - here, -dt * 0.25f, dt * 0.25f);
		cloud += std::clamp(cover - cloud, -dt * 0.2f, dt * 0.2f);
		const float water = snow ? 0.0f : here;
		wet = water > wet ? wet + (water - wet) * (std::min)(dt * 0.12f, 1.0f) : (std::max)(wet - dt * 0.012f, 0.0f);      // 乾くのは遅い
	}
	// 風: 向きはゆっくり回り、荒れるほど強い。(ラジアン, 強さ)
	static std::array<float, 2> Wind(float seconds, float amount){
		const float turn = std::sin(seconds * 0.0041f) * 1.1f + std::sin(seconds * 0.0173f + 2.0f) * 0.45f, gust = 0.5f + 0.3f * std::sin(seconds * 0.021f) + 0.2f * std::sin(seconds * 0.13f + 1.0f);
		return {turn, 0.35f + 0.55f * gust + amount * (0.9f + 0.8f * gust)};
	}
	bool falling = false;
	template<typename Random>
	void Tick(float dt, Random&& random){
		if((left -= dt) <= 0){ falling = !falling; left = falling ? 90 + random() * 150 : 420 + random() * 900; }
		amount += std::clamp((falling ? 1.0f : 0.0f) - amount, -dt * 0.06f, dt * 0.06f);
	}
};

} // namespace craft
