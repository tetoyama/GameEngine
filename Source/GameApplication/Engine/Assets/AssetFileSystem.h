// =======================================================================
//
// AssetFileSystem.h
//
// Asset Access Layer。Game runtime は資産をパス文字列 ("Asset/Model/cube.obj")
// で要求し、どこから読むかはここで決める。
//
//   DirectoryAssetSource : ディレクトリ (Project Root / Engine Root)
//   PackAssetSource      : .gepak アーカイブ (AssetPack.h)
//
// AssetFileSystem は Source を Mount 順に探す。Project mode の既定は
// [Project Root, Engine Root] で、ProjectAssetPaths.h の ResolveAssetFsPath
// (Project → Engine フォールバック) と同じ解決順になる。
//
// OS / Engine Service 非依存 (std::filesystem のみ)。
//
// =======================================================================
#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/AssetPack.h"

namespace assets {

// 読み出した資産。Pack 由来ならアーカイブ内への参照、ディレクトリ由来なら所有バッファ。
class AssetBlob {
public:
	AssetBlob() = default;
	explicit AssetBlob(std::vector<std::byte> owned) : m_owned(std::move(owned)), m_view(m_owned) {}
	explicit AssetBlob(std::span<const std::byte> borrowed) : m_view(borrowed) {}
	AssetBlob(AssetBlob&& other) noexcept { *this = std::move(other); }
	AssetBlob& operator=(AssetBlob&& other) noexcept {
		const bool owned = !other.m_owned.empty() && other.m_view.data() == other.m_owned.data();
		m_owned = std::move(other.m_owned);
		m_view = owned ? std::span<const std::byte>(m_owned) : other.m_view;
		other.m_view = {};
		return *this;
	}
	std::span<const std::byte> Bytes() const { return m_view; }
	std::string_view Text() const { return { reinterpret_cast<const char*>(m_view.data()), m_view.size() }; }
	size_t Size() const { return m_view.size(); }
private:
	std::vector<std::byte> m_owned;
	std::span<const std::byte> m_view;
};

class IAssetSource {
public:
	virtual ~IAssetSource() = default;
	virtual std::string Describe() const = 0;
	virtual bool Exists(std::string_view path) const = 0;
	virtual std::optional<AssetBlob> Read(std::string_view path) const = 0;
	// この Source が持つ `.meta` の論理パス ("Asset/Model/cube.obj.meta")。GUID → パス表を作るのに使う。
	virtual std::vector<std::string> ListMetaFiles() const { return {}; }
};

class DirectoryAssetSource final : public IAssetSource {
public:
	explicit DirectoryAssetSource(std::filesystem::path root) : m_root(std::move(root)) {}
	std::string Describe() const override;
	bool Exists(std::string_view path) const override;
	std::optional<AssetBlob> Read(std::string_view path) const override;
	// <Root>/Asset 以下を再帰的に走査する。
	std::vector<std::string> ListMetaFiles() const override;
	// 実ファイルのパス (大文字小文字が違っても見つける)。無ければ nullopt。
	std::optional<std::filesystem::path> Locate(std::string_view path) const;
	const std::filesystem::path& Root() const { return m_root; }
private:
	std::filesystem::path m_root;
};

class PackAssetSource final : public IAssetSource {
public:
	static std::unique_ptr<PackAssetSource> Open(const std::filesystem::path& file, std::string* error = nullptr);
	static std::unique_ptr<PackAssetSource> FromMemory(std::vector<std::byte> bytes, std::string name, std::string* error = nullptr);
	std::string Describe() const override { return "pack:" + m_name; }
	bool Exists(std::string_view path) const override { return m_reader.Find(path) != nullptr; }
	std::optional<AssetBlob> Read(std::string_view path) const override;
	std::vector<std::string> ListMetaFiles() const override;
	const AssetPackReader& Reader() const { return m_reader; }
private:
	AssetPackReader m_reader;
	std::string m_name;
};

class AssetFileSystem {
public:
	void Mount(std::unique_ptr<IAssetSource> source) { m_sources.push_back(std::move(source)); }
	bool Exists(std::string_view path) const;
	std::optional<AssetBlob> Read(std::string_view path) const;
	// どの Source から読めるか ("pack:Starter.gepak" 等)。診断用。
	std::string Where(std::string_view path) const;
	const std::vector<std::unique_ptr<IAssetSource>>& Sources() const { return m_sources; }
	bool Empty() const { return m_sources.empty(); }
private:
	std::vector<std::unique_ptr<IAssetSource>> m_sources;
};

// 拡張子 (小文字, '.' 付き)。"Asset\\Model\\Cube.OBJ" → ".obj"
std::string AssetExtension(std::string_view path);

} // namespace assets
