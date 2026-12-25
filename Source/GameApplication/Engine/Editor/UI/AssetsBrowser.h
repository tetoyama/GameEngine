// =======================================================================
// 
// AssetsBrowser.h
// 
// =======================================================================
#pragma once

#include "Editor/editorService.h"
#include "Editor/InterFace/IEditorUI.h"
#include "Editor/UI/AssetThumbnails.h"
#include "Assets/AssetMeta.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct TextureData;
struct SceneManagerContext;
class ResourceService;

enum FileIconType {
	FILE_UNDEFINED = 0,
	FILE_FOLDER,
	FILE_TEXT,
	FILE_YAML,
	FILE_FBX,
	FILE_OBJ,
	FILE_TTF,
	FILE_MAX,
};

// アセットブラウザUI
// ISSUE-053: 移動 (ドラッグ & ドロップ)・リネーム・削除・複製・検索・種類フィルターは
// AssetDatabase 経由で行い、資産の .meta (GUID) を一緒に動かすので参照が切れない。
class AssetsBrowser: public IEditorUI{
public:
	void Initialize(EditorService* editor) override;
	void Finalize() override;
	void Draw(const EditorDrawContext ctx) override;

	// そのファイルのあるフォルダを開いて選ぶ。path は UTF-8。
	void Reveal(const std::string& path);

private:
	struct CachedAssetEntry {
		std::filesystem::path path;
		std::string name;
		bool isDirectory = false;
		bool hasSubDirectories = false;
	};

	using CachedEntryList = std::vector<CachedAssetEntry>;

	void ClearPreviewCache();
	void InvalidateFileSystemCache();
	const CachedEntryList& GetCachedDirectories(const std::filesystem::path& directory);
	const CachedEntryList& GetCachedAssets(const std::filesystem::path& directory);
	void DrawDirectoryTree(const std::filesystem::path& directory, std::string& selectedPath);
	void DrawAssetsInDirectory(std::string& selectedPath);
	TextureData* GetIconTexture(std::string filepath);

	AssetThumbnails m_thumbnails;
	char m_searchText[256] = "";
	bool m_scrollToSelected = false;

	// ---- ISSUE-053: AssetDatabase 操作 ----
	void DrawAssetContextMenu(const CachedAssetEntry& entry);
	void AcceptAssetDrop(const std::filesystem::path& targetDirectory);
	void DrawOperationPopups();
	void DrawImportSettings();
	void RequestRename(const std::filesystem::path& target);
	void RequestDelete(const std::filesystem::path& target);
	void MoveAsset(const std::filesystem::path& source, const std::filesystem::path& targetDirectory);
	void AfterAssetOperation(bool succeeded, const std::string& message);
	const CachedEntryList& GetSearchResults(const std::string& text, const std::string& importer);

	bool openRename = false;
	bool openDelete = false;
	std::filesystem::path renameTarget;
	std::filesystem::path deleteTarget;
	char newNameBuffer[256]{};
	std::string m_selectedAsset;          // Import 設定を表示する資産 (ファイル)
	std::string m_statusMessage;
	bool m_statusIsError = false;
	int m_importerFilter = 0;
	CachedEntryList m_searchResults;
	std::string m_searchKey;
	uint64_t m_searchRevision = UINT64_MAX;
	// ISSUE-054: Hot Reload が Database を走査し直したら、フォルダ表示も読み直す。
	uint64_t m_listedDatabaseRevision = UINT64_MAX;
	// Import 設定の編集中の値 (選択した資産の GUID ごと)
	assets::AssetGuid m_editGuid;
	assets::TextureImportSettings m_editTexture;
	assets::ModelImportSettings m_editModel;

	EditorService* m_editor = nullptr;
	ResourceService* resourceService = nullptr;
	std::string m_selectedPath;

	std::shared_ptr<TextureData> fileIcon[FileIconType::FILE_MAX];
	std::unordered_map<std::string, std::shared_ptr<TextureData>> previewCache;
	std::unordered_map<std::string, CachedEntryList> m_directoryCache;
	std::unordered_map<std::string, CachedEntryList> m_assetCache;
	bool m_fileSystemCacheInvalidationPending = true;
};
