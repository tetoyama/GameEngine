// =======================================================================
// 
// EffectComponent.h
// 
// =======================================================================
#pragma once

#include "Scene/Schema/ComponentSchema.h"
#include "Interface/IComponent.h"
#include "Backends/YAMLConverters.h"
#include "Resources/resourceService.h"
#include "sceneManager.h"
#include <memory>
#include <string>

#include "scene.h"

#include "Resources/Data/effectData.h"
#include <Effekseer.h>
#include <mutex>
#include "Graphics/renderEffectSystem.h"

// Effekseer エフェクトの再生を管理するコンポーネント
// EffectSystem によって毎フレーム Update が呼ばれ、
// PlayOnStart=true の場合はシーン再生開始時に自動再生する
class EffectComponent: public IComponent {
public:
	// --------------------
	// Resource（リソース）
	// --------------------
	std::shared_ptr<EffectData> m_EffectData;  // ロード済みエフェクトデータ
	std::string FilePath;                       // エフェクトファイルのパス（YAML 保存用）

	// --------------------
	// Playback settings（再生設定）
	// --------------------
	bool Loop = false;        // ループ再生するか
	bool PlayOnStart = false; // シーン再生開始時に自動再生するか
	float Volume = 1.0f;      // エフェクトの音量

	float TimeScale = 1.0f;    // 再生速度倍率（1.0 = 通常速度）
	float MaxPlayTime = 0.0f;  // 最大再生時間（秒、0.0 = 無制限）

	// --------------------
	// Culling（カリング）
	// --------------------
	// Transform位置を中心とする境界球の半径（m、Scaleの最大成分を掛ける）。0以下ならCullingしない。
	float CullRadius = 10.0f;
	// どのViewにも映っていない間は更新を止める（再び映ると続きから再生）。falseなら常に更新する。
	bool PauseWhenOffscreen = true;

	// --------------------
	// Runtime state（実行時状態）
	// --------------------
	bool Playing = false;         // 現在再生中かどうか
	float CurrentPlayTime = 0.0f; // 現在の再生経過時間（秒）

	Effekseer::Handle m_Handle = -1; // Effekseer 再生ハンドル（-1 = 未再生）
	Effekseer::Handle m_WorldHandle = -1; // m_Handle と同じなら、位置を発生元だけに反映している（EffectSystem が使う）

	// --------------------
	// Serialize（シリアライズ）
	// --------------------
	YAML::Node encode() override{
		YAML::Node node;
		node["FilePath"] = FilePath;
		node["Loop"] = Loop;
		node["Volume"] = Volume;
		node["PlayOnStart"] = PlayOnStart;
		node["TimeScale"] = TimeScale;
		node["MaxPlayTime"] = MaxPlayTime;
		node["CullRadius"] = CullRadius;
		node["PauseWhenOffscreen"] = PauseWhenOffscreen;
		return node;
	}

	bool decode(SceneContext*, const YAML::Node& node) override{
		if(!node.IsMap()) return false;
		if(node["FilePath"])     FilePath = node["FilePath"].as<std::string>();
		if(node["Loop"])         Loop = node["Loop"].as<bool>();
		if(node["Volume"])       Volume = node["Volume"].as<float>();
		if(node["PlayOnStart"])  PlayOnStart = node["PlayOnStart"].as<bool>();
		if(node["TimeScale"])    TimeScale = node["TimeScale"].as<float>();
		if(node["MaxPlayTime"])  MaxPlayTime = node["MaxPlayTime"].as<float>();
		if(node["CullRadius"])   CullRadius = node["CullRadius"].as<float>();
		if(node["PauseWhenOffscreen"]) PauseWhenOffscreen = node["PauseWhenOffscreen"].as<bool>();
		return true;
	}

	// --------------------
	// Inspector
	// --------------------
	void inspector(SceneContext* context) override{
		ImGui::PushID(this);

		char buffer[256]{};
		strncpy_s(buffer, sizeof(buffer), FilePath.c_str(), _TRUNCATE);

		ImGui::Text("Effect");
		ImGui::SameLine(100);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 24.0f);
		if(ImGui::InputText("##EffectPath", buffer, sizeof(buffer))){
			FilePath = buffer;
		}
		ImGui::PopItemWidth();
		if(ImGui::BeginDragDropTarget()){
			if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")){
				FilePath = (const char*)payload->Data;
				m_EffectData = context->manager->resource->Load<EffectData>(FilePath);
			}
			ImGui::EndDragDropTarget();
		}
		ImGui::SameLine();
		if(ImGui::SmallButton("x")){
			FilePath.clear();
			m_EffectData.reset();
		}



		ImGui::UndoCheckbox("Loop", &Loop);
		ImGui::SameLine();
		ImGui::UndoCheckbox("Play On Start", &PlayOnStart);

		ImGui::Separator();

		ImGui::UndoSliderFloat("Time Scale", &TimeScale, 0.0f, 3.0f);
		ImGui::UndoDragFloat("Max Play Time (sec)", &MaxPlayTime,0.01f, 0.0f, 0.0f);
		ImGui::UndoDragFloat("Cull Radius (m)", &CullRadius, 0.1f, 0.0f, 0.0f);
		ImGui::UndoCheckbox("Pause When Offscreen", &PauseWhenOffscreen);

		if(ImGui::UndoSliderFloat("Current Time", &CurrentPlayTime,0.0f,MaxPlayTime)){
			SeekForEditor(context, CurrentPlayTime);
		}

		ImGui::PopID();
	}

	// --------------------
	// Play
	// --------------------
	bool Play(SceneContext* sceneContext){
		if(!m_EffectData && !FilePath.empty()){
			m_EffectData = sceneContext->manager->resource->Load<EffectData>(FilePath);
		}

		if(!m_EffectData || !sceneContext->manager->graphics)
			return false;

		if(Playing)
			return false;

		RenderEffectSystem* effects = sceneContext->manager->graphics->GetEffectSystem();
		auto manager = sceneContext->manager->graphics->GetEffectManager();
		if(!effects || manager == nullptr) return false;
		std::lock_guard<std::recursive_mutex> lock(effects->Mutex());

		m_Handle = manager->Play(
			m_EffectData->effect,
			0.0f, 0.0f, 0.0f
		);

		manager->SetSpeed(m_Handle, TimeScale);

		CurrentPlayTime = 0.0f;
		Playing = true;

		return true;
	}

	// --------------------
	// Update (毎フレーム呼ぶ)
	// --------------------
	void Update(SceneContext* sceneContext, float deltaTime){
		auto manager = sceneContext->manager->graphics->GetEffectManager();
		if(manager == nullptr) return;
		std::lock_guard<std::recursive_mutex> lock(sceneContext->manager->graphics->GetEffectSystem()->Mutex());
		Tick(sceneContext, manager, deltaTime, true);
	}

	// EffectSystem から（Mutex保持中）。simulate=false は時間を進めず UpdateHandle もしない（画面外で停止中）。
	void Tick(SceneContext* sceneContext, const Effekseer::ManagerRef& manager, float deltaTime, bool simulate){
		if(!Playing){
			if(CurrentPlayTime > 0.0f){
				if(MaxPlayTime <= 0.0f || CurrentPlayTime < MaxPlayTime){
					MaxPlayTime = CurrentPlayTime;
				}
			}
			if(Loop){
				Play(sceneContext);
			}
			return;
		}

		if(!manager->Exists(m_Handle)){
			Playing = false;
			return;
		}
		if(!simulate){
			return;
		}
		manager->UpdateHandle(m_Handle, deltaTime * 60.0f);

		// 再生速度反映
		manager->SetSpeed(m_Handle, TimeScale);

		// エンジン側で時間管理
		CurrentPlayTime += deltaTime * TimeScale;

		if(MaxPlayTime > 0.0f && CurrentPlayTime >= MaxPlayTime){
			Stop(sceneContext);
		}
	}

	// --------------------
	// Stop
	// --------------------
	void Stop(SceneContext* sceneContext){
		auto manager = sceneContext->manager->graphics->GetEffectManager();
		if(manager == nullptr) return;
		std::lock_guard<std::recursive_mutex> lock(sceneContext->manager->graphics->GetEffectSystem()->Mutex());

		if(Playing && manager->Exists(m_Handle)){
			manager->StopEffect(m_Handle);
		}

		m_Handle = -1;
		Playing = false;
		CurrentPlayTime = 0.0f;
	}
	void SeekForEditor(SceneContext* ctx, float targetTimeSec){
		Stop(ctx);
		Play(ctx);

		auto manager = ctx->manager->graphics->GetEffectManager();
		if(manager == nullptr) return;
		std::lock_guard<std::recursive_mutex> lock(ctx->manager->graphics->GetEffectSystem()->Mutex());

		const float fps = 60.0f;
		const int maxStep = static_cast<int>(targetTimeSec * fps);

		for(int i = 0; i < maxStep; ++i){
			manager->UpdateHandle(m_Handle, 1.0f);
		}

		CurrentPlayTime = targetTimeSec;
	}

};

// ---- Schema (ISSUE-100) ----
// Scene YAML の形の宣言。encode / decode を変えたらここも合わせる
// (--export-schema の往復検査が記述漏れを検出する)。
inline void DescribeComponentSchema(schema::Tag<EffectComponent>, schema::ComponentDesc& desc){
	namespace sc = schema;
	desc.category = "Effects";
	desc.description = "Plays an Effekseer effect.";
	desc.Add({
		sc::AssetRef("FilePath", "effect", "Effekseer effect (.efkefc)."),
		sc::Bool("Loop"),
		sc::Float("Volume"),
		sc::Bool("PlayOnStart", "Play when the scene starts playing."),
		sc::Float("TimeScale", "Playback speed multiplier."),
		sc::Float("MaxPlayTime", "0 = unlimited.").Min(0).Units("s"),
		sc::Float("CullRadius", "Bounding sphere radius for culling (<= 0 = never culled).").Units("m"),
		sc::Bool("PauseWhenOffscreen", "Stop updating while no view sees it."),
	});
}
