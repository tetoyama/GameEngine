// =======================================================================
//
// FileWatchService.cpp
//
// Worker Thread: Root ごとの ReadDirectoryChangesW (OVERLAPPED + Event) を WaitForMultipleObjects で待ち、
// 生イベントを Queue へ積む。I/O の発行・取り消しはすべて Worker Thread で行う
// (発行した Thread が終わると I/O が取り消されるため)。
// Main Thread: Pump() が Queue を Debouncer へ移し、Ready なら購読者へ渡す。
//
// =======================================================================
#include "Assets/FileWatchService.h"

#include <windows.h>

#include <algorithm>
#include <deque>

namespace {

using namespace assets::filewatch;

constexpr DWORD kNotifyFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
	FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_CREATION;
constexpr size_t kBufferBytes = 64 * 1024; // ネットワーク共有の上限 (64 KB) に合わせる

std::string LastErrorText(DWORD error){
	return "Win32 error " + std::to_string(error);
}

} // namespace

struct FileWatchService::Impl {
	struct Request {
		bool add = true;
		std::string id;
		std::filesystem::path directory;
	};

	struct QueuedEvent {
		RawEvent event;
		bool overflow = false;
		Clock::time_point time;
	};

	// Worker Thread だけが触る。
	struct WatchedRoot {
		std::string id;
		std::filesystem::path directory;
		HANDLE handle = INVALID_HANDLE_VALUE;
		HANDLE event = nullptr;
		OVERLAPPED overlapped{};
		std::vector<DWORD> buffer = std::vector<DWORD>(kBufferBytes / sizeof(DWORD));
		bool pending = false;
	};

	std::thread thread;
	HANDLE wake = nullptr;
	std::atomic<bool> stop{ false };

	mutable std::mutex mutex;
	std::vector<Request> requests;
	std::vector<RootInfo> infos;
	std::deque<QueuedEvent> queue;

	std::vector<std::unique_ptr<WatchedRoot>> roots; // Worker Thread only

	void SetInfo(const std::string& id, bool active, const std::string& error){
		std::lock_guard<std::mutex> lock(mutex);
		for(RootInfo& info : infos){
			if(info.id == id){
				info.active = active;
				info.error = error;
			}
		}
	}

	void Push(QueuedEvent event){
		std::lock_guard<std::mutex> lock(mutex);
		queue.push_back(std::move(event));
	}

	bool Issue(WatchedRoot& root){
		root.overlapped = OVERLAPPED{};
		root.overlapped.hEvent = root.event;
		root.pending = ReadDirectoryChangesW(root.handle, root.buffer.data(), static_cast<DWORD>(root.buffer.size() * sizeof(DWORD)),
			TRUE, kNotifyFilter, nullptr, &root.overlapped, nullptr) != FALSE;
		if(!root.pending) SetInfo(root.id, false, "ReadDirectoryChangesW failed: " + LastErrorText(GetLastError()));
		return root.pending;
	}

	void Close(WatchedRoot& root){
		if(root.handle != INVALID_HANDLE_VALUE){
			if(root.pending){
				CancelIoEx(root.handle, &root.overlapped);
				DWORD bytes = 0;
				GetOverlappedResult(root.handle, &root.overlapped, &bytes, TRUE); // 取り消しの完了を待ってから buffer を捨てる
				root.pending = false;
			}
			CloseHandle(root.handle);
			root.handle = INVALID_HANDLE_VALUE;
		}
		if(root.event){
			CloseHandle(root.event);
			root.event = nullptr;
		}
	}

	void Open(const Request& request){
		auto root = std::make_unique<WatchedRoot>();
		root->id = request.id;
		root->directory = request.directory;
		root->handle = CreateFileW(request.directory.c_str(), FILE_LIST_DIRECTORY,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
		if(root->handle == INVALID_HANDLE_VALUE){
			SetInfo(request.id, false, "CreateFileW failed: " + LastErrorText(GetLastError()));
			return;
		}
		root->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if(!root->event || !Issue(*root)){
			Close(*root);
			return;
		}
		SetInfo(request.id, true, {});
		roots.push_back(std::move(root));
	}

	void ApplyRequests(){
		std::vector<Request> pending;
		{
			std::lock_guard<std::mutex> lock(mutex);
			pending.swap(requests);
		}
		for(const Request& request : pending){
			for(auto it = roots.begin(); it != roots.end();){
				if((*it)->id == request.id){
					Close(**it);
					it = roots.erase(it);
				} else{
					++it;
				}
			}
			if(request.add) Open(request);
		}
	}

	void Parse(WatchedRoot& root, DWORD bytes){
		const Clock::time_point now = Clock::now();
		const auto* base = reinterpret_cast<const std::uint8_t*>(root.buffer.data());
		size_t offset = 0;
		while(offset < bytes){
			const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(base + offset);
			const std::wstring name(info->FileName, info->FileNameLength / sizeof(wchar_t));
			QueuedEvent queued;
			queued.time = now;
			queued.event.root = root.id;
			queued.event.path = root.directory / name;
			switch(info->Action){
			case FILE_ACTION_ADDED: queued.event.action = RawAction::Added; break;
			case FILE_ACTION_REMOVED: queued.event.action = RawAction::Removed; break;
			case FILE_ACTION_RENAMED_OLD_NAME: queued.event.action = RawAction::RenamedOld; break;
			case FILE_ACTION_RENAMED_NEW_NAME: queued.event.action = RawAction::RenamedNew; break;
			default: queued.event.action = RawAction::Modified; break;
			}
			Push(std::move(queued));
			if(info->NextEntryOffset == 0) break;
			offset += info->NextEntryOffset;
		}
	}

	void Complete(WatchedRoot& root){
		root.pending = false;
		DWORD bytes = 0;
		if(!GetOverlappedResult(root.handle, &root.overlapped, &bytes, FALSE)){
			const DWORD error = GetLastError();
			if(error != ERROR_NOTIFY_ENUM_DIR){
				// フォルダが消えた等。この Root の監視をやめる。
				SetInfo(root.id, false, "watch stopped: " + LastErrorText(error));
				Close(root);
				return;
			}
			bytes = 0; // あふれた
		}
		if(bytes == 0){
			QueuedEvent queued;
			queued.overflow = true;
			queued.time = Clock::now();
			queued.event.root = root.id;
			Push(std::move(queued));
		} else{
			Parse(root, bytes);
		}
		Issue(root);
	}

	void Run(){
		while(!stop.load()){
			ApplyRequests();
			std::vector<HANDLE> handles{ wake };
			std::vector<WatchedRoot*> owners{ nullptr };
			for(auto& root : roots){
				if(root->pending && root->event){
					handles.push_back(root->event);
					owners.push_back(root.get());
				}
				if(handles.size() >= MAXIMUM_WAIT_OBJECTS) break;
			}
			const DWORD result = WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
			if(result == WAIT_FAILED) break;
			const DWORD index = result - WAIT_OBJECT_0;
			if(index == 0 || index >= owners.size()) continue;
			Complete(*owners[index]);
		}
		for(auto& root : roots) Close(*root);
		roots.clear();
	}
};

FileWatchService::FileWatchService() : m_impl(std::make_unique<Impl>()){
	m_impl->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

FileWatchService::~FileWatchService(){
	Shutdown();
}

void FileWatchService::Shutdown(){
	if(!m_impl) return;
	m_impl->stop = true;
	if(m_impl->wake) SetEvent(m_impl->wake);
	if(m_impl->thread.joinable()) m_impl->thread.join();
	if(m_impl->wake){
		CloseHandle(m_impl->wake);
		m_impl->wake = nullptr;
	}
	m_subscribers.clear();
}

bool FileWatchService::AddRoot(const std::string& id, const std::filesystem::path& directory){
	std::error_code error;
	if(id.empty() || !std::filesystem::is_directory(directory, error) || m_impl->stop.load()) return false;
	const std::filesystem::path absolute = std::filesystem::weakly_canonical(std::filesystem::absolute(directory, error), error);
	{
		std::lock_guard<std::mutex> lock(m_impl->mutex);
		std::erase_if(m_impl->infos, [&id](const RootInfo& info){ return info.id == id; });
		m_impl->infos.push_back(RootInfo{ id, absolute.empty() ? directory : absolute, false, {} });
		m_impl->requests.push_back(Impl::Request{ true, id, absolute.empty() ? directory : absolute });
	}
	if(!m_impl->thread.joinable()){
		m_impl->thread = std::thread([impl = m_impl.get()](){ impl->Run(); });
	}
	SetEvent(m_impl->wake);
	return true;
}

void FileWatchService::RemoveRoot(const std::string& id){
	{
		std::lock_guard<std::mutex> lock(m_impl->mutex);
		std::erase_if(m_impl->infos, [&id](const RootInfo& info){ return info.id == id; });
		m_impl->requests.push_back(Impl::Request{ false, id, {} });
	}
	SetEvent(m_impl->wake);
}

std::vector<FileWatchService::RootInfo> FileWatchService::Roots() const {
	std::lock_guard<std::mutex> lock(m_impl->mutex);
	return m_impl->infos;
}

int FileWatchService::Subscribe(Callback callback, std::vector<std::string> roots){
	const int id = m_nextSubscriberId++;
	m_subscribers.push_back(Subscriber{ id, std::move(callback), std::move(roots) });
	return id;
}

void FileWatchService::Unsubscribe(int id){
	std::erase_if(m_subscribers, [id](const Subscriber& subscriber){ return subscriber.id == id; });
}

void FileWatchService::SetTiming(std::chrono::milliseconds quiet, std::chrono::milliseconds maxDelay){
	m_debouncer.SetTiming(quiet, maxDelay);
}

size_t FileWatchService::Pump(){
	if(!m_impl) return 0;
	std::deque<Impl::QueuedEvent> drained;
	{
		std::lock_guard<std::mutex> lock(m_impl->mutex);
		drained.swap(m_impl->queue);
	}
	for(const Impl::QueuedEvent& queued : drained){
		if(queued.overflow) m_debouncer.AddOverflow(queued.event.root, queued.time);
		else m_debouncer.Add(queued.event, queued.time);
	}
	if(!m_debouncer.Ready(Clock::now())) return 0;

	const FileChangeBatch batch = m_debouncer.Take();
	++m_deliveredBatches;
	// コールバック中の Subscribe / Unsubscribe に備えて写しを回す。
	const std::vector<Subscriber> subscribers = m_subscribers;
	for(const Subscriber& subscriber : subscribers){
		auto wanted = [&subscriber](const std::string& root){
			return subscriber.roots.empty() ||
				std::find(subscriber.roots.begin(), subscriber.roots.end(), root) != subscriber.roots.end();
		};
		FileChangeBatch filtered;
		for(const FileChange& change : batch.changes){
			if(wanted(change.root)) filtered.changes.push_back(change);
		}
		for(const std::string& root : batch.overflowRoots){
			if(wanted(root)) filtered.overflowRoots.push_back(root);
		}
		if(!filtered.Empty() && subscriber.callback) subscriber.callback(filtered);
	}
	return batch.changes.size();
}
