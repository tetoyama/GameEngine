#pragma once

// Shared helpers for the ISSUE-049 demo games (NightApex, Shardfall, PrismRun, ToppleYard).
// Header-only; included from componentList.h inside a min/max push_macro block, but every
// call still uses (std::min)/(std::max) so it also compiles with the Windows macros active.
//
// Design rules (Docs/Games/DemoGames.md):
//  - The generated scene owns every entity (pools included); games find them by name and never
//    create entities at runtime.
//  - Game logic advances in OnFixedUpdate (1 step per frame under --play lockstep).
//  - Verification lines go through DemoLog -> LOG_INFO -> stderr "[log] info ...".

#include "Engine/Scene/Component/CustomScriptComponent.h"
#include "Engine/Scene/Component/transformComponent.h"
#include "Engine/Scene/Component/entityNameComponent.h"
#include "Engine/Scene/Component/materialComponent.h"
#include "Engine/Scene/Component/ColliderComponent.h"
#include "Engine/Scene/Component/CameraComponent.h"
#include "Engine/Scene/Component/LightComponent.h"
#include "Engine/Scene/Component/audioComponent.h"
#include "Engine/Scene/Component/EffectComponent.h"
#include "Engine/Scene/System/Physic/physicSystem.h"
#include "Game/MiniGameCollection/Runtime/MiniGameRuntimeUi.h"
#include "Game/DemoGames/Common/DemoInputActions.h"
#include "DebugTools/DebugSystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace DemoGames {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = kPi * 2.0f;

inline float Clamp(float v, float lo, float hi) { return (std::max)(lo, (std::min)(hi, v)); }
inline float Clamp01(float v) { return Clamp(v, 0.0f, 1.0f); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float Smooth(float current, float target, float rate, float dt) {
	// Frame-rate independent exponential approach.
	return target + (current - target) * std::exp(-rate * dt);
}
inline float MoveTowards(float current, float target, float maxDelta) {
	if(std::fabs(target - current) <= maxDelta) return target;
	return current + (target > current ? maxDelta : -maxDelta);
}
inline float WrapAngle(float a) {
	while(a > kPi) a -= kTwoPi;
	while(a < -kPi) a += kTwoPi;
	return a;
}
inline Vector3 V3(float x, float y, float z) { return Vector3(x, y, z); }
inline Vector3 Flat(const Vector3& v) { return Vector3(v.x, 0.0f, v.z); }
inline float LengthXZ(const Vector3& v) { return std::sqrt(v.x * v.x + v.z * v.z); }

inline DirectX::XMFLOAT4 YawQuaternion(float yaw) {
	return DirectX::XMFLOAT4(0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f));
}
inline DirectX::XMFLOAT4 EulerQuaternion(float pitch, float yaw, float roll) {
	DirectX::XMFLOAT4 q;
	DirectX::XMStoreFloat4(&q, DirectX::XMQuaternionRotationRollPitchYaw(pitch, yaw, roll));
	return q;
}
// Rotate v by quaternion q.
inline Vector3 Rotate(const DirectX::XMFLOAT4& q, const Vector3& v) {
	const DirectX::XMVECTOR r = DirectX::XMVector3Rotate(
		DirectX::XMVectorSet(v.x, v.y, v.z, 0.0f), DirectX::XMLoadFloat4(&q));
	DirectX::XMFLOAT3 out;
	DirectX::XMStoreFloat3(&out, r);
	return Vector3(out.x, out.y, out.z);
}

//--------------------------------------------------------------------------------------------
// Deterministic RNG (xorshift32)
//--------------------------------------------------------------------------------------------
struct DemoRng {
	uint32_t state = 0x9E3779B9u;
	explicit DemoRng(uint32_t seed = 0x9E3779B9u) : state(seed ? seed : 0x9E3779B9u) {}
	uint32_t Next() {
		uint32_t x = state;
		x ^= x << 13; x ^= x >> 17; x ^= x << 5;
		state = x;
		return x;
	}
	float Next01() { return static_cast<float>(Next() >> 8) * (1.0f / 16777216.0f); }
	float Range(float lo, float hi) { return lo + (hi - lo) * Next01(); }
	int RangeInt(int lo, int hiExclusive) {
		if(hiExclusive <= lo) return lo;
		return lo + static_cast<int>(Next() % static_cast<uint32_t>(hiExclusive - lo));
	}
};

//--------------------------------------------------------------------------------------------
// Logging (verification lines)
//--------------------------------------------------------------------------------------------
inline void DemoLog(SceneContext* context, const char* format, ...) {
	if(!context || !context->manager || !context->manager->debug) return;
	char line[512];
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	context->manager->debug->LOG_INFO(std::string(line));
}

inline std::string FormatTime(float seconds, bool withMinutes = true) {
	if(!std::isfinite(seconds) || seconds < 0.0f) return withMinutes ? "-:--.--" : "--.--";
	const int hundredths = static_cast<int>(std::lround(seconds * 100.0f));
	const int minutes = hundredths / 6000;
	const int secs = (hundredths / 100) % 60;
	const int frac = hundredths % 100;
	char text[32];
	if(withMinutes) std::snprintf(text, sizeof(text), "%d:%02d.%02d", minutes, secs, frac);
	else std::snprintf(text, sizeof(text), "%d.%02d", minutes * 60 + secs, frac);
	return text;
}

inline std::string Format(const char* format, ...) {
	char text[256];
	va_list args;
	va_start(args, format);
	std::vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	return text;
}

//--------------------------------------------------------------------------------------------
// Scene lookup by NameComponent
//--------------------------------------------------------------------------------------------
struct DemoScene {
	static EntityRef FindByName(SceneContext* context, std::string_view name) {
		if(!context || !context->component) return {};
		for(Entity entity : context->component->FindEntitiesWithComponent<NameComponent>()) {
			const NameComponent* component = context->component->GetComponent<NameComponent>(entity);
			if(component && component->name == name) return EntityRef(entity, context);
		}
		return {};
	}

	// Entities whose name starts with prefix, sorted by name (pools use zero-padded indices).
	static std::vector<EntityRef> FindByPrefix(SceneContext* context, std::string_view prefix) {
		std::vector<std::pair<std::string, EntityRef>> found;
		if(context && context->component) {
			for(Entity entity : context->component->FindEntitiesWithComponent<NameComponent>()) {
				const NameComponent* component = context->component->GetComponent<NameComponent>(entity);
				if(component && component->name.size() >= prefix.size() &&
					std::string_view(component->name).substr(0, prefix.size()) == prefix) {
					found.emplace_back(component->name, EntityRef(entity, context));
				}
			}
		}
		std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
		std::vector<EntityRef> result;
		result.reserve(found.size());
		for(auto& item : found) result.push_back(item.second);
		return result;
	}

	static PhysicSystem* Physics(SceneContext* context) {
		return context && context->system ? context->system->GetSystem<PhysicSystem>() : nullptr;
	}
};

// A visual entity driven by a game (transform + material), resolved once by name.
struct DemoVisual {
	EntityRef entity;
	ComponentRef<TransformComponent> transform;
	ComponentRef<MaterialComponent> material;

	static DemoVisual From(const EntityRef& ref) {
		DemoVisual v;
		v.entity = ref;
		if(ref.IsValid()) {
			v.transform = ComponentRef<TransformComponent>(ref);
			v.material = ComponentRef<MaterialComponent>(ref);
		}
		return v;
	}
	TransformComponent* T() const { return transform.TryGet(); }
	MaterialComponent* M() const { return material.TryGet(); }
	void SetColor(float r, float g, float b, float emissive = -1.0f) const {
		if(MaterialComponent* m = M()) {
			m->Material.BaseColor = float4(r, g, b, 1.0f);
			if(emissive >= 0.0f) {
				m->Material.EmissiveColor = float3(r, g, b);
				m->Material.EmissiveIntensity = emissive;
			}
		}
	}
	void SetEmissive(float r, float g, float b, float intensity) const {
		if(MaterialComponent* m = M()) {
			m->Material.EmissiveColor = float3(r, g, b);
			m->Material.EmissiveIntensity = intensity;
		}
	}
};

// Rigid body access (actors exist only after the first physics upload, so resolve lazily).
struct DemoBody {
	EntityRef entity;
	ComponentRef<TransformComponent> transform;
	ComponentRef<ColliderComponent> collider;

	static DemoBody From(const EntityRef& ref) {
		DemoBody b;
		b.entity = ref;
		if(ref.IsValid()) {
			b.transform = ComponentRef<TransformComponent>(ref);
			b.collider = ComponentRef<ColliderComponent>(ref);
		}
		return b;
	}
	physx::PxRigidDynamic* Dynamic() const {
		ColliderComponent* c = collider.TryGet();
		return c ? c->pRigidbodyDynamic : nullptr;
	}
	TransformComponent* T() const { return transform.TryGet(); }

	void SetKinematic(bool kinematic) const {
		if(physx::PxRigidDynamic* rigid = Dynamic()) {
			rigid->setRigidBodyFlag(physx::PxRigidBodyFlag::eKINEMATIC, kinematic);
			if(!kinematic) rigid->wakeUp();
		}
	}
	bool IsKinematic() const {
		physx::PxRigidDynamic* rigid = Dynamic();
		return rigid && rigid->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC);
	}
	// Teleport. PhysicSystem uploads TransformComponent poses each step, so moving the transform is enough;
	// velocities are cleared so the body does not keep its old motion.
	void Teleport(const Vector3& position, const DirectX::XMFLOAT4& rotation = {0, 0, 0, 1}) const {
		if(TransformComponent* t = T()) {
			t->position = position;
			t->SetRotation(rotation);
		}
		if(physx::PxRigidDynamic* rigid = Dynamic()) {
			rigid->setGlobalPose(physx::PxTransform(physx::PxVec3(position.x, position.y, position.z),
				physx::PxQuat(rotation.x, rotation.y, rotation.z, rotation.w)));
			if(!rigid->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)) {
				rigid->setLinearVelocity(physx::PxVec3(0, 0, 0));
				rigid->setAngularVelocity(physx::PxVec3(0, 0, 0));
			}
		}
	}
	void SetVelocity(const Vector3& linear, const Vector3& angular = Vector3()) const {
		if(physx::PxRigidDynamic* rigid = Dynamic()) {
			if(rigid->getRigidBodyFlags().isSet(physx::PxRigidBodyFlag::eKINEMATIC)) return;
			rigid->setLinearVelocity(physx::PxVec3(linear.x, linear.y, linear.z));
			rigid->setAngularVelocity(physx::PxVec3(angular.x, angular.y, angular.z));
			rigid->wakeUp();
		}
	}
	Vector3 Velocity() const {
		if(physx::PxRigidDynamic* rigid = Dynamic()) {
			const physx::PxVec3 v = rigid->getLinearVelocity();
			return Vector3(v.x, v.y, v.z);
		}
		return {};
	}
};

//--------------------------------------------------------------------------------------------
// Session flow: Title -> Countdown -> Playing -> Result
//--------------------------------------------------------------------------------------------
enum class DemoPhase : uint8_t { Title, Countdown, Playing, Result };

struct DemoSession {
	DemoPhase phase = DemoPhase::Title;
	float phaseTime = 0.0f;       // seconds in the current phase (fixed time)
	float countdownSeconds = 3.0f;
	int lastBeat = -1;            // countdown beat already announced (3, 2, 1, 0 = GO)

	void Enter(DemoPhase next) {
		phase = next;
		phaseTime = 0.0f;
		lastBeat = -1;
	}
	// Returns the countdown beat that just started (3/2/1/0), or -1.
	int TickCountdown(float dt) {
		phaseTime += dt;
		const int beat = (std::max)(0, static_cast<int>(std::ceil(countdownSeconds - phaseTime)));
		if(beat != lastBeat) {
			lastBeat = beat;
			return beat;
		}
		return -1;
	}
	bool CountdownDone() const { return phaseTime >= countdownSeconds; }
	bool Is(DemoPhase p) const { return phase == p; }
};

//--------------------------------------------------------------------------------------------
// Procedural audio: mono 16-bit PCM built in memory (no files are written).
//--------------------------------------------------------------------------------------------
struct DemoSynth {
	static constexpr uint32_t Rate = 22050;

	static std::shared_ptr<AudioData> FromSamples(const std::vector<float>& samples, const char* name) {
		if(samples.empty()) return {};
		auto audio = std::make_shared<AudioData>();
		audio->FilePath = name;
		const size_t bytes = samples.size() * sizeof(int16_t);
		audio->m_SoundData = new BYTE[bytes];
		int16_t* pcm = reinterpret_cast<int16_t*>(audio->m_SoundData);
		for(size_t i = 0; i < samples.size(); ++i) {
			pcm[i] = static_cast<int16_t>(Clamp(samples[i], -1.0f, 1.0f) * 32000.0f);
		}
		audio->m_Length = static_cast<int>(bytes);
		audio->m_PlayLength = static_cast<int>(samples.size());
		WAVEFORMATEX format{};
		format.wFormatTag = WAVE_FORMAT_PCM;
		format.nChannels = 1;
		format.nSamplesPerSec = Rate;
		format.wBitsPerSample = 16;
		format.nBlockAlign = 2;
		format.nAvgBytesPerSec = Rate * 2;
		format.cbSize = 0;
		audio->m_Format = format;
		return audio;
	}

	static std::vector<float> Buffer(float seconds) {
		return std::vector<float>(static_cast<size_t>((std::max)(0.01f, seconds) * Rate), 0.0f);
	}

	// Enveloped tone (attack 5 ms, exponential decay).
	static void AddTone(std::vector<float>& out, float start, float freq, float duration, float volume,
		float decay = 6.0f, float freqSlide = 0.0f, int harmonics = 1) {
		const size_t begin = static_cast<size_t>(start * Rate);
		const size_t count = static_cast<size_t>(duration * Rate);
		double phase = 0.0;
		for(size_t i = 0; i < count && begin + i < out.size(); ++i) {
			const float t = static_cast<float>(i) / Rate;
			const float f = freq + freqSlide * t;
			phase += static_cast<double>(f) / Rate;
			float v = 0.0f;
			for(int h = 1; h <= harmonics; ++h) {
				v += std::sin(static_cast<float>(phase * h) * kTwoPi) / static_cast<float>(h);
			}
			const float attack = Clamp01(t / 0.005f);
			out[begin + i] += v * volume * attack * std::exp(-decay * t);
		}
	}

	static void AddNoise(std::vector<float>& out, float start, float duration, float volume, float decay,
		float smoothing, uint32_t seed = 1234u) {
		DemoRng rng(seed);
		const size_t begin = static_cast<size_t>(start * Rate);
		const size_t count = static_cast<size_t>(duration * Rate);
		float low = 0.0f;
		for(size_t i = 0; i < count && begin + i < out.size(); ++i) {
			const float t = static_cast<float>(i) / Rate;
			low += (rng.Range(-1.0f, 1.0f) - low) * smoothing;
			const float attack = Clamp01(t / 0.004f);
			out[begin + i] += low * volume * attack * std::exp(-decay * t);
		}
	}

	static std::shared_ptr<AudioData> Beep(float freq, float duration, float volume = 0.45f) {
		auto b = Buffer(duration);
		AddTone(b, 0.0f, freq, duration, volume, 5.0f, 0.0f, 3);
		return FromSamples(b, "procedural:beep");
	}

	static std::shared_ptr<AudioData> Chime(std::initializer_list<float> notes, float spacing, float volume = 0.35f) {
		auto b = Buffer(spacing * notes.size() + 0.6f);
		float t = 0.0f;
		for(float note : notes) {
			AddTone(b, t, note, 0.6f, volume, 5.0f, 0.0f, 2);
			t += spacing;
		}
		return FromSamples(b, "procedural:chime");
	}

	static std::shared_ptr<AudioData> Thud(float freq = 90.0f, float volume = 0.7f) {
		auto b = Buffer(0.28f);
		AddTone(b, 0.0f, freq, 0.28f, volume, 16.0f, -120.0f, 2);
		AddNoise(b, 0.0f, 0.08f, volume * 0.5f, 40.0f, 0.35f);
		return FromSamples(b, "procedural:thud");
	}

	static std::shared_ptr<AudioData> Whoosh(float duration = 0.35f, float volume = 0.5f) {
		auto b = Buffer(duration);
		AddNoise(b, 0.0f, duration, volume, 4.0f, 0.08f, 77u);
		return FromSamples(b, "procedural:whoosh");
	}

	static std::shared_ptr<AudioData> Crash(float volume = 0.7f) {
		auto b = Buffer(0.6f);
		AddNoise(b, 0.0f, 0.6f, volume, 7.0f, 0.5f, 99u);
		AddTone(b, 0.0f, 70.0f, 0.4f, volume * 0.8f, 9.0f, -40.0f, 3);
		return FromSamples(b, "procedural:crash");
	}

	// Seamless engine loop: harmonics of a base frequency with an integer number of cycles in 0.5 s.
	// Pitch (frequency ratio) is driven by RPM at runtime.
	static std::shared_ptr<AudioData> EngineLoop() {
		const float seconds = 0.5f;
		auto b = Buffer(seconds);
		const float base = 60.0f; // 30 cycles per loop
		for(size_t i = 0; i < b.size(); ++i) {
			const float t = static_cast<float>(i) / Rate;
			float v = 0.0f;
			v += 0.50f * std::sin(kTwoPi * base * t);
			v += 0.32f * std::sin(kTwoPi * base * 2.0f * t + 0.4f);
			v += 0.22f * std::sin(kTwoPi * base * 3.0f * t + 1.1f);
			v += 0.12f * std::sin(kTwoPi * base * 4.0f * t + 2.0f);
			v += 0.08f * std::sin(kTwoPi * base * 6.0f * t);
			// firing pulse: 4 pulses per base cycle
			const float pulse = 0.5f + 0.5f * std::sin(kTwoPi * base * 0.5f * t);
			b[i] = v * (0.6f + 0.4f * pulse) * 0.42f;
		}
		return FromSamples(b, "procedural:engine");
	}

	// Seamless tire screech loop (band-limited noise around ~1.4 kHz).
	static std::shared_ptr<AudioData> ScreechLoop() {
		auto b = Buffer(0.5f);
		DemoRng rng(4242u);
		float a = 0.0f, c = 0.0f;
		for(size_t i = 0; i < b.size(); ++i) {
			const float t = static_cast<float>(i) / Rate;
			a += (rng.Range(-1.0f, 1.0f) - a) * 0.6f;
			c += (a - c) * 0.25f;
			b[i] = (a - c) * 0.6f * (0.8f + 0.2f * std::sin(kTwoPi * 14.0f * t)) +
				0.15f * std::sin(kTwoPi * 1400.0f * t);
		}
		// fade the loop seam (first / last 10 ms)
		const size_t fade = Rate / 100;
		for(size_t i = 0; i < fade; ++i) {
			const float w = static_cast<float>(i) / fade;
			b[i] *= w;
			b[b.size() - 1 - i] *= w;
		}
		return FromSamples(b, "procedural:screech");
	}

	// Soft ambient pad loop (2 s), used under menus and the neon arena.
	static std::shared_ptr<AudioData> PadLoop(float root = 110.0f) {
		const float seconds = 4.0f;
		auto b = Buffer(seconds);
		const float ratios[] = {1.0f, 1.5f, 2.0f, 2.5198f, 3.0f};
		for(size_t i = 0; i < b.size(); ++i) {
			const float t = static_cast<float>(i) / Rate;
			float v = 0.0f;
			for(int k = 0; k < 5; ++k) {
				const float f = std::round(root * ratios[k] * seconds) / seconds; // whole cycles per loop
				v += std::sin(kTwoPi * f * t) * (0.3f / (1.0f + k * 0.6f));
			}
			const float swell = 0.65f + 0.35f * std::sin(kTwoPi * t / seconds);
			b[i] = v * swell * 0.5f;
		}
		return FromSamples(b, "procedural:pad");
	}
};

//--------------------------------------------------------------------------------------------
// Audio channels: AudioComponent entities named "<prefix>NN" in the scene, used round robin.
//--------------------------------------------------------------------------------------------
class DemoAudio {
public:
	void Bind(SceneContext* context, std::string_view prefix = "Sfx ") {
		m_context = context;
		m_channels.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, prefix)) {
			m_channels.push_back(ComponentRef<AudioComponent>(ref));
		}
		m_next = 0;
	}

	AudioContext* Context() const {
		return m_context && m_context->manager ? m_context->manager->audio : nullptr;
	}

	std::shared_ptr<AudioData> Load(const char* path) const {
		if(!m_context || !m_context->manager || !m_context->manager->resource) return {};
		return m_context->manager->resource->Load<AudioData>(path);
	}

	void Play(const std::shared_ptr<AudioData>& data, float volume = 1.0f, float pitch = 1.0f) {
		AudioContext* audio = Context();
		if(!audio || !data || m_channels.empty()) return;
		for(size_t tries = 0; tries < m_channels.size(); ++tries) {
			AudioComponent* channel = m_channels[m_next % m_channels.size()].TryGet();
			++m_next;
			if(!channel) continue;
			channel->Loop = false;
			channel->m_AudioData = data;
			channel->isInitialized = true;
			channel->Volume = volume;
			channel->Pitch = pitch;
			channel->Play(audio);
			return;
		}
	}

	// A dedicated looping channel (engine, music) found by exact name.
	static void StartLoop(SceneContext* context, const ComponentRef<AudioComponent>& ref,
		const std::shared_ptr<AudioData>& data, float volume, float pitch = 1.0f) {
		AudioComponent* channel = ref.TryGet();
		AudioContext* audio = context && context->manager ? context->manager->audio : nullptr;
		if(!channel || !audio || !data) return;
		channel->Loop = true;
		channel->m_AudioData = data;
		channel->isInitialized = true;
		channel->Volume = volume;
		channel->Pitch = pitch;
		channel->Play(audio);
	}
	static void SetLoop(const ComponentRef<AudioComponent>& ref, float volume, float pitch) {
		if(AudioComponent* channel = ref.TryGet()) {
			channel->Volume = volume;
			if(channel->m_SourceVoice) channel->m_SourceVoice->SetVolume((std::max)(0.0f, volume));
			channel->SetPitch(pitch);
		}
	}
	static void StopLoop(const ComponentRef<AudioComponent>& ref) {
		if(AudioComponent* channel = ref.TryGet()) channel->Stop();
	}

private:
	SceneContext* m_context = nullptr;
	std::vector<ComponentRef<AudioComponent>> m_channels;
	size_t m_next = 0;
};

//--------------------------------------------------------------------------------------------
// Effekseer pool: EffectComponent entities named "<prefix>NN" (PlayOnStart false, Loop false).
//--------------------------------------------------------------------------------------------
class DemoEffectPool {
public:
	void Bind(SceneContext* context, std::string_view prefix) {
		m_context = context;
		m_items.clear();
		for(const EntityRef& ref : DemoScene::FindByPrefix(context, prefix)) {
			m_items.push_back({ComponentRef<TransformComponent>(ref), ComponentRef<EffectComponent>(ref)});
		}
		m_next = 0;
	}
	size_t Size() const { return m_items.size(); }

	bool Spawn(const Vector3& position, float scale = -1.0f) {
		if(m_items.empty() || !m_context || !m_context->manager || !m_context->manager->graphics) return false;
		Item& item = m_items[m_next % m_items.size()];
		++m_next;
		TransformComponent* transform = item.transform.TryGet();
		EffectComponent* effect = item.effect.TryGet();
		if(!transform || !effect) return false;
		transform->position = position;
		if(scale > 0.0f) transform->scale = Vector3(scale, scale, scale);
		effect->Stop(m_context);
		return effect->Play(m_context);
	}

private:
	struct Item {
		ComponentRef<TransformComponent> transform;
		ComponentRef<EffectComponent> effect;
	};
	SceneContext* m_context = nullptr;
	std::vector<Item> m_items;
	size_t m_next = 0;
};

//--------------------------------------------------------------------------------------------
// Runtime HUD helpers on top of MiniGameRuntimeUi (1280x720 logical, D2D overlay in the player view).
//--------------------------------------------------------------------------------------------
using MiniGameCollection::Runtime::MiniGameRuntimeUi;

inline D2D1::ColorF Rgba(float r, float g, float b, float a = 1.0f) { return D2D1::ColorF(r, g, b, a); }

class DemoHud {
public:
	explicit DemoHud(SceneContext* context) : ui(context) {}

	MiniGameRuntimeUi ui;

	float W() const { return ui.Width(); }
	float H() const { return ui.Height(); }

	static float TextWidth(std::string_view text, float size) {
		float units = 0.0f;
		// Rough per-glyph advances of the runtime UI's proportional font (no text measuring API there):
		// narrow punctuation and spaces must not count as a full digit or right-aligned columns drift.
		for(unsigned char c : text) {
			if(c > 0x7f) units += 0.33f; // UTF-8 bytes; a CJK glyph (3 bytes) ~ 1 em
			else if(c == ' ' || c == '.' || c == ',' || c == ':' || c == ';' || c == '!' || c == '\'' || c == '|') units += 0.37f;
			else if(c == '/' || c == '-' || c == '(' || c == ')' || c == '[' || c == ']') units += 0.40f;
			else if(c == 'I' || c == 'i' || c == 'l' || c == 'j' || c == 'f' || c == 't' || c == 'r') units += 0.30f;
			else if(c == 'M' || c == 'W' || c == 'm' || c == 'w') units += 0.84f;
			else if(c >= 'A' && c <= 'Z') units += 0.66f;
			else if(c >= 'a' && c <= 'z') units += 0.55f;
			else units += 0.62f; // digits and the rest
		}
		return units * size;
	}

	void Panel(float x, float y, float w, float h, D2D1::ColorF color = Rgba(0.02f, 0.03f, 0.06f, 0.78f)) const {
		ui.FillPanel(x, y, w, h, color);
	}
	// Panel with a colored accent strip on the left.
	void AccentPanel(float x, float y, float w, float h, D2D1::ColorF accent,
		D2D1::ColorF color = Rgba(0.02f, 0.03f, 0.06f, 0.78f)) const {
		ui.FillPanel(x, y, w, h, color);
		ui.FillPanel(x, y, 4.0f, h, accent);
	}
	void Text(std::string_view text, float x, float y, float size, D2D1::ColorF color = Rgba(0.94f, 0.96f, 1.0f)) const {
		ui.DrawText(text, x, y, size, color, true);
	}
	void TextRight(std::string_view text, float rightX, float y, float size,
		D2D1::ColorF color = Rgba(0.94f, 0.96f, 1.0f)) const {
		ui.DrawText(text, rightX - TextWidth(text, size), y, size, color, true);
	}
	void TextCenter(std::string_view text, float centerX, float y, float size,
		D2D1::ColorF color = Rgba(0.94f, 0.96f, 1.0f)) const {
		ui.DrawText(text, centerX - TextWidth(text, size) * 0.5f, y, size, color, true);
	}
	void Bar(float x, float y, float w, float h, float fraction, D2D1::ColorF fill,
		D2D1::ColorF back = Rgba(1.0f, 1.0f, 1.0f, 0.12f)) const {
		ui.FillPanel(x, y, w, h, back);
		const float f = Clamp01(fraction);
		if(f > 0.0f) ui.FillPanel(x, y, w * f, h, fill);
	}
	void Dot(float cx, float cy, float size, D2D1::ColorF color) const {
		ui.FillPanel(cx - size * 0.5f, cy - size * 0.5f, size, size, color);
	}
	// Full-screen dim layer + centered card used by title / result screens.
	void Card(float w, float h, D2D1::ColorF accent, float dim = 0.45f) const {
		ui.FillPanel(0.0f, 0.0f, W(), H(), Rgba(0.0f, 0.0f, 0.02f, dim));
		const float x = (W() - w) * 0.5f;
		const float y = (H() - h) * 0.5f;
		ui.FillPanel(x, y, w, h, Rgba(0.015f, 0.02f, 0.045f, 0.9f));
		ui.FillPanel(x, y, w, 5.0f, accent);
		ui.FillPanel(x, y + h - 3.0f, w, 3.0f, Rgba(accent.r, accent.g, accent.b, 0.5f));
	}
	float CardX(float w) const { return (W() - w) * 0.5f; }
	float CardY(float h) const { return (H() - h) * 0.5f; }

	// Big countdown number / GO with a scale pulse driven by the beat fraction (0..1).
	void Countdown(int beat, float beatFraction, D2D1::ColorF color) const {
		const char* text = beat >= 3 ? "3" : beat == 2 ? "2" : beat == 1 ? "1" : "GO!";
		const float size = 150.0f * (1.25f - 0.25f * Clamp01(beatFraction * 3.0f));
		const float alpha = beat == 0 ? Clamp01(1.0f - beatFraction) : 1.0f;
		TextCenter(text, W() * 0.5f, H() * 0.5f - size * 0.62f, size, Rgba(color.r, color.g, color.b, alpha));
	}
};

//--------------------------------------------------------------------------------------------
// Base class for the demo game managers: input actions (ISSUE-058), sampled once per frame and
// latched for FixedUpdate, so presses are never lost when several (or zero) fixed steps run.
//
// The actions come from the project's Asset/Input/<Game>.inputactions (loaded by the engine at
// start, rebindable) or, when the project has none, from the defaults in DemoInputActions.h.
// Names are "Map/Action". The verification autopilots feed their decisions through the same
// actions with Drive*(), which writes the action for this step and reads it back into the latch.
//--------------------------------------------------------------------------------------------
class DemoGameBase : public CustomScriptComponent {
public:
	explicit DemoGameBase(std::string name) : CustomScriptComponent(std::move(name)) {}

protected:
	// Call from OnStart: makes sure the maps exist, then tracks the listed actions.
	void UseActions(std::initializer_list<std::string_view> maps, const char* defaultAssetYaml,
		std::initializer_list<const char*> actions) {
		EnsureActionMaps(maps, defaultAssetYaml);
		m_tracked.clear();
		for(const char* action : actions) m_tracked.push_back(Tracked{ action });
	}

	// Call from OnUpdate. While the pause menu holds the time (dt = 0) the keys belong to the menu.
	void SampleActions(float dt) {
		if(dt <= 0.0f) {
			for(Tracked& tracked : m_tracked) { tracked.pressed = tracked.held = false; tracked.value = {}; }
			return;
		}
		const input::InputActionSystem* actions = Actions();
		for(Tracked& tracked : m_tracked) {
			if(!actions) { tracked.held = false; tracked.value = {}; continue; }
			const input::ActionState state = actions->State(tracked.name);
			if(state.pressed) tracked.pressed = true;
			tracked.held = state.held;
			tracked.value = state.value;
		}
	}

	bool Held(std::string_view action) const {
		const Tracked* tracked = Find(action);
		return tracked && tracked->held;
	}
	// Button / Value actions: the value (keys read 1.0, triggers and sticks analog).
	float Value(std::string_view action) const {
		const Tracked* tracked = Find(action);
		return tracked ? tracked->value.x : 0.0f;
	}
	input::Value2 Vector(std::string_view action) const {
		const Tracked* tracked = Find(action);
		return tracked ? tracked->value : input::Value2{};
	}
	// Consumes a latched press (FixedUpdate side).
	bool Pressed(std::string_view action) {
		Tracked* tracked = Find(action);
		if(!tracked || !tracked->pressed) return false;
		tracked->pressed = false;
		return true;
	}
	void ClearPresses() { for(Tracked& tracked : m_tracked) tracked.pressed = false; }

	// Autopilot: the decision for this step goes into the action, and the game reads it back
	// exactly like a player's input.
	void DriveButton(std::string_view action, bool held, bool pressed) {
		if(input::InputActionSystem* actions = Actions()) actions->Drive(action, held, pressed);
		Resample(action);
	}
	void DriveValue(std::string_view action, float value) {
		if(input::InputActionSystem* actions = Actions()) actions->Drive(action, input::Value2{ value, 0.0f }, false);
		Resample(action);
	}
	void DriveVector(std::string_view action, float x, float y) {
		if(input::InputActionSystem* actions = Actions()) actions->Drive(action, input::Value2{ x, y }, false);
		Resample(action);
	}

	// Help text: "{Map/Action}" becomes the key or button assigned now (Controls screen).
	std::string Prompt(std::string_view text) const {
		const input::InputActionSystem* actions = Actions();
		return actions ? actions->FillPrompts(text) : std::string(text);
	}

	SceneContext* Scene() const { return m_ref.GetScene(); }

private:
	struct Tracked {
		std::string name;
		bool held = false;
		bool pressed = false;
		input::Value2 value;
	};

	Tracked* Find(std::string_view action) {
		for(Tracked& tracked : m_tracked) if(tracked.name == action) return &tracked;
		return nullptr;
	}
	const Tracked* Find(std::string_view action) const {
		for(const Tracked& tracked : m_tracked) if(tracked.name == action) return &tracked;
		return nullptr;
	}
	void Resample(std::string_view action) {
		Tracked* tracked = Find(action);
		const input::InputActionSystem* actions = Actions();
		if(!tracked || !actions) return;
		// The driven value replaces whatever was latched: the autopilot owns the action for this step.
		const input::ActionState state = actions->State(action);
		tracked->pressed = state.pressed;
		tracked->held = state.held;
		tracked->value = state.value;
	}

	std::vector<Tracked> m_tracked;
};

} // namespace DemoGames
