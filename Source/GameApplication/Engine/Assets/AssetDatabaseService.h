// =======================================================================
//
// AssetDatabaseService.h
//
// Engine 実行中の AssetDatabase (Engine/Assets/AssetDatabase.h)。
// engine.core.resource Module が ResourceService と一緒に登録する。
//
//   Root: Project Root (優先) と Engine Root (Project mode のとき)。どちらも "<Root>/Asset" を走査する
//   起動時: `.meta` の無い資産に `.meta` を生成し、GUID 表を作る
//   登録中は assets::ActiveAssetDatabase() が返す (Scene / Prefab の保存・読込、Loader が使う)
//
// =======================================================================
#pragma once

#include "Service/IService.h"
#include "Assets/AssetDatabase.h"

class DebugLogService;

class AssetDatabaseService final : public IService {
public:
	explicit AssetDatabaseService(DebugLogService* log);
	~AssetDatabaseService() override;
	void Shutdown() override;

	assets::AssetDatabase& Database() { return m_database; }
	// ディスクを走査し直す (Asset Browser の Refresh)。
	assets::AssetRefreshReport Refresh();

private:
	void OnRefreshed(assets::AssetRefreshReport report, double ms);
	void Report(const assets::AssetRefreshReport& report);

	assets::AssetDatabase m_database;
	DebugLogService* m_log = nullptr;
	bool m_reportedToStderr = false;
};
