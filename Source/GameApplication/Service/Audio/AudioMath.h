// =======================================================================
//
// AudioMath.h
//
// 3D Audio の純粋な計算 (ISSUE-061)。デバイスにも OS にも触れないので、
// Editor (XAudio2 / X3DAudio)、Portable Player (SDL3 の CPU Mixer)、Smoke Test で共有する。
//
//   距離減衰    Linear / Logarithmic (逆距離) / Custom (正規化距離 0..1 の折れ線)
//   パン        Listener の右方向への射影 (-1 = 左, +1 = 右) と定電力パン
//   Doppler     音源・Listener の速度から周波数比
//   Cone        音源の向きによる減衰 (内側 1 → 外側 outerGain を線形補間)
//   Spread      左右ゲインを等パワーの中央へ寄せる (0° = 点音源、360° = 無指向)
//   SpatialBlend 0 = 2D (減衰・パン・Doppler 無し)、1 = 完全な 3D
//
// 座標系は Engine と同じ左手系 (x 右、y 上、z 前)。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace audio {

struct Vec3 {
	float x = 0.0f, y = 0.0f, z = 0.0f;
};

inline Vec3 operator+(Vec3 a, Vec3 b){ return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Vec3 operator-(Vec3 a, Vec3 b){ return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline Vec3 operator*(Vec3 a, float s){ return { a.x * s, a.y * s, a.z * s }; }
inline float Dot(Vec3 a, Vec3 b){ return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(Vec3 a, Vec3 b){
	return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline float Length(Vec3 v){ return std::sqrt(Dot(v, v)); }
inline Vec3 Normalize(Vec3 v, Vec3 fallback = { 0.0f, 0.0f, 1.0f }){
	const float length = Length(v);
	return length > 1e-6f ? v * (1.0f / length) : fallback;
}

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kSpeedOfSound = 343.0f;   // m/s (1 unit = 1 m)

enum class Rolloff : uint8_t {
	Linear = 0,
	Logarithmic = 1,
	Custom = 2,
};

inline const char* RolloffName(Rolloff rolloff){
	switch(rolloff){
	case Rolloff::Linear: return "Linear";
	case Rolloff::Custom: return "Custom";
	default: return "Logarithmic";
	}
}

inline Rolloff RolloffFromName(const char* name, Rolloff fallback = Rolloff::Logarithmic){
	if(!name) return fallback;
	const std::string_view text(name);
	if(text == "Linear") return Rolloff::Linear;
	if(text == "Logarithmic") return Rolloff::Logarithmic;
	if(text == "Custom") return Rolloff::Custom;
	return fallback;
}

// Custom 減衰曲線の点。distance は maxDistance で正規化した 0..1、gain は 0..1。
struct CurvePoint {
	float distance = 0.0f;
	float gain = 1.0f;
};

struct AttenuationSettings {
	float minDistance = 1.0f;
	float maxDistance = 50.0f;
	Rolloff rolloff = Rolloff::Logarithmic;
	std::vector<CurvePoint> curve;   // Rolloff::Custom のときだけ使う
};

// 折れ線を評価する (点は distance 昇順でなくてもよい)。範囲外は端の値。点が無ければ 1。
inline float EvaluateCurve(const std::vector<CurvePoint>& curve, float t){
	if(curve.empty()) return 1.0f;
	std::vector<CurvePoint> sorted = curve;
	std::sort(sorted.begin(), sorted.end(), [](const CurvePoint& a, const CurvePoint& b){ return a.distance < b.distance; });
	if(t <= sorted.front().distance) return std::clamp(sorted.front().gain, 0.0f, 1.0f);
	if(t >= sorted.back().distance) return std::clamp(sorted.back().gain, 0.0f, 1.0f);
	for(size_t i = 1; i < sorted.size(); ++i){
		const CurvePoint& a = sorted[i - 1];
		const CurvePoint& b = sorted[i];
		if(t > b.distance) continue;
		const float span = b.distance - a.distance;
		const float u = span > 1e-6f ? (t - a.distance) / span : 1.0f;
		return std::clamp(a.gain + (b.gain - a.gain) * u, 0.0f, 1.0f);
	}
	return std::clamp(sorted.back().gain, 0.0f, 1.0f);
}

// 距離 → ゲイン (0..1)。
//   Linear      : minDistance まで 1、maxDistance で 0 (間は線形)。
//   Logarithmic : minDistance / d (d は [minDistance, maxDistance] に丸める。maxDistance より先は一定)。
//   Custom      : curve を d / maxDistance で評価。
inline float EvaluateAttenuation(const AttenuationSettings& settings, float distance){
	const float minDistance = (std::max)(settings.minDistance, 1e-4f);
	const float maxDistance = (std::max)(settings.maxDistance, minDistance + 1e-4f);
	const float d = (std::max)(distance, 0.0f);
	switch(settings.rolloff){
	case Rolloff::Linear:
		if(d <= minDistance) return 1.0f;
		if(d >= maxDistance) return 0.0f;
		return 1.0f - (d - minDistance) / (maxDistance - minDistance);
	case Rolloff::Custom:
		return EvaluateCurve(settings.curve, d / maxDistance);
	case Rolloff::Logarithmic:
	default:
		return minDistance / std::clamp(d, minDistance, maxDistance);
	}
}

// X3DAudio の X3DAUDIO_DISTANCE_CURVE 用に、0..1 (maxDistance 正規化) を count 点で標本化する。
// 先頭は distance 0、末尾は distance 1。CurveDistanceScaler = maxDistance で使う。
inline std::vector<CurvePoint> SampleAttenuationCurve(const AttenuationSettings& settings, size_t count){
	count = (std::max)(count, static_cast<size_t>(2));
	const float maxDistance = (std::max)(settings.maxDistance, (std::max)(settings.minDistance, 1e-4f) + 1e-4f);
	std::vector<CurvePoint> points(count);
	for(size_t i = 0; i < count; ++i){
		const float t = static_cast<float>(i) / static_cast<float>(count - 1);
		points[i] = { t, EvaluateAttenuation(settings, t * maxDistance) };
	}
	return points;
}

// 定電力パン。pan -1 = 左だけ、0 = 両方 0.7071、+1 = 右だけ。
struct StereoGains {
	float left = 0.70710678f;
	float right = 0.70710678f;
};

inline StereoGains PanToStereo(float pan){
	const float angle = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * (kPi * 0.25f);
	return { std::cos(angle), std::sin(angle) };
}

// Spread: 左右のゲインを、合計パワーを保ったまま中央へ寄せる。spread は度 (0..360)。
inline StereoGains ApplySpread(StereoGains gains, float spreadDegrees){
	const float s = std::clamp(spreadDegrees / 360.0f, 0.0f, 1.0f);
	if(s <= 0.0f) return gains;
	const float center = std::sqrt((gains.left * gains.left + gains.right * gains.right) * 0.5f);
	return { gains.left + (center - gains.left) * s, gains.right + (center - gains.right) * s };
}

struct ListenerState {
	Vec3 position{};
	Vec3 forward{ 0.0f, 0.0f, 1.0f };
	Vec3 up{ 0.0f, 1.0f, 0.0f };
	Vec3 velocity{};
};

struct EmitterState {
	Vec3 position{};
	Vec3 forward{ 0.0f, 0.0f, 1.0f };
	Vec3 velocity{};
};

// Listener の右方向。左手系なので Cross(up, forward)。
inline Vec3 ListenerRight(const ListenerState& listener){
	const Vec3 forward = Normalize(listener.forward);
	const Vec3 up = Normalize(listener.up, { 0.0f, 1.0f, 0.0f });
	return Normalize(Cross(up, forward), { 1.0f, 0.0f, 0.0f });
}

// 音源の左右位置 (-1..1)。音源が Listener と重なっていれば 0。
inline float ComputePan(const ListenerState& listener, Vec3 emitterPosition){
	const Vec3 offset = emitterPosition - listener.position;
	const float distance = Length(offset);
	if(distance < 1e-5f) return 0.0f;
	return std::clamp(Dot(offset * (1.0f / distance), ListenerRight(listener)), -1.0f, 1.0f);
}

// Doppler の周波数比 (> 1 で高く聞こえる)。dopplerLevel は速度の倍率 (0 で無効)。
// f' = f (c - vListener) / (c - vSource)。v は音源 → Listener 方向の成分。
inline float ComputeDopplerRatio(const ListenerState& listener, const EmitterState& emitter,
	float dopplerLevel = 1.0f, float speedOfSound = kSpeedOfSound){
	if(dopplerLevel <= 0.0f || speedOfSound <= 0.0f) return 1.0f;
	const Vec3 offset = listener.position - emitter.position;
	if(Length(offset) < 1e-5f) return 1.0f;
	const Vec3 direction = Normalize(offset);
	const float limit = speedOfSound * 0.5f;   // 音速付近の発散を防ぐ
	const float sourceSpeed = std::clamp(Dot(emitter.velocity, direction) * dopplerLevel, -limit, limit);
	const float listenerSpeed = std::clamp(Dot(listener.velocity, direction) * dopplerLevel, -limit, limit);
	return std::clamp((speedOfSound - listenerSpeed) / (speedOfSound - sourceSpeed), 0.25f, 4.0f);
}

// 音源の向きによるゲイン。角度は円錐の全角 (度)。inner の内側で 1、outer の外側で outerGain。
inline float ComputeConeGain(const EmitterState& emitter, Vec3 listenerPosition,
	float innerAngleDegrees, float outerAngleDegrees, float outerGain){
	const float inner = std::clamp(innerAngleDegrees, 0.0f, 360.0f);
	const float outer = std::clamp((std::max)(outerAngleDegrees, inner), 0.0f, 360.0f);
	if(inner >= 360.0f) return 1.0f;
	const Vec3 toListener = listenerPosition - emitter.position;
	if(Length(toListener) < 1e-5f) return 1.0f;
	const float cosine = std::clamp(Dot(Normalize(emitter.forward), Normalize(toListener)), -1.0f, 1.0f);
	const float angle = std::acos(cosine) * (180.0f / kPi) * 2.0f;   // 全角に揃える
	const float gainOutside = std::clamp(outerGain, 0.0f, 1.0f);
	if(angle <= inner) return 1.0f;
	if(angle >= outer) return gainOutside;
	const float u = (angle - inner) / (std::max)(outer - inner, 1e-4f);
	return 1.0f + (gainOutside - 1.0f) * u;
}

struct SpatialSettings {
	float spatialBlend = 1.0f;            // 0 = 2D, 1 = 3D
	AttenuationSettings attenuation;
	float dopplerLevel = 1.0f;
	float spread = 0.0f;                  // 度
	float coneInnerAngle = 360.0f;        // 度 (360 = Cone 無し)
	float coneOuterAngle = 360.0f;
	float coneOuterGain = 1.0f;
};

struct SpatialResult {
	float distance = 0.0f;
	float attenuation = 1.0f;     // 距離減衰 (Blend 前)
	float cone = 1.0f;            // Cone 減衰 (Blend 前)
	float gain = 1.0f;            // Blend 後の音量倍率 (attenuation * cone を 1 と補間)
	float pan = 0.0f;             // Blend 後のパン
	StereoGains stereo{};         // Blend 後の左右ゲイン (Spread と gain 込み)
	float dopplerRatio = 1.0f;    // Blend 後の周波数比
};

// 2D と 3D の左右ゲインを spatialBlend で補間する。2D 側はパン 0 の定電力 (0.7071 ずつ)。
inline SpatialResult ComputeSpatial(const SpatialSettings& settings, const ListenerState& listener,
	const EmitterState& emitter, float speedOfSound = kSpeedOfSound){
	SpatialResult result;
	const float blend = std::clamp(settings.spatialBlend, 0.0f, 1.0f);
	result.distance = Length(emitter.position - listener.position);
	result.attenuation = EvaluateAttenuation(settings.attenuation, result.distance);
	result.cone = ComputeConeGain(emitter, listener.position, settings.coneInnerAngle, settings.coneOuterAngle, settings.coneOuterGain);
	const float gain3D = result.attenuation * result.cone;
	result.gain = 1.0f + (gain3D - 1.0f) * blend;
	result.pan = ComputePan(listener, emitter.position) * blend;

	const StereoGains flat = PanToStereo(0.0f);
	const StereoGains spatial = ApplySpread(PanToStereo(ComputePan(listener, emitter.position)), settings.spread);
	result.stereo.left = (flat.left + (spatial.left * gain3D - flat.left) * blend);
	result.stereo.right = (flat.right + (spatial.right * gain3D - flat.right) * blend);

	const float doppler = ComputeDopplerRatio(listener, emitter, settings.dopplerLevel, speedOfSound);
	result.dopplerRatio = 1.0f + (doppler - 1.0f) * blend;
	return result;
}

// dB ⇔ 線形。
inline float LinearToDecibels(float linear){
	return linear <= 1e-5f ? -100.0f : 20.0f * std::log10(linear);
}
inline float DecibelsToLinear(float decibels){
	return decibels <= -100.0f ? 0.0f : std::pow(10.0f, decibels / 20.0f);
}

} // namespace audio
