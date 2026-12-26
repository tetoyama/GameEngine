// =======================================================================
//
// ClipEditorPanel.cpp
//
// =======================================================================
#include "ClipEditorPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "Backends/ImGui/ImGuizmo.h"
#include "Editor/Command/PropertyChangeCommand.h"
#include "Editor/UI/SequenceCurveEditor.h"
#include "Editor/editorService.h"
#include "Project/ProjectAssetPaths.h"
#include "Registry/componentRegistry.h"
#include "Registry/entityRegistry.h"
#include "Scene/Component/modelRendererComponent.h"
#include "Scene/Component/transformComponent.h"
#include "Scene/System/Animation/ClipEditYaml.h"
#include "Scene/System/Animation/FootIKMath.h"
#include "Scene/System/Render/Animation/AnimationPoseEvaluator.h"
#include "Scene/scene.h"
#include "Scene/sceneManager.h"

namespace {

using namespace DirectX;
using clipedit::ClipEdit;

constexpr const char* kXYZ[] = { "X", "Y", "Z" };
constexpr float kRowHeight = 20.0f;

struct Target {
	SceneContext* context = nullptr;
	Entity entity{};
};

struct PanelState {
	bool open = false;
	EditorService* editor = nullptr;

	std::string path;                  // 保存先。空なら何も開いていない
	char pathBuffer[512]{};
	ClipEdit edit;
	std::string committed, saved;      // 履歴に積んだ所までと、File にある内容 (YAML)
	std::string status;
	std::string pending;               // 保存するか聞いている間の、次に開く物
	bool ask = false;

	std::string bone;
	int channel = 0;                   // 0: 回転、1: 位置
	int key = -1;
	float time = 0.0f;
	bool playing = false, showBones = true, ik = true, allBones = false;
	char filter[64]{};
	SequenceCurveEditor curves;

	Target target;                     // 姿勢を見せているモデル
	std::shared_ptr<ModelData> model;  // 焼き込んだ相手 (モデルが替わったら焼き直す)
	bool rebake = true, sourceFound = true;

	// ギズモで動かしている間
	bool dragging = false;
	XMFLOAT4X4 gizmo{};
	aiMatrix4x4 startWorld[3], startLocal[3];      // 0: 選んだ骨、1: 親、2: その親
	int dragBones[3] = { -1, -1, -1 };
	bool dragIk = false, dragMove = false;
};

PanelState& Panel(){
	static PanelState state;
	return state;
}

void CopyText(char* buffer, size_t size, const std::string& text){
	const size_t length = (std::min)(text.size(), size - 1);
	std::copy_n(text.data(), length, buffer);
	buffer[length] = '\0';
}

XMMATRIX ToDirectX(const aiMatrix4x4& m){
	return XMMATRIX(m.a1, m.b1, m.c1, m.d1, m.a2, m.b2, m.c2, m.d2, m.a3, m.b3, m.c3, m.d3, m.a4, m.b4, m.c4, m.d4);
}
aiMatrix4x4 ToAssimp(FXMMATRIX matrix){
	XMFLOAT4X4 m;
	XMStoreFloat4x4(&m, matrix);
	return aiMatrix4x4(m._11, m._21, m._31, m._41, m._12, m._22, m._32, m._42, m._13, m._23, m._33, m._43, m._14, m._24, m._34, m._44);
}
aiMatrix4x4 Inverted(aiMatrix4x4 m){ m.Inverse(); return m; }
footik::V3 Origin(const aiMatrix4x4& m){ return { m.a4, m.b4, m.c4 }; }

bool HasEdit(){ return !Panel().path.empty(); }
bool Dirty(){ return HasEdit() && clipedit::ToYaml(Panel().edit) != Panel().saved; }

// ---- 開く・保存する ----

void ResetView(){
	PanelState& panel = Panel();
	panel.bone.clear();
	panel.key = -1;
	panel.time = 0.0f;
	panel.playing = panel.dragging = false;
	panel.curves.Reset();
	panel.rebake = true;
}

void OpenNow(const std::string& path){
	PanelState& panel = Panel();
	const std::filesystem::path file = project::PathFromEngineString(path);
	if(clipedit::IsClipFile(file)){
		ClipEdit edit;
		std::string error;
		if(!clipedit::Load(project::PathFromEngineString(project::ResolveAssetPathWithFallback(path)), edit, &error)){
			panel.status = "Could not open " + path + ": " + error;
			return;
		}
		panel.path = path;
		panel.edit = std::move(edit);
		panel.committed = panel.saved = clipedit::ToYaml(panel.edit);
		panel.status.clear();
	} else{
		// 元の動きから新しく作る。まだ File は無い。名前がぶつかったら番号を付ける。
		const std::string stem = path.empty() ? "NewMotion" : project::PathToUtf8(file.stem());
		std::string target = "Asset/Animation/" + stem + clipedit::kExtension;
		std::error_code error;
		for(int i = 2; std::filesystem::exists(project::PathFromEngineString(project::ResolveAssetPathWithFallback(target)), error); ++i)
			target = "Asset/Animation/" + stem + std::to_string(i) + clipedit::kExtension;
		panel.path = target;
		panel.edit = {};
		panel.edit.source = path;
		panel.committed = clipedit::ToYaml(panel.edit);
		panel.saved.clear();
		panel.status = "New. Save to use it.";
	}
	CopyText(panel.pathBuffer, sizeof(panel.pathBuffer), panel.path);
	ResetView();
}

bool Save(){
	PanelState& panel = Panel();
	std::string wanted = panel.pathBuffer, error;
	if(wanted.empty()){ panel.status = "Give the clip a file name first."; return false; }
	if(!clipedit::IsClipFile(project::PathFromEngineString(wanted))) wanted += clipedit::kExtension;
	if(!clipedit::Save(project::PathFromEngineString(project::ResolveAssetPathWithFallback(wanted)), panel.edit, &error)){
		panel.status = "Could not save: " + error;
		return false;
	}
	if(wanted != panel.path){
		panel.path = wanted;
		panel.rebake = true;
	}
	CopyText(panel.pathBuffer, sizeof(panel.pathBuffer), panel.path);
	panel.saved = clipedit::ToYaml(panel.edit);
	if(panel.model) panel.model->MarkClipSaved(ModelData::ClipKey(panel.path));
	panel.status = "Saved " + panel.path;
	return true;
}

// 保存していない編集を捨てる時は、焼き込んだ姿も File の内容へ戻す。
void DropEdits(){
	PanelState& panel = Panel();
	if(panel.model && Dirty()) panel.model->ReloadClip(ModelData::ClipKey(panel.path));
}

// ---- 相手のモデル ----

bool IsStopped(){
	const SceneManager* scenes = Panel().editor ? Panel().editor->sceneManager : nullptr;
	return scenes && scenes->State == SceneManagerState::Stopped && scenes->OldState == SceneManagerState::Stopped;
}

ModelRendererComponent* Renderer(const Target& target){
	const SceneManager* scenes = Panel().editor ? Panel().editor->sceneManager : nullptr;
	if(!scenes || !target.context || !target.entity) return nullptr;
	for(const auto& [name, scene] : scenes->GetActiveScenes()){
		if(!scene || scene->GetSceneContext() != target.context) continue;      // 閉じた Scene の物には触らない
		if(!target.context->component || !target.context->entity || !target.context->entity->IsAlive(target.entity)) return nullptr;
		ModelRendererComponent* renderer = target.context->component->GetComponent<ModelRendererComponent>(target.entity);
		if(!renderer || !renderer->model || !renderer->model->AiScene || renderer->model->m_Bones.empty()) return nullptr;
		const std::vector<bool>& skinned = AnimationPoseEvaluator::PoseCache(*renderer->model).isSkinBone;
		return std::find(skinned.begin(), skinned.end(), true) != skinned.end() ? renderer : nullptr;
	}
	return nullptr;
}

void StopPreview(){
	PanelState& panel = Panel();
	// 再生を始めた後は Component が作り直されている。そちらには触らない。
	if(IsStopped()){
		if(ModelRendererComponent* renderer = Renderer(panel.target); renderer && renderer->blendedAnimations.size() == 1 && renderer->blendedAnimations[0].name.starts_with("clip:")){
			renderer->blendedAnimations.clear();
			renderer->animatorDriven = false;
		}
	}
	panel.target = {};
	panel.model.reset();
	panel.dragging = false;
}

const aiAnimation* SourceMotion(){
	const PanelState& panel = Panel();
	if(!panel.model) return nullptr;
	const auto found = panel.model->m_Animation.find(ModelData::ClipKey(panel.path));
	return found != panel.model->m_Animation.end() ? found->second.EditSource : nullptr;
}
float Length(){ return clipedit::UsedRange(Panel().edit, SourceMotion()).length; }

clipedit::Pose BasePose(const std::string& bone){
	const PanelState& panel = Panel();
	return clipedit::BasePose(panel.edit, SourceMotion(), bone, panel.time, [&](const std::string& name, clipedit::Pose& out){
		return panel.model && panel.model->BindPose(name, out.rotation, out.position);
	});
}

// 選んでいるモデルへ、今の時刻の姿勢を入れる。
void UpdatePreview(){
	PanelState& panel = Panel();
	if(!HasEdit() || !IsStopped()){ StopPreview(); return; }
	const Target selected{ panel.editor->selection.Context(), panel.editor->selection.Active() };
	if(!(selected.context == panel.target.context && selected.entity == panel.target.entity) && Renderer(selected)){
		StopPreview();
		panel.target = selected;
	}
	ModelRendererComponent* renderer = Renderer(panel.target);
	if(!renderer){ StopPreview(); return; }
	const std::string key = ModelData::ClipKey(panel.path);
	if(panel.model != renderer->model || panel.rebake || !renderer->model->m_Animation.contains(key)){
		panel.model = renderer->model;
		panel.sourceFound = panel.model->SetClipEdit(key, panel.edit, project::ResolveAssetPathWithFallback(panel.path));
		panel.rebake = false;
	}
	const aiAnimation* animation = panel.model->m_Animation[key].Animation;
	panel.time = std::clamp(panel.time, 0.0f, Length());
	renderer->animatorDriven = true;       // 時計を進めさせない
	renderer->blendedAnimations = { { key, 1.0f, static_cast<float>(panel.time * animation->mTicksPerSecond) - renderer->animationTime, false } };
}

// ---- 変更 ----

std::vector<sequence::Key>* Keys(const std::string& bone, int channel){
	for(clipedit::BoneTrack& track : Panel().edit.bones) if(track.bone == bone) return channel == 0 ? &track.rotation : &track.position;
	return nullptr;
}
sequence::Value ValueNow(const std::string& bone, int channel){
	const std::vector<sequence::Key>* keys = Keys(bone, channel);
	return keys ? sequence::Evaluate(*keys, Panel().time) : sequence::Value{};
}
void Record(const std::string& bone, int channel, const sequence::Value& value){
	PanelState& panel = Panel();
	clipedit::BoneTrack& track = panel.edit.Track(bone);
	const size_t index = clipedit::SetKey(channel == 0 ? track.rotation : track.position, panel.time, value);
	if(bone == panel.bone && channel == panel.channel) panel.key = static_cast<int>(index);
	panel.rebake = true;
}
// 骨の、親に対する姿勢を local にする Key を付ける。
void RecordLocal(const std::string& bone, const aiMatrix4x4& local, bool rotation, bool position){
	aiVector3D scale, place;
	aiQuaternion turn;
	local.Decompose(scale, turn, place);
	const clipedit::Pose base = BasePose(bone);
	if(rotation) Record(bone, 0, clipedit::ToDegrees(clipedit::Inverse(base.rotation) * turn, ValueNow(bone, 0)));
	if(position){
		const aiVector3D offset = place - base.position;
		Record(bone, 1, { offset.x, offset.y, offset.z, 0.0f });
	}
}

void CommitEdits(){
	PanelState& panel = Panel();
	if(!HasEdit() || panel.dragging || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
	std::string now = clipedit::ToYaml(panel.edit);
	if(now == panel.committed) return;
	if(panel.editor){
		CommandManager& commands = panel.editor->commandManager;
		const bool sceneClean = !commands.HasUnsavedChanges();
		commands.Push(std::make_unique<PropertyChangeCommandWithSetter<std::string>>([path = panel.path](const std::string& yaml){
			PanelState& state = Panel();
			if(state.path != path || !clipedit::FromYaml(yaml, state.edit)) return;      // 別の Clip を開いた後なら何もしない
			state.committed = clipedit::ToYaml(state.edit);
			state.key = -1;
			state.rebake = true;
		}, panel.committed, now, "Edit Animation Clip"));
		if(sceneClean) commands.MarkSaved();      // Scene は変わっていない
	}
	panel.committed = std::move(now);
}

// ---- 骨 ----

struct BoneInfo { std::string name; int index = -1, parent = -1, depth = 0; };

// モデルの骨を親から順に。FBX の補助 Node と、Skin にも動きにも関わらない Node は除く。
std::vector<BoneInfo> ListBones(const ModelData& model){
	const ModelPoseCache& cache = AnimationPoseEvaluator::PoseCache(model);
	const aiAnimation* source = SourceMotion();
	std::vector<BoneInfo> bones;
	std::vector<int> nodeBone(cache.nodes.size(), -1);        // その Node か、一番近い先祖の、一覧での番号
	for(size_t i = 0; i < cache.nodes.size(); ++i){
		const ModelPoseCache::Node& node = cache.nodes[i];
		const int parent = node.parent >= 0 ? nodeBone[node.parent] : -1;
		nodeBone[i] = parent;
		if(node.bone < 0 || !cache.boneNodes[node.bone]) continue;
		const std::string name = cache.boneNodes[node.bone]->mName.C_Str();
		if(name.empty() || name.find("_$AssimpFbx$") != std::string::npos) continue;
		if(!cache.isSkinBone[node.bone] && !clipedit::FindChannel(source, name)) continue;
		nodeBone[i] = static_cast<int>(bones.size());
		bones.push_back({ name, node.bone, parent, parent >= 0 ? bones[parent].depth + 1 : 0 });
	}
	return bones;
}

void SelectBone(const std::string& bone){
	PanelState& panel = Panel();
	if(panel.bone == bone) return;
	panel.bone = bone;
	panel.key = -1;
	panel.curves.Reset();
}

// ---- 画面 ----

void DrawFile(){
	PanelState& panel = Panel();
	ImGui::SetNextItemWidth((std::max)(ImGui::GetContentRegionAvail().x - 190.0f, 120.0f));
	ImGui::InputTextWithHint("##ClipPath", "Asset/Animation/Name.clip", panel.pathBuffer, sizeof(panel.pathBuffer));
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) if(const char* dropped = static_cast<const char*>(payload->Data)) ClipEditorPanel::Open(dropped);
		ImGui::EndDragDropTarget();
	}
	ImGui::SameLine();
	if(ImGui::Button("Open")){
		const std::string wanted = panel.pathBuffer;
		CopyText(panel.pathBuffer, sizeof(panel.pathBuffer), panel.path);
		if(!wanted.empty()) ClipEditorPanel::Open(wanted);
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Open a .clip, or start a new one from a motion (.glb, .fbx).");
	ImGui::SameLine();
	ImGui::BeginDisabled(!HasEdit());
	if(ImGui::Button(Dirty() ? "Save*" : "Save")) Save();
	ImGui::EndDisabled();
	ImGui::SameLine();
	if(ImGui::Button("New")){
		if(Dirty()){ panel.pending = "?"; panel.ask = true; }
		else OpenNow("");
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("Start from the model's rest pose.");
	if(!panel.status.empty()) ImGui::TextWrapped("%s", panel.status.c_str());

	if(panel.ask){ ImGui::OpenPopup("Unsaved clip"); panel.ask = false; }
	if(ImGui::BeginPopupModal("Unsaved clip", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
		ImGui::Text("Save the changes to %s?", panel.path.c_str());
		const auto next = [&]{
			OpenNow(panel.pending == "?" ? std::string() : panel.pending);
			panel.pending.clear();
			ImGui::CloseCurrentPopup();
		};
		if(ImGui::Button("Save", ImVec2(90, 0))){ if(Save()) next(); else ImGui::CloseCurrentPopup(); }
		ImGui::SameLine();
		if(ImGui::Button("Discard", ImVec2(90, 0))){ DropEdits(); next(); }
		ImGui::SameLine();
		if(ImGui::Button("Cancel", ImVec2(90, 0))){ panel.pending.clear(); ImGui::CloseCurrentPopup(); }
		ImGui::EndPopup();
	}
}

void DrawMotionSettings(){
	PanelState& panel = Panel();
	ClipEdit& edit = panel.edit;
	const aiAnimation* source = SourceMotion();
	const float whole = source ? static_cast<float>(source->mDuration / clipedit::TicksPerSecond(source)) : 0.0f;
	bool changed = false;
	char buffer[512];
	CopyText(buffer, sizeof(buffer), edit.source);
	ImGui::SetNextItemWidth(-60.0f);
	if(ImGui::InputTextWithHint("Source", "(the model's rest pose)", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)){ edit.source = buffer; changed = true; }
	if(ImGui::BeginDragDropTarget()){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_PATH")) if(const char* dropped = static_cast<const char*>(payload->Data)){ edit.source = dropped; changed = true; }
		ImGui::EndDragDropTarget();
	}
	if(panel.model && !panel.sourceFound) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f), "The source has no usable motion. The rest pose is used instead.");
	const auto field = [&](const char* label, float& value, float speed, float low, float high, const char* format, const char* tip){
		ImGui::SetNextItemWidth(82.0f);
		changed |= ImGui::DragFloat(label, &value, speed, low, high, format, ImGuiSliderFlags_AlwaysClamp);
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
	};
	if(!edit.source.empty()){
		field("Start", edit.start, 0.01f, 0.0f, (std::max)(whole, 0.01f), "%.2f s", "Where to begin in the source.");
		ImGui::SameLine();
		field("End", edit.end, 0.01f, 0.0f, (std::max)(whole, 0.01f), edit.end > 0.0f ? "%.2f s" : "Whole", "Where to stop in the source. 0 uses all of it.");
	} else field("Length", edit.length, 0.01f, 0.05f, 600.0f, "%.2f s", "How long the motion is.");
	ImGui::SameLine();
	field("Speed", edit.speed, 0.01f, 0.05f, 20.0f, "%.2f", "How fast the source plays.");
	ImGui::SameLine();
	field("Loop blend", edit.loopBlend, 0.01f, 0.0f, (std::max)(Length(), 0.01f), "%.2f s", "Ease the end back into the first pose over this time, so it loops without a jump.");
	if(changed) panel.rebake = true;
}

void DrawBoneList(const std::vector<BoneInfo>& bones){
	PanelState& panel = Panel();
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##BoneFilter", "Find a bone", panel.filter, sizeof(panel.filter));
	ImGui::BeginChild("Bones", ImVec2(0, 0), ImGuiChildFlags_Borders);
	ImGuiTextFilter filter(panel.filter);
	for(const BoneInfo& bone : bones){
		if(!filter.PassFilter(bone.name.c_str())) continue;
		const clipedit::BoneTrack* track = panel.edit.Find(bone.name);
		const bool edited = track && (!track->rotation.empty() || !track->position.empty());
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (panel.filter[0] ? 0 : (std::min)(bone.depth, 16)) * 8.0f);
		if(edited) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
		if(ImGui::Selectable(bone.name.c_str(), panel.bone == bone.name)) SelectBone(bone.name);
		if(edited) ImGui::PopStyleColor();
	}
	ImGui::EndChild();
}

void DrawTimeline(){
	PanelState& panel = Panel();
	struct Row { std::string bone; int channel; };
	std::vector<Row> rows;
	for(const clipedit::BoneTrack& track : panel.edit.bones){
		if(!track.rotation.empty()) rows.push_back({ track.bone, 0 });
		if(!track.position.empty()) rows.push_back({ track.bone, 1 });
	}
	const float width = (std::max)(ImGui::GetContentRegionAvail().x, 160.0f), labelWidth = (std::min)(width * 0.35f, 190.0f), left = 8.0f;
	const float area = width - labelWidth - left * 2.0f, length = (std::max)(Length(), 0.05f);
	const ImVec2 origin = ImGui::GetCursorScreenPos(), size(width, kRowHeight * (rows.size() + 1.0f));
	ImDrawList* draw = ImGui::GetWindowDrawList();
	const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled), accent = ImGui::GetColorU32(ImGuiCol_CheckMark), line = ImGui::GetColorU32(ImGuiCol_Border);
	const auto x = [&](float time){ return origin.x + labelWidth + left + area * time / length; };
	// 60 分の 1 秒の刻みに合わせる (焼き込みの細かさ)。
	const auto timeAt = [&](float mouseX){ return std::round(std::clamp((mouseX - origin.x - labelWidth - left) / area, 0.0f, 1.0f) * length * clipedit::kRate) / clipedit::kRate; };
	draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);
	float step = 0.1f;
	for(int i = 0; step * area / length < 40.0f && i < 24; ++i) step *= i % 3 == 1 ? 2.5f : 2.0f;
	for(int i = 0; i * step <= length + 1.0e-4f; ++i){
		draw->AddLine(ImVec2(x(i * step), origin.y + kRowHeight * 0.6f), ImVec2(x(i * step), origin.y + size.y), line);
		char label[16];
		std::snprintf(label, sizeof(label), "%g", i * step);
		draw->AddText(ImVec2(x(i * step) + 3.0f, origin.y + 1.0f), dim, label);
	}
	if(const float blend = (std::min)(panel.edit.loopBlend, length); blend > 0.0f)
		draw->AddRectFilled(ImVec2(x(length - blend), origin.y), ImVec2(x(length), origin.y + size.y), ImGui::GetColorU32(ImGuiCol_Header, 0.35f));

	ImGui::SetCursorScreenPos(ImVec2(origin.x + labelWidth, origin.y));
	ImGui::InvisibleButton("##Ruler", ImVec2(width - labelWidth, kRowHeight));
	if(ImGui::IsItemActive() && ImGui::IsMousePosValid()){
		panel.time = timeAt(ImGui::GetIO().MousePos.x);
		panel.playing = false;
	}
	for(size_t r = 0; r < rows.size(); ++r){
		const Row& row = rows[r];
		std::vector<sequence::Key>* keys = Keys(row.bone, row.channel);
		if(!keys) continue;
		const float top = origin.y + kRowHeight * (r + 1.0f), centerY = top + kRowHeight * 0.5f;
		const bool current = panel.bone == row.bone && panel.channel == row.channel;
		const auto select = [&](int key){
			SelectBone(row.bone);
			if(panel.channel != row.channel) panel.curves.Reset();
			panel.channel = row.channel;
			panel.key = key;
		};
		ImGui::PushID(static_cast<int>(r));
		ImGui::SetCursorScreenPos(ImVec2(origin.x, top));
		if(ImGui::InvisibleButton("##Row", ImVec2(labelWidth, kRowHeight))) select(-1);
		if(current) draw->AddRectFilled(ImVec2(origin.x, top), ImVec2(origin.x + size.x, top + kRowHeight), ImGui::GetColorU32(ImGuiCol_Header, 0.5f));
		draw->PushClipRect(origin, ImVec2(origin.x + labelWidth, origin.y + size.y), true);
		draw->AddText(ImVec2(origin.x + 6.0f, top + 2.0f), text, (row.bone + (row.channel == 0 ? "  Rotation" : "  Position")).c_str());
		draw->PopClipRect();
		if(keys->size() > 1) draw->AddLine(ImVec2(x(keys->front().time), centerY), ImVec2(x((std::min)(keys->back().time, length)), centerY), dim, 2.0f);
		for(int i = 0; i < static_cast<int>(keys->size()); ++i){
			sequence::Key& key = (*keys)[i];
			if(key.time > length + 1.0e-3f) continue;
			ImGui::PushID(i);
			ImGui::SetCursorScreenPos(ImVec2(x(key.time) - 6.0f, top));
			ImGui::InvisibleButton("##Key", ImVec2(12.0f, kRowHeight));
			if(ImGui::IsItemActivated()){ select(i); panel.time = key.time; panel.playing = false; }
			if(ImGui::IsItemHovered()) ImGui::SetTooltip("%.2f s", key.time);
			if(ImGui::IsItemActive() && ImGui::IsMousePosValid() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)){
				const float low = i > 0 ? (*keys)[i - 1].time + 0.01f : 0.0f, high = i + 1 < static_cast<int>(keys->size()) ? (*keys)[i + 1].time - 0.01f : length;
				if(const float time = low < high ? std::clamp(timeAt(ImGui::GetIO().MousePos.x), low, high) : key.time; time != key.time){
					key.time = panel.time = time;
					panel.rebake = true;
				}
			}
			const bool chosen = current && panel.key == i;
			const float radius = chosen ? 6.5f : 5.0f, center = x(key.time);
			draw->AddQuadFilled(ImVec2(center, centerY - radius), ImVec2(center + radius, centerY), ImVec2(center, centerY + radius), ImVec2(center - radius, centerY), chosen ? accent : text);
			ImGui::PopID();
		}
		ImGui::PopID();
	}
	draw->AddLine(ImVec2(x(panel.time), origin.y), ImVec2(x(panel.time), origin.y + size.y), IM_COL32(235, 90, 80, 255), 1.5f);
	ImGui::SetCursorScreenPos(origin);
	ImGui::Dummy(size);
	if(rows.empty()) ImGui::TextDisabled("No keys yet. Select a bone and turn it in the Editor View, or change the values below.");
}

void DrawSelected(){
	PanelState& panel = Panel();
	if(panel.bone.empty()){ ImGui::TextDisabled("Select a bone in the list or in the Editor View."); return; }
	ImGui::SeparatorText(panel.bone.c_str());
	for(int channel = 0; channel < 2; ++channel){
		sequence::Value value = ValueNow(panel.bone, channel);
		ImGui::SetNextItemWidth(260.0f);
		if(ImGui::DragFloat3(channel == 0 ? "Rotation" : "Position", value.data(), channel == 0 ? 0.5f : 0.005f, 0.0f, 0.0f, channel == 0 ? "%.1f" : "%.3f")){
			if(panel.channel != channel) panel.curves.Reset();
			panel.channel = channel;
			panel.playing = false;
			Record(panel.bone, channel, value);
		}
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("Added to the motion at %.2f s. Changing it sets a key there.", panel.time);
	}
	std::vector<sequence::Key>* keys = Keys(panel.bone, panel.channel);
	ImGui::SameLine();
	ImGui::BeginDisabled(!keys || keys->empty());
	if(ImGui::Button("Curves")) panel.curves.open = true;
	ImGui::EndDisabled();
	if(!keys || keys->empty()) return;

	if(panel.key < 0 || panel.key >= static_cast<int>(keys->size())){
		if(ImGui::Button("Clear track")){ keys->clear(); panel.rebake = true; }
		return;
	}
	sequence::Key& key = (*keys)[panel.key];
	int ease = static_cast<int>(key.ease);
	ImGui::SetNextItemWidth(120.0f);
	if(ImGui::Combo("Ease to next", &ease, sequence::kEaseNames, IM_ARRAYSIZE(sequence::kEaseNames))){
		if(static_cast<sequence::Ease>(ease) == sequence::Ease::Curve) sequence::MakeCurve(*keys, panel.key);
		else key.ease = static_cast<sequence::Ease>(ease);
		panel.rebake = true;
	}
	ImGui::SameLine();
	if(ImGui::Button("Only around here")){
		// 前後 0.2 秒に「足さない」Key を置き、直しをこの時刻のまわりだけにする。
		const float time = key.time, reach = 0.2f, length = Length();
		for(const float side : { time - reach, time + reach }) if(side > 0.0f && side < length) clipedit::SetKey(*keys, side, {});
		for(sequence::Key& each : *keys) if(each.ease == sequence::Ease::Linear && std::fabs(each.time - time) <= reach + 0.01f) each.ease = sequence::Ease::EaseInOut;
		for(size_t i = 0; i < keys->size(); ++i) if(std::fabs((*keys)[i].time - time) < 0.001f) panel.key = static_cast<int>(i);
		panel.rebake = true;
	}
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("One key changes the whole motion.\nThis adds keys without a change 0.2 s before and after.");
	ImGui::SameLine();
	if(ImGui::Button("Remove key")){
		keys->erase(keys->begin() + panel.key);
		panel.key = -1;
		panel.rebake = true;
	}
}

} // namespace

void ClipEditorPanel::Open(const std::string& path){
	PanelState& panel = Panel();
	panel.open = true;
	if(path.empty() || path == panel.path) return;
	if(Dirty()){ panel.pending = path; panel.ask = true; }
	else OpenNow(path);
}
void ClipEditorPanel::Close(){ Panel().open = false; }
bool ClipEditorPanel::IsOpen(){ return Panel().open; }

void ClipEditorPanel::Draw(const EditorDrawContext){
	PanelState& panel = Panel();
	panel.editor = m_editor;
	if(!panel.open){
		if(panel.target.context) StopPreview();
		return;
	}
	ImGui::SetNextWindowSize(ImVec2(860.0f, 460.0f), ImGuiCond_FirstUseEver);
	const std::string title = std::string("Clip Editor") + (Dirty() ? " *" : "") + "###ClipEditor";
	const bool visible = ImGui::Begin(title.c_str(), &panel.open);
	if(visible) DrawFile();
	UpdatePreview();
	if(visible && HasEdit()){
		DrawMotionSettings();
		if(!IsStopped()) ImGui::TextDisabled("Stop the game to edit.");
		else if(!panel.model) ImGui::TextDisabled("Select an entity with a skinned model to see and edit the motion on it.");
		else{
			const std::vector<BoneInfo> bones = ListBones(*panel.model);
			ImGui::BeginChild("Left", ImVec2(210.0f, 0.0f));
			DrawBoneList(bones);
			ImGui::EndChild();
			ImGui::SameLine();
			ImGui::BeginChild("Right", ImVec2(0.0f, 0.0f));
			if(ImGui::Button(panel.playing ? "Pause" : "Play", ImVec2(60.0f, 0.0f))) panel.playing = !panel.playing;
			ImGui::SameLine();
			ImGui::Text("%.2f / %.2f s", panel.time, Length());
			ImGui::SameLine();
			ImGui::Checkbox("Bones", &panel.showBones);
			ImGui::SameLine();
			ImGui::Checkbox("IK", &panel.ik);
			if(ImGui::IsItemHovered()) ImGui::SetTooltip("Moving a bone (W) bends the two bones above it instead of pulling it off.\nFor hands and feet.");
			if(panel.playing){
				panel.time += (std::min)(ImGui::GetIO().DeltaTime, 0.1f);
				if(const float length = Length(); panel.time > length) panel.time = std::fmod(panel.time, length);
			}
			DrawTimeline();
			DrawSelected();
			ImGui::EndChild();

			if(std::vector<sequence::Key>* keys = Keys(panel.bone, panel.channel); keys && !keys->empty()){
				const std::string name = panel.bone + (panel.channel == 0 ? "  Rotation" : "  Position");
				const SequenceCurveEditor::Target target{ name.c_str(), kXYZ, 3, keys, Length(), true };
				bool scrubbed = false;
				if(panel.curves.Draw(target, panel.key, panel.time, scrubbed)) panel.rebake = true;
				if(scrubbed) panel.playing = false;
			}
		}
	}
	ImGui::End();
	CommitEdits();
}

ClipEditorPanel::Used ClipEditorPanel::UpdateView(const View& view){
	PanelState& panel = Panel();
	Used used;
	ModelRendererComponent* renderer = panel.open && panel.showBones && panel.model && IsStopped() ? Renderer(panel.target) : nullptr;
	if(!renderer || renderer->model != panel.model || renderer->evaluatedBones.size() != panel.model->m_Bones.size()){
		panel.dragging = false;
		return used;
	}
	const TransformComponent* transform = panel.target.context->component->GetComponent<TransformComponent>(panel.target.entity);
	if(!transform) return used;
	const XMMATRIX world = transform->CalculateWorldMatrix(transform, panel.target.context->component);
	const XMMATRIX viewProjection = view.view * view.projection;
	const std::vector<BONE>& evaluated = renderer->evaluatedBones;
	const std::vector<BoneInfo> bones = ListBones(*panel.model);

	// 骨: 関節の点と、親から子への線。
	struct Joint { ImVec2 at; bool seen = false; };
	std::vector<Joint> joints(bones.size());
	int selected = -1;
	for(size_t i = 0; i < bones.size(); ++i){
		const footik::V3 place = Origin(evaluated[bones[i].index].WorldMatrix);
		const XMVECTOR clip = XMVector4Transform(XMVectorSet(place.x, place.y, place.z, 1.0f), world * viewProjection);
		const float w = XMVectorGetW(clip);
		joints[i].seen = w > 0.05f;
		if(joints[i].seen) joints[i].at = ImVec2(view.position.x + (XMVectorGetX(clip) / w * 0.5f + 0.5f) * view.size.x, view.position.y + (0.5f - XMVectorGetY(clip) / w * 0.5f) * view.size.y);
		if(bones[i].name == panel.bone) selected = static_cast<int>(i);
	}
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	int nearest = -1;
	float nearestDistance = 9.0f;
	const auto offer = [&](int bone, float distance){ if(distance < nearestDistance){ nearestDistance = distance; nearest = bone; } };
	for(size_t i = 0; i < bones.size(); ++i){
		if(!joints[i].seen) continue;
		offer(static_cast<int>(i), std::hypot(mouse.x - joints[i].at.x, mouse.y - joints[i].at.y) - 3.0f);
		if(bones[i].parent < 0 || !joints[bones[i].parent].seen) continue;
		// 線は、根元の骨を選ぶ。
		const ImVec2 a = joints[bones[i].parent].at, d(joints[i].at.x - a.x, joints[i].at.y - a.y);
		const float square = d.x * d.x + d.y * d.y, t = square > 1.0f ? std::clamp(((mouse.x - a.x) * d.x + (mouse.y - a.y) * d.y) / square, 0.0f, 1.0f) : 0.0f;
		offer(bones[i].parent, std::hypot(mouse.x - a.x - d.x * t, mouse.y - a.y - d.y * t) + 2.0f);
	}
	const bool inside = mouse.x >= view.position.x && mouse.y >= view.position.y && mouse.x < view.position.x + view.size.x && mouse.y < view.position.y + view.size.y;
	if(!inside || panel.dragging) nearest = -1;

	if(view.draw){
		view.draw->PushClipRect(view.position, ImVec2(view.position.x + view.size.x, view.position.y + view.size.y), true);
		const auto color = [&](int bone){
			if(bone == selected) return IM_COL32(255, 170, 40, 255);
			if(bone == nearest) return IM_COL32(255, 255, 255, 255);
			const clipedit::BoneTrack* track = panel.edit.Find(bones[bone].name);
			return track && (!track->rotation.empty() || !track->position.empty()) ? IM_COL32(110, 230, 150, 230) : IM_COL32(120, 190, 255, 190);
		};
		for(size_t i = 0; i < bones.size(); ++i){
			const int parent = bones[i].parent;
			if(joints[i].seen && parent >= 0 && joints[parent].seen){
				view.draw->AddLine(joints[parent].at, joints[i].at, IM_COL32(0, 0, 0, 120), 4.0f);
				view.draw->AddLine(joints[parent].at, joints[i].at, color(parent), parent == selected ? 3.0f : 1.8f);
			}
		}
		for(size_t i = 0; i < bones.size(); ++i) if(joints[i].seen) view.draw->AddCircleFilled(joints[i].at, static_cast<int>(i) == selected ? 5.0f : 3.0f, color(static_cast<int>(i)));
		if(nearest >= 0) view.draw->AddText(ImVec2(mouse.x + 14.0f, mouse.y - 6.0f), IM_COL32(255, 255, 255, 255), bones[nearest].name.c_str());
		view.draw->PopClipRect();
	}

	// ギズモ
	if(selected >= 0){
		used.gizmo = true;
		const int self = bones[selected].index;
		if(!panel.dragging) XMStoreFloat4x4(&panel.gizmo, ToDirectX(evaluated[self].WorldMatrix) * world);
		XMFLOAT4X4 viewMatrix, projectionMatrix;
		XMStoreFloat4x4(&viewMatrix, view.view);
		XMStoreFloat4x4(&projectionMatrix, view.projection);
		const float snap[3] = { view.snap, view.snap, view.snap };
		ImGuizmo::SetOrthographic(false);
		ImGuizmo::Manipulate(&viewMatrix.m[0][0], &projectionMatrix.m[0][0], view.move ? ImGuizmo::TRANSLATE : ImGuizmo::ROTATE,
			view.local ? ImGuizmo::LOCAL : ImGuizmo::WORLD, &panel.gizmo.m[0][0], nullptr, view.snap > 0.0f ? snap : nullptr);
		const bool moving = ImGuizmo::IsUsing();
		if(moving && !panel.dragging){
			panel.dragging = true;
			panel.playing = false;
			panel.dragMove = view.move;
			int bone = selected;
			for(int i = 0; i < 3; ++i){
				panel.dragBones[i] = bone;
				if(bone < 0) continue;
				panel.startWorld[i] = evaluated[bones[bone].index].WorldMatrix;
				panel.startLocal[i] = evaluated[bones[bone].index].AnimationMatrix;
				bone = bones[bone].parent;
			}
			panel.dragIk = view.move && panel.ik && panel.dragBones[2] >= 0;
		} else if(!moving) panel.dragging = false;

		if(moving && panel.dragging && panel.dragBones[0] == selected){
			const aiMatrix4x4 wanted = ToAssimp(XMLoadFloat4x4(&panel.gizmo) * XMMatrixInverse(nullptr, world));
			// 親の姿勢 = 自分の姿勢 × (親に対する姿勢) の逆。間に挟まる Node も含む。
			const auto parentOf = [&](int i){ return panel.startWorld[i] * Inverted(panel.startLocal[i]); };
			if(!panel.dragIk){
				if(panel.channel != (panel.dragMove ? 1 : 0)){ panel.channel = panel.dragMove ? 1 : 0; panel.curves.Reset(); }
				RecordLocal(panel.bone, Inverted(parentOf(0)) * wanted, !panel.dragMove, panel.dragMove);
			} else{
				const footik::LegResult result = footik::SolveLeg({ Origin(panel.startWorld[2]), Origin(panel.startWorld[1]), Origin(panel.startWorld[0]) }, Origin(wanted), { 0, 0, 1 });
				const auto turned = [](const footik::Q& q, aiMatrix4x4 matrix, const footik::V3& place){
					matrix.a4 = matrix.b4 = matrix.c4 = 0.0f;
					matrix = aiMatrix4x4(aiQuaternion(q.w, q.x, q.y, q.z).GetMatrix()) * matrix;
					matrix.a4 = place.x;
					matrix.b4 = place.y;
					matrix.c4 = place.z;
					return matrix;
				};
				const aiMatrix4x4 upper = turned(result.thigh, panel.startWorld[2], Origin(panel.startWorld[2]));
				const aiMatrix4x4 lower = turned(result.shin, panel.startWorld[1], result.knee);
				const aiMatrix4x4 end = turned({}, panel.startWorld[0], result.ankle);      // 手首・足首の向きは変えない
				const auto between = [&](int child, int parent){ return Inverted(panel.startWorld[parent]) * parentOf(child); };
				if(panel.channel != 0){ panel.channel = 0; panel.curves.Reset(); }
				RecordLocal(bones[panel.dragBones[2]].name, Inverted(parentOf(2)) * upper, true, false);
				RecordLocal(bones[panel.dragBones[1]].name, Inverted(upper * between(1, 2)) * lower, true, false);
				RecordLocal(bones[panel.dragBones[0]].name, Inverted(lower * between(0, 1)) * end, true, false);
			}
		}
	} else panel.dragging = false;

	if(view.pressed && nearest >= 0 && !(selected >= 0 && (ImGuizmo::IsOver() || ImGuizmo::IsUsing()))){
		SelectBone(bones[nearest].name);
		used.press = true;
	}
	return used;
}
