// =======================================================================
//
// AudioStream.h
//
// 長い音 (BGM) の Streaming 再生の純粋な部分 (ISSUE-061)。デバイス非依存。
//
//   ParseWavHeader   RIFF WAVE の先頭から fmt / data の位置を読む (data は読まない)。
//   StreamScheduler  何 Frame 目からどれだけを次の Chunk として出すか、Queue に何個
//                    積まれているか、Loop の折り返し、終端 (END_OF_STREAM) を決める。
//
// XAudio2 側 (AudioStreamVoice) は、Voice Callback の OnBufferEnd で完了数を数え、
// Update で StreamScheduler に完了を伝えてから WantsChunk() の間 Chunk を読み足す。
//
// =======================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace audio {

struct WavInfo {
	uint16_t formatTag = 0;       // 1 = PCM, 3 = IEEE float, 0xFFFE = Extensible
	uint16_t channels = 0;
	uint32_t sampleRate = 0;
	uint32_t byteRate = 0;
	uint16_t blockAlign = 0;
	uint16_t bitsPerSample = 0;
	uint64_t dataOffset = 0;      // ファイル先頭から data Chunk の中身まで
	uint64_t dataSize = 0;        // data Chunk のバイト数 (ファイルが短ければ切り詰め済み)
	uint8_t formatBytes[40] = {}; // fmt Chunk の中身 (WAVEFORMATEX / EXTENSIBLE をそのまま使う)
	uint32_t formatSize = 0;

	uint64_t FrameCount() const{ return blockAlign ? dataSize / blockAlign : 0; }
};

// header は少なくとも data Chunk の頭まで含むこと (通常は先頭 64 KB で足りる)。fileSize は全体の大きさ。
inline bool ParseWavHeader(const uint8_t* header, size_t headerSize, uint64_t fileSize, WavInfo& info){
	auto u16 = [&](size_t at){ return static_cast<uint16_t>(header[at] | (header[at + 1] << 8)); };
	auto u32 = [&](size_t at){
		return static_cast<uint32_t>(header[at]) | (static_cast<uint32_t>(header[at + 1]) << 8) |
			(static_cast<uint32_t>(header[at + 2]) << 16) | (static_cast<uint32_t>(header[at + 3]) << 24);
	};
	info = WavInfo{};
	if(!header || headerSize < 12) return false;
	if(std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8, "WAVE", 4) != 0) return false;
	bool haveFormat = false;
	size_t cursor = 12;
	while(cursor + 8 <= headerSize){
		const uint32_t size = u32(cursor + 4);
		const size_t body = cursor + 8;
		if(std::memcmp(header + cursor, "fmt ", 4) == 0){
			if(size < 16 || body + 16 > headerSize) return false;
			info.formatTag = u16(body);
			info.channels = u16(body + 2);
			info.sampleRate = u32(body + 4);
			info.byteRate = u32(body + 8);
			info.blockAlign = u16(body + 12);
			info.bitsPerSample = u16(body + 14);
			info.formatSize = static_cast<uint32_t>((std::min)(static_cast<size_t>(size), sizeof(info.formatBytes)));
			if(body + info.formatSize > headerSize) info.formatSize = static_cast<uint32_t>(headerSize - body);
			std::memcpy(info.formatBytes, header + body, info.formatSize);
			haveFormat = true;
		} else if(std::memcmp(header + cursor, "data", 4) == 0){
			if(!haveFormat || info.channels == 0 || info.blockAlign == 0 || info.sampleRate == 0) return false;
			info.dataOffset = body;
			const uint64_t available = fileSize > body ? fileSize - body : 0;
			info.dataSize = (std::min)(static_cast<uint64_t>(size), available);
			info.dataSize -= info.dataSize % info.blockAlign;
			return true;
		}
		cursor = body + size + (size & 1u);   // Chunk は偶数境界
	}
	return false;
}

struct StreamChunk {
	uint64_t startFrame = 0;
	uint32_t frameCount = 0;
	bool endOfStream = false;   // 最後の Chunk (Loop しない時だけ)
	bool valid = false;
};

class StreamScheduler {
public:
	// loopStart は Loop で戻る Frame (既定 0)。
	void Reset(uint64_t totalFrames, uint32_t chunkFrames, uint32_t queueDepth, bool loop, uint64_t loopStart = 0){
		m_total = totalFrames;
		m_chunk = (std::max)(chunkFrames, 1u);
		m_depth = (std::max)(queueDepth, 1u);
		m_loop = loop;
		m_loopStart = loopStart < totalFrames ? loopStart : 0;
		m_cursor = 0;
		m_queued = 0;
		m_submitted = 0;
		m_completed = 0;
		m_endSubmitted = totalFrames == 0;
		m_loops = 0;
	}

	bool WantsChunk() const{ return !m_endSubmitted && m_queued < m_depth && m_total > 0; }

	StreamChunk NextChunk(){
		StreamChunk chunk;
		if(!WantsChunk()) return chunk;
		if(m_cursor >= m_total){   // Loop の折り返し
			m_cursor = m_loopStart;
			++m_loops;
		}
		const uint64_t remaining = m_total - m_cursor;
		chunk.startFrame = m_cursor;
		chunk.frameCount = static_cast<uint32_t>((std::min)(static_cast<uint64_t>(m_chunk), remaining));
		chunk.valid = chunk.frameCount > 0;
		m_cursor += chunk.frameCount;
		if(m_cursor >= m_total && !m_loop){
			chunk.endOfStream = true;
			m_endSubmitted = true;
		}
		++m_queued;
		++m_submitted;
		return chunk;
	}

	// Voice の OnBufferEnd 1 回分。
	void OnBufferEnd(){
		if(m_queued > 0){ --m_queued; ++m_completed; }
	}

	// 最後の Chunk まで出し、すべて再生し終えた。
	bool Finished() const{ return m_endSubmitted && m_queued == 0; }

	uint32_t Queued() const{ return m_queued; }
	uint32_t Depth() const{ return m_depth; }
	uint64_t Cursor() const{ return m_cursor; }
	uint64_t Submitted() const{ return m_submitted; }
	uint64_t Completed() const{ return m_completed; }
	uint32_t Loops() const{ return m_loops; }
	uint64_t TotalFrames() const{ return m_total; }
	uint32_t ChunkFrames() const{ return m_chunk; }

private:
	uint64_t m_total = 0;
	uint32_t m_chunk = 1;
	uint32_t m_depth = 1;
	bool m_loop = false;
	uint64_t m_loopStart = 0;
	uint64_t m_cursor = 0;
	uint32_t m_queued = 0;
	uint64_t m_submitted = 0;
	uint64_t m_completed = 0;
	bool m_endSubmitted = false;
	uint32_t m_loops = 0;
};

} // namespace audio
