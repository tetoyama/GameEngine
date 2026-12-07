// =======================================================================
//
// AudioStreamVoice.cpp
//
// =======================================================================
#include "Audio/AudioStreamVoice.h"

#include <algorithm>
#include <cstring>

#include "Audio/audioContext.h"

AudioStreamVoice::~AudioStreamVoice(){
	Close();
}

bool AudioStreamVoice::Open(AudioContext* context, const std::filesystem::path& path, std::string_view group, bool loop,
	float maxFrequencyRatio, std::string* error){
	Close();
	auto fail = [&](const char* message){
		if(error) *error = message;
		Close();
		m_failed = true;
		return false;
	};
	m_failed = false;
	if(!context || !context->GetXAudio()) return fail("audio device is not available");

	std::error_code sizeError;
	const uint64_t fileSize = std::filesystem::file_size(path, sizeError);
	if(sizeError) return fail("file not found");
	m_file.open(path, std::ios::binary);
	if(!m_file) return fail("file could not be opened");

	std::vector<uint8_t> header(static_cast<size_t>((std::min)(fileSize, static_cast<uint64_t>(64 * 1024))));
	m_file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
	if(!audio::ParseWavHeader(header.data(), static_cast<size_t>(m_file.gcount()), fileSize, m_info)){
		return fail("not a streamable RIFF WAVE file");
	}
	m_file.clear();

	// fmt Chunk の中身を WAVEFORMATEX(EXTENSIBLE) として渡す。16 byte の PCMWAVEFORMAT は cbSize = 0 で補う。
	alignas(8) uint8_t format[sizeof(WAVEFORMATEXTENSIBLE)] = {};
	std::memcpy(format, m_info.formatBytes, (std::min)(static_cast<size_t>(m_info.formatSize), sizeof(format)));
	if(m_info.formatSize < sizeof(WAVEFORMATEX)) reinterpret_cast<WAVEFORMATEX*>(format)->cbSize = 0;

	const uint32_t chunkFrames = (std::max)(1u, static_cast<uint32_t>(m_info.sampleRate * kChunkSeconds));
	const size_t chunkBytes = static_cast<size_t>(chunkFrames) * m_info.blockAlign;
	for(auto& buffer : m_buffers) buffer.resize(chunkBytes);
	m_scheduler.Reset(m_info.FrameCount(), chunkFrames, kQueueDepth, loop);
	m_nextBuffer = 0;
	m_completed.store(0);
	m_voiceError.store(false);

	m_voice = context->CreateSourceVoice(reinterpret_cast<const WAVEFORMATEX*>(format), group, this, maxFrequencyRatio);
	if(!m_voice) return fail("source voice could not be created (unsupported format?)");

	Pump();
	if(m_failed){ Close(); return false; }
	return true;
}

void AudioStreamVoice::Close(){
	if(m_voice){
		m_voice->Stop();
		m_voice->FlushSourceBuffers();
		m_voice->DestroyVoice();   // Callback が終わるまで待つので、この後 Buffer を解放してよい
		m_voice = nullptr;
	}
	if(m_file.is_open()) m_file.close();
	m_file.clear();
	m_scheduler.Reset(0, 1, 1, false);
}

void AudioStreamVoice::Pump(){
	if(!m_voice) return;
	if(m_voiceError.load(std::memory_order_acquire)){ m_failed = true; return; }
	for(uint32_t done = m_completed.exchange(0, std::memory_order_acquire); done > 0; --done){
		m_scheduler.OnBufferEnd();
	}
	while(m_scheduler.WantsChunk()){
		if(!SubmitNext()){ m_failed = true; return; }
	}
}

bool AudioStreamVoice::SubmitNext(){
	const audio::StreamChunk chunk = m_scheduler.NextChunk();
	if(!chunk.valid) return false;
	std::vector<uint8_t>& buffer = m_buffers[m_nextBuffer];
	m_nextBuffer = (m_nextBuffer + 1) % kQueueDepth;
	const size_t bytes = static_cast<size_t>(chunk.frameCount) * m_info.blockAlign;
	if(buffer.size() < bytes) buffer.resize(bytes);
	m_file.clear();
	m_file.seekg(static_cast<std::streamoff>(m_info.dataOffset + chunk.startFrame * m_info.blockAlign));
	m_file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(bytes));
	const size_t read = static_cast<size_t>(m_file.gcount());
	if(read < bytes) std::memset(buffer.data() + read, 0, bytes - read);   // 途中で切れたファイルは無音で埋める

	XAUDIO2_BUFFER submit{};
	submit.AudioBytes = static_cast<UINT32>(bytes);
	submit.pAudioData = buffer.data();
	submit.Flags = chunk.endOfStream ? XAUDIO2_END_OF_STREAM : 0;
	return SUCCEEDED(m_voice->SubmitSourceBuffer(&submit));
}
