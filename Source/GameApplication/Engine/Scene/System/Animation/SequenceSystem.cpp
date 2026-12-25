#include "SequenceSystem.h"

#include <cmath>
#include <string>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "DebugTools/debugSystem.h"
#include "Editor/Command/CommandManager.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/EffectComponent.h"
#include "Scene/Component/EntityStateComponents.h"
#include "Scene/Component/LightComponent.h"
#include "Scene/Component/UIComponents.h"
#include "Scene/Component/audioComponent.h"
#include "Scene/Component/cameraComponent.h"
#include "Scene/Component/entityNameComponent.h"
#include "Scene/Component/materialComponent.h"
#include "Scene/Component/sequenceComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Registry/componentRegistry.h"
#include "Scene/Registry/entityRegistry.h"

namespace {

constexpr float kDegrees = 57.2957795f;

Entity FindByName(ComponentRegistry& components, const std::string& name){
	for(const Entity entity : components.FindEntitiesWithComponent<NameComponent>()){
		const NameComponent* component = components.GetComponent<NameComponent>(entity);
		if(component && component->name == name) return entity;
	}
	return {};
}

Entity FindDescendant(ComponentRegistry& components, Entity parent, const std::string& name){
	const TransformComponent* transform = components.GetComponent<TransformComponent>(parent);
	if(!transform) return {};
	for(const Entity child : transform->children){
		const NameComponent* component = components.GetComponent<NameComponent>(child);
		if(component && component->name == name) return child;
		if(const Entity found = FindDescendant(components, child, name)) return found;
	}
	return {};
}

void Fire(SceneContext* context, Entity owner, const SequenceEvent& event){
	if(event.action == SequenceAction::Signal) return;
	ComponentRegistry& components = *context->component;
	const Entity target = sequence::FindTarget(context, owner, event.name);
	bool ok = false;
	if(event.action == SequenceAction::PlayAudio){
		AudioComponent* audio = target ? components.GetComponent<AudioComponent>(target) : nullptr;
		ok = audio != nullptr;
		// 音の出ない環境 (検証など) では audio が無い。
		if(audio && context->manager->audio) audio->Play(context->manager->audio);
	} else if(event.action == SequenceAction::PlayEffect){
		if(EffectComponent* effect = target ? components.GetComponent<EffectComponent>(target) : nullptr){
			effect->Stop(context);
			effect->Play(context);
			ok = true;
		}
	} else if(SequenceComponent* other = target ? components.GetComponent<SequenceComponent>(target) : nullptr){
		other->Rewind();
		other->Play();
		ok = true;
	}
	if(!ok && context->manager->debug){
		context->manager->debug->LOG_WARNING("Sequence: '" + event.name + "' cannot be started (" + sequence::kActionNames[static_cast<int>(event.action)] + ")");
	}
}

} // namespace

namespace sequence {

Entity FindTarget(SceneContext* context, Entity owner, const std::string& target){
	if(target.empty()) return owner;
	const Entity child = FindDescendant(*context->component, owner, target);
	return child ? child : FindByName(*context->component, target);
}

// 値の読み書きは同じ場所を指すので 1 か所にまとめる。access(float& value, float scale): 保存値 = 部品の値 * scale。
template<typename Access>
static bool Visit(SceneContext* context, Entity entity, SequenceProperty property, Access&& access){
	ComponentRegistry& components = *context->component;
	switch(property){
	case SequenceProperty::Position:
	case SequenceProperty::Scale: {
		TransformComponent* transform = components.GetComponent<TransformComponent>(entity);
		if(!transform) return false;
		Vector3& value = property == SequenceProperty::Position ? transform->position : transform->scale;
		access(0, value.x); access(1, value.y); access(2, value.z);
		return true;
	}
	case SequenceProperty::CameraFov: {
		CameraComponent* camera = components.GetComponent<CameraComponent>(entity);
		if(camera) access(0, camera->FOV);
		return camera != nullptr;
	}
	case SequenceProperty::LightColor: {
		LightComponent* light = components.GetComponent<LightComponent>(entity);
		if(light){ access(0, light->light.Diffuse.x); access(1, light->light.Diffuse.y); access(2, light->light.Diffuse.z); }
		return light != nullptr;
	}
	case SequenceProperty::MaterialColor:
	case SequenceProperty::Emissive: {
		MaterialComponent* material = components.GetComponent<MaterialComponent>(entity);
		if(!material) return false;
		if(property == SequenceProperty::Emissive) access(0, material->Material.EmissiveIntensity);
		else{
			auto& color = material->Material.BaseColor;
			access(0, color.x); access(1, color.y); access(2, color.z); access(3, color.w);
		}
		return true;
	}
	case SequenceProperty::UIPosition: {
		UIRectComponent* rect = components.GetComponent<UIRectComponent>(entity);
		if(rect){ access(0, rect->rect.anchoredPosition.x); access(1, rect->rect.anchoredPosition.y); }
		return rect != nullptr;
	}
	case SequenceProperty::UIColor: {
		UIImageComponent* image = components.GetComponent<UIImageComponent>(entity);
		UITextComponent* text = image ? nullptr : components.GetComponent<UITextComponent>(entity);
		if(!image && !text) return false;
		ui::Color& color = image ? image->color : text->color;
		access(0, color.r); access(1, color.g); access(2, color.b); access(3, color.a);
		return true;
	}
	default: return false;
	}
}

bool ReadProperty(SceneContext* context, Entity entity, SequenceProperty property, Value& out){
	if(!context || !context->component || !entity || !context->entity->IsAlive(entity)) return false;
	out = {};
	if(property == SequenceProperty::Rotation){
		const TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
		if(!transform) return false;
		const Vector3 euler = transform->GetRotationEuler();
		out = { euler.x * kDegrees, euler.y * kDegrees, euler.z * kDegrees, 0.0f };
		return true;
	}
	if(property == SequenceProperty::Volume){
		const AudioComponent* audio = context->component->GetComponent<AudioComponent>(entity);
		if(audio) out[0] = audio->Volume;
		return audio != nullptr;
	}
	return Visit(context, entity, property, [&](int i, float& value){ out[i] = value; });
}

bool WriteProperty(SceneContext* context, Entity entity, SequenceProperty property, const Value& value){
	if(!context || !context->component || !entity || !context->entity->IsAlive(entity)) return false;
	if(property == SequenceProperty::Rotation){
		TransformComponent* transform = context->component->GetComponent<TransformComponent>(entity);
		if(transform) transform->SetRotationEuler(Vector3(value[0] / kDegrees, value[1] / kDegrees, value[2] / kDegrees));
		return transform != nullptr;
	}
	if(property == SequenceProperty::Volume){
		AudioComponent* audio = context->component->GetComponent<AudioComponent>(entity);
		if(audio) audio->SetVolume(value[0]);
		return audio != nullptr;
	}
	return Visit(context, entity, property, [&](int i, float& target){ target = value[i]; });
}

Value Resolve(const SequenceTrack& track, float time){
	Value value = Evaluate(track.keys, time);
	if(track.relative) for(size_t i = 0; i < value.size(); ++i) value[i] = IsAdditive(track.property) ? track.base[i] + value[i] : track.base[i] * value[i];
	return value;
}

} // namespace sequence

void SequenceSystem::RegisterTasks(SystemScheduleBuilder& builder){
	// どの Entity の何を書くかは Scene 次第なので、他の処理と並べない。Script (Default) の後に動かす。
	builder.AddTask("SequenceSystem.Update", SystemTaskDomain::Frame, SystemPhase::Late, 0,
		[this](const SystemTaskContext& context){ Update(context.deltaTime); });
	builder.AddTask("SequenceSystem.Preview", SystemTaskDomain::Editor, SystemPhase::Latest, 0, [](const SystemTaskContext&){
		sequence::preview::Active();   // Inspector が閉じられていれば、ここで元へ戻る
	});
}

void SequenceSystem::Update(float deltaTime){
	for(auto& [name, scene] : m_context->sceneManager->GetActiveScenes()){
		(void)name;
		SceneContext* context = scene ? scene->GetSceneContext() : nullptr;
		if(!context || !context->component) continue;
		ComponentRegistry& components = *context->component;
		for(const Entity entity : components.FindEntitiesWithComponent<SequenceComponent>()){
			SequenceComponent* sequence = components.GetComponent<SequenceComponent>(entity);
			if(!sequence || components.HasComponent<DisabledComponent>(entity)) continue;
			sequence->signals.clear();
			for(SequenceTrack& track : sequence->tracks){
				if(track.captured && context->entity->IsAlive(track.entity)) continue;
				track.entity = sequence::FindTarget(context, entity, track.target);
				track.captured = sequence::ReadProperty(context, track.entity, track.property, track.base);
			}

			if(!sequence->started){
				sequence->started = true;
				if(const TransformComponent* transform = components.GetComponent<TransformComponent>(entity)){
					const Vector3 position = transform->GetWorldPosition(&components);
					sequence->origin[0] = position.x;
					sequence->origin[1] = position.y;
					sequence->origin[2] = position.z;
				}
				if(sequence->playOnStart && sequence->nearEntity.empty()) sequence->clock.playing = true;
			}
			const float length = sequence->Length();
			if(!sequence->nearEntity.empty()){
				const Entity visitor = FindByName(components, sequence->nearEntity);
				if(const TransformComponent* transform = visitor ? components.GetComponent<TransformComponent>(visitor) : nullptr){
					const Vector3 position = transform->GetWorldPosition(&components);
					const float distance = std::hypot(position.x - sequence->origin[0], position.y - sequence->origin[1], position.z - sequence->origin[2]);
					sequence::Clock& clock = sequence->clock;
					if(distance <= sequence->nearDistance){
						if(sequence->wrap != sequence::Wrap::Once) clock.playing = true;
						else if(clock.time < length || clock.fresh){ clock.direction = 1.0f; clock.playing = true; }
					} else if(sequence->reverseWhenAway){
						if(sequence->wrap != sequence::Wrap::Once) clock.playing = false;
						else if(clock.time > 0.0f){ clock.direction = -1.0f; clock.playing = true; }
					}
				}
			}

			if(!sequence->clock.playing && !sequence->applyOnce) continue;
			sequence->applyOnce = false;
			std::vector<float> times;
			for(const SequenceEvent& event : sequence->events) times.push_back(event.time);
			std::vector<uint32_t> passed;
			sequence::Advance(sequence->clock, deltaTime * sequence->speed, length, sequence->wrap, times,
				[&](size_t index){ passed.push_back(static_cast<uint32_t>(index)); });
			for(const SequenceTrack& track : sequence->tracks){
				if(track.captured && !track.keys.empty()) sequence::WriteProperty(context, track.entity, track.property, sequence::Resolve(track, sequence->clock.time));
			}
			sequence->signals = std::move(passed);
			for(const uint32_t index : sequence->signals) Fire(context, entity, sequence->events[index]);
		}
	}
}

namespace sequence::preview {
namespace {
struct Saved { Entity entity; SequenceProperty property; Value value, shown; };
SceneContext* g_context = nullptr;
std::vector<Saved> g_saved;
int g_frame = 0;

// 下見で動かしている値を利用者が変えたか。その操作は Record で Key になるか、下見の終わりに消えるので、
// 履歴には残さない (残すと、後の Undo が下見の姿を Scene へ書き込む)。
bool TookEdit(){
	if(!g_context) return false;
	bool edited = false;
	for(Saved& saved : g_saved){
		Value now;
		if(!ReadProperty(g_context, saved.entity, saved.property, now) || now == saved.shown) continue;
		saved.shown = now;
		edited = true;
	}
	return edited;
}
}

void Show(SceneContext* context, Entity owner, SequenceComponent& component, float time){
	if(!context) return;
	End();
	g_context = context;
	KeepAlive();
	for(SequenceTrack track : component.tracks){
		track.entity = FindTarget(context, owner, track.target);
		if(track.keys.empty() || !ReadProperty(context, track.entity, track.property, track.base)) continue;
		g_saved.push_back({ track.entity, track.property, track.base, {} });
		WriteProperty(context, track.entity, track.property, Resolve(track, time));
	}
	// 書いた値ではなく読み直した値と比べる (角度は往復で少し変わる)。
	for(Saved& saved : g_saved) ReadProperty(context, saved.entity, saved.property, saved.shown);
	CommandManager::IsTemporaryEdit = &TookEdit;
	CommandManager::EndTemporary = &End;
}

void KeepAlive(){ g_frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0; }

void End(){
	if(!g_context) return;
	SceneContext* context = g_context;
	g_context = nullptr;
	// 同じ値を 2 つの Track が動かしていても、最初に覚えた値で終わる。
	for(auto saved = g_saved.rbegin(); saved != g_saved.rend(); ++saved) WriteProperty(context, saved->entity, saved->property, saved->value);
	g_saved.clear();
}

bool Active(){
	if(g_context && ImGui::GetCurrentContext() && ImGui::GetFrameCount() > g_frame + 2) End();
	return g_context != nullptr;
}
} // namespace sequence::preview
