// =======================================================================
// 
// resourceService.h
// 
// =======================================================================
#pragma once

#include <unordered_map>
#include <typeindex>
#include <memory>
#include <string>
#include <sstream>
#include <type_traits>
#include <mutex>
#include <unordered_set>

#include "Service/IService.h"
#include "Service/DebugTools/DebugSystem.h"
#include "Loader/IResourceLoader.h"
#include "Loader/ResourceLoader.h"

class GraphicsContext;
class AudioContext;
class AudioData;

// リソースの読み込み・キャッシュ・解放を管理するサービス
class ResourceService : public IService {
public:
	// 描画・音声コンテキストを受け取り、各種ローダーを登録する
	void Initialize(GraphicsContext* graphics, AudioContext* audio, DebugLogService* debugLog = nullptr);

	void Shutdown() override;

    template<typename T, typename... Args>
    std::shared_ptr<T> Load(const std::string& path, Args&&... args) {
        auto it = m_Loaders.find(std::type_index(typeid(T)));
        if (it != m_Loaders.end()) {
            if (m_DebugLog) {
                std::ostringstream oss;
                oss << "リソースをロードします: type=" << typeid(T).name() << " path=" << path;
                m_DebugLog->LOG_TRACE(oss.str());
            }
            auto loader = static_cast<ResourceLoader<T>*>(it->second.get());
            auto resource = loader->Load(path, std::forward<Args>(args)...);
            // 音は無くてもゲームが進むので、書き出しで抜けても遊ぶまで気付けない。書き出しの起動確認がこの警告を拾う。
            if constexpr (std::is_same_v<T, AudioData>) if (!resource) WarnMissing(path);
            return resource;
        }
        if (m_DebugLog) {
            std::ostringstream oss;
            oss << "対応するローダーが見つかりません: type=" << typeid(T).name() << " path=" << path;
            m_DebugLog->LOG_WARNING(oss.str());
        }
        return nullptr;
    }

    template<typename T>
    void Unload(const std::string& path) {
        auto it = m_Loaders.find(std::type_index(typeid(T)));
        if (it != m_Loaders.end()) {
            if (m_DebugLog) {
                std::ostringstream oss;
                oss << "リソースをアンロードします: type=" << typeid(T).name() << " path=" << path;
                m_DebugLog->LOG_TRACE(oss.str());
            }
            it->second->Unload(path);
        }
    }

    template<typename T>
    void ClearUnused() {
        auto it = m_Loaders.find(std::type_index(typeid(T)));
        if (it != m_Loaders.end()) {
            if (m_DebugLog) {
                std::ostringstream oss;
                oss << "未使用リソースを解放します: type=" << typeid(T).name();
                m_DebugLog->LOG_TRACE(oss.str());
            }
            it->second->ClearUnused();
        }
    }

	// キャッシュ中の未使用リソースを全ローダーに対して一括解放する
    void ClearAllUnused() {
        if (m_DebugLog) {
            m_DebugLog->LOG_DEBUG("全ローダーの未使用リソース解放を開始します");
        }
        for (auto& [type, loader] : m_Loaders) {
            loader->ClearUnused();
        }
        if (m_DebugLog) {
            m_DebugLog->LOG_DEBUG("全ローダーの未使用リソース解放が完了しました");
        }
    }

    // ISSUE-054 Hot Reload: 型ごとの Loader (Cache の列挙・読み直し)。未登録なら nullptr。
    template<typename T>
    ResourceLoader<T>* GetLoader() {
        auto it = m_Loaders.find(std::type_index(typeid(T)));
        return it != m_Loaders.end() ? static_cast<ResourceLoader<T>*>(it->second.get()) : nullptr;
    }

    // Load と同じ key の要素を読み直す (HotReloadSwap を持つ型は中身を入れ替える)。
    // Cache に無ければ Load と同じ。読み直しに失敗したら今の要素を返す。
    template<typename T, typename... Args>
    std::shared_ptr<T> Reload(const std::string& path, Args&&... args) {
        ResourceLoader<T>* loader = GetLoader<T>();
        return loader ? loader->Reload(path, std::forward<Args>(args)...) : nullptr;
    }

    GraphicsContext* GetGraphicsContext() const {
        return m_Graphics;
    }

    // T 型のキャッシュ中リソースを列挙する (Profiler window のメモリ内訳、ISSUE-073)。
    // function は Loader の Mutex を保持したまま呼ばれる。
    template<typename T, typename Fn>
    void ForEachCached(Fn&& function) const {
        auto it = m_Loaders.find(std::type_index(typeid(T)));
        if (it == m_Loaders.end() || !it->second) return;
        it->second->VisitCached(
            [](void* user, const void* resource) {
                (*static_cast<std::remove_reference_t<Fn>*>(user))(*static_cast<const T*>(resource));
            },
            const_cast<void*>(static_cast<const void*>(&function)));
    }

private:
    // 同じ物は 1 度だけ知らせる (無い音を毎 Frame 探す呼び出し側がある)。
    void WarnMissing(const std::string& path) {
        if (path.empty() || !m_DebugLog) return;
        {
            std::lock_guard<std::mutex> lock(m_MissingMutex);
            if (!m_Missing.insert(path).second) return;
        }
        m_DebugLog->LOG_WARNING("音を読めません (ファイルが無いか、対応していない形式): " + path);
    }

    template<typename T>
    void RegisterLoader() {
        auto loader = std::make_shared<ResourceLoader<T>>();
        loader->SetupLoadFunc(static_cast<void*>(m_Graphics));
        m_Loaders[std::type_index(typeid(T))] = loader;
    }

    GraphicsContext* m_Graphics = nullptr;
	AudioContext* m_Audio = nullptr;
    DebugLogService* m_DebugLog = nullptr;
    std::mutex m_MissingMutex;
    std::unordered_set<std::string> m_Missing;

    std::unordered_map<std::type_index, std::shared_ptr<IResourceLoader>> m_Loaders;
};
