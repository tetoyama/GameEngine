// =======================================================================
//
// SteamClient.cpp
//
// =======================================================================
#include "SteamClient.h"

#include <cstdio>
#include <iterator>
#include <windows.h>

namespace game {

namespace {
using Bool = bool; // Flat API の bool は 1 byte
}

SteamClient::~SteamClient(){ Shutdown(); }

template<typename Function>
Function SteamClient::Get(const char* name) const {
	return m_module ? reinterpret_cast<Function>(GetProcAddress(static_cast<HMODULE>(m_module), name)) : nullptr;
}

// SteamAPI_SteamUserStats_v013() のように、SDK の版ごとに番号の違う取得関数を新しい方から探す。
void* SteamClient::Interface(const char* prefix, int newest, int oldest) const {
	for(int version = newest; version >= oldest; --version){
		char name[96];
		std::snprintf(name, sizeof(name), "%s_v%03d", prefix, version);
		if(auto get = Get<void*(*)()>(name)) return get();
	}
	return nullptr;
}

SteamClient::StartResult SteamClient::Start(const std::filesystem::path& library, uint32_t appId, std::string* message){
	auto say = [&](std::string text){ if(message) *message = std::move(text); };
	std::error_code ec;
	if(!std::filesystem::exists(library, ec)) return StartResult::NotInstalled;
	m_module = LoadLibraryExW(library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	if(!m_module){
		say("steam_api64.dll could not be loaded (error " + std::to_string(GetLastError()) + ")");
		return StartResult::Failed;
	}
	// steam_appid.txt があれば (開発中) SteamAPI 側が false を返し、そのまま続く。
	if(appId != 0){
		if(auto restart = Get<Bool(*)(uint32_t)>("SteamAPI_RestartAppIfNecessary"); restart && restart(appId)){
			say("restarting through Steam");
			Shutdown();
			return StartResult::Restarting;
		}
	}
	bool ok = false;
	char steamError[1024] = {};
	if(auto init = Get<int(*)(char*)>("SteamAPI_InitFlat")) ok = init(steamError) == 0; // k_ESteamAPIInitResult_OK
	else if(auto legacy = Get<Bool(*)()>("SteamAPI_Init")) ok = legacy();
	if(!ok){
		steamError[std::size(steamError) - 1] = '\0';
		say(steamError[0] ? std::string(steamError) : std::string("SteamAPI initialization failed (is Steam running?)"));
		Shutdown();
		return StartResult::Failed;
	}
	m_started = true;
	m_userStats = Interface("SteamAPI_SteamUserStats", 20, 11);
	m_friends = Interface("SteamAPI_SteamFriends", 25, 15);
	m_apps = Interface("SteamAPI_SteamApps", 15, 8);
	// 古い SDK では現在の統計を要求しないと実績を設定できない (新しい SDK には無い関数)。
	if(m_userStats){
		if(auto request = Get<Bool(*)(void*)>("SteamAPI_ISteamUserStats_RequestCurrentStats")) request(m_userStats);
	}
	say("Steam initialized");
	return StartResult::Started;
}

void SteamClient::Shutdown(){
	if(m_started){
		if(auto shutdown = Get<void(*)()>("SteamAPI_Shutdown")) shutdown();
	}
	m_started = false;
	m_userStats = m_friends = m_apps = nullptr;
	if(m_module) FreeLibrary(static_cast<HMODULE>(m_module));
	m_module = nullptr;
}

void SteamClient::RunCallbacks(){
	if(!m_started) return;
	if(auto run = Get<void(*)()>("SteamAPI_RunCallbacks")) run();
}

bool SteamClient::UnlockAchievement(const char* id){
	auto set = Get<Bool(*)(void*, const char*)>("SteamAPI_ISteamUserStats_SetAchievement");
	return m_userStats && set && set(m_userStats, id);
}

bool SteamClient::IsAchievementUnlocked(const char* id) const {
	auto get = Get<Bool(*)(void*, const char*, Bool*)>("SteamAPI_ISteamUserStats_GetAchievement");
	Bool unlocked = false;
	return m_userStats && get && get(m_userStats, id, &unlocked) && unlocked;
}

bool SteamClient::SetStat(const char* id, int32_t value){
	auto set = Get<Bool(*)(void*, const char*, int32_t)>("SteamAPI_ISteamUserStats_SetStatInt32");
	return m_userStats && set && set(m_userStats, id, value);
}

bool SteamClient::StoreStats(){
	auto store = Get<Bool(*)(void*)>("SteamAPI_ISteamUserStats_StoreStats");
	return m_userStats && store && store(m_userStats);
}

std::string SteamClient::PlayerName() const {
	auto name = Get<const char*(*)(void*)>("SteamAPI_ISteamFriends_GetPersonaName");
	const char* text = m_friends && name ? name(m_friends) : nullptr;
	return text ? text : "";
}

std::string SteamClient::Language() const {
	auto language = Get<const char*(*)(void*)>("SteamAPI_ISteamApps_GetCurrentGameLanguage");
	const char* text = m_apps && language ? language(m_apps) : nullptr;
	return text ? LanguageCode(text) : "";
}

std::string SteamClient::LanguageCode(const std::string& steamName){
	static constexpr const char* kLanguages[][2] = {
		{ "japanese", "ja" }, { "english", "en" }, { "schinese", "zh-Hans" }, { "tchinese", "zh-Hant" }, { "koreana", "ko" },
		{ "french", "fr" }, { "german", "de" }, { "spanish", "es" }, { "latam", "es-419" }, { "italian", "it" },
		{ "russian", "ru" }, { "portuguese", "pt" }, { "brazilian", "pt-BR" }, { "polish", "pl" }, { "turkish", "tr" },
		{ "thai", "th" }, { "vietnamese", "vi" }, { "ukrainian", "uk" }, { "dutch", "nl" }, { "czech", "cs" },
	};
	for(const auto& [name, code] : kLanguages) if(steamName == name) return code;
	return {};
}

} // namespace game
