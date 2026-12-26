// =======================================================================
//
// AssetsBrowser.cpp
//
// =======================================================================
#include "AssetsBrowser.h"
#include "Backends/checkFileExtention.h"
#include "buildSetting.h"
#include "Project/ProjectAssetPaths.h"
#include <filesystem>
#include <algorithm>
#include <array>
#include <windows.h>

#include "Inspector.h"
#include <ImGui/imgui_internal.h>
#include <memory>
#include <sceneManager.h>
#include "Editor/editorService.h"
#include "Editor/UI/MenuBar.h"
#include "Editor/UI/ModernImGui/ModernImGui.h"
#include "Editor/UI/ModernImGui/EditorIconWidgets.h"
#include <scene.h>
#include <Component/transformComponent.h>
#include <Component/entityNameComponent.h>
#include "Hierarchy.h"
#include "InputActionsInspector.h"
#include "AnimatorEditorPanel.h"
#include "ClipEditorPanel.h"
#include "Scene/System/Animation/ClipEditYaml.h"
#include "CommandPalette.h"
#include "MaterialGraphPanel.h"
#include "Graphics/graphicsContext.h"
#include "DebugTools/DebugSystem.h"

#include "Resources/resourceService.h"
#include "Resources/Loader/textureLoader.h"
#include "Resources/Data/textureData.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetHotReloadService.h"
#include "Prefab/PrefabSystem.h"
#include "PrefabInspectorPanel.h"

namespace {

// Asset Browser の種類フィルター (AssetMeta.h の Importer 名)。0 = すべて。
constexpr std::array<const char*, 11> kImporterFilters{
	"All", "Texture", "Model", "Material", "Audio", "Scene", "Prefab", "Effect", "Font", "Data", "BakedLighting"
};
constexpr std::array<const char*, 4> kCompressionModes{ "None", "BC1", "BC3", "BC7" };
constexpr std::array<const char*, 3> kUpAxisModes{ "Auto", "Y", "Z" };

// std::filesystem::path::string() は ANSI なので、AssetDatabase へは UTF-8 で渡す。
std::string ToUtf8(const std::filesystem::path& path){
	const std::u8string text = path.generic_u8string();
	return std::string(text.begin(), text.end());
}

bool IsPrefabFile(const std::filesystem::path& path){
	std::string extension = path.extension().string();
	std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
	return extension == ".prefab";
}

std::filesystem::path FromUtf8(const std::string& text){
	return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

int IndexOf(const char* value, const char* const* items, int count){
	for(int i = 0; i < count; ++i){
		if(std::string_view(items[i]) == value) return i;
	}
	return 0;
}

} // namespace

void AssetsBrowser::Initialize(EditorService* editor){
	resourceService = editor->resourceService;
	m_editor = editor;
	m_selectedPath = std::filesystem::path(ASSET_PATH).string();
	InvalidateFileSystemCache();

	fileIcon[FileIconType::FILE_UNDEFINED] = resourceService->Load<TextureData>(project::EngineAssetPath("Asset\\Texture\\UI\\FileIcon\\file_undefied.png"));
	// Folder tiles use the shared monochrome vector glyph. Keep bitmap icons
	// only for file formats whose thumbnails communicate actual file type.
	fileIcon[FileIconType::FILE_TEXT] = resourceService->Load<TextureData>(project::EngineAssetPath("Asset\\Texture\\UI\\FileIcon\\file_txt.png"));
	fileIcon[FileIconType::FILE_YAML] = resourceService->Load<TextureData>(project::EngineAssetPath("Asset\\Texture\\UI\\FileIcon\\file_yaml.png"));
	fileIcon[FileIconType::FILE_FBX] = resourceService->Load<TextureData>(project::EngineAssetPath("Asset\\Texture\\UI\\FileIcon\\file_fbx.png"));
	fileIcon[FileIconType::FILE_OBJ] = resourceService->Load<TextureData>(project::EngineAssetPath("Asset\\Texture\\UI\\FileIcon\\file_obj.png"));
	fileIcon[FileIconType::FILE_TTF] = resourceService->Load<TextureData>(project::EngineAssetPath("Asset\\Texture\\UI\\FileIcon\\file_ttf.png"));
}

void AssetsBrowser::Reveal(const std::string& path){
	const std::filesystem::path file = FromUtf8(path);
	m_selectedPath = file.parent_path().string();
	m_selectedAsset = ToUtf8(file);
	m_searchText[0] = '\0';
	m_importerFilter = 0;
	m_scrollToSelected = true;
	m_editor->GetUI<MenuBar>()->showAssetsBrowser = true;
	ImGui::SetWindowFocus("Assets Browser");
}

void AssetsBrowser::Finalize(){
	m_thumbnails.Stop();
	for(int i = 0; i < FileIconType::FILE_MAX; i++){
		fileIcon[i].reset();
	}
	ClearPreviewCache();
	InvalidateFileSystemCache();
}

void AssetsBrowser::Draw(const EditorDrawContext ctx){
	(void)ctx;
	bool* showAssetsBrowser = &m_editor->GetUI<MenuBar>()->showAssetsBrowser;
	if(!showAssetsBrowser || !*showAssetsBrowser){
		return;
	}

	const std::filesystem::path assetsRoot = ASSET_PATH;
	if(m_selectedPath.empty()){
		m_selectedPath = assetsRoot.string();
	}

	ImGuiWindowClass windowClass;
	windowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton;
	ImGui::SetNextWindowClass(&windowClass);

	if(!ImGui::Begin("Assets Browser", showAssetsBrowser, MImGui::StartupWindowFlags())){
		ImGui::End();
		return;
	}

	if(const assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
		const uint64_t revision = database->Revision();
		if(m_listedDatabaseRevision != revision){
			if(m_listedDatabaseRevision != UINT64_MAX) InvalidateFileSystemCache();
			m_listedDatabaseRevision = revision;
		}
	}

	if(m_fileSystemCacheInvalidationPending){
		m_directoryCache.clear();
		m_assetCache.clear();
		m_searchRevision = UINT64_MAX;
		m_fileSystemCacheInvalidationPending = false;
		m_thumbnails.Recheck();
	}

	const MImGui::Theme& modernTheme = MImGui::GetTheme();
	if(MImGui::Button(
		"Refresh",
		ImVec2(74.0f, modernTheme.compactHeight),
		MImGui::ButtonKind::Secondary
	)){
		// 外部で追加・削除されたファイルを取り込み、.meta の無い資産には .meta を作る。
		if(assets::AssetDatabase* database = assets::ActiveAssetDatabase()){
			const assets::AssetRefreshReport report = database->Refresh(true);
			AfterAssetOperation(true, std::to_string(report.assets) + " assets, " + std::to_string(report.metasCreated) + " .meta created");
		}
		InvalidateFileSystemCache();
		ClearPreviewCache();
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(110.0f);
	ImGui::Combo("##AssetTypeFilter", &m_importerFilter, kImporterFilters.data(), static_cast<int>(kImporterFilters.size()));
	if(ImGui::IsItemHovered()) ImGui::SetTooltip("種類で絞り込む (プロジェクト全体)");
	if(AssetHotReloadService* hotReload = AssetHotReloadService::Active()){
		// ISSUE-054: ファイルの変更を自動で読み直す。無効の間の変更は溜めておき、Apply / 有効化で反映する。
		ImGui::SameLine();
		bool autoReload = hotReload->IsEnabled();
		if(ImGui::Checkbox("Auto Reload", &autoReload)) hotReload->SetEnabled(autoReload);
		if(ImGui::IsItemHovered()){
			ImGui::SetTooltip("資産 (Texture / Model / .mtl / .meta) と Shader の変更を監視して、再起動せずに反映する");
		}
		const AssetHotReloadService::Status status = hotReload->GetStatus();
		if(!status.enabled && status.pending > 0){
			ImGui::SameLine();
			if(MImGui::Button(("Apply " + std::to_string(status.pending) + "###ApplyHotReload").c_str(), ImVec2(0.0f, modernTheme.compactHeight),
				MImGui::ButtonKind::Secondary)){
				hotReload->ApplyPending();
			}
			if(ImGui::IsItemHovered()) ImGui::SetTooltip("無効の間に変わったファイルを今すぐ反映する");
		}
	}
	if(!m_statusMessage.empty()){
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		if(m_statusIsError) ImGui::TextColored(modernTheme.dangerHover, "%s", m_statusMessage.c_str());
		else ImGui::TextDisabled("%s", m_statusMessage.c_str());
	}

	ImGui::Columns(2, "AssetColumns", true);
	static bool firstFrame = true;
	if(firstFrame){
		ImGui::SetColumnWidth(0, 400);
		firstFrame = false;
	}

	ImGui::BeginChild("LeftPane", ImVec2(0, 0), true, 0);
	std::error_code ec;
	if(std::filesystem::exists(assetsRoot, ec) && std::filesystem::is_directory(assetsRoot, ec)){
		ImGui::PushID("AssetsRoot");
		if(ImGui::TreeNodeEx("Assets", ImGuiTreeNodeFlags_DefaultOpen)){
			AcceptAssetDrop(assetsRoot);
			if(ImGui::IsItemClicked() && m_selectedPath != assetsRoot.string()){
				ClearPreviewCache();
				m_selectedPath = assetsRoot.string();
			}
			if(ImGui::BeginPopupContextItem()){
				if(ImGui::MenuItem("新しいフォルダを作成")){
					std::filesystem::path newFolder = assetsRoot / "NewFolder";
					int index = 1;
					while(std::filesystem::exists(newFolder)){
						newFolder = assetsRoot / ("NewFolder" + std::to_string(index++));
					}
					std::filesystem::create_directory(newFolder);
					InvalidateFileSystemCache();
				}
				ImGui::EndPopup();
			}
			DrawDirectoryTree(assetsRoot, m_selectedPath);
			ImGui::TreePop();
		}
		ImGui::PopID();
	} else{
		ImGui::TextColored(modernTheme.dangerHover, "Assets directory not found!");
	}
	ImGui::EndChild();

	ImGui::NextColumn();
	ImGui::BeginChild("RightPane", ImVec2(0, 0), true, 0);
	DrawAssetsInDirectory(m_selectedPath);
	ImGui::EndChild();

	ImGui::Columns(1);
	DrawOperationPopups();
	ImGui::End();
}

void AssetsBrowser::InvalidateFileSystemCache(){
	// Context menu操作中はキャッシュ配列を走査中の場合があるため、
	// 実際の破棄は次のDraw開始時まで遅延する。
	m_fileSystemCacheInvalidationPending = true;
}

const AssetsBrowser::CachedEntryList& AssetsBrowser::GetCachedDirectories(
	const std::filesystem::path& directory
){
	const std::string key = directory.lexically_normal().string();
	auto found = m_directoryCache.find(key);
	if(found != m_directoryCache.end()){
		return found->second;
	}

	CachedEntryList entries;
	std::error_code ec;
	for(std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)){
		const auto& entry = *it;
		if(!entry.is_directory(ec)) continue;

		CachedAssetEntry cached{};
		cached.path = entry.path();
		cached.name = cached.path.filename().string();
		cached.isDirectory = true;

		std::error_code childError;
		for(std::filesystem::directory_iterator childIt(cached.path, childError), childEnd;
			!childError && childIt != childEnd;
			childIt.increment(childError)){
			if(childIt->is_directory(childError)){
				cached.hasSubDirectories = true;
				break;
			}
		}
		entries.push_back(std::move(cached));
	}

	std::sort(entries.begin(), entries.end(), [](const CachedAssetEntry& a, const CachedAssetEntry& b){
		return a.name < b.name;
	});
	return m_directoryCache.emplace(key, std::move(entries)).first->second;
}

const AssetsBrowser::CachedEntryList& AssetsBrowser::GetCachedAssets(
	const std::filesystem::path& directory
){
	const std::string key = directory.lexically_normal().string();
	auto found = m_assetCache.find(key);
	if(found != m_assetCache.end()){
		return found->second;
	}

	CachedEntryList entries;
	std::error_code ec;
	for(std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)){
		const auto& entry = *it;
		const bool isDirectory = entry.is_directory(ec);
		const bool isFile = !ec && entry.is_regular_file(ec);
		if(!isDirectory && !isFile) continue;
		// .meta は資産と一体で扱う (Unity と同じく表示しない)。
		if(isFile && assets::IsMetaPath(ToUtf8(entry.path()))) continue;

		CachedAssetEntry cached{};
		cached.path = entry.path();
		cached.name = cached.path.filename().string();
		cached.isDirectory = isDirectory;
		entries.push_back(std::move(cached));
	}

	std::sort(entries.begin(), entries.end(), [](const CachedAssetEntry& a, const CachedAssetEntry& b){
		if(a.isDirectory != b.isDirectory) return a.isDirectory;
		return a.name < b.name;
	});
	return m_assetCache.emplace(key, std::move(entries)).first->second;
}

const AssetsBrowser::CachedEntryList& AssetsBrowser::GetSearchResults(
	const std::string& text,
	const std::string& importer
){
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	const uint64_t revision = database ? database->Revision() : 0;
	const std::string key = text + "\n" + importer;
	if(key == m_searchKey && revision == m_searchRevision){
		return m_searchResults;
	}
	m_searchKey = key;
	m_searchRevision = revision;
	m_searchResults.clear();
	if(!database) return m_searchResults;

	for(const assets::AssetRecord& record : database->Search({ text, importer, "" })){
		CachedAssetEntry cached{};
		cached.path = database->ToFileSystemPath(record);
		cached.name = cached.path.filename().string();
		cached.isDirectory = false;
		m_searchResults.push_back(std::move(cached));
	}
	return m_searchResults;
}

void AssetsBrowser::ClearPreviewCache(){
	for(auto& [key, tex] : previewCache){
		previewCache[key].reset();
		resourceService->Unload<TextureData>(key);
	}
	previewCache.clear();
}

void AssetsBrowser::DrawDirectoryTree(const std::filesystem::path& directory, std::string& selectedPath){
	// Recursive expansion may insert another cache entry and rehash the map.
	// Copy cached metadata so the current traversal remains valid.
	const CachedEntryList directories = GetCachedDirectories(directory);
	for(const CachedAssetEntry& entry : directories){
		const std::filesystem::path& path = entry.path;
		// Nested folders are lazy-opened. DefaultOpen here would enumerate the
		// complete Asset tree on the first frame and create a startup spike.
		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
			ImGuiTreeNodeFlags_SpanAvailWidth;
		if(!entry.hasSubDirectories){
			flags |= ImGuiTreeNodeFlags_Leaf;
		}

		const bool isSelected = selectedPath == path.string();
		if(isSelected) flags |= ImGuiTreeNodeFlags_Selected;

		ImGui::PushID(path.string().c_str());
		const bool opened = ImGui::TreeNodeEx(entry.name.c_str(), flags);

		// ファイル / フォルダをこのフォルダへドロップすると移動 (.meta ごと、参照は GUID で保たれる)。
		AcceptAssetDrop(path);
		if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)){
			const std::string fullPath = path.string();
			ImGui::SetDragDropPayload("ASSET_FOLDER", fullPath.c_str(), fullPath.size() + 1);
			ImGui::Text("Move: %s", entry.name.c_str());
			ImGui::EndDragDropSource();
		}

		if(ImGui::BeginPopupContextItem()){
			if(ImGui::MenuItem("新しいフォルダを作成")){
				std::filesystem::path newFolder = path / "NewFolder";
				int index = 1;
				while(std::filesystem::exists(newFolder)){
					newFolder = path / ("NewFolder" + std::to_string(index++));
				}
				std::filesystem::create_directory(newFolder);
				InvalidateFileSystemCache();
			}
			if(ImGui::MenuItem("材質グラフを作成")){
				MaterialGraphPanel::Open(MaterialGraphPanel::CreateFileIn(path));
				InvalidateFileSystemCache();
			}
			if(ImGui::MenuItem("名前を変更")){
				RequestRename(path);
			}
			if(ImGui::MenuItem("削除")){
				RequestDelete(path);
			}
			if(ImGui::MenuItem("エクスプローラーで開く")){
				ShellExecuteA(NULL, "open", path.string().c_str(), NULL, NULL, SW_SHOW);
			}
			ImGui::EndPopup();
		}

		if(ImGui::IsItemClicked() && selectedPath != path.string()){
			selectedPath = path.string();
			ClearPreviewCache();
		}

		if(opened){
			if(entry.hasSubDirectories) DrawDirectoryTree(path, selectedPath);
			ImGui::TreePop();
		}
		ImGui::PopID();
	}
}

void AssetsBrowser::DrawAssetsInDirectory(std::string& selectedPath){
	const std::filesystem::path path = selectedPath;

	float searchWidth = 160.0f;
	if(ImGui::GetContentRegionAvail().x * 0.34f > searchWidth){
		searchWidth = ImGui::GetContentRegionAvail().x * 0.34f;
	}
	char (&searchBuffer)[256] = m_searchText;
	const std::string importer = m_importerFilter > 0 ? kImporterFilters[m_importerFilter] : "";
	const bool searching = searchBuffer[0] != '\0' || !importer.empty();

	ImGui::AlignTextToFramePadding();
	if(searching) ImGui::TextDisabled("Search: project (%s)", importer.empty() ? "All" : importer.c_str());
	else ImGui::TextDisabled("%s", selectedPath.c_str());
	ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - searchWidth);
	MImGui::SearchField(
		"##AssetSearch",
		"Search assets...",
		searchBuffer,
		sizeof(searchBuffer),
		searchWidth
	);
	ImGui::Dummy(ImVec2(0.0f, 3.0f));

	// 選択中の資産があれば下に Import 設定を出す。
	const float settingsHeight = m_selectedAsset.empty() ? 0.0f : 150.0f;
	ImGui::BeginChild("Child", ImVec2(0, -settingsHeight), false, 0);

	const float itemSize = 70.0f;
	const float panelWidth = ImGui::GetContentRegionAvail().x;
	const float padding = 5.0f;
	int columnsCount = static_cast<int>(panelWidth / (itemSize + padding));
	if(columnsCount < 1) columnsCount = 1;

	// 検索語・種類フィルターがあればプロジェクト全体 (AssetDatabase) から探す。
	const CachedEntryList entries = searching ? GetSearchResults(searchBuffer, importer) : GetCachedAssets(path);
	int index = 0;
	for(const CachedAssetEntry& entry : entries){
		if(index % columnsCount != 0){
			ImGui::SameLine(0.0f, (panelWidth - itemSize * columnsCount) / columnsCount);
		}

		ImGui::PushID(entry.path.string().c_str());
		ImGui::BeginGroup();
		const ImVec2 cursorPos = ImGui::GetCursorPos();

		if(entry.isDirectory){
			if(MImGui::Button(
				"##Folder",
				ImVec2(itemSize, itemSize),
				MImGui::ButtonKind::Secondary
			)){
				ClearPreviewCache();
				selectedPath = entry.path.string();
			}
			AcceptAssetDrop(entry.path);
			if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)){
				const std::string fullPath = entry.path.string();
				ImGui::SetDragDropPayload("ASSET_FOLDER", fullPath.c_str(), fullPath.size() + 1);
				ImGui::Text("Move: %s", entry.name.c_str());
				ImGui::EndDragDropSource();
			}
		} else{
			if(MImGui::Button(
				"##ICON",
				ImVec2(itemSize, itemSize),
				MImGui::ButtonKind::Secondary
			)){
				m_selectedAsset = ToUtf8(entry.path);
				if(InputActionsInspector::IsInputActionsFile(entry.path)){
					InputActionsInspector::Inspect(entry.path);
					m_editor->selection.Clear();
				} else if(AnimatorEditorPanel::IsAnimatorFile(entry.path)){
					// ISSUE-060: .animator は Node Editor で開く。
					const std::u8string path = entry.path.u8string();
					AnimatorEditorPanel::Open(std::string(path.begin(), path.end()));
				} else if(clipedit::IsClipFile(entry.path)){
					ClipEditorPanel::Open(ToUtf8(entry.path));
				} else if(MaterialGraphPanel::IsGraphFile(entry.path)){
					MaterialGraphPanel::Open(ToUtf8(entry.path));
				}
			}
			// ISSUE-056: .prefab をダブルクリックすると Prefab 編集モードで、.scene は今の Scene を閉じて開く。
			if((IsPrefabFile(entry.path) || entry.path.extension() == L".scene") && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)){
				if(CommandPalette* palette = m_editor->GetUI<CommandPalette>()) palette->OpenAsset(ToUtf8(entry.path));
			}
			if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)){
				const std::string fullPath = entry.path.string();
				ImGui::SetDragDropPayload("ASSET_PATH", fullPath.c_str(), fullPath.size() + 1);
				ImGui::Text("Drag: %s", entry.name.c_str());
				ImGui::EndDragDropSource();
			}
		}
		if(ImGui::BeginPopupContextItem("##AssetContext")){
			DrawAssetContextMenu(entry);
			ImGui::EndPopup();
		}
		const bool tileHovered = ImGui::IsItemHovered();
		const bool tileActive = ImGui::IsItemActive();
		const ImVec2 tileMin = ImGui::GetItemRectMin();
		const ImVec2 tileMax = ImGui::GetItemRectMax();
		const ImVec2 afterCursorPos = ImGui::GetCursorPos();

		if(entry.isDirectory){
			const float glyphSize = 34.0f;
			MImGui::DrawEditorIcon(
				m_editor->icons.Get(EditorIcon::Assets),
				ImVec2(
					(tileMin.x + tileMax.x - glyphSize) * 0.5f,
					(tileMin.y + tileMax.y - glyphSize) * 0.5f
				),
				glyphSize,
				tileActive ? 0.58f : (tileHovered ? 1.0f : 0.76f)
			);
		} else{
			// 画面に出ている物だけ描く。モデルと Prefab は裏で描いた絵、無ければ種類の印。
			ID3D11ShaderResourceView* thumbnail = nullptr;
			if(AssetThumbnails::Supports(entry.path) && ImGui::IsRectVisible(tileMin, tileMax)){
				if(GraphicsContext* graphics = resourceService->GetGraphicsContext()) thumbnail = m_thumbnails.Get(graphics->GetDevice(), entry.path);
			}
			TextureData* icon = thumbnail ? nullptr : GetIconTexture(entry.path.string());
			if(thumbnail){
				ImGui::GetWindowDrawList()->AddImage(thumbnail, ImVec2(tileMin.x + 3.0f, tileMin.y + 3.0f), ImVec2(tileMax.x - 3.0f, tileMax.y - 3.0f),
					ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(ImVec4(1, 1, 1, tileActive ? 0.7f : 1.0f)));
			} else if(icon && icon->pTexture){
				ImVec2 iconSize(static_cast<float>(icon->Width), static_cast<float>(icon->Height));
				if(iconSize.x < iconSize.y){
					iconSize.x = iconSize.x * itemSize / iconSize.y;
					iconSize.y = itemSize;
					ImGui::SetCursorPos(ImVec2(cursorPos.x + (itemSize - iconSize.x) * 0.5f, cursorPos.y));
				} else{
					iconSize.y = iconSize.y * itemSize / iconSize.x;
					iconSize.x = itemSize;
					ImGui::SetCursorPos(ImVec2(cursorPos.x, cursorPos.y + (itemSize - iconSize.y) * 0.5f));
				}
				const ImVec4 imageColor = tileActive
					? ImVec4(1, 1, 1, 0.70f)
					: (tileHovered ? ImVec4(1, 1, 1, 0.88f) : ImVec4(1, 1, 1, 1));
				ImGui::Image(icon->pTexture.Get(), iconSize, ImVec2(0, 0), ImVec2(1, 1), imageColor, ImVec4(0, 0, 0, 0));
				ImGui::SetCursorPos(afterCursorPos);
			}
			if(!m_selectedAsset.empty() && m_selectedAsset == ToUtf8(entry.path)){
				ImGui::GetWindowDrawList()->AddRect(tileMin, tileMax, ImGui::GetColorU32(MImGui::GetTheme().accent), 6.0f, 0, 2.0f);
				if(std::exchange(m_scrollToSelected, false)) ImGui::SetScrollHereY(0.5f);
			}
		}

		std::string displayName = entry.name;
		const float maxTextWidth = itemSize;
		if(ImGui::CalcTextSize(displayName.c_str()).x > maxTextWidth){
			int len = static_cast<int>(displayName.size());
			while(len > 0 && ImGui::CalcTextSize((displayName.substr(0, len) + "...").c_str()).x > maxTextWidth){
				--len;
			}
			displayName = displayName.substr(0, len) + "...";
		}
		ImGui::TextUnformatted(displayName.c_str());
		if(ImGui::IsItemHovered()){
			ImGui::SetTooltip("%s", searching ? entry.path.string().c_str() : entry.name.c_str());
		}
		ImGui::EndGroup();
		ImGui::PopID();
		++index;
	}
	if(searching && entries.empty()) ImGui::TextDisabled("No assets match.");
	ImGui::EndChild();

	if(!m_selectedAsset.empty()) DrawImportSettings();
}

// ---- ISSUE-053: AssetDatabase 操作 ----------------------------------------

void AssetsBrowser::DrawAssetContextMenu(const CachedAssetEntry& entry){
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	if(ImGui::MenuItem("名前を変更")) RequestRename(entry.path);
	if(!entry.isDirectory && ImGui::MenuItem("複製", nullptr, false, database != nullptr)){
		std::string error;
		const auto copy = database->Duplicate(ToUtf8(entry.path), &error);
		AfterAssetOperation(copy.has_value(), copy ? "複製: " + *copy : "複製に失敗: " + error);
	}
	if(ImGui::MenuItem("削除")) RequestDelete(entry.path);
	if(!entry.isDirectory && IsPrefabFile(entry.path)){
		// ISSUE-056: Prefab の編集モードと Variant。
		ImGui::Separator();
		if(ImGui::MenuItem("Prefab を開く")){
			m_editor->sceneManager->RequestOpenPrefabStage(ToUtf8(entry.path));
			PrefabInspectorPanel::Invalidate();
		}
		if(ImGui::MenuItem("Prefab Variant を作成")){
			const std::filesystem::path directory = entry.path.parent_path();
			const std::string stem = ToUtf8(entry.path.stem());
			std::filesystem::path variant = directory / FromUtf8(stem + " Variant.prefab");
			for(int number = 2; std::filesystem::exists(variant) && number < 1000; ++number){
				variant = directory / FromUtf8(stem + " Variant " + std::to_string(number) + ".prefab");
			}
			std::vector<SceneContext*> contexts;
			if(m_editor->sceneManager) contexts = m_editor->sceneManager->GetAllSceneContexts();
			SceneContext* context = contexts.empty() ? nullptr : contexts.front();
			std::string error;
			const bool ok = PrefabSystem::CreateVariant(context, ToUtf8(entry.path), ToUtf8(variant), &error);
			AfterAssetOperation(ok, ok ? "Prefab Variant を作成: " + ToUtf8(variant) : "Prefab Variant の作成に失敗: " + error);
		}
	}
	ImGui::Separator();
	if(!entry.isDirectory){
		const auto record = database ? database->FindByPath(ToUtf8(entry.path)) : std::nullopt;
		if(ImGui::MenuItem("GUID をコピー", nullptr, false, record.has_value())){
			ImGui::SetClipboardText(record->guid.ToString().c_str());
		}
		if(ImGui::MenuItem("Import 設定")) m_selectedAsset = ToUtf8(entry.path);
	}
	if(ImGui::MenuItem("エクスプローラーで表示")){
		const std::wstring arguments = L"/select,\"" + std::filesystem::absolute(entry.path).wstring() + L"\"";
		ShellExecuteW(NULL, L"open", L"explorer.exe", arguments.c_str(), NULL, SW_SHOW);
	}
}

void AssetsBrowser::AcceptAssetDrop(const std::filesystem::path& targetDirectory){
	if(!ImGui::BeginDragDropTarget()) return;
	for(const char* type : { "ASSET_PATH", "ASSET_FOLDER" }){
		if(const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)){
			const std::filesystem::path source = static_cast<const char*>(payload->Data);
			MoveAsset(source, targetDirectory);
		}
	}
	ImGui::EndDragDropTarget();
}

void AssetsBrowser::MoveAsset(const std::filesystem::path& source, const std::filesystem::path& targetDirectory){
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	if(!database) return;
	const std::filesystem::path destination = targetDirectory / source.filename();
	if(source.lexically_normal() == destination.lexically_normal()) return;
	std::string error;
	const bool moved = database->Move(ToUtf8(source), ToUtf8(destination), &error);
	if(moved && m_selectedAsset == ToUtf8(source)) m_selectedAsset = ToUtf8(destination);
	AfterAssetOperation(moved, moved ? "移動: " + ToUtf8(destination) : "移動に失敗: " + error);
}

void AssetsBrowser::RequestRename(const std::filesystem::path& target){
	renameTarget = target;
	const std::string name = ToUtf8(target.filename());
	strncpy_s(newNameBuffer, name.c_str(), _TRUNCATE);
	openRename = true;
}

void AssetsBrowser::RequestDelete(const std::filesystem::path& target){
	deleteTarget = target;
	openDelete = true;
}

void AssetsBrowser::AfterAssetOperation(bool succeeded, const std::string& message){
	m_statusMessage = message;
	m_statusIsError = !succeeded;
	if(m_editor && m_editor->debugLogSystem){
		if(succeeded) m_editor->debugLogSystem->Info(message, "AssetsBrowser");
		else m_editor->debugLogSystem->Error(message, "AssetsBrowser");
	}
	InvalidateFileSystemCache();
	ClearPreviewCache();
}

void AssetsBrowser::DrawOperationPopups(){
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	if(openRename){
		ImGui::OpenPopup("名前を変更");
		openRename = false;
	}
	if(ImGui::BeginPopupModal("名前を変更", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
		ImGui::TextDisabled("%s", ToUtf8(renameTarget).c_str());
		MImGui::TextField(
			"新しい名前",
			newNameBuffer,
			IM_ARRAYSIZE(newNameBuffer),
			0,
			260.0f
		);
		if(MImGui::PrimaryButton("OK") && database){
			std::string error;
			const std::string source = ToUtf8(renameTarget);
			const bool renamed = database->Rename(source, newNameBuffer, &error);
			if(renamed && m_selectedAsset == source) m_selectedAsset = ToUtf8(renameTarget.parent_path() / FromUtf8(newNameBuffer));
			if(renamed && m_selectedPath == renameTarget.string()) m_selectedPath = (renameTarget.parent_path() / FromUtf8(newNameBuffer)).string();
			AfterAssetOperation(renamed, renamed ? std::string("名前を変更: ") + newNameBuffer : "名前の変更に失敗: " + error);
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if(MImGui::Button("キャンセル")) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	if(openDelete){
		ImGui::OpenPopup("削除の確認");
		openDelete = false;
	}
	if(ImGui::BeginPopupModal("削除の確認", nullptr, ImGuiWindowFlags_AlwaysAutoResize)){
		ImGui::Text("%s を削除します (.meta も削除)。元に戻せません。", ToUtf8(deleteTarget).c_str());
		ImGui::TextDisabled("この資産を GUID で参照している Scene / Prefab は参照を失います。");
		if(MImGui::Button("削除", ImVec2(0, 0), MImGui::ButtonKind::Danger) && database){
			std::string error;
			const bool deleted = database->Delete(ToUtf8(deleteTarget), &error);
			if(deleted && m_selectedAsset == ToUtf8(deleteTarget)) m_selectedAsset.clear();
			if(deleted && m_selectedPath == deleteTarget.string()) m_selectedPath = std::filesystem::path(ASSET_PATH).string();
			AfterAssetOperation(deleted, deleted ? "削除: " + ToUtf8(deleteTarget) : "削除に失敗: " + error);
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if(MImGui::Button("キャンセル")) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
}

void AssetsBrowser::DrawImportSettings(){
	assets::AssetDatabase* database = assets::ActiveAssetDatabase();
	ImGui::Separator();
	const auto record = database ? database->FindByPath(m_selectedAsset) : std::nullopt;
	if(!record){
		ImGui::TextDisabled("%s (AssetDatabase に未登録)", m_selectedAsset.c_str());
		if(MImGui::Button("閉じる")) m_selectedAsset.clear();
		return;
	}
	if(!(record->guid == m_editGuid)){
		m_editGuid = record->guid;
		m_editTexture = assets::TextureImportSettings::From(record->meta.settings);
		m_editModel = assets::ModelImportSettings::From(record->meta.settings);
	}

	ImGui::Text("%s", record->path.c_str());
	ImGui::TextDisabled("GUID %s  /  Importer %s", record->guid.ToString().c_str(), record->meta.importer.c_str());
	ImGui::SameLine();
	if(ImGui::SmallButton("Copy GUID")) ImGui::SetClipboardText(record->guid.ToString().c_str());

	bool editable = false;
	if(record->meta.importer == "Texture"){
		editable = true;
		ImGui::Checkbox("sRGB", &m_editTexture.sRGB);
		ImGui::SameLine();
		ImGui::Checkbox("Generate Mips", &m_editTexture.generateMips);
		ImGui::SameLine();
		int compression = IndexOf(m_editTexture.compression.c_str(), kCompressionModes.data(), static_cast<int>(kCompressionModes.size()));
		ImGui::SetNextItemWidth(90.0f);
		if(ImGui::Combo("Compression", &compression, kCompressionModes.data(), static_cast<int>(kCompressionModes.size()))){
			m_editTexture.compression = kCompressionModes[compression];
		}
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("BC 圧縮は予約 (現状は None として読み込む)");
	} else if(record->meta.importer == "Model"){
		editable = true;
		ImGui::SetNextItemWidth(120.0f);
		ImGui::DragFloat("Scale", &m_editModel.scale, 0.01f, 0.0001f, 10000.0f, "%.4f");
		ImGui::SameLine();
		int axis = IndexOf(m_editModel.upAxis.c_str(), kUpAxisModes.data(), static_cast<int>(kUpAxisModes.size()));
		ImGui::SetNextItemWidth(80.0f);
		if(ImGui::Combo("Up Axis", &axis, kUpAxisModes.data(), static_cast<int>(kUpAxisModes.size()))){
			m_editModel.upAxis = kUpAxisModes[axis];
		}
		if(ImGui::IsItemHovered()) ImGui::SetTooltip("Auto: Component の isBlender に従う / Z: Z-up を Y-up へ変換");
	} else {
		ImGui::TextDisabled("この種類に Import 設定はありません。");
	}

	if(editable && MImGui::PrimaryButton("Apply")){
		assets::ImportSettings settings = record->meta.settings;
		if(record->meta.importer == "Texture") m_editTexture.WriteTo(settings);
		else m_editModel.WriteTo(settings);
		std::string error;
		const bool saved = database->SaveImportSettings(record->guid, settings, &error);
		AfterAssetOperation(saved, saved ? "Import 設定を保存 (次に読み込んだときに反映)" : "Import 設定の保存に失敗: " + error);
	}
	ImGui::SameLine();
	if(MImGui::Button("閉じる")){
		m_selectedAsset.clear();
		m_editGuid = {};
	}
}

TextureData* AssetsBrowser::GetIconTexture(std::string filepath){

	FileIconType type = FileIconType::FILE_UNDEFINED;
	std::string ext = GetFileExtension(filepath);

	if(ext == ".wav"){

	}
	if(ext == ".txt"){
		type = FileIconType::FILE_TEXT;
	}
	if(ext == ".yaml"){
		type = FileIconType::FILE_YAML;
	}
	if(ext == ".fbx"){
		type = FileIconType::FILE_FBX;
	}
	if(ext == ".obj"){
		type = FileIconType::FILE_OBJ;
	}
	if(ext == ".ttf"){
		type = FileIconType::FILE_TTF;
	}
	if(ext == ".png" || ext == ".tga" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp"){
		// キャッシュされていればそれを返す（重複読み込みを避ける）
		auto it = previewCache.find(filepath);
		if(it != previewCache.end() && it->second->pTexture){
			return it->second.get();
		}
		// 初回読み込み → テクスチャ作成
		auto tex = resourceService->Load<TextureData>(filepath);
		if(tex){
			previewCache[filepath] = tex;
			tex.reset();
			return previewCache[filepath].get();
		}
	}

	return fileIcon[type].get();
}
