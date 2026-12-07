// =======================================================================
// 
// IResourceLoader.h
// 
// =======================================================================
#pragma once
#include <typeinfo>
#include <string>

// リソースローダーの基底インターフェース
class IResourceLoader {
public:
	virtual ~IResourceLoader() = default;

	virtual const std::type_info& GetType() const = 0;
	virtual void SetupLoadFunc(void* contextPtr) = 0;

	virtual void Unload(const std::string& path) = 0;
	virtual void ClearUnused() = 0;
	virtual void DumpCacheState() const = 0;

	// キャッシュ中の各リソースを visitor へ渡す (Profiler window のメモリ内訳、ISSUE-073)。
	// resource は ResourceLoader<T> の T*。呼び出し中は Loader の Mutex を保持するので、
	// visitor から同じ Loader の Load / Unload を呼ばないこと。
	using CachedResourceVisitor = void(*)(void* user, const void* resource);
	virtual void VisitCached(CachedResourceVisitor visitor, void* user) const {
		(void)visitor;
		(void)user;
	}
};
