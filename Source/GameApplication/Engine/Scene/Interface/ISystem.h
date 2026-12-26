// =======================================================================
//
// ISystem.h
//
// =======================================================================
#pragma once

#include <vector>

#include <backends/yaml-cpp/yaml.h>

#include "System/Scheduler/SystemTask.h"

// ECSのSystem基底インターフェース。
// Systemは状態と設定を所有し、実行処理はRegisterTasksでSchedulerへ明示登録する。
class ISystem {
public:
	ISystem() = default;
	virtual ~ISystem() = default;

	virtual void Initialize() {}
	virtual void Finalize() {}

	// Start / Stop はScene再生状態の切り替え時に即時実行されるLifecycle処理。
	// 毎Frame/Fixed/Render/Editorの実行処理はRegisterTasksへ移行する。
	virtual void Start() {}
	virtual void Stop() {}

	// Scene をファイルに書く直前。System が持つ Scene の中身を、部品やほかのファイルへ書き出す。
	virtual void BeforeSave(struct SceneContext*) {}

	virtual void SystemSetting() {}

	// SystemSetting() に有効なUI実装があるかどうかを返す。
	virtual bool HasSystemSetting() const { return false; }

	virtual const char* GetSystemName() const {
		return nullptr;
	}

	// Systemは必要なDomainだけをTaskとして明示登録する。
	// 旧式のFixedUpdate/Update/EditorUpdate/Draw互換Taskは廃止する。
	// 段階移行用のMigrateRegisteredTasks互換Hookは全移行完了により撤去済み
	// （Step 17-C。Taskは必ずRegisterTasksで完結させる）。
	virtual void RegisterTasks(SystemScheduleBuilder& builder) {
		(void)builder;
	}

	virtual YAML::Node encode() { return YAML::Node(); }
	virtual bool decode(const YAML::Node& node) { return true; }
};
