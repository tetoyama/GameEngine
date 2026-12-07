// =======================================================================
//
// audioContext.h
//
// =======================================================================
#pragma once
#include <xaudio2.h>
#include <x3daudio.h>
#include <memory>
#include <string_view>
#include "Service/IService.h"
#include "Audio/AudioMixerGraph.h"

#pragma comment(lib, "xaudio2.lib")

class DebugLogService;

// XAudio2を用いたオーディオエンジンの管理クラス
//
// ISSUE-061:
//   - Mixer Group ごとの Submix Voice (GetMixerBackend / GetGroupVoice)。
//     Source Voice は Group の Submix へ送り、Submix は親 Group の Submix へ送る
//     (Master の Submix → Mastering Voice)。音量チェーンは XAudio2 の接続で掛かる。
//   - X3DAudio (パン・距離減衰・Doppler) のハンドル。
class AudioContext: public IService {
private:
	IXAudio2* m_XAudio = nullptr;
	IXAudio2MasteringVoice* m_MasteringVoice = nullptr;
	DebugLogService* m_DebugLog = nullptr;
	bool m_IsInitialized = false;

	X3DAUDIO_HANDLE m_X3DAudio{};
	bool m_HasX3DAudio = false;
	DWORD m_ChannelMask = 0;
	UINT32 m_OutputChannels = 2;
	UINT32 m_OutputSampleRate = 48000;

	class SubmixBuses;
	std::unique_ptr<SubmixBuses> m_Buses;

public:
	explicit AudioContext(DebugLogService* debugLog = nullptr);

	~AudioContext();

	bool Initialize();

	void Shutdown() override;

	IXAudio2* GetXAudio() const{
		return m_XAudio;
	}

	IXAudio2MasteringVoice* GetMasteringVoice() const{
		return m_MasteringVoice;
	}

	IXAudio2SourceVoice* CreateSourceVoice(WAVEFORMATEX* wfx);

	// group の Submix へ送る Source Voice を作る。group が無ければ Master、Bus が無ければ Mastering Voice。
	IXAudio2SourceVoice* CreateSourceVoice(const WAVEFORMATEX* wfx, std::string_view group,
		IXAudio2VoiceCallback* callback = nullptr, float maxFrequencyRatio = XAUDIO2_DEFAULT_FREQ_RATIO);

	// Mixer Group の Bus (Submix Voice)。XAudio2 が無ければ nullptr。
	audio::IMixerBackend* GetMixerBackend();
	// group の Bus。無ければ Master の Bus、それも無ければ Mastering Voice。
	IXAudio2Voice* GetGroupVoice(std::string_view group) const;

	bool HasX3DAudio() const{ return m_HasX3DAudio; }
	const X3DAUDIO_HANDLE& GetX3DAudio() const{ return m_X3DAudio; }
	DWORD GetChannelMask() const{ return m_ChannelMask; }
	UINT32 GetOutputChannels() const{ return m_OutputChannels; }
	UINT32 GetOutputSampleRate() const{ return m_OutputSampleRate; }
};
