// Audio smoke test (ISSUE-061): distance attenuation curves (linear / logarithmic / custom),
// stereo pan and constant-power gains, spread, cone, doppler factor, spatial blend,
// the mixer group volume chain (nesting, mute, solo, null backend bus chain), ducking envelopes,
// the streaming chunk scheduler (queue depth, end of stream, loop wrap) and the WAV header parser.
// Header only: no audio device, no XAudio2.
//   powershell -NoProfile -ExecutionPolicy Bypass -File Tools/Verify/Invoke-SmokeTest.ps1 -Test AudioSmokeTest

#include "Audio/AudioLimiter.h"
#include "Audio/AudioMath.h"
#include "Audio/AudioMixerGraph.h"
#include "Audio/AudioStream.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace audio;

namespace {

#define CHECK(condition) do { if(!(condition)) { std::fprintf(stderr, "CHECK failed: %s (line %d)\n", #condition, __LINE__); std::fflush(stderr); assert(false); std::abort(); } } while(0)

bool Near(float a, float b, float epsilon = 1e-3f){
	const bool near = std::fabs(a - b) <= epsilon;
	if(!near) std::fprintf(stderr, "  %.6f != %.6f\n", a, b);
	return near;
}

// ------------------------------------------------------------------ attenuation

void TestAttenuation(){
	AttenuationSettings linear;
	linear.rolloff = Rolloff::Linear;
	linear.minDistance = 1.0f;
	linear.maxDistance = 11.0f;
	CHECK(Near(EvaluateAttenuation(linear, 0.0f), 1.0f));
	CHECK(Near(EvaluateAttenuation(linear, 1.0f), 1.0f));
	CHECK(Near(EvaluateAttenuation(linear, 6.0f), 0.5f));
	CHECK(Near(EvaluateAttenuation(linear, 8.5f), 0.25f));
	CHECK(Near(EvaluateAttenuation(linear, 11.0f), 0.0f));
	CHECK(Near(EvaluateAttenuation(linear, 100.0f), 0.0f));

	AttenuationSettings logarithmic;
	logarithmic.rolloff = Rolloff::Logarithmic;
	logarithmic.minDistance = 2.0f;
	logarithmic.maxDistance = 20.0f;
	CHECK(Near(EvaluateAttenuation(logarithmic, 0.5f), 1.0f));
	CHECK(Near(EvaluateAttenuation(logarithmic, 2.0f), 1.0f));
	CHECK(Near(EvaluateAttenuation(logarithmic, 4.0f), 0.5f));
	CHECK(Near(EvaluateAttenuation(logarithmic, 8.0f), 0.25f));
	CHECK(Near(EvaluateAttenuation(logarithmic, 20.0f), 0.1f));
	CHECK(Near(EvaluateAttenuation(logarithmic, 400.0f), 0.1f));   // max より先は一定
	// 単調減少。
	float previous = 2.0f;
	for(float d = 0.0f; d <= 30.0f; d += 0.25f){
		const float gain = EvaluateAttenuation(logarithmic, d);
		CHECK(gain <= previous + 1e-6f);
		previous = gain;
	}

	AttenuationSettings custom;
	custom.rolloff = Rolloff::Custom;
	custom.maxDistance = 10.0f;
	custom.curve = { { 1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.5f, 0.2f } };   // 順不同でよい
	CHECK(Near(EvaluateAttenuation(custom, 0.0f), 1.0f));
	CHECK(Near(EvaluateAttenuation(custom, 2.5f), 0.6f));
	CHECK(Near(EvaluateAttenuation(custom, 5.0f), 0.2f));
	CHECK(Near(EvaluateAttenuation(custom, 7.5f), 0.1f));
	CHECK(Near(EvaluateAttenuation(custom, 50.0f), 0.0f));
	custom.curve.clear();
	CHECK(Near(EvaluateAttenuation(custom, 5.0f), 1.0f));   // 点が無ければ減衰しない

	// X3DAudio へ渡す標本: 0 と 1 を含み、値は EvaluateAttenuation と一致。
	const std::vector<CurvePoint> samples = SampleAttenuationCurve(linear, 11);
	CHECK(samples.size() == 11);
	CHECK(Near(samples.front().distance, 0.0f));
	CHECK(Near(samples.back().distance, 1.0f));
	for(const CurvePoint& point : samples){
		CHECK(Near(point.gain, EvaluateAttenuation(linear, point.distance * linear.maxDistance)));
	}

	CHECK(RolloffFromName("Linear") == Rolloff::Linear);
	CHECK(RolloffFromName("Custom") == Rolloff::Custom);
	CHECK(RolloffFromName("bogus", Rolloff::Linear) == Rolloff::Linear);
	CHECK(std::string(RolloffName(Rolloff::Logarithmic)) == "Logarithmic");
}

// ------------------------------------------------------------------ pan

void TestPan(){
	ListenerState listener;   // 原点、+z を向き、+y が上
	CHECK(Near(ComputePan(listener, { 5, 0, 0 }), 1.0f));
	CHECK(Near(ComputePan(listener, { -5, 0, 0 }), -1.0f));
	CHECK(Near(ComputePan(listener, { 0, 0, 5 }), 0.0f));
	CHECK(Near(ComputePan(listener, { 0, 0, -5 }), 0.0f));
	CHECK(Near(ComputePan(listener, { 3, 0, 3 }), 0.70710678f));
	CHECK(Near(ComputePan(listener, { 0, 0, 0 }), 0.0f));   // 重なっている

	// +x を向くと、右は -z (左手系)。
	ListenerState turned;
	turned.forward = { 1, 0, 0 };
	CHECK(Near(ComputePan(turned, { 0, 0, -5 }), 1.0f));
	CHECK(Near(ComputePan(turned, { 0, 0, 5 }), -1.0f));
	CHECK(Near(ComputePan(turned, { 5, 0, 0 }), 0.0f));

	// 定電力パン。
	const StereoGains center = PanToStereo(0.0f);
	CHECK(Near(center.left, 0.70710678f) && Near(center.right, 0.70710678f));
	const StereoGains left = PanToStereo(-1.0f);
	CHECK(Near(left.left, 1.0f) && Near(left.right, 0.0f));
	const StereoGains right = PanToStereo(1.0f);
	CHECK(Near(right.left, 0.0f) && Near(right.right, 1.0f));
	for(float pan = -1.0f; pan <= 1.0f; pan += 0.1f){
		const StereoGains gains = PanToStereo(pan);
		CHECK(Near(gains.left * gains.left + gains.right * gains.right, 1.0f));
	}
	CHECK(Near(PanToStereo(5.0f).right, 1.0f));   // 範囲外は丸める

	// Spread: 0 は変えず、360 は中央 (パワー保存)、180 は半分。
	const StereoGains hard{ 1.0f, 0.0f };
	CHECK(Near(ApplySpread(hard, 0.0f).left, 1.0f));
	const StereoGains wide = ApplySpread(hard, 360.0f);
	CHECK(Near(wide.left, 0.70710678f) && Near(wide.right, 0.70710678f));
	const StereoGains half = ApplySpread(hard, 180.0f);
	CHECK(Near(half.left, (1.0f + 0.70710678f) * 0.5f) && Near(half.right, 0.70710678f * 0.5f));
}

// ------------------------------------------------------------------ doppler / cone

void TestDoppler(){
	ListenerState listener;
	EmitterState emitter;
	emitter.position = { 0, 0, 100 };
	const float c = kSpeedOfSound;

	CHECK(Near(ComputeDopplerRatio(listener, emitter), 1.0f));   // 静止
	emitter.velocity = { 0, 0, -0.1f * c };                         // 近づく
	CHECK(Near(ComputeDopplerRatio(listener, emitter), 1.0f / 0.9f));
	emitter.velocity = { 0, 0, 0.1f * c };                          // 遠ざかる
	CHECK(Near(ComputeDopplerRatio(listener, emitter), 1.0f / 1.1f));
	emitter.velocity = { 0.3f * c, 0, 0 };                          // 横切る (視線に直交)
	CHECK(Near(ComputeDopplerRatio(listener, emitter), 1.0f));

	emitter.velocity = {};
	listener.velocity = { 0, 0, 0.1f * c };                         // Listener が近づく
	CHECK(Near(ComputeDopplerRatio(listener, emitter), 1.1f));
	listener.velocity = {};

	emitter.velocity = { 0, 0, -0.1f * c };
	CHECK(Near(ComputeDopplerRatio(listener, emitter, 0.0f), 1.0f));          // Doppler Level 0
	CHECK(Near(ComputeDopplerRatio(listener, emitter, 2.0f), 1.0f / 0.8f));   // Level 2 = 速度 2 倍
	emitter.velocity = { 0, 0, -10.0f * c };                                  // 音速超えは 0.5c に丸める
	CHECK(Near(ComputeDopplerRatio(listener, emitter), 2.0f));

	// Cone: 内側 90°、外側 180°、外側の音量 0.25。音源は +z を向く。
	EmitterState speaker;
	speaker.forward = { 0, 0, 1 };
	CHECK(Near(ComputeConeGain(speaker, { 0, 0, 10 }, 90.0f, 180.0f, 0.25f), 1.0f));      // 正面
	CHECK(Near(ComputeConeGain(speaker, { 10, 0, 10 }, 90.0f, 180.0f, 0.25f), 1.0f));     // 45° = 内側の縁
	CHECK(Near(ComputeConeGain(speaker, { 10, 0, 0 }, 90.0f, 180.0f, 0.25f), 0.25f));     // 90° = 外側の縁
	const float mid = std::tan(67.5f * kPi / 180.0f);
	CHECK(Near(ComputeConeGain(speaker, { mid, 0, 1 }, 90.0f, 180.0f, 0.25f), 0.625f));   // 間は線形
	CHECK(Near(ComputeConeGain(speaker, { 0, 0, -10 }, 90.0f, 180.0f, 0.25f), 0.25f));    // 背面
	CHECK(Near(ComputeConeGain(speaker, { 0, 0, -10 }, 360.0f, 360.0f, 0.0f), 1.0f));     // Cone 無し
}

void TestSpatialBlend(){
	SpatialSettings settings;
	settings.attenuation.rolloff = Rolloff::Linear;
	settings.attenuation.minDistance = 0.0f;
	settings.attenuation.maxDistance = 20.0f;
	ListenerState listener;
	EmitterState emitter;
	emitter.position = { 10, 0, 0 };   // 右、減衰 0.5
	emitter.velocity = { -0.1f * kSpeedOfSound, 0, 0 };

	settings.spatialBlend = 0.0f;   // 2D: 何も掛からない
	SpatialResult flat = ComputeSpatial(settings, listener, emitter);
	CHECK(Near(flat.gain, 1.0f) && Near(flat.pan, 0.0f) && Near(flat.dopplerRatio, 1.0f));
	CHECK(Near(flat.stereo.left, 0.70710678f) && Near(flat.stereo.right, 0.70710678f));
	CHECK(Near(flat.attenuation, 0.5f));   // Blend 前の値は報告する

	settings.spatialBlend = 1.0f;
	SpatialResult full = ComputeSpatial(settings, listener, emitter);
	CHECK(Near(full.gain, 0.5f) && Near(full.pan, 1.0f) && Near(full.dopplerRatio, 1.0f / 0.9f));
	CHECK(Near(full.stereo.left, 0.0f) && Near(full.stereo.right, 0.5f));
	CHECK(Near(full.distance, 10.0f));

	settings.spatialBlend = 0.5f;
	SpatialResult half = ComputeSpatial(settings, listener, emitter);
	CHECK(Near(half.gain, 0.75f) && Near(half.pan, 0.5f));
	CHECK(Near(half.dopplerRatio, 1.0f + (1.0f / 0.9f - 1.0f) * 0.5f));
	CHECK(Near(half.stereo.left, 0.70710678f * 0.5f) && Near(half.stereo.right, (0.70710678f + 0.5f) * 0.5f));

	CHECK(Near(LinearToDecibels(1.0f), 0.0f));
	CHECK(Near(LinearToDecibels(0.5f), -6.0206f));
	CHECK(Near(DecibelsToLinear(-6.0206f), 0.5f));
	CHECK(Near(DecibelsToLinear(-120.0f), 0.0f));
}

// ------------------------------------------------------------------ mixer

MixerDesc NestedDesc(){
	MixerDesc desc = DefaultMixerDesc();
	desc.groups.push_back({ "UI", "SE", 1.0f, false, false });
	desc.groups.push_back({ "Voice", "", 1.0f, false, false });
	return desc;
}

void TestMixerGraph(){
	MixerGraph defaults;
	CHECK(defaults.Count() == 3);
	CHECK(defaults.Find("Master") == 0 && defaults.Find("BGM") > 0 && defaults.Find("SE") > 0);
	CHECK(defaults.Resolve("Missing") == 0);

	MixerGraph mixer;
	std::string warnings;
	mixer.Build(NestedDesc(), &warnings);
	CHECK(warnings.empty());
	const int master = mixer.Find("Master"), bgm = mixer.Find("BGM"), se = mixer.Find("SE"), ui = mixer.Find("UI"), voice = mixer.Find("Voice");
	CHECK(mixer.Count() == 5);
	CHECK(mixer.At(static_cast<size_t>(ui)).parent == se && mixer.At(static_cast<size_t>(voice)).parent == master);
	CHECK(mixer.Depth(ui) == 2 && mixer.Depth(master) == 0 && mixer.MaxDepth() == 2);
	CHECK(mixer.IsAncestor(master, ui) && mixer.IsAncestor(se, ui) && !mixer.IsAncestor(bgm, ui));
	// 親が先。
	const std::vector<int> order = mixer.CreationOrder();
	CHECK(order.front() == master);
	for(size_t i = 0; i < order.size(); ++i){
		for(size_t j = i + 1; j < order.size(); ++j) CHECK(!mixer.IsAncestor(order[j], order[i]));
	}

	// 音量チェーン。
	mixer.SetVolume(master, 0.5f);
	mixer.SetVolume(bgm, 0.8f);
	mixer.SetVolume(se, 0.5f);
	mixer.SetVolume(ui, 0.5f);
	CHECK(Near(mixer.EffectiveVolume(bgm), 0.4f));
	CHECK(Near(mixer.EffectiveVolume(ui), 0.125f));
	CHECK(Near(mixer.EffectiveVolume(voice), 0.5f));
	mixer.SetVolume(bgm, 9.0f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).volume, kMaxGroupVolume));
	mixer.SetVolume(bgm, 0.8f);

	// Null Backend の Bus チェーンは EffectiveVolume と一致する。
	NullMixerBackend backend;
	CHECK(backend.BuildBuses(mixer));
	CHECK(backend.BusCount() == mixer.Count());
	ApplyMixerVolumes(mixer, backend);
	for(size_t i = 0; i < mixer.Count(); ++i){
		CHECK(Near(backend.ChainVolume(static_cast<int>(i)), mixer.EffectiveVolume(static_cast<int>(i))));
	}
	CHECK(Near(backend.BusVolume(ui), 0.5f));

	// Mute は自分と子孫だけ。
	mixer.SetMute(se, true);
	CHECK(Near(mixer.EffectiveVolume(se), 0.0f) && Near(mixer.EffectiveVolume(ui), 0.0f));
	CHECK(Near(mixer.EffectiveVolume(bgm), 0.4f));
	mixer.SetMute(se, false);

	// Solo BGM: SE 系と Voice は外れ、Master (祖先) は残る。
	mixer.SetSolo(bgm, true);
	CHECK(mixer.IsSoloSuppressed(se) && mixer.IsSoloSuppressed(ui) && mixer.IsSoloSuppressed(voice));
	CHECK(!mixer.IsSoloSuppressed(master) && !mixer.IsSoloSuppressed(bgm));
	CHECK(Near(mixer.EffectiveVolume(bgm), 0.4f) && Near(mixer.EffectiveVolume(ui), 0.0f));
	ApplyMixerVolumes(mixer, backend);
	CHECK(Near(backend.ChainVolume(ui), 0.0f) && Near(backend.ChainVolume(bgm), 0.4f));
	// Solo UI も追加: SE は UI の祖先なので戻る。
	mixer.SetSolo(ui, true);
	CHECK(!mixer.IsSoloSuppressed(se) && !mixer.IsSoloSuppressed(ui) && mixer.IsSoloSuppressed(voice));
	CHECK(Near(mixer.EffectiveVolume(ui), 0.125f));
	mixer.SetSolo(bgm, false);
	mixer.SetSolo(ui, false);
	CHECK(!mixer.AnySolo());

	// 読み替え: 不明な親 → Master、自己参照・循環 → Master、重複は捨てる、Master は常に 0。
	MixerDesc broken;
	broken.groups.push_back({ "A", "B", 1.0f, false, false });
	broken.groups.push_back({ "B", "A", 1.0f, false, false });
	broken.groups.push_back({ "C", "Nope", 1.0f, false, false });
	broken.groups.push_back({ "C", "", 1.0f, false, false });
	broken.groups.push_back({ "D", "D", 1.0f, false, false });
	broken.groups.push_back({ "Master", "", 0.7f, false, false });
	MixerGraph repaired;
	warnings.clear();
	repaired.Build(broken, &warnings);
	CHECK(!warnings.empty());
	CHECK(repaired.Count() == 5);
	CHECK(repaired.Find("Master") == 0 && Near(repaired.At(0).volume, 0.7f));
	for(size_t i = 1; i < repaired.Count(); ++i){
		int cursor = static_cast<int>(i), steps = 0;
		while(cursor > 0 && steps < 10){ cursor = repaired.At(static_cast<size_t>(cursor)).parent; ++steps; }
		CHECK(cursor == 0);   // すべて根に届く
	}
	CHECK(repaired.At(static_cast<size_t>(repaired.Find("C"))).parent == 0);
	CHECK(repaired.At(static_cast<size_t>(repaired.Find("D"))).parent == 0);

	// ToDesc → Build で往復できる。
	MixerGraph copy;
	copy.Build(mixer.ToDesc());
	CHECK(copy.Count() == mixer.Count());
	for(size_t i = 0; i < copy.Count(); ++i){
		const int other = mixer.Find(copy.At(i).name);
		CHECK(other >= 0);
		CHECK(Near(copy.EffectiveVolume(static_cast<int>(i)), mixer.EffectiveVolume(other)));
	}
}

void TestDucking(){
	MixerDesc desc = NestedDesc();
	desc.groups.push_back({ "Narration", "Voice", 1.0f, false, false });
	desc.ducking.push_back({ "BGM", "Voice", 0.25f, 0.1f, 0.5f });
	desc.ducking.push_back({ "BGM", "Nope", 0.5f, 0.1f, 0.1f });   // 不明な Group は捨てる
	desc.ducking.push_back({ "SE", "SE", 0.5f, 0.1f, 0.1f });      // target == trigger は捨てる
	MixerGraph mixer;
	std::string warnings;
	mixer.Build(desc, &warnings);
	CHECK(mixer.Ducks().size() == 1);
	CHECK(!warnings.empty());
	const int bgm = mixer.Find("BGM"), voice = mixer.Find("Voice"), narration = mixer.Find("Narration"), se = mixer.Find("SE");

	// 何も鳴っていない: 下がらない。
	mixer.Update(1.0f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 1.0f));

	// Voice の子 (Narration) が鳴る → BGM が attack 0.1 秒で 0.25 へ。
	mixer.ClearActiveVoices();
	mixer.AddActiveVoices(narration);
	mixer.AddActiveVoices(se, 3);
	CHECK(mixer.SubtreeActiveVoices(voice) == 1);
	CHECK(mixer.SubtreeActiveVoices(0) == 4);
	mixer.Update(0.05f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 0.625f));
	CHECK(Near(mixer.EffectiveVolume(bgm), 0.625f));
	mixer.Update(0.05f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 0.25f));
	mixer.Update(1.0f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 0.25f));   // 下限で止まる
	CHECK(Near(mixer.At(static_cast<size_t>(se)).duck, 1.0f));      // 他の Group は変わらない
	mixer.SetVolume(bgm, 0.8f);
	CHECK(Near(mixer.EffectiveVolume(bgm), 0.2f));
	NullMixerBackend backend;
	backend.BuildBuses(mixer);
	ApplyMixerVolumes(mixer, backend);
	CHECK(Near(backend.ChainVolume(bgm), 0.2f));

	// 止むと release 0.5 秒で戻る。
	mixer.ClearActiveVoices();
	mixer.Update(0.25f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 0.625f));
	mixer.Update(0.25f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 1.0f));
	mixer.Update(1.0f);
	CHECK(Near(mixer.At(static_cast<size_t>(bgm)).duck, 1.0f));

	// attack 0 は即座。Mute は duck と独立。
	MixerDesc instant = DefaultMixerDesc();
	instant.ducking.push_back({ "BGM", "SE", 0.5f, 0.0f, 0.0f });
	MixerGraph quick;
	quick.Build(instant);
	quick.AddActiveVoices(quick.Find("SE"));
	quick.Update(0.0f);
	CHECK(Near(quick.EffectiveVolume(quick.Find("BGM")), 0.5f));
	quick.ClearActiveVoices();
	quick.Update(0.0f);
	CHECK(Near(quick.EffectiveVolume(quick.Find("BGM")), 1.0f));

	// Ducking だけを差し替えても Group は変わらず、同じ規則の Envelope は引き継ぐ。
	quick.AddActiveVoices(quick.Find("SE"));
	quick.Update(0.0f);
	std::vector<DuckRule> rules{ { "BGM", "SE", 0.4f, 0.0f, 0.0f } };
	quick.SetDuckRules(rules);
	CHECK(quick.Count() == 3);
	CHECK(Near(quick.At(static_cast<size_t>(quick.Find("BGM"))).duck, 0.5f));
	quick.Update(0.0f);
	CHECK(Near(quick.At(static_cast<size_t>(quick.Find("BGM"))).duck, 0.4f));
}

// ------------------------------------------------------------------ streaming

void TestStreamScheduler(){
	// 10 Frame、Chunk 4、Queue 2、Loop なし。
	StreamScheduler scheduler;
	scheduler.Reset(10, 4, 2, false);
	CHECK(scheduler.WantsChunk());
	StreamChunk a = scheduler.NextChunk();
	CHECK(a.valid && a.startFrame == 0 && a.frameCount == 4 && !a.endOfStream);
	StreamChunk b = scheduler.NextChunk();
	CHECK(b.valid && b.startFrame == 4 && b.frameCount == 4 && !b.endOfStream);
	CHECK(!scheduler.WantsChunk() && scheduler.Queued() == 2);        // Queue が埋まった
	CHECK(!scheduler.NextChunk().valid);
	scheduler.OnBufferEnd();
	CHECK(scheduler.WantsChunk());
	StreamChunk c = scheduler.NextChunk();
	CHECK(c.valid && c.startFrame == 8 && c.frameCount == 2 && c.endOfStream);   // 端数の最後
	scheduler.OnBufferEnd();
	CHECK(!scheduler.WantsChunk());                                    // 最後を出した後は出さない
	CHECK(!scheduler.Finished());
	scheduler.OnBufferEnd();
	CHECK(scheduler.Finished() && scheduler.Queued() == 0);
	CHECK(scheduler.Submitted() == 3 && scheduler.Completed() == 3);
	scheduler.OnBufferEnd();                                           // 余分な通知は無視
	CHECK(scheduler.Queued() == 0 && scheduler.Completed() == 3);

	// Loop: 末尾の端数の次は先頭 (終端にならない)。
	scheduler.Reset(10, 4, 3, true);
	CHECK(scheduler.NextChunk().startFrame == 0);
	CHECK(scheduler.NextChunk().startFrame == 4);
	StreamChunk tail = scheduler.NextChunk();
	CHECK(tail.startFrame == 8 && tail.frameCount == 2 && !tail.endOfStream);
	CHECK(!scheduler.WantsChunk());
	uint64_t frames = 10;
	for(int i = 0; i < 30; ++i){
		scheduler.OnBufferEnd();
		CHECK(scheduler.WantsChunk());
		const StreamChunk chunk = scheduler.NextChunk();
		CHECK(chunk.valid && !chunk.endOfStream && chunk.frameCount > 0);
		CHECK(chunk.startFrame + chunk.frameCount <= 10);
		frames += chunk.frameCount;
	}
	CHECK(!scheduler.Finished());
	CHECK(scheduler.Loops() >= 1);
	CHECK(frames % 2 == 0);   // 4,4,2 の繰り返し
	CHECK(scheduler.Queued() == 3);

	// Loop の戻り先。
	scheduler.Reset(10, 4, 4, true, 6);
	scheduler.NextChunk(); scheduler.NextChunk(); scheduler.NextChunk();   // 0,4,8
	const StreamChunk wrap = scheduler.NextChunk();
	CHECK(wrap.startFrame == 6 && wrap.frameCount == 4);

	// 1 Chunk に収まる短い音、空の音。
	scheduler.Reset(3, 4, 2, false);
	const StreamChunk only = scheduler.NextChunk();
	CHECK(only.frameCount == 3 && only.endOfStream);
	scheduler.Reset(0, 4, 2, false);
	CHECK(!scheduler.WantsChunk() && scheduler.Finished());
}

void Put16(std::vector<uint8_t>& out, uint16_t v){ out.push_back(static_cast<uint8_t>(v)); out.push_back(static_cast<uint8_t>(v >> 8)); }
void Put32(std::vector<uint8_t>& out, uint32_t v){ for(int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i))); }
void PutTag(std::vector<uint8_t>& out, const char* tag){ out.insert(out.end(), tag, tag + 4); }

void TestWavHeader(){
	std::vector<uint8_t> file;
	PutTag(file, "RIFF"); Put32(file, 0); PutTag(file, "WAVE");
	PutTag(file, "LIST"); Put32(file, 3); file.push_back(1); file.push_back(2); file.push_back(3); file.push_back(0);   // 奇数長 + pad
	PutTag(file, "fmt "); Put32(file, 16);
	Put16(file, 1); Put16(file, 2); Put32(file, 44100); Put32(file, 44100 * 4); Put16(file, 4); Put16(file, 16);
	PutTag(file, "data"); Put32(file, 4000);
	const size_t dataOffset = file.size();
	file.resize(dataOffset + 4000, 0);

	WavInfo info;
	CHECK(ParseWavHeader(file.data(), file.size(), file.size(), info));
	CHECK(info.formatTag == 1 && info.channels == 2 && info.sampleRate == 44100 && info.blockAlign == 4 && info.bitsPerSample == 16);
	CHECK(info.dataOffset == dataOffset && info.dataSize == 4000 && info.FrameCount() == 1000);
	CHECK(info.formatSize == 16);

	// ファイルが途中で切れていれば data は実在分 (Block 境界) に縮める。
	CHECK(ParseWavHeader(file.data(), dataOffset, dataOffset + 1003, info));
	CHECK(info.dataSize == 1000 && info.FrameCount() == 250);

	// 壊れたもの。
	std::vector<uint8_t> bad = file;
	std::memcpy(bad.data() + 8, "AVI ", 4);
	CHECK(!ParseWavHeader(bad.data(), bad.size(), bad.size(), info));
	CHECK(!ParseWavHeader(file.data(), 20, file.size(), info));   // fmt / data まで届かない
	std::vector<uint8_t> noFormat;
	PutTag(noFormat, "RIFF"); Put32(noFormat, 0); PutTag(noFormat, "WAVE");
	PutTag(noFormat, "data"); Put32(noFormat, 4);
	Put32(noFormat, 0);
	CHECK(!ParseWavHeader(noFormat.data(), noFormat.size(), noFormat.size(), info));
}

// ------------------------------------------------------------------ output limiter

void TestLimiter(){
	constexpr size_t kFrames = 48000;
	const auto tone = [](float amplitude, float hz, size_t i){ return amplitude * std::sin(static_cast<float>(i) * hz * 6.2831853f / 48000.0f); };
	const auto run = [&](Limiter& limiter, std::vector<float>& samples){   // 480 frame ずつ (XAudio2 と同じ) 流す
		for(size_t at = 0; at < samples.size(); at += 960) limiter.Process(samples.data() + at, (std::min)(samples.size() - at, size_t{ 960 }) / 2);
	};
	Limiter limiter;
	limiter.Prepare(2, 48000);
	const size_t delay = limiter.LatencyFrames();

	// 上限より小さい音は、遅れるだけで 1 サンプルも変わらない。
	std::vector<float> source(kFrames * 2);
	for(size_t i = 0; i < kFrames; ++i){ source[i * 2] = tone(0.9f, 440, i); source[i * 2 + 1] = tone(0.3f, 97, i); }
	std::vector<float> output = source;
	run(limiter, output);
	for(size_t i = delay; i < kFrames; ++i) for(size_t c = 0; c < 2; ++c) CHECK(output[i * 2 + c] == source[(i - delay) * 2 + c]);

	// 途中で大きく超えても、上限の中に収まり、頭が平らに切れない (波の形は滑らかなまま)。左右の比も変わらない。
	limiter.Prepare(2, 48000);
	for(size_t i = 0; i < kFrames; ++i){ const float v = tone(i >= 20400 && i < 30000 ? 4.0f : 0.5f, 440, i); source[i * 2] = v; source[i * 2 + 1] = v * 0.5f; }
	output = source;
	run(limiter, output);
	float peak = 0.0f;
	for(size_t i = 1; i < kFrames; ++i){
		peak = (std::max)(peak, std::fabs(output[i * 2]));
		CHECK(std::fabs(output[i * 2] - output[i * 2 - 2]) < 0.09f);
		CHECK(Near(output[i * 2 + 1], output[i * 2] * 0.5f, 1e-5f));
	}
	CHECK(peak <= Limiter::kCeiling + 1e-4f);
	CHECK(peak > 0.9f);
	// 静かになれば、元の大きさへ戻る。
	for(size_t i = kFrames - 2000; i < kFrames; ++i) CHECK(Near(output[i * 2], source[(i - delay) * 2], 0.06f));

	// 1 サンプルだけの突出と、壊れた値。
	limiter.Prepare(1, 48000);
	std::vector<float> spike(2000, 0.0f);
	spike[700] = 10.0f;
	spike[1200] = std::nanf("");
	limiter.Process(spike.data(), spike.size());
	CHECK(Near(spike[700 + delay], Limiter::kCeiling, 1e-3f));
	CHECK(spike[1200 + delay] == 0.0f);
}

} // namespace

int main(){
	TestAttenuation();
	TestPan();
	TestDoppler();
	TestSpatialBlend();
	TestMixerGraph();
	TestDucking();
	TestStreamScheduler();
	TestWavHeader();
	TestLimiter();
	std::printf("AudioSmokeTest passed\n");
	return 0;
}
