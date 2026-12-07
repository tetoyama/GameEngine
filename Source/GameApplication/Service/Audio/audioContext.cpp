// =======================================================================
//
// audioContext.cpp
//
// =======================================================================
#include "audioContext.h"

#include <Windows.h>
#include <mutex>
#include <string>
#include <vector>
#include "Service/DebugTools/DebugSystem.h"

#define AUDIO_LOG(level, msg) do { if(m_DebugLog) { m_DebugLog->Log(level, msg, __FUNCTION__, __FILE__, __LINE__); } } while(0)

// Mixer Group ごとの Submix Voice。親 Group の Submix へ送る (Master → Mastering Voice)。
// XAudio2 の Submix は自分より Processing Stage の大きい Voice へしか送れないので、
// 深い Group ほど小さい Stage にする。
class AudioContext::SubmixBuses final : public audio::IMixerBackend {
public:
	explicit SubmixBuses(AudioContext& owner) : m_owner(owner) {}
	~SubmixBuses() override { ReleaseBuses(); }

	const char* Name() const override { return "xaudio2"; }

	bool BuildBuses(const audio::MixerGraph& graph) override {
		ReleaseBuses();
		IXAudio2* xaudio = m_owner.m_XAudio;
		if(!xaudio || !m_owner.m_MasteringVoice) return false;
		std::lock_guard lock(m_mutex);
		m_voices.assign(graph.Count(), nullptr);
		m_names.clear();
		for(const audio::MixerGraph::Group& group : graph.Groups()) m_names.push_back(group.name);
		const int maxDepth = graph.MaxDepth();
		bool ok = true;
		for(int index : graph.CreationOrder()){
			const int parent = graph.At(static_cast<size_t>(index)).parent;
			XAUDIO2_SEND_DESCRIPTOR send{};
			XAUDIO2_VOICE_SENDS sends{};
			if(parent >= 0){
				if(!m_voices[parent]){ ok = false; continue; }
				send.pOutputVoice = m_voices[parent];
				sends.SendCount = 1;
				sends.pSends = &send;
			}
			const UINT32 stage = static_cast<UINT32>(maxDepth - graph.Depth(index));
			IXAudio2SubmixVoice* voice = nullptr;
			const HRESULT hr = xaudio->CreateSubmixVoice(&voice, m_owner.m_OutputChannels, m_owner.m_OutputSampleRate,
				0, stage, parent >= 0 ? &sends : nullptr);
			if(FAILED(hr)){ ok = false; continue; }
			m_voices[index] = voice;
		}
		return ok;
	}

	void SetBusVolume(int index, float volume) override {
		std::lock_guard lock(m_mutex);
		if(index < 0 || index >= static_cast<int>(m_voices.size()) || !m_voices[index]) return;
		m_voices[index]->SetVolume(volume);
	}

	void ReleaseBuses() override {
		std::lock_guard lock(m_mutex);
		// 子から先に壊す (親は子の送り先)。
		for(size_t i = m_voices.size(); i-- > 0;){
			if(m_voices[i]) m_voices[i]->DestroyVoice();
		}
		m_voices.clear();
		m_names.clear();
	}

	IXAudio2Voice* Find(std::string_view group) const {
		std::lock_guard lock(m_mutex);
		for(size_t i = 0; i < m_names.size(); ++i){
			if(m_names[i] == group && m_voices[i]) return m_voices[i];
		}
		return m_voices.empty() ? nullptr : m_voices[0];
	}

private:
	AudioContext& m_owner;
	mutable std::mutex m_mutex;
	std::vector<IXAudio2SubmixVoice*> m_voices;
	std::vector<std::string> m_names;
};

AudioContext::AudioContext(DebugLogService* debugLog)
	: m_DebugLog(debugLog){}

AudioContext::~AudioContext(){
	Shutdown();
}

bool AudioContext::Initialize(){
	AUDIO_LOG(LogLevel::Info, "AudioContext の初期化を開始します");
	if(!m_XAudio){
		HRESULT hr = XAudio2Create(&m_XAudio, 0, XAUDIO2_DEFAULT_PROCESSOR);
		if(FAILED(hr)){
			AUDIO_LOG(LogLevel::Error, "XAudio2 エンジンの生成に失敗しました");
			OutputDebugStringA("Failed to create XAudio2 engine\n");
			return false;
		}

		hr = m_XAudio->CreateMasteringVoice(&m_MasteringVoice);
		if(FAILED(hr)){
			AUDIO_LOG(LogLevel::Error, "MasteringVoice の生成に失敗しました");
			OutputDebugStringA("Failed to create MasteringVoice\n");
			m_XAudio->Release();
			m_XAudio = nullptr;
			return false;
		}

		hr = m_XAudio->StartEngine();
		if(FAILED(hr)){
			AUDIO_LOG(LogLevel::Error, "XAudio2 エンジンの開始に失敗しました");
			OutputDebugStringA("Failed to start XAudio2 engine\n");
			m_MasteringVoice->DestroyVoice();
			m_MasteringVoice = nullptr;
			m_XAudio->Release();
			m_XAudio = nullptr;
			return false;
		}

		// 出力の形式 (Submix と X3DAudio の行列の大きさ)。
		XAUDIO2_VOICE_DETAILS details{};
		m_MasteringVoice->GetVoiceDetails(&details);
		m_OutputChannels = details.InputChannels ? details.InputChannels : 2;
		m_OutputSampleRate = details.InputSampleRate ? details.InputSampleRate : 48000;
		if(FAILED(m_MasteringVoice->GetChannelMask(&m_ChannelMask)) || m_ChannelMask == 0){
			m_ChannelMask = m_OutputChannels == 1 ? SPEAKER_MONO : SPEAKER_STEREO;
		}
		m_HasX3DAudio = SUCCEEDED(X3DAudioInitialize(m_ChannelMask, X3DAUDIO_SPEED_OF_SOUND, m_X3DAudio));
		if(!m_HasX3DAudio){
			AUDIO_LOG(LogLevel::Warning, "X3DAudio の初期化に失敗しました (3D 音響はソフトウェア計算にフォールバックします)");
		}
		m_Buses = std::make_unique<SubmixBuses>(*this);
	}
	m_IsInitialized = true;
	AUDIO_LOG(LogLevel::Info, "AudioContext の初期化が完了しました");
	return true;
}

void AudioContext::Shutdown(){
	if (!m_IsInitialized) {
		return;
	}
	m_IsInitialized = false;

	AUDIO_LOG(LogLevel::Info, "AudioContext を終了します");
	m_Buses.reset();
	if(m_MasteringVoice){
		m_MasteringVoice->DestroyVoice();
		m_MasteringVoice = nullptr;
	}
	if(m_XAudio){
		m_XAudio->StopEngine();
		m_XAudio->Release();
		m_XAudio = nullptr;
	}
	m_HasX3DAudio = false;
	AUDIO_LOG(LogLevel::Info, "AudioContext の終了が完了しました");
}

IXAudio2SourceVoice* AudioContext::CreateSourceVoice(WAVEFORMATEX* wfx){
	if(!m_XAudio) return nullptr;

	AUDIO_LOG(LogLevel::Trace, "SourceVoice を生成します");

	char buf[256];
	sprintf_s(buf, "CreateSourceVoice: format=%d, channels=%d, sampleRate=%d, bitsPerSample=%d\n",
			  wfx->wFormatTag, wfx->nChannels, wfx->nSamplesPerSec, wfx->wBitsPerSample);
	OutputDebugStringA(buf);

	IXAudio2SourceVoice* voice = nullptr;
	HRESULT hr = m_XAudio->CreateSourceVoice(&voice, wfx);
	if(FAILED(hr)){
		AUDIO_LOG(LogLevel::Error, "SourceVoice の生成に失敗しました");
		OutputDebugStringA("Failed to create SourceVoice\n");
		return nullptr;
	}
	AUDIO_LOG(LogLevel::Debug, "SourceVoice の生成が完了しました");
	return voice;
}

IXAudio2SourceVoice* AudioContext::CreateSourceVoice(const WAVEFORMATEX* wfx, std::string_view group,
	IXAudio2VoiceCallback* callback, float maxFrequencyRatio){
	if(!m_XAudio || !wfx) return nullptr;

	XAUDIO2_SEND_DESCRIPTOR send{};
	XAUDIO2_VOICE_SENDS sends{};
	IXAudio2Voice* target = GetGroupVoice(group);
	if(target && target != m_MasteringVoice){
		send.pOutputVoice = target;
		sends.SendCount = 1;
		sends.pSends = &send;
	}
	IXAudio2SourceVoice* voice = nullptr;
	const float ratio = maxFrequencyRatio < XAUDIO2_MIN_FREQ_RATIO ? XAUDIO2_DEFAULT_FREQ_RATIO
		: (maxFrequencyRatio > XAUDIO2_MAX_FREQ_RATIO ? XAUDIO2_MAX_FREQ_RATIO : maxFrequencyRatio);
	const HRESULT hr = m_XAudio->CreateSourceVoice(&voice, wfx, 0, ratio, callback, sends.SendCount ? &sends : nullptr);
	if(FAILED(hr)){
		AUDIO_LOG(LogLevel::Error, "SourceVoice (Mixer Group) の生成に失敗しました");
		return nullptr;
	}
	return voice;
}

audio::IMixerBackend* AudioContext::GetMixerBackend(){
	return m_Buses.get();
}

IXAudio2Voice* AudioContext::GetGroupVoice(std::string_view group) const{
	if(m_Buses){
		if(IXAudio2Voice* voice = m_Buses->Find(group)) return voice;
	}
	return m_MasteringVoice;
}

#undef AUDIO_LOG
