// =======================================================================
//
// ScriptModuleTables.h
//
// Module がスクリプトへ公開する API Table の Engine 共通 Registry (ISSUE-104)。
//
//   登録: Builtin Module は RegisterServices 内で、External Module DLL は
//         GameEngineModule_Host::registerScriptTable (ModulePluginAPI.h) 経由で Register() する。
//   検索: SceneContext::scriptModules.find (= FindForScript) → Script の GetModuleTable<T>()。
//   解除: Module の終了時に UnregisterOwner(moduleId)。以後の検索は nullptr を返す。
//
// Windows / yaml 非依存のヘッダーだけで完結させる (単体テストを cl 1 本でビルドできるように)。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

namespace module {

struct ScriptTableEntry {
	std::string id;
	uint32_t version = 0;
	const void* table = nullptr;
	// 登録した Module の id。
	std::string owner;
};

class ScriptModuleTableRegistry {
public:
	static ScriptModuleTableRegistry& Instance() {
		static ScriptModuleTableRegistry registry;
		return registry;
	}

	// 同じ id の二重登録は失敗する (別 Module が同じ API を名乗るのは設定ミス)。
	bool Register(std::string_view id, uint32_t version, const void* table, std::string_view owner, std::string* error = nullptr) {
		if(id.empty() || !table || version == 0){
			if(error) *error = "script table id, version and pointer are required";
			return false;
		}
		std::unique_lock lock(m_mutex);
		for(const ScriptTableEntry& entry : m_entries){
			if(entry.id == id){
				if(error) *error = "script table '" + std::string(id) + "' is already registered by '" + entry.owner + "'";
				return false;
			}
		}
		m_entries.push_back(ScriptTableEntry{ std::string(id), version, table, std::string(owner) });
		return true;
	}

	void UnregisterOwner(std::string_view owner) {
		std::unique_lock lock(m_mutex);
		std::erase_if(m_entries, [&](const ScriptTableEntry& entry){ return entry.owner == owner; });
	}

	// version が minVersion 未満なら nullptr (Script が要求する関数が Table に無い)。
	const void* Find(std::string_view id, uint32_t minVersion) const {
		std::shared_lock lock(m_mutex);
		for(const ScriptTableEntry& entry : m_entries){
			if(entry.id == id) return entry.version >= minVersion ? entry.table : nullptr;
		}
		return nullptr;
	}

	std::vector<ScriptTableEntry> Entries() const {
		std::shared_lock lock(m_mutex);
		return m_entries;
	}

	// ScriptModuleTablesAPI::find の実体。owner (SceneContext*) は今は使わない
	// (Table は Engine 共通。Scene 依存の関数は引数で Scene を受け取る)。
	static const void* FindForScript(void* owner, const char* tableId, uint32_t minVersion) {
		(void)owner;
		if(!tableId) return nullptr;
		return Instance().Find(tableId, minVersion);
	}

private:
	mutable std::shared_mutex m_mutex;
	std::vector<ScriptTableEntry> m_entries;
};

} // namespace module
