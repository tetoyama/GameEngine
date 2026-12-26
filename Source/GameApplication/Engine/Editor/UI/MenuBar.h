// =======================================================================
//
// MenuBar.h
//
// =======================================================================
#pragma once
#include "buildSetting.h"
#include <string>
#include <unordered_map>
#include <functional>

#include "Editor/editorService.h"
#include "Editor/InterFace/IEditorUI.h"

#ifdef _DEBUG_BUILD
#define IMGUI_SHOW_DEFAULT (true)
#else
#define IMGUI_SHOW_DEFAULT (false)
#endif

enum class MenuEvent
{
	File_New,
	File_Open,
	File_Save,
	File_Exit,
	Edit_Undo,
	Edit_Redo,
	Window_ResetLayout,
};

class MenuBar : public IEditorUI {
public:
	bool IsVisible() const { return showMenuBar; }      // F3 で、窓と一緒に隠れる
	MenuBar() = default;
	~MenuBar() override = default;

	void Initialize(EditorService* editor) override { m_editor = editor; }
	void Finalize() override {}
	void Draw(const EditorDrawContext ctx) override;

	using Callback = std::function<void()>;

	void Register(MenuEvent event, const Callback& callback);
	void Invoke(MenuEvent event);
	// 貼り付けや配置の先になる Scene。選択のある Scene、無ければ開いている最初の Scene。
	SceneContext* PasteTarget() const;

	bool showSceneHierarchy = IMGUI_SHOW_DEFAULT;
	bool showInspector = IMGUI_SHOW_DEFAULT;
	bool showConsole = IMGUI_SHOW_DEFAULT;
	bool showAssetsBrowser = IMGUI_SHOW_DEFAULT;
	bool showBRAIN = IMGUI_SHOW_DEFAULT;
	bool showEditorView = IMGUI_SHOW_DEFAULT;
	bool showPlayerView = IMGUI_SHOW_DEFAULT;
	bool showPerformanceMonitor = IMGUI_SHOW_DEFAULT;
	bool showProjectSettings = IMGUI_SHOW_DEFAULT;
	bool showSceneSettings = IMGUI_SHOW_DEFAULT;
	bool showCB41 = IMGUI_SHOW_DEFAULT;
	// Module Manager は起動時には開かない (従来の起動レイアウトを維持)。
	bool showModuleManager = false;
	// Audio Mixer (ISSUE-061) も起動時には開かない。
	bool showAudioMixer = false;
	// Profiler window (ISSUE-073) も起動時には開かない。
	bool showProfiler = false;

private:
	EditorService* m_editor = nullptr;
	bool showMenuBar = IMGUI_SHOW_DEFAULT;

	std::unordered_map<MenuEvent, Callback> m_eventCallbacks;

	void HandleShortcuts();
	void RenderFileMenu();
	void RenderEditMenu();
};
