// =======================================================================
//
// AssetDatabaseService.cpp
//
// =======================================================================
#include "Assets/AssetDatabaseService.h"

#include "DebugTools/DebugSystem.h"
#include "Diagnostics/StartupTimeline.h"
#include "Project/ProjectPaths.h"

#include <chrono>
#include <cstdio>
#include <string>

AssetDatabaseService::AssetDatabaseService(DebugLogService* log) : m_log(log){
	const std::filesystem::path& projectRoot = project::ProjectRoot();
	const std::filesystem::path& engineRoot = project::EngineRoot();
	m_database.AddRoot(projectRoot.empty() ? std::filesystem::current_path() : projectRoot, true, "project");
	if(!engineRoot.empty() && engineRoot != projectRoot) m_database.AddRoot(engineRoot, true, "engine");
	assets::SetActiveAssetDatabase(&m_database);
	// ISSUE-096: 起動時の走査は背景スレッドで行い、Window / D3D11 Device の作成などと重ねる。
	// 完了するまで Database の検索・編集は待つ (AssetDatabase::RefreshInBackground) ので、結果は同期の Refresh と同じ。
	// 起動計測では "assetDatabase.refresh" の区間 (背景スレッド) になる。
	const double startMs = diagnostics::startup::NowMs();
	const auto start = std::chrono::steady_clock::now();
	// 書き出したゲームはインストール先に書き込まない (`.meta` が無くても GUID は論理パスから決まる)。
	m_database.RefreshInBackground(!project::LaunchOptions().gameMode, [this, startMs, start](const assets::AssetRefreshReport& report){
		diagnostics::startup::Record("assetDatabase.refresh", startMs, diagnostics::startup::NowMs());
		OnRefreshed(report, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
	});
}

AssetDatabaseService::~AssetDatabaseService(){
	Shutdown();
}

void AssetDatabaseService::Shutdown(){
	// 背景の走査がまだ this (Report) を使っているかもしれないので終わるまで待つ。
	m_database.WaitBackgroundRefresh();
	if(assets::ActiveAssetDatabase() == &m_database) assets::SetActiveAssetDatabase(nullptr);
}

assets::AssetRefreshReport AssetDatabaseService::Refresh(){
	const auto start = std::chrono::steady_clock::now();
	assets::AssetRefreshReport report = m_database.Refresh(true);
	OnRefreshed(report, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
	return report;
}

void AssetDatabaseService::OnRefreshed(assets::AssetRefreshReport report, double ms){
	// 起動計測 (ISSUE-095): 起動時の走査規模と Cold 判定 (.meta 生成あり = 初回)。interactive 以降は無視される。
	diagnostics::startup::AddValue("assetDatabase.refreshes", 1.0);
	diagnostics::startup::SetValue("assetDatabase.assets", static_cast<double>(report.assets));
	diagnostics::startup::AddValue("assetDatabase.metasCreated", static_cast<double>(report.metasCreated));
	diagnostics::startup::AddValue("assetDatabase.refreshMs", ms);
	report.messages.insert(report.messages.begin(),
		std::to_string(report.assets) + " assets, " + std::to_string(report.metasCreated) + " .meta created, " +
		std::to_string(report.guidConflictsFixed) + " GUID conflicts fixed, " + std::to_string(report.orphanMetas) + " orphan .meta, " +
		std::to_string(static_cast<int>(ms)) + " ms");
	Report(report);
}

void AssetDatabaseService::Report(const assets::AssetRefreshReport& report){
	// 起動時の Refresh は Module 登録中 (Engine::Initialize が StderrLogSink を付ける前) に始まる。
	// 非対話起動 (Tools/Verify) でも結果を見られるよう、最初の 1 回だけ同じ形式で stderr にも書く。
	if(!m_reportedToStderr && !project::IsInteractiveLaunch()){
		m_reportedToStderr = true;
		for(size_t i = 0; i < report.messages.size(); ++i){
			std::fprintf(stderr, "[log] %s AssetDatabase: %s\n", i == 0 ? "info" : "warning", report.messages[i].c_str());
		}
		std::fflush(stderr);
	}
	if(!m_log) return;
	for(size_t i = 0; i < report.messages.size(); ++i){
		if(i == 0) m_log->Info(report.messages[i], "AssetDatabase");
		else m_log->Log(LogLevel::Warning, report.messages[i], "AssetDatabase", __FILE__, __LINE__);
	}
}
