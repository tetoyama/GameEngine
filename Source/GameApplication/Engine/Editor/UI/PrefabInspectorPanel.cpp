// =======================================================================
//
// PrefabInspectorPanel.cpp
//
// ISSUE-056: Inspector の Prefab 表示 (Override の太字表示、Apply / Revert、編集モードのバナー)。
//
// =======================================================================
#include "PrefabInspectorPanel.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include <ImGui/imgui.h>
#include <backends/yaml-cpp/yaml.h>

#include "Editor/editorService.h"
#include "Editor/UI/ModernImGui/ModernImGui.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"
#include "Scene/Component/PrefabComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/Prefab/PrefabSystem.h"
#include "DebugTools/DebugSystem.h"

namespace PrefabInspectorPanel {
namespace {

// Override の計算は全メンバーの Component を encode するので、毎フレームはやらない。
constexpr int kRefreshInterval = 10;

EntityOverrides g_cache;
int g_cacheFrame = -1000;
bool g_dirty = true;

std::string ShortValue(const YAML::Node& value){
	if(!value) return "(none)";
	std::string text;
	if(value.IsScalar()){
		text = value.Scalar();
	} else {
		YAML::Emitter emitter;
		emitter.SetMapFormat(YAML::Flow);
		emitter.SetSeqFormat(YAML::Flow);
		emitter << value;
		text = emitter.c_str() ? emitter.c_str() : "";
	}
	constexpr size_t kMax = 48;
	if(text.size() > kMax) text = text.substr(0, kMax - 3) + "...";
	return text;
}

void Report(EditorService* editor, bool ok, const std::string& what, const std::string& error){
	if(!editor || !editor->debugLogSystem) return;
	if(ok){
		editor->debugLogSystem->LOG_INFO(("Prefab: " + what).c_str());
	} else {
		editor->debugLogSystem->LOG_ERROR(("Prefab: " + what + " に失敗しました: " + error).c_str());
	}
}

const char* FileNameOf(const std::string& path, std::string& storage){
	storage = std::filesystem::path(path).filename().string();
	return storage.c_str();
}

void Rebuild(SceneContext* context, Entity entity){
	EntityOverrides state;
	state.context = context;
	state.entity = entity;
	if(!context || !context->component || !entity){
		g_cache = std::move(state);
		return;
	}
	const Entity root = PrefabSystem::FindInstanceRoot(context, entity);
	if(!root){
		g_cache = std::move(state);
		return;
	}
	const PrefabComponent* instance = context->component->GetComponent<PrefabComponent>(root);
	if(!instance){
		g_cache = std::move(state);
		return;
	}
	state.root = root;
	state.isRoot = root == entity;
	state.sourcePath = instance->filePath;
	const bool member = state.isRoot || PrefabSystem::IsMemberOf(context, root, entity);
	state.added = !member;
	state.active = true;

	if(instance->unresolved && instance->unresolved.IsMap()){
		state.error = "ソース Prefab が見つかりません (Override は保存時にそのまま残ります)";
		g_cache = std::move(state);
		return;
	}
	std::string error;
	auto baseline = PrefabSystem::GetExpanded(context, instance->filePath, &error);
	if(!baseline){
		state.error = error.empty() ? "ソース Prefab を読めません" : error;
		g_cache = std::move(state);
		return;
	}
	const prefab::Overrides all = prefab::Diff(*baseline, PrefabSystem::CaptureInstance(context, root, *baseline));
	state.totalCount = all.Count();
	if(member){
		state.id = PrefabSystem::InstanceId(context, root, entity, *baseline);
		if(!state.id.empty()) state.overrides = all.ForTarget(state.id);
	}
	g_cache = std::move(state);
}

prefab::Overrides OnlyModification(const EntityOverrides& state, const prefab::Modification& modification){
	(void)state;
	prefab::Overrides result;
	result.modifications.push_back(modification);
	return result;
}

prefab::Overrides ComponentOverrides(const EntityOverrides& state, const std::string& componentName){
	prefab::Overrides result;
	for(const prefab::Modification& m : state.overrides.modifications){
		if(m.component == componentName) result.modifications.push_back(m);
	}
	for(const prefab::AddedComponent& a : state.overrides.addedComponents){
		if(a.data["Component"] && a.data["Component"].as<std::string>() == componentName) result.addedComponents.push_back(a);
	}
	return result;
}

// Component のセクションを描いている途中で Component を消すと Inspector が持つ ComponentView が無効になるので、
// プロパティ単位の Apply / Revert は次の Query (次のフレーム) の先頭で実行する。
std::function<void()> g_pending;

void DoApply(EditorService* editor, const EntityOverrides& state, const prefab::Overrides& overrides, const std::string& what){
	SceneContext* context = state.context;
	const Entity root = state.root;
	g_pending = [editor, context, root, overrides, what](){
		std::string error;
		const bool ok = PrefabSystem::ApplyOverrides(context, root, overrides, &error);
		Report(editor, ok, what + " を Apply", error);
	};
	g_dirty = true;
}

void DoRevert(EditorService* editor, const EntityOverrides& state, const prefab::Overrides& overrides, const std::string& what){
	SceneContext* context = state.context;
	const Entity root = state.root;
	g_pending = [editor, context, root, overrides, what](){
		std::string error;
		const bool ok = PrefabSystem::RevertOverrides(context, root, overrides, &error);
		Report(editor, ok, what + " を Revert", error);
	};
	g_dirty = true;
}

// Override の行の左端に付けるアクセントの縦線。
void AccentBar(float height){
	const MImGui::Theme& theme = MImGui::GetTheme();
	const ImVec2 position = ImGui::GetCursorScreenPos();
	ImGui::GetWindowDrawList()->AddRectFilled(
		ImVec2(position.x - 6.0f, position.y),
		ImVec2(position.x - 4.0f, position.y + height),
		ImGui::GetColorU32(theme.accent)
	);
}

} // namespace

void BoldText(const char* text){
	if(!text) return;
	const ImVec2 position = ImGui::GetCursorScreenPos();
	ImGui::TextUnformatted(text);
	ImGui::GetWindowDrawList()->AddText(ImVec2(position.x + 1.0f, position.y), ImGui::GetColorU32(ImGuiCol_Text), text);
}

const EntityOverrides& Query(SceneContext* context, Entity entity){
	if(g_pending){
		const std::function<void()> pending = std::move(g_pending);
		g_pending = nullptr;
		pending();
		g_dirty = true;
	}
	const int frame = ImGui::GetFrameCount();
	if(g_dirty || g_cache.context != context || g_cache.entity != entity || frame - g_cacheFrame >= kRefreshInterval){
		Rebuild(context, entity);
		g_cacheFrame = frame;
		g_dirty = false;
	}
	return g_cache;
}

void Invalidate(){
	g_dirty = true;
}

void DrawStageBanner(EditorService* editor){
	if(!editor || !editor->sceneManager || !editor->sceneManager->IsPrefabStageOpen()) return;
	const MImGui::Theme& theme = MImGui::GetTheme();
	SceneManager* manager = editor->sceneManager;
	std::string nameStorage;

	ImGui::PushID("PrefabStageBanner");
	ImGui::PushStyleColor(ImGuiCol_ChildBg, MImGui::WithAlpha(theme.accent, 0.16f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
	const float height = theme.compactHeight * 2.0f + 14.0f;
	if(ImGui::BeginChild("Banner", ImVec2(0.0f, height), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)){
		MImGui::Badge("Prefab Mode");
		ImGui::SameLine();
		BoldText(FileNameOf(manager->GetPrefabStagePath(), nameStorage));
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", manager->GetPrefabStagePath().c_str());

		const float buttonWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
		const ImVec2 size((std::max)(40.0f, buttonWidth), theme.compactHeight);
		if(MImGui::Button("Save##PrefabStage", size, MImGui::ButtonKind::Primary)){
			if(auto stage = manager->GetPrefabStageScene()) stage->Save();
			Invalidate();
		}
		ImGui::SameLine();
		if(MImGui::Button("Save & Close##PrefabStage", size, MImGui::ButtonKind::Secondary)){
			manager->RequestClosePrefabStage(true);
			Invalidate();
		}
		ImGui::SameLine();
		if(MImGui::Button("Discard##PrefabStage", size, MImGui::ButtonKind::Danger)){
			manager->RequestClosePrefabStage(false);
			Invalidate();
		}
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("保存せずに Prefab 編集モードを閉じます");
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
	ImGui::PopID();
	ImGui::Dummy(ImVec2(0.0f, 4.0f));
}

void DrawInstanceSection(EditorService* editor, const EntityOverrides& state){
	if(!state.active) return;
	const MImGui::Theme& theme = MImGui::GetTheme();
	std::string nameStorage;

	ImGui::PushID("PrefabInstanceSection");
	ImGui::Dummy(ImVec2(0.0f, 6.0f));
	MImGui::Badge(state.isRoot ? "Prefab Instance" : (state.added ? "Added to Instance" : "Prefab Member"));
	ImGui::SameLine();
	ImGui::TextUnformatted(FileNameOf(state.sourcePath, nameStorage));
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", state.sourcePath.c_str());

	if(!state.error.empty()){
		ImGui::PushStyleColor(ImGuiCol_Text, theme.dangerHover);
		ImGui::TextWrapped("%s", state.error.c_str());
		ImGui::PopStyleColor();
	} else if(state.added){
		ImGui::TextDisabled("インスタンスに追加した Entity です。Apply All で Prefab に追加されます。");
	} else if(state.totalCount == 0){
		ImGui::TextDisabled("Override なし");
	} else {
		ImGui::TextDisabled("Override: この Entity %zu 件 / インスタンス全体 %zu 件", state.overrides.Count(), state.totalCount);
	}

	const int buttons = 4;
	const float spacing = ImGui::GetStyle().ItemSpacing.x;
	const float width = (std::max)(48.0f, (ImGui::GetContentRegionAvail().x - spacing * (buttons - 1)) / buttons);
	const ImVec2 size(width, theme.compactHeight);
	const bool canModify = state.error.empty();

	if(!canModify) ImGui::BeginDisabled();
	if(MImGui::Button("Apply All##Prefab", size, MImGui::ButtonKind::Primary)){
		std::string error;
		const bool ok = PrefabSystem::ApplyAll(state.context, state.root, &error);
		Report(editor, ok, "Apply All", error);
		Invalidate();
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("インスタンスの全 Override (追加した子 Entity を含む) をソース Prefab に書き込みます");
	ImGui::SameLine();
	if(MImGui::Button("Revert All##Prefab", size, MImGui::ButtonKind::Secondary)){
		std::string error;
		const bool ok = PrefabSystem::RevertAll(state.context, state.root, &error);
		Report(editor, ok, "Revert All", error);
		Invalidate();
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("ルートの配置以外の Override を捨ててソース Prefab と同じにします");
	if(!canModify) ImGui::EndDisabled();
	ImGui::SameLine();
	if(MImGui::Button("Open##Prefab", size, MImGui::ButtonKind::Secondary)){
		if(editor && editor->sceneManager) editor->sceneManager->RequestOpenPrefabStage(state.sourcePath);
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("ソース Prefab を Prefab 編集モードで開きます");
	ImGui::SameLine();
	if(MImGui::Button("Unpack##Prefab", size, MImGui::ButtonKind::Ghost)){
		PrefabSystem::Unpack(state.context, state.root);
		Report(editor, true, "Unpack", "");
		Invalidate();
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Prefab との繋がりを外して普通の Entity 階層にします");

	if(!state.isRoot){
		if(ImGui::SmallButton("Select Instance Root")){
			if(editor) editor->selection.Select(state.context, state.root);
		}
	}
	ImGui::PopID();
}

bool IsComponentOverridden(const EntityOverrides& state, const std::string& componentName){
	if(!state.active || state.added) return false;
	return !ComponentOverrides(state, componentName).Empty();
}

void DrawComponentOverrides(EditorService* editor, const EntityOverrides& state, const std::string& componentName){
	if(!IsComponentOverridden(state, componentName)) return;
	const MImGui::Theme& theme = MImGui::GetTheme();
	const prefab::Overrides overrides = ComponentOverrides(state, componentName);

	ImGui::PushID("PrefabOverrides");
	const float lineHeight = ImGui::GetFrameHeight();
	const float buttonWidth = 52.0f;
	const float spacing = ImGui::GetStyle().ItemSpacing.x;

	auto actions = [&](const prefab::Overrides& subset, const std::string& what){
		const float right = ImGui::GetWindowContentRegionMax().x;
		ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), right - buttonWidth * 2.0f - spacing));
		if(MImGui::Button("Apply", ImVec2(buttonWidth, theme.compactHeight), MImGui::ButtonKind::Ghost)){
			DoApply(editor, state, subset, what);
		}
		ImGui::SameLine();
		if(MImGui::Button("Revert", ImVec2(buttonWidth, theme.compactHeight), MImGui::ButtonKind::Ghost)){
			DoRevert(editor, state, subset, what);
		}
	};

	if(!overrides.addedComponents.empty()){
		AccentBar(lineHeight);
		BoldText("Added Component");
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("ソース Prefab に無い Component です。Revert で削除します。");
		prefab::Overrides subset;
		subset.addedComponents = overrides.addedComponents;
		actions(subset, componentName + " (追加)");
	}

	int index = 0;
	for(const prefab::Modification& modification : overrides.modifications){
		ImGui::PushID(index++);
		AccentBar(lineHeight);
		BoldText(modification.property.c_str());
		ImGui::SameLine();
		const std::string value = ShortValue(modification.value);
		ImGui::TextDisabled("= %s", value.c_str());
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("Override された値です (太字)。Apply でソース Prefab に書き込み、Revert でソースの値に戻します。");
		actions(OnlyModification(state, modification), componentName + "." + modification.property);
		ImGui::PopID();
	}

	if(overrides.modifications.size() > 1){
		const float width = ImGui::GetContentRegionAvail().x;
		const float half = (width - spacing) * 0.5f;
		if(MImGui::Button("Apply Component", ImVec2(half, theme.compactHeight), MImGui::ButtonKind::Secondary)){
			DoApply(editor, state, overrides, componentName);
		}
		ImGui::SameLine();
		if(MImGui::Button("Revert Component", ImVec2(half, theme.compactHeight), MImGui::ButtonKind::Secondary)){
			DoRevert(editor, state, overrides, componentName);
		}
	}
	ImGui::Separator();
	ImGui::PopID();
}

void DrawRemovedComponents(EditorService* editor, const EntityOverrides& state){
	if(!state.active || state.added || state.overrides.removedComponents.empty()) return;
	const MImGui::Theme& theme = MImGui::GetTheme();
	ImGui::PushID("PrefabRemovedComponents");
	ImGui::Dummy(ImVec2(0.0f, 4.0f));
	ImGui::TextDisabled("インスタンスで削除された Component");
	int index = 0;
	for(const prefab::ComponentRef& removed : state.overrides.removedComponents){
		ImGui::PushID(index++);
		AccentBar(ImGui::GetFrameHeight());
		ImGui::PushStyleColor(ImGuiCol_Text, theme.dangerHover);
		BoldText(removed.component.c_str());
		ImGui::PopStyleColor();
		prefab::Overrides subset;
		subset.removedComponents.push_back(removed);
		const float buttonWidth = 52.0f;
		const float right = ImGui::GetWindowContentRegionMax().x;
		ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), right - buttonWidth * 2.0f - ImGui::GetStyle().ItemSpacing.x));
		if(MImGui::Button("Apply", ImVec2(buttonWidth, theme.compactHeight), MImGui::ButtonKind::Ghost)){
			DoApply(editor, state, subset, removed.component + " の削除");
		}
		ImGui::SameLine();
		if(MImGui::Button("Revert", ImVec2(buttonWidth, theme.compactHeight), MImGui::ButtonKind::Ghost)){
			DoRevert(editor, state, subset, removed.component + " の削除");
		}
		ImGui::PopID();
	}
	ImGui::PopID();
}

} // namespace PrefabInspectorPanel
