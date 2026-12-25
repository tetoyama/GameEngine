// =======================================================================
//
// SteamClient.h
//
// steam_api64.dll を実行時に読み、Flat API (steam_api_flat.h の C 関数) だけで使う。
// Steamworks SDK は再配布できないので Engine には含めない。ゲームの開発者が SDK の
// redistributable_bin/win64/steam_api64.dll を配布フォルダに置くと有効になる。
// DLL が無い / Steam が起動していない場合は Available() == false で、ゲームはそのまま動く。
//
// =======================================================================
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace game {

class SteamClient {
public:
	SteamClient() = default;
	~SteamClient();
	SteamClient(const SteamClient&) = delete;
	SteamClient& operator=(const SteamClient&) = delete;

	enum class StartResult {
		NotInstalled,   // DLL が無い
		Failed,         // DLL はあるが初期化できない (Steam 未起動など)
		Restarting,     // Steam 経由で起動し直される。このプロセスはすぐ終了すること
		Started,
	};
	StartResult Start(const std::filesystem::path& library, uint32_t appId, std::string* message);
	void Shutdown();
	void RunCallbacks();
	bool Available() const { return m_started; }

	bool UnlockAchievement(const char* id);
	bool IsAchievementUnlocked(const char* id) const;
	bool SetStat(const char* id, int32_t value);
	bool StoreStats();
	std::string PlayerName() const;
	// Steam の言語名 ("japanese") を "ja" 形式にしたもの。不明なら空。
	std::string Language() const;

	static std::string LanguageCode(const std::string& steamName);

private:
	void* m_module = nullptr;
	void* m_userStats = nullptr;
	void* m_friends = nullptr;
	void* m_apps = nullptr;
	bool m_started = false;

	template<typename Function>
	Function Get(const char* name) const;
	void* Interface(const char* prefix, int newest, int oldest) const;
};

} // namespace game
