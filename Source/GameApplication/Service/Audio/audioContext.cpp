// =======================================================================
//
// audioContext.cpp
//
// =======================================================================
#include "audioContext.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <xapo.h>
#include "Audio/AudioLimiter.h"
#include "Service/DebugTools/DebugSystem.h"

#define AUDIO_LOG(level, msg) do { if(m_DebugLog) { m_DebugLog->Log(level, msg, __FUNCTION__, __FILE__, __LINE__); } } while(0)

namespace {

// Mastering Voice に付ける Limiter。音が重なって上限を超えても割れないようにする。
// (SDK の CXAPOBase は動的 CRT を引き込み、静的 CRT のこのプロジェクトとリンクできないので IXAPO を直接書く)
class LimiterEffect final : public IXAPO {
public:
	STDMETHODIMP QueryInterface(REFIID id, void** object) override {
		if(!object) return E_POINTER;
		*object = id == __uuidof(IUnknown) || id == __uuidof(IXAPO) ? static_cast<IXAPO*>(this) : nullptr;
		if(!*object) return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}
	STDMETHODIMP_(ULONG) AddRef() override { return ++m_references; }
	STDMETHODIMP_(ULONG) Release() override {
		const ULONG left = --m_references;
		if(left == 0) delete this;
		return left;
	}

	STDMETHODIMP GetRegistrationProperties(XAPO_REGISTRATION_PROPERTIES** properties) override {
		if(!properties) return E_POINTER;
		auto* result = static_cast<XAPO_REGISTRATION_PROPERTIES*>(CoTaskMemAlloc(sizeof(XAPO_REGISTRATION_PROPERTIES)));   // 呼んだ側が CoTaskMemFree する
		if(!result) return E_OUTOFMEMORY;
		*result = {};
		result->clsid = { 0x6b1c6a0e, 0x7d0b, 0x4c38, { 0x9c, 0x55, 0x2a, 0x3b, 0x7e, 0x1d, 0x9f, 0x40 } };
		wcscpy_s(result->FriendlyName, L"GameEngine Limiter");
		result->MajorVersion = 1;
		result->Flags = XAPO_FLAG_CHANNELS_MUST_MATCH | XAPO_FLAG_FRAMERATE_MUST_MATCH | XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH |
			XAPO_FLAG_BUFFERCOUNT_MUST_MATCH | XAPO_FLAG_INPLACE_SUPPORTED;
		result->MinInputBufferCount = result->MaxInputBufferCount = result->MinOutputBufferCount = result->MaxOutputBufferCount = 1;
		*properties = result;
		return S_OK;
	}
	STDMETHODIMP IsInputFormatSupported(const WAVEFORMATEX*, const WAVEFORMATEX* requested, WAVEFORMATEX** supported) override { return Supports(requested, supported); }
	STDMETHODIMP IsOutputFormatSupported(const WAVEFORMATEX*, const WAVEFORMATEX* requested, WAVEFORMATEX** supported) override { return Supports(requested, supported); }
	STDMETHODIMP Initialize(const void*, UINT32) override { return S_OK; }
	STDMETHODIMP_(void) Reset() override { m_limiter.Prepare(m_channels, m_sampleRate); }

	STDMETHODIMP LockForProcess(UINT32 inputCount, const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS* input,
		UINT32 outputCount, const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS* output) override {
		if(inputCount != 1 || outputCount != 1 || !input || !output) return E_INVALIDARG;
		m_channels = input[0].pFormat->nChannels;
		m_sampleRate = input[0].pFormat->nSamplesPerSec;
		m_limiter.Prepare(m_channels, m_sampleRate);
		return S_OK;
	}
	STDMETHODIMP_(void) UnlockForProcess() override {}
	STDMETHODIMP_(void) Process(UINT32, const XAPO_PROCESS_BUFFER_PARAMETERS* input, UINT32,
		XAPO_PROCESS_BUFFER_PARAMETERS* output, BOOL enabled) override {
		const size_t frames = input[0].ValidFrameCount, samples = frames * m_channels;
		float* out = static_cast<float*>(output[0].pBuffer);
		if(input[0].BufferFlags == XAPO_BUFFER_SILENT) std::fill_n(out, samples, 0.0f);   // 遅らせた残りを出し切る
		else if(out != input[0].pBuffer) std::copy_n(static_cast<const float*>(input[0].pBuffer), samples, out);
		if(enabled) m_limiter.Process(out, frames);
		output[0].ValidFrameCount = input[0].ValidFrameCount;
		output[0].BufferFlags = XAPO_BUFFER_VALID;
	}
	STDMETHODIMP_(UINT32) CalcInputFrames(UINT32 frames) override { return frames; }
	STDMETHODIMP_(UINT32) CalcOutputFrames(UINT32 frames) override { return frames; }

private:
	~LimiterEffect() = default;
	// XAudio2 の Effect は 32 bit float だけで動く。
	static HRESULT Supports(const WAVEFORMATEX* format, WAVEFORMATEX** supported){
		if(!format) return E_POINTER;
		if(supported) *supported = nullptr;
		return format->wBitsPerSample == 32 ? S_OK : XAPO_E_FORMAT_UNSUPPORTED;
	}

	std::atomic<ULONG> m_references{ 1 };
	audio::Limiter m_limiter;
	UINT32 m_channels = 2, m_sampleRate = 48000;
};

} // namespace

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

		LimiterEffect* limiter = new LimiterEffect();
		XAUDIO2_EFFECT_DESCRIPTOR effect{};
		effect.pEffect = static_cast<IXAPO*>(limiter);
		effect.InitialState = TRUE;
		XAUDIO2_VOICE_DETAILS device{};
		hr = m_XAudio->CreateMasteringVoice(&m_MasteringVoice);
		if(SUCCEEDED(hr)){
			m_MasteringVoice->GetVoiceDetails(&device);
			effect.OutputChannels = device.InputChannels;
			const XAUDIO2_EFFECT_CHAIN chain{ 1, &effect };
			if(FAILED(m_MasteringVoice->SetEffectChain(&chain))) AUDIO_LOG(LogLevel::Warning, "Limiter を付けられませんでした (音が重なると割れることがあります)");
		}
		limiter->Release();   // Voice が持ち続ける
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
