// =======================================================================
// 
// resourceLoader.h
// 
// =======================================================================
#pragma once
#include <chrono>
#include <unordered_map>
#include <string>
#include <memory>
#include <functional>
#include <typeinfo>
#include <Windows.h>
#include <sstream>
#include <mutex>
#include <future>
#include <exception>
#include <tuple>
#include <vector>

#include "IResourceLoader.h"
#include "Project/ProjectAssetPaths.h"
#include "Diagnostics/StartupTimeline.h"

// ISSUE-054 Hot Reload: T が `void HotReloadSwap(T& fresh)` を持てば、読み直した中身を
// 既存オブジェクトへ入れ替える (参照している shared_ptr はそのまま新しい中身を見る)。
// 持たない型は Cache の要素を新しいオブジェクトへ差し替える (持ち主が取り直す必要がある)。
template<typename T>
concept HotReloadSwappableResource = requires(T& existing, T& fresh){ existing.HotReloadSwap(fresh); };

// 汎用リソースローダーのテンプレートクラス
template<typename T>
class ResourceLoader : public IResourceLoader {
public:
    // Hot Reload が Cache を調べるための写し (key = path + ":" + 引数)。
    struct CacheEntry {
        std::string key;
        std::string path;
        std::shared_ptr<T> resource;
    };

    enum class ReloadOutcome { NotCached, Failed, SwappedInPlace, Replaced };
    virtual ~ResourceLoader() {
        OutputDebugStringA("ResourceLoader destroyed\n");
        if (!m_Cache.empty()) {
            DumpCacheState();
        }
    }

    using AnyLoadFunc = std::function<std::shared_ptr<T>(const std::string&, std::shared_ptr<void>)>;

    template<typename... Args>
    std::shared_ptr<T> Load(const std::string& path, Args&&... args) {
        try {
            using ArgsTuple = std::tuple<std::decay_t<Args>...>;
            auto argsTuple = std::make_shared<ArgsTuple>(std::forward<Args>(args)...);

            std::string cacheKey = CreateCacheKey(path, *argsTuple);

            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = m_Cache.find(cacheKey);
                if (it != m_Cache.end()) return it->second;
            }

            if (!m_LoadFunc) return nullptr;

            // Projectに無い相対パスはEngine同梱資産へフォールバックする。
            // Cache keyとData側のFilePathは論理パス (Scene保存用) のまま保つ。
            const std::string loadPath = project::ResolveAssetPathWithFallback(path);
            // 起動計測 (ISSUE-095): 型ごとの読み込み回数と時間 ("resource.<Type>.loads" / ".ms")。interactive 以降は無視される。
            const auto loadStart = std::chrono::steady_clock::now();
            auto result = m_LoadFunc(loadPath, argsTuple);
            diagnostics::startup::RecordResourceLoad(typeid(T).name(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loadStart).count());
            if (result && loadPath != path) {
                if constexpr (requires { result->FilePath = path; }) result->FilePath = path;
                if constexpr (requires { result->filePath = path; }) result->filePath = path;
            }
            if (result) {
                OutputDebugStringA("Load Success: ");
                OutputDebugStringA(cacheKey.c_str());
                OutputDebugStringA("\n");

                std::lock_guard<std::mutex> lock(m_mutex);
                m_Cache[cacheKey] = result;
                m_Info[cacheKey] = EntryInfo{ path, argsTuple };
            } else {
                OutputDebugStringA("Load FAILED: ");
                OutputDebugStringA(cacheKey.c_str());
                OutputDebugStringA("\n");
            }

            return result;
        }
        catch (const std::exception& e) {
            OutputDebugStringA(("Load exception: " + std::string(e.what()) + "\n").c_str());
            return nullptr;
        }
        catch (...) {
            OutputDebugStringA("Load unknown exception\n");
            return nullptr;
        }
    }

    // 非同期ロード
    template<typename... Args>
    std::future<std::shared_ptr<T>> LoadAsync(const std::string& path, Args&&... args) {
        return std::async(std::launch::async, [this, path, argsTuple = std::make_tuple(std::forward<Args>(args)...)]() mutable {
            return this->Load(path, argsTuple);
        });
    }

    void SetLoadFunction(AnyLoadFunc func) {
        m_LoadFunc = func;
    }

    const std::type_info& GetType() const override {
        return typeid(T);
    }

    virtual void SetupLoadFunc(void* contextPtr) override {
        // 特殊化で実装
    }

    // path + args を使うアンロード（推奨）
    template<typename... Args>
    void Unload(const std::string& path, Args&&... args) {
        using ArgsTuple = std::tuple<std::decay_t<Args>...>;
        ArgsTuple argsTuple(std::forward<Args>(args)...);

        std::string cacheKey = CreateCacheKey(path, argsTuple);

        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_Cache.find(cacheKey);
        if (it != m_Cache.end()) {
            if (it->second.use_count() == 1) {
                m_Cache.erase(it);
                m_Info.erase(cacheKey);
                OutputDebugStringA("Unloaded resource: ");
            } else {
                OutputDebugStringA("Cannot unload: still in use: ");
            }
            OutputDebugStringA(cacheKey.c_str());
            OutputDebugStringA("\n");
        }
    }

    void Unload(const std::string& path) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_Cache.begin(); it != m_Cache.end(); ) {
            if (it->first.rfind(path + ":", 0) == 0) {
                if (it->second.use_count() == 1) {
                    OutputDebugStringA(("Unloaded: " + it->first + "\n").c_str());
                    m_Info.erase(it->first);
                    it = m_Cache.erase(it);
                } else {
                    OutputDebugStringA(("Still in use: " + it->first + "\n").c_str());
                    ++it;
                }
            } else {
                ++it;
            }
        }
    }

    void ClearUnused() override {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_Cache.begin(); it != m_Cache.end();) {
            if (it->second.use_count() == 1) {
                m_Info.erase(it->first);
                it = m_Cache.erase(it);
            } else
                ++it;
        }
    }

    // ---- ISSUE-054 Hot Reload (Main Thread のフレーム境界から呼ぶ) ----

    std::vector<CacheEntry> Entries() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<CacheEntry> entries;
        entries.reserve(m_Cache.size());
        for (const auto& [key, resource] : m_Cache) {
            auto info = m_Info.find(key);
            entries.push_back(CacheEntry{ key, info != m_Info.end() ? info->second.path : key, resource });
        }
        return entries;
    }

    // Cache の 1 要素を同じ引数で読み直す。失敗したら今の中身を残す (Failed)。
    // 成功したら HotReloadSwap で中身を入れ替える (SwappedInPlace) か、要素を差し替える (Replaced)。
    ReloadOutcome ReloadEntry(const std::string& cacheKey) {
        std::shared_ptr<T> existing;
        EntryInfo info;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_Cache.find(cacheKey);
            auto infoIt = m_Info.find(cacheKey);
            if (it == m_Cache.end() || infoIt == m_Info.end()) return ReloadOutcome::NotCached;
            existing = it->second;
            info = infoIt->second;
        }
        std::shared_ptr<T> fresh = LoadFresh(info.path, info.args);
        if (!fresh) return ReloadOutcome::Failed;
        if constexpr (HotReloadSwappableResource<T>) {
            existing->HotReloadSwap(*fresh);
            return ReloadOutcome::SwappedInPlace;
        } else {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_Cache[cacheKey] = fresh;
            return ReloadOutcome::Replaced;
        }
    }

    // Load と同じ key の要素を読み直す。Cache に無ければ通常の Load と同じ。
    // 読み直しに失敗したら Cache の今の要素 (あれば) を返す。
    template<typename... Args>
    std::shared_ptr<T> Reload(const std::string& path, Args&&... args) {
        using ArgsTuple = std::tuple<std::decay_t<Args>...>;
        const std::string cacheKey = CreateCacheKey(path, ArgsTuple(args...));
        if (ReloadEntry(cacheKey) == ReloadOutcome::NotCached) {
            return Load(path, std::forward<Args>(args)...);
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_Cache.find(cacheKey);
        return it != m_Cache.end() ? it->second : nullptr;
    }

    // 使用中でも Cache から外す (持ち主は古いオブジェクトを持ち続ける)。
    void Evict(const std::string& cacheKey) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_Cache.erase(cacheKey);
        m_Info.erase(cacheKey);
    }

    void DumpCacheState() const override {
        OutputDebugStringA("DumpCacheState\n");
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_Cache.empty()) {
            OutputDebugStringA("  Cache is empty\n");
        }
        for (const auto& [key, ptr] : m_Cache) {
            std::string msg = key + ", use_count = " + std::to_string(ptr.use_count()) + "\n";
            OutputDebugStringA(msg.c_str());
        }
    }

    void VisitCached(CachedResourceVisitor visitor, void* user) const override {
        if (!visitor) return;
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& [key, ptr] : m_Cache) {
            (void)key;
            if (ptr) visitor(user, ptr.get());
        }
    }

private:
    struct EntryInfo {
        std::string path;              // Load に渡されたパス (論理パスのまま)
        std::shared_ptr<void> args;    // Load の引数 tuple (読み直しで同じ引数を渡す)
    };

    // Load と同じ解決 (Project → Engine フォールバック、FilePath は論理パスへ戻す) で 1 回読む。Cache は触らない。
    std::shared_ptr<T> LoadFresh(const std::string& path, const std::shared_ptr<void>& args) {
        if (!m_LoadFunc) return nullptr;
        try {
            const std::string loadPath = project::ResolveAssetPathWithFallback(path);
            std::shared_ptr<T> result = m_LoadFunc(loadPath, args);
            if (result && loadPath != path) {
                if constexpr (requires { result->FilePath = path; }) result->FilePath = path;
                if constexpr (requires { result->filePath = path; }) result->filePath = path;
            }
            return result;
        }
        catch (const std::exception& e) {
            OutputDebugStringA(("Reload exception: " + std::string(e.what()) + "\n").c_str());
            return nullptr;
        }
        catch (...) {
            return nullptr;
        }
    }

    mutable std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<T>> m_Cache;
    std::unordered_map<std::string, EntryInfo> m_Info;
    AnyLoadFunc m_LoadFunc = nullptr;

    template<typename... Args>
    std::string CreateCacheKey(const std::string& path, const std::tuple<Args...>& args) {
        return path + ":" + TupleToString(args);
    }

    template<typename Tuple, std::size_t... I>
    std::string TupleToStringImpl(const Tuple& tuple, std::index_sequence<I...>) {
        std::ostringstream oss;
        ((oss << (I == 0 ? "" : ",") << std::get<I>(tuple)), ...);
        return oss.str();
    }

    template<typename... Args>
    std::string TupleToString(const std::tuple<Args...>& tuple) {
        try {
            return TupleToStringImpl(tuple, std::index_sequence_for<Args...>{});
        }
        catch (...) {
            return "TupleToStringError";
        }
    }
};
