// =======================================================================
//
// HubSelfTest.h
//
// UI無しでHubの主要フローを確認するための自己テスト。
//
//   GameEngineHub.exe --self-test <workDir> [--engine <GameEngine.exe>]
//                     [--catalog <catalog.yaml>] [--quick-check] [--build <Debug|Release>]
//
// Hub設定は <workDir>/HubHome に隔離され、結果は <workDir>/selftest.log に書く。
// 成功なら終了コード 0。
//
// =======================================================================
#pragma once

#include <string>
#include <vector>

namespace hub {

int RunSelfTest(const std::vector<std::wstring>& arguments);

} // namespace hub
