// =======================================================================
//
// AssetThumbnails.h
//
// モデルと Prefab の小さな絵。Assets Browser などが使う。
//
//   - 裏のスレッドが CPU で描くので、一覧を開いても編集は止まらず、描画の状態にも触れない
//   - 描いた絵は <Project>/Library/Thumbnails に残し、元のファイルが変わったら描き直す
//   - Prefab は、中の一番大きなモデルを代表として描く
//
// =======================================================================
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

class AssetThumbnails {
public:
	static constexpr int kSize = 128;

	~AssetThumbnails(){ Stop(); }

	static bool Supports(const std::filesystem::path& path);

	// 絵があれば返す。まだなら描く順番に入れて nullptr。描けないファイルもずっと nullptr。Main Thread から呼ぶ。
	ID3D11ShaderResourceView* Get(ID3D11Device* device, const std::filesystem::path& path);
	// ファイルの更新を次の Get で確かめ直す。
	void Recheck(){ ++m_generation; }
	void Stop();

	// path を描いて RGBA8 (kSize × kSize) にする。描けなければ空。どのスレッドからでもよい。
	static std::vector<std::uint8_t> Render(const std::filesystem::path& path);

private:
	struct Entry {
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
		std::uint64_t stamp = 0;
		std::uint64_t generation = 0;
		bool waiting = false;
	};
	struct Work {
		std::wstring key;
		std::uint64_t stamp = 0;
		std::vector<std::uint8_t> pixels;
	};

	void Run();

	std::unordered_map<std::wstring, Entry> m_entries;
	std::uint64_t m_generation = 1;

	std::thread m_thread;
	std::mutex m_mutex;
	std::condition_variable m_wake;
	std::deque<Work> m_queue;
	std::vector<Work> m_done;
	bool m_stop = false;
};
