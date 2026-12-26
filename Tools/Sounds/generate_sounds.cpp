// =======================================================================
//
// generate_sounds.cpp
//
// 見本のゲームの曲と効果音を計算だけで作る。録音や外部の素材は使わないので、権利の心配なく配れる。
// 乱数の種は固定で、何度作っても同じになる。
//
//   build_sounds.ps1                     全部を Asset/Audio/Synth へ
//   build_sounds.ps1 -Name Coin,Meadow   それだけ
//   build_sounds.ps1 -Measure a.wav      長さ・最大値・平均の大きさ・つなぎ目の段差を調べる (16 bit PCM)
//
// 曲は最後まで鳴ると最初へつながる。はみ出した余韻は先頭に足してある。
//
// =======================================================================
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr float kTau = 6.28318531f;

struct Sound {
	int rate = 44100, channels = 1;
	std::vector<float> samples;     // channels 個ずつ
	size_t Frames() const { return samples.size() / static_cast<size_t>(channels); }
};

struct Noise {
	uint32_t state = 0x1234567u;
	float operator()(){ state = state * 1664525u + 1013904223u; return static_cast<float>(state >> 8) / 8388608.0f - 1.0f; }
};

// ---- ファイル ----

bool Save(const std::filesystem::path& path, const Sound& sound){
	std::vector<int16_t> pcm(sound.samples.size());
	for(size_t i = 0; i < pcm.size(); ++i) pcm[i] = static_cast<int16_t>(std::lround(std::clamp(sound.samples[i], -1.0f, 1.0f) * 32767.0f));
	const uint32_t bytes = static_cast<uint32_t>(pcm.size() * 2), rate = static_cast<uint32_t>(sound.rate), channels = static_cast<uint32_t>(sound.channels);
	std::ofstream file(path, std::ios::binary);
	const auto word = [&](uint32_t value, int size){ file.write(reinterpret_cast<const char*>(&value), size); };
	file.write("RIFF", 4); word(36 + bytes, 4); file.write("WAVEfmt ", 8); word(16, 4);
	word(1, 2); word(channels, 2); word(rate, 4); word(rate * channels * 2, 4); word(channels * 2, 2); word(16, 2);
	file.write("data", 4); word(bytes, 4);
	file.write(reinterpret_cast<const char*>(pcm.data()), bytes);
	return file.flush().good();
}
bool Load(const std::filesystem::path& path, Sound& sound){
	std::ifstream file(path, std::ios::binary);
	const std::vector<char> data((std::istreambuf_iterator<char>(file)), {});
	if(data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0) return false;
	int bits = 0;
	for(size_t at = 12; at + 8 <= data.size();){
		uint32_t size = 0;
		std::memcpy(&size, &data[at + 4], 4);
		if(std::memcmp(&data[at], "fmt ", 4) == 0 && at + 24 <= data.size()){
			uint16_t channels = 0, depth = 0;
			uint32_t rate = 0;
			std::memcpy(&channels, &data[at + 10], 2);
			std::memcpy(&rate, &data[at + 12], 4);
			std::memcpy(&depth, &data[at + 22], 2);
			sound.channels = channels; sound.rate = static_cast<int>(rate); bits = depth;
		}else if(std::memcmp(&data[at], "data", 4) == 0){
			if(bits != 16 || sound.channels < 1) return false;
			const size_t count = (std::min)(static_cast<size_t>(size), data.size() - at - 8) / 2;
			sound.samples.resize(count);
			for(size_t i = 0; i < count; ++i){ int16_t v; std::memcpy(&v, &data[at + 8 + i * 2], 2); sound.samples[i] = static_cast<float>(v) / 32768.0f; }
			return true;
		}
		at += 8 + size + (size & 1);
	}
	return false;
}
void Report(const std::string& name, const Sound& sound){
	float peak = 0, seam = 0, step = 0;
	double power = 0;
	const size_t c = static_cast<size_t>(sound.channels);
	for(size_t i = 0; i < sound.samples.size(); ++i){
		peak = (std::max)(peak, std::fabs(sound.samples[i]));
		power += static_cast<double>(sound.samples[i]) * sound.samples[i];
		if(i >= c) step = (std::max)(step, std::fabs(sound.samples[i] - sound.samples[i - c]));
	}
	for(size_t i = 0; i < c && sound.samples.size() >= c; ++i) seam = (std::max)(seam, std::fabs(sound.samples[i] - sound.samples[sound.samples.size() - c + i]));
	std::printf("%-14s %6.2f s  %5d Hz x%d  peak %5.1f dB  rms %5.1f dB  seam %.3f (largest step %.3f)\n", name.c_str(),
		static_cast<double>(sound.Frames()) / sound.rate, sound.rate, sound.channels, 20 * std::log10((std::max)(peak, 1e-6f)),
		10 * std::log10((std::max)(power / static_cast<double>((std::max)(sound.samples.size(), size_t{1})), 1e-12)), seam, step);
}

// ---- 音色 ----

float Hz(float midi){ return 440.0f * std::exp2((midi - 69.0f) / 12.0f); }
// 角の折り返しノイズを抑える (polyBLEP)。
float Blep(float phase, float step){
	if(phase < step){ const float t = phase / step; return t + t - t * t - 1.0f; }
	if(phase > 1.0f - step){ const float t = (phase - 1.0f) / step; return t * t + t + t + 1.0f; }
	return 0.0f;
}
struct Oscillator {
	float phase = 0;
	float Advance(float step){ const float now = phase; phase += step; phase -= std::floor(phase); return now; }
	float Saw(float step){ const float p = Advance(step); return 2.0f * p - 1.0f - Blep(p, step); }
	float Pulse(float step, float width){
		const float p = Advance(step), q = p + 1.0f - width - std::floor(p + 1.0f - width);
		return (p < width ? 1.0f : -1.0f) + Blep(p, step) - Blep(q, step) - (2.0f * width - 1.0f);
	}
	float Triangle(float step){ return 1.0f - 4.0f * std::fabs(Advance(step) - 0.5f); }
	float Sine(float step){ return std::sin(kTau * Advance(step)); }
};
struct LowPass {
	float a = 0, b = 0;
	float operator()(float in, float cutoff, float rate){
		const float k = 1.0f - std::exp(-kTau * cutoff / rate);
		a += (in - a) * k;
		b += (a - b) * k;
		return b;
	}
};

enum class Voice { Bell, Pad, Lead, SoftLead, TriangleBass, SawBass, Pluck, Kick, Snare, Hat };

class Song {
public:
	Song(float bpm, int bars, float echo) : m_beat(60.0f / bpm), m_echo(echo) {
		m_frames = static_cast<size_t>(std::lround(static_cast<float>(bars) * 4.0f * m_beat * kRate));
		for(auto& bus : m_dry) bus.assign(m_frames * 2, 0.0f);
	}
	// beat は曲の頭からの拍。wet は響きに送る量。
	void Play(Voice voice, float beat, float length, float midi, float gain, float pan = 0, float wet = 0.3f){
		const float hold = length * m_beat;
		const float tail = voice == Voice::Bell ? 2.4f : voice == Voice::Pad ? 1.2f : voice == Voice::Pluck ? 0.5f : 0.12f;
		const size_t start = static_cast<size_t>(beat * m_beat * kRate), count = static_cast<size_t>((hold + tail) * kRate);
		const float step = Hz(midi) / kRate, left = std::cos((pan + 1) * kTau / 8), right = std::sin((pan + 1) * kTau / 8);
		std::array<Oscillator, 4> osc;
		for(size_t i = 0; i < osc.size(); ++i) osc[i].phase = voice == Voice::Pad ? static_cast<float>(i) * 0.37f - std::floor(static_cast<float>(i) * 0.37f) : 0.0f;
		LowPass low, high;
		for(size_t i = 0; i < count; ++i){
			const float t = static_cast<float>(i) / kRate;
			const float release = t < hold ? 1.0f : std::exp(-(t - hold) * 5.0f / tail);
			const float fade = (std::min)(1.0f, static_cast<float>(count - i) / 200.0f);   // 最後のプツッという音を消す
			float v = 0;
			switch(voice){
			case Voice::Bell: v = std::sin(kTau * osc[0].Advance(step) + std::exp(-t * 7.0f) * 1.3f * osc[1].Sine(step * 4.0f)) * std::exp(-t * 2.2f) * (std::min)(1.0f, t * 400.0f); break;
			case Voice::Pad: v = low((osc[0].Saw(step) + osc[1].Saw(step * 1.004f) + osc[2].Saw(step * 0.9965f)) / 3.0f, 700.0f + 250.0f * std::sin(t * 1.1f), kRate) * (std::min)(1.0f, t * 1.4f) * release; break;
			case Voice::Lead: v = osc[0].Pulse(step * (1.0f + 0.004f * std::sin(t * 34.0f) * (std::min)(1.0f, t * 3.0f)), 0.25f) * (0.55f + 0.45f * std::exp(-t * 9.0f)) * (std::min)(1.0f, t * 500.0f) * release; break;
			case Voice::SoftLead: v = low(osc[0].Saw(step * (1.0f + 0.004f * std::sin(t * 32.0f) * (std::min)(1.0f, t * 2.0f))) * 0.6f + osc[1].Pulse(step * 1.003f, 0.5f) * 0.4f, 2400.0f, kRate) * (std::min)(1.0f, t * 60.0f) * release; break;
			case Voice::TriangleBass: v = osc[0].Triangle(step) * (std::min)(1.0f, t * 500.0f) * release * (0.7f + 0.3f * std::exp(-t * 8.0f)); break;
			case Voice::SawBass: v = low(osc[0].Saw(step), 220.0f + 1500.0f * std::exp(-t * 14.0f), kRate) * 1.4f * (std::min)(1.0f, t * 500.0f) * release; break;
			case Voice::Pluck: v = low(osc[0].Pulse(step, 0.5f) * 0.5f + osc[1].Saw(step * 1.005f) * 0.5f, 400.0f + 3200.0f * std::exp(-t * 11.0f), kRate) * std::exp(-t * 4.0f) * (std::min)(1.0f, t * 500.0f); break;
			case Voice::Kick: v = std::sin(kTau * osc[0].Advance((46.0f + 120.0f * std::exp(-t * 34.0f)) / kRate)) * std::exp(-t * 9.0f); break;
			case Voice::Snare: { const float n = m_noise(); v = (n - high(n, 900.0f, kRate)) * std::exp(-t * 19.0f) * 0.7f + osc[0].Sine(190.0f / kRate) * std::exp(-t * 26.0f) * 0.5f; break; }
			case Voice::Hat: { const float n = m_noise(); v = (n - high(n, 6500.0f, kRate)) * std::exp(-t * (midi > 0 ? 14.0f : 60.0f)); break; }
			}
			v *= gain * fade;
			const size_t at = (start + i) % m_frames * 2;
			m_dry[0][at] += v * left;
			m_dry[0][at + 1] += v * right;
			m_dry[1][at] += v * left * wet;
			m_dry[1][at + 1] += v * right * wet;
		}
	}
	void Notes(Voice voice, float beat, const std::vector<std::array<float, 2>>& notes, float gain, float pan = 0, float shift = 0, float wet = 0.35f){
		for(const auto& [midi, length] : notes){
			if(midi > 0) Play(voice, beat, length * 0.92f, midi + shift, gain, pan, wet);
			beat += length;
		}
	}
	Sound Finish(float rms){
		Sound out;
		out.rate = static_cast<int>(kRate);
		out.channels = 2;
		out.samples = m_dry[0];
		// 響き。2 周まわし、2 周目だけを使う (1 周目の余韻が先頭に乗る)。
		constexpr std::array<int, 4> kComb = {1187, 1301, 1423, 1531};
		constexpr std::array<int, 2> kAll = {409, 137};
		for(int c = 0; c < 2; ++c){
			std::array<std::vector<float>, 4> comb;
			std::array<std::vector<float>, 2> all;
			std::array<float, 4> damp{};
			for(size_t i = 0; i < 4; ++i) comb[i].assign(static_cast<size_t>(kComb[i] + c * 23), 0.0f);
			for(size_t i = 0; i < 2; ++i) all[i].assign(static_cast<size_t>(kAll[i] + c * 11), 0.0f);
			std::vector<float> delay(static_cast<size_t>(m_beat * 0.75f * kRate) + 1, 0.0f);
			for(size_t n = 0; n < m_frames * 2; ++n){
				const size_t at = n % m_frames * 2 + static_cast<size_t>(c);
				float& line = delay[n % delay.size()];
				const float in = m_dry[1][at] + line * m_echo;
				line = in;
				float wet = 0;
				for(size_t i = 0; i < 4; ++i){
					float& cell = comb[i][n % comb[i].size()];
					wet += cell;
					damp[i] += (cell - damp[i]) * 0.55f;
					cell = in + damp[i] * 0.84f;
				}
				wet *= 0.25f;
				for(size_t i = 0; i < 2; ++i){
					float& cell = all[i][n % all[i].size()];
					const float held = cell;
					cell = wet + held * 0.5f;
					wet = held - wet * 0.5f;
				}
				if(n >= m_frames) out.samples[at] += wet * 0.8f + (in - m_dry[1][at]) * 0.5f;
			}
		}
		double power = 0;
		for(const float v : out.samples) power += static_cast<double>(v) * v;
		const float scale = std::pow(10.0f, rms / 20.0f) / static_cast<float>(std::sqrt(power / static_cast<double>(out.samples.size())) + 1e-9);
		for(float& v : out.samples){
			v *= scale;
			if(std::fabs(v) > 0.6f) v = std::copysign(0.6f + 0.35f * std::tanh((std::fabs(v) - 0.6f) / 0.35f), v);
		}
		return out;
	}
private:
	static constexpr float kRate = 32000.0f;
	float m_beat, m_echo;
	size_t m_frames = 0;
	std::array<std::vector<float>, 2> m_dry;   // そのまま、響きへ
	Noise m_noise;
};

using Chord = std::vector<float>;
using Line = std::vector<std::array<float, 2>>;

// 夜の庭。オルゴールと薄い和音。
Sound Night(){
	Song song(76, 24, 0.32f);
	const std::vector<Chord> chords = {{50, 57, 60, 64, 65}, {46, 53, 57, 62, 65}, {53, 57, 60, 64, 67}, {48, 55, 57, 60, 64}, {43, 50, 58, 62, 65}, {50, 57, 60, 65, 69}, {46, 53, 58, 62, 65}, {45, 52, 57, 62, 64}};
	const Line melody = {{74, 1.5f}, {77, .5f}, {81, 2}, {79, 1}, {77, 1}, {74, 2}, {72, 1.5f}, {74, .5f}, {77, 2}, {76, 4},
		{74, 1}, {77, 1}, {79, 2}, {81, 1.5f}, {79, .5f}, {77, 2}, {74, 1}, {77, 1}, {82, 2}, {81, 2}, {79, 1}, {76, 1}};
	for(int bar = 0; bar < 24; ++bar){
		const Chord& c = chords[static_cast<size_t>(bar % 8)];
		const float at = static_cast<float>(bar) * 4;
		for(size_t i = 1; i < c.size(); ++i) song.Play(Voice::Pad, at, 3.8f, c[i], 0.10f, (static_cast<float>(i) - 2.5f) * 0.4f, 0.5f);
		song.Play(Voice::TriangleBass, at, 1.8f, c[0] - 12, 0.20f, 0, 0.1f);
		song.Play(Voice::TriangleBass, at + 2.5f, 1.2f, c[0] - 12, 0.13f, 0, 0.1f);
		constexpr std::array<size_t, 8> kOrder = {1, 3, 2, 4, 3, 2, 4, 3};
		for(size_t i = 0; i < 8; ++i) if(bar < 8 || i % 2 == 0 || bar >= 20) song.Play(Voice::Bell, at + static_cast<float>(i) * 0.5f, 0.4f, c[kOrder[i]] + 12, 0.075f, i % 2 ? 0.5f : -0.5f, 0.6f);
	}
	song.Notes(Voice::Bell, 32, melody, 0.20f, 0.1f, 0, 0.6f);
	song.Notes(Voice::Bell, 64, melody, 0.18f, 0.1f, 0, 0.6f);
	song.Notes(Voice::SoftLead, 64, melody, 0.035f, -0.3f, -12, 0.7f);
	return song.Finish(-21);
}

// 明るい 2D アクション。
Sound Meadow(){
	Song song(132, 32, 0.2f);
	const std::vector<Chord> a = {{48, 60, 64, 67}, {43, 59, 62, 67}, {45, 60, 64, 69}, {41, 60, 65, 69}, {48, 60, 64, 67}, {43, 59, 62, 67}, {41, 60, 65, 69}, {43, 59, 62, 67}};
	const std::vector<Chord> b = {{41, 60, 65, 69}, {43, 59, 62, 67}, {40, 59, 64, 67}, {45, 60, 64, 69}, {41, 60, 65, 69}, {43, 59, 62, 67}, {48, 60, 64, 67}, {43, 59, 62, 67}};
	const Line first = {{76, .5f}, {79, .5f}, {84, 1}, {83, .5f}, {79, .5f}, {76, 1}, {74, .5f}, {79, .5f}, {83, 1}, {81, .5f}, {79, .5f}, {74, 1},
		{72, .5f}, {76, .5f}, {81, 1}, {79, .5f}, {76, .5f}, {72, 1}, {77, .5f}, {81, .5f}, {84, 1}, {81, 1}, {77, 1},
		{76, .5f}, {79, .5f}, {84, 1}, {83, .5f}, {79, .5f}, {76, 1}, {74, .5f}, {79, .5f}, {83, 1}, {86, 1}, {83, 1},
		{81, .5f}, {84, .5f}, {81, .5f}, {77, .5f}, {81, 1}, {84, 1}, {83, 1}, {81, .5f}, {83, .5f}, {79, 2}};
	const Line second = {{81, 1.5f}, {79, .5f}, {77, 1}, {81, 1}, {83, 1.5f}, {81, .5f}, {79, 1}, {83, 1}, {79, 1}, {76, 1}, {83, 1}, {79, 1}, {84, 1.5f}, {83, .5f}, {81, 2},
		{77, .5f}, {81, .5f}, {84, 1}, {86, 1}, {84, 1}, {83, .5f}, {86, .5f}, {83, 1}, {79, 2}, {88, 1}, {86, .5f}, {84, .5f}, {79, 1}, {76, 1},
		{74, .5f}, {76, .5f}, {77, .5f}, {79, .5f}, {81, 1}, {83, 1}};
	for(int bar = 0; bar < 32; ++bar){
		const bool bridge = bar / 8 == 2;
		const Chord& c = (bridge ? b : a)[static_cast<size_t>(bar % 8)];
		const float at = static_cast<float>(bar) * 4;
		for(int i = 0; i < 8; ++i) song.Play(Voice::TriangleBass, at + static_cast<float>(i) * 0.5f, 0.4f, c[0] + (i % 4 == 2 ? 12.0f : i % 4 == 3 ? 7.0f : 0.0f), 0.24f, 0, 0.05f);
		for(int i = 0; i < 4; ++i) for(size_t n = 1; n < c.size(); ++n) song.Play(Voice::Pluck, at + static_cast<float>(i) + 0.5f, 0.3f, c[n], 0.075f, n == 1 ? -0.6f : n == 3 ? 0.6f : 0.0f, 0.3f);
		if(bridge) for(size_t n = 1; n < c.size(); ++n) song.Play(Voice::Pad, at, 3.7f, c[n], 0.07f, 0, 0.4f);
		for(const float beat : {0.0f, 2.0f, 2.5f}) song.Play(Voice::Kick, at + beat, 0.2f, 0, 0.42f, 0, 0.02f);
		for(const float beat : {1.0f, 3.0f}) song.Play(Voice::Snare, at + beat, 0.2f, 0, 0.26f, 0, 0.15f);
		for(int i = 0; i < 8; ++i) song.Play(Voice::Hat, at + static_cast<float>(i) * 0.5f, 0.1f, i == 7 ? 1.0f : 0.0f, i % 2 ? 0.13f : 0.07f, 0.3f, 0.05f);
		if(bar % 8 == 7) for(int i = 0; i < 4; ++i) song.Play(Voice::Snare, at + 3 + static_cast<float>(i) * 0.25f, 0.1f, 0, 0.12f + 0.05f * static_cast<float>(i), 0, 0.15f);
	}
	for(const float start : {0.0f, 32.0f, 96.0f}) song.Notes(Voice::Lead, start, first, 0.11f, 0, 0, 0.3f);
	song.Notes(Voice::Lead, 64, second, 0.11f, 0, 0, 0.3f);
	song.Notes(Voice::Bell, 32, first, 0.08f, 0.4f, 0, 0.4f);
	song.Notes(Voice::SoftLead, 96, first, 0.05f, -0.4f, -12, 0.4f);
	return song.Finish(-19);
}

// 夜の道と光のアリーナ。
Sound Drive(){
	Song song(118, 32, 0.38f);
	const std::vector<Chord> chords = {{45, 57, 60, 64, 71}, {41, 57, 60, 65, 67}, {48, 55, 60, 64, 67}, {43, 55, 59, 62, 69}};
	const Line melody = {{76, 1.5f}, {74, .5f}, {72, 1}, {71, 1}, {72, 3}, {69, 1}, {67, 1.5f}, {72, .5f}, {76, 2}, {74, 4},
		{76, 1.5f}, {79, .5f}, {81, 2}, {79, 1}, {76, 1}, {72, 2}, {74, 1.5f}, {76, .5f}, {79, 2}, {71, 2}, {74, 2}};
	for(int bar = 0; bar < 32; ++bar){
		const Chord& c = chords[static_cast<size_t>(bar % 4)];
		const float at = static_cast<float>(bar) * 4;
		const bool full = bar >= 4 && bar % 16 != 15;
		for(int i = 0; i < 16; ++i) song.Play(Voice::SawBass, at + static_cast<float>(i) * 0.25f, 0.18f, c[0] - 12 + (i % 4 == 2 ? 12.0f : 0.0f), i % 4 == 0 ? 0.16f : 0.24f, 0, 0.03f);
		for(size_t n = 1; n < c.size(); ++n) song.Play(Voice::Pad, at, 3.9f, c[n], 0.085f, (static_cast<float>(n) - 2.5f) * 0.5f, 0.4f);
		if(bar >= 8) for(int i = 0; i < 8; ++i) song.Play(Voice::Pluck, at + static_cast<float>(i) * 0.5f, 0.3f, c[1 + static_cast<size_t>(i * 3 % 4)] + 12, 0.075f, i % 2 ? 0.6f : -0.6f, 0.5f);
		if(full){
			for(int i = 0; i < 4; ++i) song.Play(Voice::Kick, at + static_cast<float>(i), 0.2f, 0, 0.46f, 0, 0.02f);
			for(const float beat : {1.0f, 3.0f}) song.Play(Voice::Snare, at + beat, 0.2f, 0, 0.30f, 0, 0.35f);
		}
		for(int i = 0; i < 16; ++i) song.Play(Voice::Hat, at + static_cast<float>(i) * 0.25f, 0.1f, i % 4 == 2 ? 1.0f : 0.0f, i % 4 == 2 ? 0.10f : 0.05f, i % 2 ? 0.3f : -0.3f, 0.05f);
	}
	song.Notes(Voice::SoftLead, 64, melody, 0.12f, 0, 0, 0.5f);
	song.Notes(Voice::SoftLead, 96, melody, 0.12f, 0, 0, 0.5f);
	song.Notes(Voice::Bell, 96, melody, 0.05f, 0.3f, 12, 0.6f);
	return song.Finish(-19);
}

// 考えるゲーム。
Sound Focus(){
	Song song(96, 24, 0.4f);
	const std::vector<Chord> chords = {{40, 59, 64, 67, 71}, {48, 60, 64, 67, 71}, {43, 59, 62, 67, 74}, {50, 57, 62, 66, 69}, {40, 59, 64, 67, 71}, {48, 60, 64, 67, 71}, {45, 60, 64, 69, 71}, {47, 57, 63, 66, 71}};
	const Line melody = {{71, 1}, {76, 1}, {79, 2}, {78, 1.5f}, {76, .5f}, {71, 2}, {74, 1}, {71, 1}, {67, 2}, {69, 3}, {0, 1},
		{71, 1}, {76, 1}, {79, 2}, {83, 1.5f}, {79, .5f}, {76, 2}, {72, 1}, {76, 1}, {81, 2}, {78, 2}, {75, 2}};
	for(int bar = 0; bar < 24; ++bar){
		const Chord& c = chords[static_cast<size_t>(bar % 8)];
		const float at = static_cast<float>(bar) * 4;
		constexpr std::array<size_t, 8> kOrder = {1, 2, 3, 4, 3, 4, 2, 3};
		for(size_t i = 0; i < 8; ++i) song.Play(Voice::Pluck, at + static_cast<float>(i) * 0.5f, 0.4f, c[kOrder[i]], 0.13f, i % 2 ? 0.45f : -0.45f, 0.5f);
		for(size_t n = 1; n < c.size(); ++n) song.Play(Voice::Pad, at, 3.9f, c[n] - 12, 0.05f, 0, 0.4f);
		song.Play(Voice::TriangleBass, at, 1.4f, c[0], 0.26f, 0, 0.05f);
		song.Play(Voice::TriangleBass, at + 1.5f, 0.9f, c[0], 0.18f, 0, 0.05f);
		song.Play(Voice::TriangleBass, at + 3, 0.8f, c[0] + 7, 0.18f, 0, 0.05f);
		if(bar >= 4){
			for(const float beat : {0.0f, 1.5f, 2.5f}) song.Play(Voice::Kick, at + beat, 0.2f, 0, 0.30f, 0, 0.02f);
			for(const float beat : {1.0f, 3.0f}) song.Play(Voice::Snare, at + beat, 0.2f, 0, 0.13f, 0, 0.4f);
			for(int i = 0; i < 8; ++i) song.Play(Voice::Hat, at + static_cast<float>(i) * 0.5f, 0.1f, 0, 0.06f, 0.3f, 0.1f);
		}
	}
	song.Notes(Voice::Bell, 32, melody, 0.17f, 0, 0, 0.55f);
	song.Notes(Voice::SoftLead, 64, melody, 0.07f, 0, 0, 0.6f);
	return song.Finish(-20);
}

// ---- 効果音 ----

// t は秒。最後は必ず静かに終わる。
Sound Effect(float seconds, float peak, const std::function<float(float, float)>& wave){
	Sound out;
	const size_t count = static_cast<size_t>(seconds * static_cast<float>(out.rate));
	out.samples.resize(count);
	float loudest = 1e-6f;
	for(size_t i = 0; i < count; ++i){
		const float t = static_cast<float>(i) / static_cast<float>(out.rate);
		const float edge = (std::min)({1.0f, t * 700.0f, (seconds - t) * 60.0f});
		out.samples[i] = wave(t, 1.0f / static_cast<float>(out.rate)) * edge;
		loudest = (std::max)(loudest, std::fabs(out.samples[i]));
	}
	for(float& v : out.samples) v *= 0.6f * peak / loudest;   // 0.6: 重ねて鳴らしても割れない余裕
	return out;
}
// 音を順に鳴らし、余韻を重ねる。
Sound Chime(float seconds, float peak, const std::vector<std::array<float, 2>>& notes, float decay, float modulation){
	return Effect(seconds, peak, [=](float t, float){
		float v = 0;
		for(const auto& [at, midi] : notes){
			const float s = t - at;
			if(s < 0) continue;
			const float w = kTau * Hz(midi) * s;
			v += std::sin(w + modulation * std::exp(-s * 12.0f) * std::sin(w * 3.0f)) * std::exp(-s * decay) * (std::min)(1.0f, s * 500.0f);
		}
		return v;
	});
}

Sound Jump(){
	Oscillator osc, body;
	return Effect(0.22f, 0.7f, [=](float t, float dt) mutable {
		const float hz = 260.0f + 520.0f * (1.0f - std::exp(-t * 11.0f));
		return (osc.Pulse(hz * dt, 0.3f) * 0.45f + body.Sine(hz * dt) * 0.55f) * std::exp(-t * 11.0f);
	});
}
Sound Landing(){
	Noise noise; LowPass low; Oscillator osc;
	return Effect(0.2f, 0.7f, [=](float t, float dt) mutable {
		return osc.Sine((62.0f + 90.0f * std::exp(-t * 40.0f)) * dt) * std::exp(-t * 22.0f) + low(noise(), 900.0f, 44100.0f) * 0.9f * std::exp(-t * 34.0f);
	});
}
// 続けて鳴るので短く小さい。pitch を左右で変える。
Sound Step(float pitch){
	Noise noise; LowPass low, floor; Oscillator osc;
	return Effect(0.13f, 0.3f, [=](float t, float dt) mutable {
		const float grit = low(noise(), 2600.0f * pitch, 44100.0f);
		return osc.Sine((70.0f + 60.0f * std::exp(-t * 60.0f)) * pitch * dt) * std::exp(-t * 45.0f) + (grit - floor(grit, 350.0f, 44100.0f)) * 0.8f * std::exp(-t * 48.0f);
	});
}
Sound Impact(){
	Noise noise; LowPass low; Oscillator osc;
	return Effect(0.5f, 0.85f, [=](float t, float dt) mutable {
		return osc.Sine((48.0f + 130.0f * std::exp(-t * 26.0f)) * dt) * std::exp(-t * 8.0f) + low(noise(), 300.0f + 3500.0f * std::exp(-t * 20.0f), 44100.0f) * std::exp(-t * 12.0f);
	});
}
Sound Shot(){
	Noise noise; LowPass low; Oscillator osc;
	return Effect(0.4f, 0.85f, [=](float t, float dt) mutable {
		const float n = noise();
		return osc.Sine((70.0f + 420.0f * std::exp(-t * 30.0f)) * dt) * std::exp(-t * 13.0f) + low(n, 500.0f + 6000.0f * std::exp(-t * 28.0f), 44100.0f) * 1.2f * std::exp(-t * 17.0f);
	});
}
// 固い物が割れて転がる。
Sound Break(){
	Noise noise; LowPass low;
	return Effect(0.6f, 0.8f, [=](float t, float) mutable {
		float v = low(noise(), 2600.0f, 44100.0f) * std::exp(-t * 26.0f) * 1.3f;
		int i = 0;
		for(const auto& [at, hz] : {std::pair{0.0f, 1240.0f}, {0.03f, 1710.0f}, {0.075f, 960.0f}, {0.14f, 2130.0f}, {0.21f, 1420.0f}, {0.31f, 1870.0f}}){
			const float s = t - at;
			if(s >= 0) v += std::sin(kTau * hz * s) * std::exp(-s * 55.0f) * (0.9f - 0.12f * static_cast<float>(i));
			++i;
		}
		return v;
	});
}
// 熱い物に水がかかる。
Sound Hiss(){
	Noise noise; LowPass low, body;
	return Effect(1.1f, 0.6f, [=](float t, float) mutable {
		const float n = noise(), dark = low(n, 1500.0f, 44100.0f), crackle = 0.75f + 0.25f * std::sin(kTau * (23.0f * t + 9.0f * std::sin(t * 31.0f)));
		return ((n - dark) * 0.55f * std::exp(-t * 4.0f) * crackle + body(n, 420.0f, 44100.0f) * std::exp(-t * 14.0f)) * (std::min)(1.0f, t * 60.0f);
	});
}
Sound Charge(){
	Oscillator a, b; LowPass low;
	return Effect(0.8f, 0.7f, [=](float t, float dt) mutable {
		const float hz = 90.0f * std::exp2(t * 1.9f), wobble = 0.7f + 0.3f * std::sin(kTau * (9.0f * t + 12.0f * t * t));
		return low(a.Saw(hz * dt) + b.Saw(hz * 1.012f * dt), 500.0f + 3000.0f * t, 44100.0f) * wobble * (std::min)(1.0f, t * 4.0f);
	});
}
Sound Click(){
	return Effect(0.07f, 0.5f, [](float t, float){ return std::sin(kTau * 1150.0f * t) * std::exp(-t * 90.0f) + 0.5f * std::sin(kTau * 2300.0f * t) * std::exp(-t * 140.0f); });
}

const std::map<std::string, std::function<Sound()>> kSounds = {
	{"Night", Night}, {"Meadow", Meadow}, {"Drive", Drive}, {"Focus", Focus},
	{"Click", Click}, {"Jump", Jump}, {"Landing", Landing}, {"StepLeft", []{ return Step(1.0f); }}, {"StepRight", []{ return Step(1.12f); }}, {"Impact", Impact}, {"Shot", Shot}, {"Break", Break}, {"Hiss", Hiss}, {"Charge", Charge},
	{"Coin", []{ return Chime(0.5f, 0.6f, {{0.0f, 83}, {0.07f, 88}}, 9.0f, 0.8f); }},
	{"Light", []{ return Chime(1.3f, 0.6f, {{0.0f, 76}, {0.06f, 81}, {0.12f, 85}, {0.18f, 88}}, 3.6f, 1.0f); }},
	{"Checkpoint", []{ return Chime(1.0f, 0.65f, {{0.0f, 72}, {0.09f, 76}, {0.18f, 79}}, 4.5f, 1.2f); }},
	{"Clear", []{ return Chime(2.2f, 0.7f, {{0.0f, 72}, {0.13f, 76}, {0.26f, 79}, {0.39f, 84}, {0.65f, 79}, {0.78f, 84}, {0.78f, 88}, {0.78f, 91}}, 2.6f, 1.2f); }},
};

} // namespace

int main(int argc, char** argv){
	if(argc >= 3 && std::string(argv[1]) == "--measure"){
		for(int i = 2; i < argc; ++i){
			Sound sound;
			if(!Load(argv[i], sound)){ std::fprintf(stderr, "cannot read %s\n", argv[i]); return 1; }
			Report(std::filesystem::path(argv[i]).stem().string(), sound);
		}
		return 0;
	}
	if(argc < 2){ std::fprintf(stderr, "usage: generate_sounds <out folder> [name...] | --measure <wav...>\n"); return 2; }
	for(int i = 2; i < argc; ++i) if(!kSounds.contains(argv[i])){ std::fprintf(stderr, "no such sound: %s\n", argv[i]); return 2; }
	for(const auto& [name, make] : kSounds){
		if(argc > 2 && std::find(argv + 2, argv + argc, name) == argv + argc) continue;
		const Sound sound = make();
		if(!Save(std::filesystem::path(argv[1]) / (name + ".wav"), sound)){ std::fprintf(stderr, "cannot write %s\n", name.c_str()); return 1; }
		Report(name, sound);
	}
	return 0;
}
