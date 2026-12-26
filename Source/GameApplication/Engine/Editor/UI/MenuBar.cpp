// =======================================================================
//
// MenuBar.cpp
//
// =======================================================================
#include "Backends/ImGui/imgui.h"
#include "DebugTools/ImGuiSystem.h"
#include "MenuBar.h"
#include "Graphics/ShaderCompileBatch.h"
#include "AnimatorEditorPanel.h"
#include "ClipEditorPanel.h"
#include "CommandPalette.h"
#include "MaterialGraphPanel.h"
#include "VoxelStructurePanel.h"
#include "ScriptEditorPanel.h"
#include "GameExportPanel.h"
#include "ModernImGui/AppleTransport.h"
#include "ModernImGui/EditorIconWidgets.h"
#include "Scene/sceneManager.h"
#include "Scene/scene.h"
#include "Editor/Selection/SelectionOperations.h"

void MenuBar::Register(MenuEvent event, const Callback& callback){
	m_eventCallbacks[event] = callback;
}

void MenuBar::Draw(const EditorDrawContext ctx){
	(void)ctx;

	if(ImGui::IsKeyPressed(ImGuiKey_F3, false)){
		showMenuBar = !showMenuBar;

		showSceneHierarchy = showMenuBar;
		showInspector = showMenuBar;
		showConsole = showMenuBar;
		showAssetsBrowser = showMenuBar;
		showEditorView = showMenuBar;
		showPlayerView = showMenuBar;
		showPerformanceMonitor = showMenuBar;
		if(!showMenuBar){
			showProjectSettings = false;
			showSceneSettings = false;
		}
	}

	HandleShortcuts();

	if(showMenuBar && ImGui::BeginMainMenuBar()){
		RenderFileMenu();
		RenderEditMenu();

		if(ImGui::BeginMenu("Window")){
			if(ImGui::MenuItem("Scene Hierarchy", nullptr, showSceneHierarchy)){
				showSceneHierarchy = !showSceneHierarchy;
			}
			if(ImGui::MenuItem("Inspector", nullptr, showInspector)){
				showInspector = !showInspector;
			}
			if(ImGui::MenuItem("Debug Log", nullptr, showConsole)){
				showConsole = !showConsole;
			}
			if(ImGui::MenuItem("Assets Browser", nullptr, showAssetsBrowser)){
				showAssetsBrowser = !showAssetsBrowser;
			}
			if(ImGui::MenuItem("Editor View", nullptr, showEditorView)){
				showEditorView = !showEditorView;
			}
			if(ImGui::MenuItem("Player View", nullptr, showPlayerView)){
				showPlayerView = !showPlayerView;
			}
			if(ImGui::MenuItem("Performance Monitor", nullptr, showPerformanceMonitor)){
				showPerformanceMonitor = !showPerformanceMonitor;
			}
			if(ImGui::MenuItem("Profiler", nullptr, showProfiler)){
				showProfiler = !showProfiler;
			}
			if(ImGui::MenuItem("B.R.A.I.N.", nullptr, showBRAIN)){
				showBRAIN = !showBRAIN;
			}
			ImGui::Separator();
			if(ImGui::MenuItem("Scene Settings", nullptr, showSceneSettings)){
				showSceneSettings = !showSceneSettings;
			}
			if(ImGui::MenuItem("Project Settings", nullptr, showProjectSettings)){
				showProjectSettings = !showProjectSettings;
			}
			if(ImGui::MenuItem("Module Manager", nullptr, showModuleManager)){
				showModuleManager = !showModuleManager;
			}
			if(ImGui::MenuItem("Animator Editor", nullptr, AnimatorEditorPanel::IsOpen())){
				if(AnimatorEditorPanel::IsOpen()) AnimatorEditorPanel::Close();
				else AnimatorEditorPanel::Open("");
			}
			if(ImGui::MenuItem("Clip Editor", nullptr, ClipEditorPanel::IsOpen())){
				if(ClipEditorPanel::IsOpen()) ClipEditorPanel::Close();
				else ClipEditorPanel::Open("");
			}
			if(ImGui::MenuItem("Material Graph", nullptr, MaterialGraphPanel::IsOpen())){
				if(MaterialGraphPanel::IsOpen()) MaterialGraphPanel::Close();
				else MaterialGraphPanel::Open("");
			}
			if(ImGui::MenuItem("Audio Mixer", nullptr, showAudioMixer)){
				showAudioMixer = !showAudioMixer;
			}
			if(ImGui::MenuItem("Voxel Structures", nullptr, VoxelStructurePanel::IsOpen())){
				if(VoxelStructurePanel::IsOpen()) VoxelStructurePanel::Close();
				else VoxelStructurePanel::Open();
			}
			ImGui::Separator();
			if(ImGui::MenuItem("Reset Layout")) Invoke(MenuEvent::Window_ResetLayout);

			ImGui::EndMenu();
		}

		// Script.dll が登録したメニュー項目と Editor ウィンドウ (ISSUE-069)。
		ScriptEditorPanel::DrawMenu(m_editor);

		// 裏でコンパイル中の Shader。終わるまで前の Shader で描いているので、見た目が変わらない理由が分かるようにする。
		if(const graphics::ShaderCompileProgress shaders = graphics::BackgroundShaderProgress(); shaders.total > 0){
			ImGui::TextDisabled("Compiling shaders %d / %d", static_cast<int>(shaders.finished), static_cast<int>(shaders.total));
		}

		if(m_editor){
			const float menuEndX = ImGui::GetCursorPosX();
			const float contentMinX = ImGui::GetWindowContentRegionMin().x;
			const float contentMaxX = ImGui::GetWindowContentRegionMax().x;

			constexpr float shortcutSpacing = 4.0f;
			const float shortcutGroupWidth =
				MImGui::PanelShortcutWidth("Hierarchy") +
				MImGui::PanelShortcutWidth("Assets") +
				MImGui::PanelShortcutWidth("Inspector") +
				MImGui::PanelShortcutWidth("Log") +
				MImGui::PanelShortcutWidth("Profiler") +
				shortcutSpacing * 4.0f;
			const float shortcutTargetX =
				contentMaxX - shortcutGroupWidth - 6.0f;
			const bool canShowShortcuts =
				shortcutTargetX > menuEndX + 16.0f;

			const float transportWidth = MImGui::TransportGroupWidth(3);
			const float transportTargetX =
				(contentMinX + contentMaxX - transportWidth) * 0.5f;
			const float transportRightLimit = canShowShortcuts
				? shortcutTargetX - 16.0f
				: contentMaxX - 8.0f;
			const bool canShowTransport =
				transportTargetX > menuEndX + 16.0f &&
				transportTargetX + transportWidth < transportRightLimit;

			if(canShowTransport && m_editor->sceneManager){
				ImGui::SameLine();
				ImGui::SetCursorPosX(transportTargetX);
				ImGui::PushID("GlobalTransport");

				const ImVec2 transportTopLeft = ImGui::GetCursorScreenPos();
				MImGui::DrawTransportGroupBackground(transportTopLeft, 3);
				ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

				const SceneManagerState state = m_editor->sceneManager->State;
				if(MImGui::TransportButton(
					"Stop",
					MImGui::TransportGlyph::Stop,
					false,
					state != SceneManagerState::Stopped,
					true,
					"Stop"
				)){
					m_editor->sceneManager->State = SceneManagerState::Stopped;
					ImGui::SetWindowFocus("Editor View");
				}

				ImGui::SameLine(0.0f, 0.0f);
				const bool playing = state == SceneManagerState::Playing;
				const bool paused = state == SceneManagerState::Paused;
				if(MImGui::TransportButton(
					"PlayPause",
					playing ? MImGui::TransportGlyph::Pause : MImGui::TransportGlyph::Play,
					playing || paused,
					true,
					true,
					playing ? "Pause" : "Play"
				)){
					if(playing){
						m_editor->sceneManager->State = SceneManagerState::Paused;
					}else{
						m_editor->sceneManager->State = SceneManagerState::Playing;
						ImGui::SetWindowFocus("Play View");
					}
				}

				ImGui::SameLine(0.0f, 0.0f);
				if(MImGui::TransportButton(
					"Step",
					MImGui::TransportGlyph::Step,
					false,
					true,
					false,
					"Step one frame"
				)){
					m_editor->sceneManager->State = SceneManagerState::Step;
				}

				ImGui::PopStyleVar();
				ImGui::PopID();
			}

			if(canShowShortcuts){
				ImGui::SameLine();
				ImGui::SetCursorPosX(shortcutTargetX);
				ImGui::PushID("EditorPanelShortcuts");

				auto drawPanelShortcut = [this](
					const char* id,
					const char* label,
					EditorIcon icon,
					bool& visible,
					const char* tooltip
				){
					if(MImGui::PanelShortcutButton(
						id,
						label,
						m_editor->icons.Get(icon),
						visible,
						tooltip
					)){
						visible = !visible;
					}
				};

				drawPanelShortcut(
					"Hierarchy",
					"Hierarchy",
					EditorIcon::Hierarchy,
					showSceneHierarchy,
					"Show or hide Hierarchy"
				);
				ImGui::SameLine(0.0f, shortcutSpacing);
				drawPanelShortcut(
					"Assets",
					"Assets",
					EditorIcon::Assets,
					showAssetsBrowser,
					"Show or hide Assets Browser"
				);
				ImGui::SameLine(0.0f, shortcutSpacing);
				drawPanelShortcut(
					"Inspector",
					"Inspector",
					EditorIcon::Inspector,
					showInspector,
					"Show or hide Inspector"
				);
				ImGui::SameLine(0.0f, shortcutSpacing);
				drawPanelShortcut(
					"Console",
					"Log",
					EditorIcon::Console,
					showConsole,
					"Show or hide Debug Log"
				);
				ImGui::SameLine(0.0f, shortcutSpacing);
				drawPanelShortcut(
					"Performance",
					"Profiler",
					EditorIcon::Performance,
					showPerformanceMonitor,
					"Show or hide Performance Monitor"
				);

				ImGui::PopID();
			}
		}

		ImGui::EndMainMenuBar();
	}
}

// メニューに書いてあるショートカット。文字の入力中は、入力欄の Ctrl+Z / C / V などを優先する。
void MenuBar::HandleShortcuts(){
	const ImGuiIO& io = ImGui::GetIO();
	if(!io.KeyCtrl || io.KeyAlt || io.WantTextInput) return;
	if(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
	const auto pressed = [](ImGuiKey key){ return ImGui::IsKeyPressed(key, false); };

	if(pressed(ImGuiKey_Z)) Invoke(io.KeyShift ? MenuEvent::Edit_Redo : MenuEvent::Edit_Undo);
	else if(pressed(ImGuiKey_Y)) Invoke(MenuEvent::Edit_Redo);
	else if(io.KeyShift) return;
	else if(pressed(ImGuiKey_S)) Invoke(MenuEvent::File_Save);
	else if(pressed(ImGuiKey_N)) Invoke(MenuEvent::File_New);
	else if(pressed(ImGuiKey_O)) Invoke(MenuEvent::File_Open);
	else if(pressed(ImGuiKey_Q)) Invoke(MenuEvent::File_Exit);
	else if(pressed(ImGuiKey_X)) SelectionOperations::CutSelection(m_editor);
	else if(pressed(ImGuiKey_C)) SelectionOperations::CopySelection(m_editor);
	else if(pressed(ImGuiKey_V)) SelectionOperations::Paste(m_editor, PasteTarget());
}

// 選択のある Scene。何も選んでいなければ、開いている最初の Scene。
SceneContext* MenuBar::PasteTarget() const{
	if(!m_editor || !m_editor->sceneManager) return nullptr;
	if(!m_editor->selection.Empty() && m_editor->selection.Context()) return m_editor->selection.Context();
	for(const auto& [name, scene] : m_editor->sceneManager->GetActiveScenes()) if(scene) return scene->GetSceneContext();
	return nullptr;
}

void MenuBar::Invoke(MenuEvent event){
	auto it = m_eventCallbacks.find(event);
	if(it != m_eventCallbacks.end()){
		it->second();
	}
}

void MenuBar::RenderFileMenu(){
	if(ImGui::BeginMenu("File")){
		if(ImGui::MenuItem("New Scene", "Ctrl+N")){
			Invoke(MenuEvent::File_New);
		}
		if(ImGui::MenuItem("Open...", "Ctrl+O")){
			Invoke(MenuEvent::File_Open);
		}
		if(ImGui::MenuItem("Save", "Ctrl+S")){
			Invoke(MenuEvent::File_Save);
		}

		ImGui::Separator();
		if(ImGui::MenuItem("Export Game...")){
			GameExportPanel::Open();
		}
		ImGui::Separator();

		if(ImGui::MenuItem("Exit", "Ctrl+Q")){
			Invoke(MenuEvent::File_Exit);
		}

		ImGui::EndMenu();
	}
}

void MenuBar::RenderEditMenu(){
	if(ImGui::BeginMenu("Edit")){
		const bool canUndo = m_editor && m_editor->commandManager.CanUndo();
		const bool canRedo = m_editor && m_editor->commandManager.CanRedo();

		const std::string undoDesc = canUndo
			? m_editor->commandManager.PeekUndoDescription()
			: "";
		const std::string undoLabel = undoDesc.empty()
			? "Undo"
			: "Undo: " + undoDesc;
		if(ImGui::MenuItem(undoLabel.c_str(), "Ctrl+Z", false, canUndo)){
			Invoke(MenuEvent::Edit_Undo);
		}

		const std::string redoDesc = canRedo
			? m_editor->commandManager.PeekRedoDescription()
			: "";
		const std::string redoLabel = redoDesc.empty()
			? "Redo"
			: "Redo: " + redoDesc;
		if(ImGui::MenuItem(redoLabel.c_str(), "Ctrl+Y", false, canRedo)){
			Invoke(MenuEvent::Edit_Redo);
		}

		ImGui::Separator();
		const bool hasSelection = m_editor && !m_editor->selection.Empty();
		if(ImGui::MenuItem("Cut", "Ctrl+X", false, hasSelection)) SelectionOperations::CutSelection(m_editor);
		if(ImGui::MenuItem("Copy", "Ctrl+C", false, hasSelection)) SelectionOperations::CopySelection(m_editor);
		if(ImGui::MenuItem("Paste", "Ctrl+V", false, SelectionOperations::CanPaste())) SelectionOperations::Paste(m_editor, PasteTarget());

		ImGui::Separator();
		if(ImGui::MenuItem("Find...", "Ctrl+P") && m_editor) if(CommandPalette* palette = m_editor->GetUI<CommandPalette>()) palette->Open();
		ImGui::Separator();
		if(ImGui::MenuItem("Scene Settings...")){
			showSceneSettings = true;
			ImGui::SetWindowFocus("Scene Settings");
		}
		if(ImGui::MenuItem("Project Settings...")){
			showProjectSettings = true;
			ImGui::SetWindowFocus("Project Settings");
		}

		ImGui::EndMenu();
	}
}
