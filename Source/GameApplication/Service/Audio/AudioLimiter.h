// =======================================================================
//
// AudioLimiter.h
//
// 最終出力の音割れ防止。上限を超える所だけ、少し前から滑らかに音量を下げる。
// 上限より小さい音は 1 サンプルも変えない (先読みの分だけ遅れる)。
// OS の API を使わない (XAudio2 へのつなぎ込みは audioContext.cpp)。
//
// =======================================================================
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace audio {

class Limiter {
public:
	static constexpr float kCeiling = 0.97f;
	static constexpr float kLookaheadSeconds = 0.004f;
	static constexpr float kReleaseSeconds = 0.15f;

	void Prepare(uint32_t channels, uint32_t sampleRate){
		m_channels = (std::max)(channels, 1u);
		m_window = (std::max)(static_cast<size_t>(static_cast<float>(sampleRate) * kLookaheadSeconds), size_t{ 1 });
		m_release = 1.0f - std::exp(-1.0f / (kReleaseSeconds * static_cast<float>((std::max)(sampleRate, 1u))));
		m_delay.assign(m_window * m_channels, 0.0f);
		m_minima.assign(m_window, 1.0f);
		m_queue.assign(m_window, {});
		m_head = m_queued = 0;
		m_frame = 0;
		m_level = 1.0f;
		m_sum = static_cast<double>(m_window);
		m_reducedMinima = 0;
	}
	size_t LatencyFrames() const { return m_window - 1; }

	// samples: frames * channels の交互並び。その場で書き換える。
	void Process(float* samples, size_t frames){
		if(m_delay.empty()) return;
		for(size_t i = 0; i < frames; ++i, ++m_frame){
			float* frame = samples + i * m_channels;
			float peak = 0.0f;
			for(uint32_t c = 0; c < m_channels; ++c){
				if(!std::isfinite(frame[c])) frame[c] = 0.0f;
				peak = (std::max)(peak, std::abs(frame[c]));
			}
			// 下げるのはすぐ、戻すのはゆっくり。
			m_level += (1.0f - m_level) * m_release;
			if(m_level > 0.9999f) m_level = 1.0f;
			if(peak > kCeiling) m_level = (std::min)(m_level, kCeiling / peak);

			// 先読みの幅の最小値を、同じ幅で平均する。遅らせた音の山では、平均する値がどれも必要な量まで下がっている。
			while(m_queued && Back().value >= m_level) --m_queued;
			m_queue[(m_head + m_queued++) % m_window] = { m_level, m_frame };
			if(m_queue[m_head].frame + m_window <= m_frame){ m_head = (m_head + 1) % m_window; --m_queued; }
			const float minimum = m_queue[m_head].value;
			const size_t slot = static_cast<size_t>(m_frame % m_window);
			m_reducedMinima += (minimum < 1.0f) - (m_minima[slot] < 1.0f);
			m_sum += static_cast<double>(minimum) - m_minima[slot];
			m_minima[slot] = minimum;
			if(m_reducedMinima == 0) m_sum = static_cast<double>(m_window);   // 誤差をためない
			const float gain = m_reducedMinima == 0 ? 1.0f : static_cast<float>(m_sum / static_cast<double>(m_window));

			const size_t oldest = static_cast<size_t>((m_frame + 1) % m_window);
			for(uint32_t c = 0; c < m_channels; ++c){
				m_delay[slot * m_channels + c] = frame[c];
				frame[c] = std::clamp(m_delay[oldest * m_channels + c] * gain, -1.0f, 1.0f);
			}
		}
	}

private:
	struct Entry { float value = 1.0f; uint64_t frame = 0; };
	const Entry& Back() const { return m_queue[(m_head + m_queued - 1) % m_window]; }

	uint32_t m_channels = 0;
	size_t m_window = 0;
	float m_release = 0.0f, m_level = 1.0f;
	std::vector<float> m_delay, m_minima;
	std::vector<Entry> m_queue;   // 値が増えていく順の輪
	size_t m_head = 0, m_queued = 0;
	uint64_t m_frame = 0;
	double m_sum = 0.0;
	int m_reducedMinima = 0;
};

} // namespace audio
