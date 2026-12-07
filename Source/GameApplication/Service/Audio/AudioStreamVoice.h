// =======================================================================
//
// AudioStreamVoice.h
//
// 長い WAV (BGM) を Chunk ごとに読みながら再生する XAudio2 Source Voice (ISSUE-061)。
//
//   - ファイルは開いたまま、StreamScheduler が決めた Chunk (既定 0.5 秒) を
//     kQueueDepth 個の Buffer に順に読んで SubmitSourceBuffer する。
//   - Voice Callback (OnBufferEnd) は XAudio2 の Thread で呼ばれるので、完了数を
//     atomic に数えるだけにする。Pump() (AudioSystem の Update) で完了を
//     Scheduler に伝え、空いた Buffer に次の Chunk を読む。
//   - Loop は Scheduler がファイル末尾で先頭へ折り返す (隙間なく繋がる)。
//
// =======================================================================
#pragma once

#include <xaudio2.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "Audio/AudioStream.h"

class AudioContext;

class AudioStreamVoice final : public IXAudio2VoiceCallback {
public:
	static constexpr uint32_t kQueueDepth = 3;
	static constexpr float kChunkSeconds = 0.5f;

	AudioStreamVoice() = default;
	~AudioStreamVoice();
	AudioStreamVoice(const AudioStreamVoice&) = delete;
	AudioStreamVoice& operator=(const AudioStreamVoice&) = delete;

	// path の WAV を開き、group の Bus へ送る Voice を作って先頭の Chunk を積む (Start はしない)。
	bool Open(AudioContext* context, const std::filesystem::path& path, std::string_view group, bool loop,
		float maxFrequencyRatio, std::string* error = nullptr);
	void Close();

	// 完了した Buffer を回収し、空いた分の Chunk を読んで積む。
	void Pump();

	IXAudio2SourceVoice* Voice() const{ return m_voice; }
	const audio::WavInfo& Info() const{ return m_info; }
	const audio::StreamScheduler& Scheduler() const{ return m_scheduler; }
	bool Finished() const{ return m_scheduler.Finished(); }
	bool Failed() const{ return m_failed; }

	// IXAudio2VoiceCallback
	void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
	void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
	void STDMETHODCALLTYPE OnStreamEnd() override {}
	void STDMETHODCALLTYPE OnBufferStart(void*) override {}
	void STDMETHODCALLTYPE OnBufferEnd(void*) override { m_completed.fetch_add(1, std::memory_order_release); }
	void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
	void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override { m_voiceError.store(true, std::memory_order_release); }

private:
	bool SubmitNext();

	IXAudio2SourceVoice* m_voice = nullptr;
	std::ifstream m_file;
	audio::WavInfo m_info{};
	audio::StreamScheduler m_scheduler;
	std::array<std::vector<uint8_t>, kQueueDepth> m_buffers;
	uint32_t m_nextBuffer = 0;
	std::atomic<uint32_t> m_completed{ 0 };
	std::atomic<bool> m_voiceError{ false };
	bool m_failed = false;
};
