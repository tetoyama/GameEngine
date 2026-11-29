// =======================================================================
//
// WaveFile.h
//
// RIFF WAVE をメモリ上で解釈する最小パーサ (PCM 8/16/24/32bit, IEEE float32)。
// Win32 (XAudio2) と SDL3 の Audio 実装が共有する。OS 非依存。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace platform {

struct WaveData {
	uint16_t formatTag = 0;       // 1 = PCM, 3 = IEEE float
	uint16_t channels = 0;
	uint32_t sampleRate = 0;
	uint16_t bitsPerSample = 0;
	uint16_t blockAlign = 0;
	std::span<const std::byte> samples; // 元のバッファを指す (コピーしない)
};

inline std::optional<WaveData> ParseWave(std::span<const std::byte> bytes){
	auto u32 = [&](size_t offset) -> uint32_t {
		uint32_t value = 0;
		std::memcpy(&value, bytes.data() + offset, 4);
		return value;
	};
	auto u16 = [&](size_t offset) -> uint16_t {
		uint16_t value = 0;
		std::memcpy(&value, bytes.data() + offset, 2);
		return value;
	};
	auto tag = [&](size_t offset, const char* name){
		return std::memcmp(bytes.data() + offset, name, 4) == 0;
	};
	if(bytes.size() < 12 || !tag(0, "RIFF") || !tag(8, "WAVE")) return std::nullopt;
	WaveData wave;
	bool haveFormat = false, haveData = false;
	size_t offset = 12;
	while(offset + 8 <= bytes.size()){
		const uint32_t size = u32(offset + 4);
		const size_t body = offset + 8;
		if(size > bytes.size() - body) return std::nullopt;
		if(tag(offset, "fmt ") && size >= 16){
			wave.formatTag = u16(body);
			wave.channels = u16(body + 2);
			wave.sampleRate = u32(body + 4);
			wave.blockAlign = u16(body + 12);
			wave.bitsPerSample = u16(body + 14);
			if(wave.formatTag == 0xFFFE && size >= 40) wave.formatTag = u16(body + 24); // WAVE_FORMAT_EXTENSIBLE
			haveFormat = true;
		} else if(tag(offset, "data")){
			wave.samples = bytes.subspan(body, size);
			haveData = true;
		}
		offset = body + size + (size & 1u);
	}
	if(!haveFormat || !haveData || wave.channels == 0 || wave.sampleRate == 0) return std::nullopt;
	if(wave.formatTag != 1 && wave.formatTag != 3) return std::nullopt;
	return wave;
}

} // namespace platform
