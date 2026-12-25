// =======================================================================
//
// SceneRecovery.h
//
// 保存していない編集を守る。編集した後の手が止まった時と、再生を始めた時に、開いている Scene の写しを
//   <Project>/Library/Recovery/<ProcessID>/
// に置く。元の Scene ファイルには触らない。保存した時と、正しく終了した時に消す。
// 次の起動で、動いていない Editor の写しが残っていれば、復元するかを尋ねる。
//
// =======================================================================
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

class EditorService;

class SceneRecovery {
public:
	struct SavedScene {
		std::string name;
		std::string path;              // 元のファイル (UTF-8)。一度も保存していなければ空
		std::filesystem::path file;    // 写し
	};

	// 対話起動か --autosave-seconds があるときだけ動く。
	void Initialize(EditorService* editor);
	void Draw();                       // 毎 Frame
	void Finish();                     // 正しく終了した

	// 再生の開始時に作った一時保存 (TempSaveDirectory) を、そのまま写しにする。
	void CopyPlayStart(const std::filesystem::path& directory);

	const std::vector<SavedScene>& Found() const { return m_found; }
	const std::string& FoundTime() const { return m_foundTime; }
	bool Restore(std::string* error);
	void Discard();                    // 見つかった写しを捨てる
	bool HasCopy() const { return m_writtenRevision != 0; }

private:
	bool Write();
	void RemoveOwn();
	void DrawDialog();

	EditorService* m_editor = nullptr;
	double m_interval = 0.0;           // 秒。0 なら動かない
	std::filesystem::path m_directory; // この Process の写し
	std::vector<std::filesystem::path> m_foundDirectories;
	std::vector<SavedScene> m_found;
	std::string m_foundTime;
	std::uint64_t m_seenRevision = 0, m_writtenRevision = 0;
	std::chrono::steady_clock::time_point m_lastEdit{}, m_lastWrite{};
};
