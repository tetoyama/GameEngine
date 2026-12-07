// =======================================================================
//
// ModuleManagerPanel.cpp
//
// =======================================================================
#include "ModuleManagerPanel.h"

#include <algorithm>
#include <set>
#include <vector>

#include "Backends/ImGui/imgui.h"
#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"
#include "Module/ModuleRegistry.h"
#include "Project/ProjectPaths.h"

namespace {

std::string Join(const std::vector<std::string>& values){
	std::string result;
	for(const std::string& value : values){
		if(!result.empty()) result += ", ";
		result += value;
	}
	return result.empty() ? "-" : result;
}

const ImVec4 kWarningColor(1.0f, 0.75f, 0.3f, 1.0f);
const ImVec4 kErrorColor(1.0f, 0.4f, 0.4f, 1.0f);
const ImVec4 kOkColor(0.5f, 0.9f, 0.5f, 1.0f);

} // namespace

void ModuleManagerPanel::Initialize(EditorService* editor){
	m_editor = editor;
	Revert();
}

void ModuleManagerPanel::Revert(){
	m_pending = project::ActiveManifest();
	m_dirty = false;
}

void ModuleManagerPanel::SetEnabledWithDependencies(const std::string& id, bool enabled){
	m_pending.SetModuleEnabled(id, enabled);
	if(!enabled) return;

	// 有効化時は依存Moduleも明示的に有効化して、manifestを読む側 (Hub) にも分かる形にする。
	const module::ModuleRegistry& registry = module::ModuleRegistry::Builtin();
	if(const module::ModuleDescriptor* descriptor = registry.Find(id)){
		for(const std::string& dependency : descriptor->dependencies){
			const module::ModuleDescriptor* dependencyDescriptor = registry.Find(dependency);
			if(dependencyDescriptor && !dependencyDescriptor->required &&
				!m_pending.IsModuleEnabled(dependency)){
				SetEnabledWithDependencies(dependency, true);
			}
		}
	}
}

void ModuleManagerPanel::Draw(const EditorDrawContext){
	MenuBar* menu = m_editor ? m_editor->GetUI<MenuBar>() : nullptr;
	if(!menu || !menu->showModuleManager) return;

	ImGui::SetNextWindowSize(ImVec2(560.0f, 520.0f), ImGuiCond_FirstUseEver);
	if(!ImGui::Begin("Module Manager", &menu->showModuleManager)){
		ImGui::End();
		return;
	}

	const module::ModuleRegistry& registry = module::ModuleRegistry::Builtin();
	const bool hasProject = project::HasProject();
	const module::ModuleResolution& boot = module::BootResolution();
	const module::ModuleResolution pending = registry.Resolve(m_pending, hasProject);

	if(hasProject){
		ImGui::Text("Project: %s", m_pending.name.empty() ? "(unnamed)" : m_pending.name.c_str());
		const std::u8string root = project::ProjectRoot().u8string();
		ImGui::TextDisabled("%s", reinterpret_cast<const char*>(root.c_str()));
	} else{
		ImGui::TextColored(kWarningColor, "No project is open: showing built-in defaults (read-only).");
		ImGui::TextDisabled("Launch with --project <root> to edit the project's modules.");
	}

	// 起動時と保留中の有効Module集合が違えば再起動が必要。
	const std::set<std::string> bootSet(boot.order.begin(), boot.order.end());
	const std::set<std::string> pendingSet(pending.order.begin(), pending.order.end());
	const bool restartRequired = pending.ok && bootSet != pendingSet;
	if(restartRequired){
		ImGui::TextColored(kWarningColor, "Restart required: module changes apply on the next launch.");
	}

	for(const std::string& error : pending.errors){
		ImGui::TextColored(kErrorColor, "Error: %s", error.c_str());
	}
	if(!pending.warnings.empty() && ImGui::TreeNode("Warnings", "Warnings (%d)", static_cast<int>(pending.warnings.size()))){
		for(const std::string& warning : pending.warnings){
			ImGui::BulletText("%s", warning.c_str());
		}
		ImGui::TreePop();
	}

	ImGui::Separator();

	// Saveボタン群
	{
		const bool canSave = hasProject && m_dirty && pending.ok;
		ImGui::BeginDisabled(!canSave);
		if(ImGui::Button("Save")){
			const project::ManifestResult result = project::SaveActiveManifest(m_pending);
			if(result.ok){
				m_dirty = false;
				m_statusIsError = false;
				m_status = "Saved Project.geproject.";
			} else{
				m_statusIsError = true;
				m_status = "Save failed: " + result.error;
			}
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!m_dirty);
		if(ImGui::Button("Revert")){
			Revert();
			m_status.clear();
		}
		ImGui::EndDisabled();
		if(!m_status.empty()){
			ImGui::SameLine();
			ImGui::TextColored(m_statusIsError ? kErrorColor : kOkColor, "%s", m_status.c_str());
		}
	}

	ImGui::Separator();

	const std::vector<const module::ModuleDescriptor*> descriptors = registry.Descriptors();
	constexpr module::ModuleCategory kCategories[] = {
		module::ModuleCategory::Core,
		module::ModuleCategory::Feature,
		module::ModuleCategory::Editor,
		module::ModuleCategory::Game,
	};

	ImGui::BeginChild("ModuleList");
	for(module::ModuleCategory category : kCategories){
		const bool any = std::any_of(descriptors.begin(), descriptors.end(),
			[category](const module::ModuleDescriptor* d){ return d->category == category; });
		if(!any) continue;
		if(!ImGui::CollapsingHeader(module::ToString(category), ImGuiTreeNodeFlags_DefaultOpen)) continue;

		for(const module::ModuleDescriptor* descriptor : descriptors){
			if(descriptor->category != category) continue;
			ImGui::PushID(descriptor->id.c_str());

			const bool enabled = pending.Contains(descriptor->id);
			const bool running = boot.Contains(descriptor->id);

			// 有効Moduleのうち、このModuleに依存するもの。
			std::vector<std::string> dependents;
			for(const std::string& id : pending.order){
				const module::ModuleDescriptor* other = registry.Find(id);
				if(!other) continue;
				if(std::find(other->dependencies.begin(), other->dependencies.end(), descriptor->id) !=
					other->dependencies.end()){
					dependents.push_back(id);
				}
			}

			const bool lockedByDependents = enabled && !dependents.empty();
			const bool locked = !hasProject || descriptor->required || lockedByDependents;

			bool value = enabled;
			ImGui::BeginDisabled(locked);
			if(ImGui::Checkbox("##enabled", &value)){
				SetEnabledWithDependencies(descriptor->id, value);
				m_dirty = true;
				m_status.clear();
			}
			ImGui::EndDisabled();
			if(locked && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
				if(descriptor->required) ImGui::SetTooltip("Required module: cannot be disabled.");
				else if(lockedByDependents) ImGui::SetTooltip("Required by: %s", Join(dependents).c_str());
				else ImGui::SetTooltip("Open a project to change modules.");
			}

			ImGui::SameLine();
			const bool open = ImGui::TreeNodeEx("##details", ImGuiTreeNodeFlags_SpanAvailWidth,
				"%s", descriptor->displayName.c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("%s  v%s", descriptor->id.c_str(), descriptor->version.c_str());
			if(descriptor->required){
				ImGui::SameLine();
				ImGui::TextDisabled("[required]");
			}
			if(running != enabled){
				ImGui::SameLine();
				ImGui::TextColored(kWarningColor, running ? "[running, disabled on restart]" : "[enabled on restart]");
			}

			if(open){
				ImGui::TextWrapped("%s", descriptor->description.c_str());
				ImGui::Text("Dependencies: %s", Join(descriptor->dependencies).c_str());
				ImGui::Text("Capabilities: %s", Join(descriptor->capabilities).c_str());
				if(!dependents.empty()){
					ImGui::Text("Required by: %s", Join(dependents).c_str());
				}
				// オプトイン External Module (ISSUE-104)。
				if(descriptor->source == module::ModuleSource::External){
					const std::u8string directory = descriptor->directory.u8string();
					ImGui::TextDisabled("Opt-in module: %s", reinterpret_cast<const char*>(directory.c_str()));
					ImGui::Text("Library: %s", descriptor->library.empty() ? "-" : descriptor->library.c_str());
					ImGui::Text("Native libraries: %s", Join(descriptor->nativeLibraries).c_str());
					std::vector<std::string> tables;
					for(const module::ScriptTableDescriptor& table : descriptor->scriptTables){
						tables.push_back(table.id + "@" + std::to_string(table.version));
					}
					ImGui::Text("Script API: %s", Join(tables).c_str());
					const bool shippable = descriptor->shipInPlayer || descriptor->shipInPortable;
					project::ModuleReference* reference = m_pending.FindModule(descriptor->id);
					bool ship = reference ? reference->ship : true;
					ImGui::BeginDisabled(!hasProject || !reference || !shippable);
					if(ImGui::Checkbox("Include in Player / Portable builds", &ship) && reference){
						reference->ship = ship;
						m_dirty = true;
						m_status.clear();
					}
					ImGui::EndDisabled();
					ImGui::SameLine();
					ImGui::TextDisabled("(module allows:%s%s%s)",
						descriptor->shipInPlayer ? " Player" : "", descriptor->shipInPortable ? " Portable" : "",
						shippable ? "" : " editor only");
				}
				ImGui::TreePop();
			}

			ImGui::PopID();
		}
	}
	ImGui::EndChild();

	ImGui::End();
}
