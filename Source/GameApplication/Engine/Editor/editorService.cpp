// =======================================================================
// 
// editorService.cpp
// 
// =======================================================================
#include "editorService.h"
#include "Editor/InterFace/IEditorUI.h"
#include "UI/MenuBar.h"
#include "UI/PerformanceMonitor.h"
#include "UI/Hierarchy.h"
#include "UI/Inspector.h"
#include "UI/AssetsBrowser.h"
#include "UI/CommandPalette.h"
#include "UI/DebugLogWindow.h"
#include "UI/ViewWindow.h"
#include "UI/SystemSetting.h"
#include "UI/SceneStorageSettingsPanel.h"
#include "UI/ModuleManagerPanel.h"
#include "UI/AnimatorEditorPanel.h"
#include "UI/ClipEditorPanel.h"
#include "UI/MaterialGraphPanel.h"
#include "UI/AudioMixerPanel.h"
#include "UI/VoxelStructurePanel.h"
#include "UI/ProfilerWindow.h"
#include "UI/ScriptEditorPanel.h"
#include "UI/BRAIN/BRAIN.h"
#include "UI/CB41.h"
#include "UI/ModernImGui/EditorIconWidgets.h"
#include "UI/ModernImGui/EditorEmptyState.h"
#include "AgentOS/UI/AgentOSPanel.h"

#include "Analysis/AnalyzerManager.h"
#include "Diagnostics/PerfCounters.h"
#include "Diagnostics/Profiler/ProfilerMarkers.h"
#include "UI/GameExportPanel.h"

#include <chrono>

void EditorService::Initialize(EditorServiceContext context) {
	debugLogSystem = context.debugLogSystem;
	resourceService = context.resourceService;
	sceneManager = context.sceneManager;
	llamaService = context.llamaService;
	icons.Initialize(resourceService);
	recovery.Initialize(this);

	analyzer = new AnalyzerManager();
	if (analyzer) {
		AnalyzerManagerContext ctx;
		ctx.debug = debugLogSystem;
		analyzer->Initialize(ctx);
	}

	UIs.clear();
	// Scene の入れ替えを他の画面より先に行うので、先頭に置く。
	UIs.push_back({"CommandPalette", new CommandPalette()});
	UIs.push_back({"MenuBar", new MenuBar()});
	UIs.push_back({"PerformanceMonitor", new PerformanceMonitor()});
	UIs.push_back({"Hierarchy", new Hierarchy()});
	UIs.push_back({"Inspector", new Inspector()});
	UIs.push_back({"AssetsBrowser", new AssetsBrowser()});
	UIs.push_back({"DebugLogWindow", new DebugLogWindow()});
	UIs.push_back({"ViewWindow", new ViewWindow()});
	UIs.push_back({"SystemSetting", new SystemSetting()});
	UIs.push_back({"SceneStorageSettings", new SceneStorageSettingsPanel()});
	UIs.push_back({"ModuleManager", new ModuleManagerPanel()});
	UIs.push_back({"AnimatorEditor", new AnimatorEditorPanel()});
	UIs.push_back({"ClipEditor", new ClipEditorPanel()});
	UIs.push_back({"MaterialGraph", new MaterialGraphPanel()});
	UIs.push_back({"AudioMixer", new AudioMixerPanel()});
	UIs.push_back({"VoxelStructures", new VoxelStructurePanel()});
	UIs.push_back({"Profiler", new ProfilerWindow()});
	// Script.dll の Editor ウィンドウ (ISSUE-069。メニューは MenuBar が ScriptEditorPanel::DrawMenu で出す)。
	UIs.push_back({"ScriptEditor", new ScriptEditorPanel()});
	UIs.push_back({"GameExport", new GameExportPanel()});
	// AgentOSPanel: BRAIN後継のLLMエージェント基盤UI。
	// 表示トグルは MenuBar::showBRAIN を共有する。
	UIs.push_back({"BRAIN", new agentos::AgentOSPanel()});

	m_CurrentPanelTimings.clear();
	m_CompletedPanelTimings.clear();
	m_CurrentPanelTimings.reserve(UIs.size());
	m_CompletedPanelTimings.reserve(UIs.size());

	for (auto& panel : UIs) {
		if(panel.ui){
			panel.ui->Initialize(this);
		}
	}
}

void EditorService::Draw(EditorDrawContext ctx) {
	ctx.EditorPanelTimings = &m_CompletedPanelTimings;
	m_CurrentPanelTimings.clear();
	// 破棄された Entity を選択から外す (Undo や Play 停止で消えた Entity)。
	selection.Prune();
	recovery.Draw();

	using Clock = std::chrono::steady_clock;
	for (auto& panel : UIs) {
		if(!panel.ui) continue;

		const auto begin = Clock::now();
		{
			// Profiler window (ISSUE-073): Panel 名は静的な文字列リテラル。
			PROFILE_SCOPE(panel.name ? panel.name : "EditorPanel");
			panel.ui->Draw(ctx);
		}
		const auto end = Clock::now();

		const double seconds =
			std::chrono::duration<double>(end - begin).count();
		m_CurrentPanelTimings.push_back({panel.name, seconds});
		// perf report の counters に "editor.<Panel>Ms" として出る (ISSUE-030)。
		diagnostics::SetPerfCounter(std::string("editor.") + panel.name + "Ms", seconds * 1000.0);
	}

	if(selection.Empty()){
		MImGui::DrawInspectorEmptyState(icons);
	}

	m_CompletedPanelTimings = m_CurrentPanelTimings;
}

void EditorService::Shutdown() {
	recovery.Finish();
	if (analyzer) {
		analyzer->Finalize();
		delete analyzer;
		analyzer = nullptr;
	}

	for (auto& panel : UIs) {
		if(panel.ui){
			panel.ui->Finalize();
			delete panel.ui;
			panel.ui = nullptr;
		}
	}
	UIs.clear();
	icons.Shutdown();
	m_CurrentPanelTimings.clear();
	m_CompletedPanelTimings.clear();
}
