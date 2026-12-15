#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace AssetMeta
{
	enum class AssetType : std::uint8_t
	{
		Unknown = 0,
		Scene,
		Model,
		Texture,
		Animation,
		Effect,
		Sound,
		Font,
		Other,
	};

	struct CacheLookup
	{
		std::string guid;
		std::filesystem::path metaPath;
		std::filesystem::path cachePath;
		std::uint64_t validationToken = 0;
		bool valid = false;
	};

	// source の横に <source>.meta を保証する。
	// Scene の既存 .json.meta は上書きせず、root["assetMeta"] だけをmergeする。
	ENGINECORE_API void EnsureMeta(
		const std::filesystem::path& source,
		AssetType type,
		const std::vector<std::filesystem::path>& logicalDependencies = {});

	// GUIDベースの安定したcache pathを返す。
	// cacheの妥当性はsource + validationDependenciesの size/write-time とcacheVersionで判定する。
	// 元assetの更新でcacheファイル名を増殖させないのが目的。
	ENGINECORE_API CacheLookup ResolveCache(
		const std::filesystem::path& source,
		AssetType type,
		std::string_view cacheName,
		std::uint32_t cacheVersion,
		const std::filesystem::path& cacheDirectory,
		std::string_view extension,
		std::string_view variant = {},
		const std::vector<std::filesystem::path>& validationDependencies = {},
		const std::vector<std::filesystem::path>& logicalDependencies = {});

	// 元ファイルがすでに実行向けバイナリ（wav/xwb/font等）の場合に、GUID固定名へ
	// 1回だけatomic copyして以後の実行で再利用する。重い変換は行わない。
	ENGINECORE_API CacheLookup EnsureSourceCopyCache(
		const std::filesystem::path& source,
		AssetType type,
		std::string_view cacheName,
		std::uint32_t cacheVersion,
		const std::filesystem::path& cacheDirectory,
		std::string_view extension,
		std::string_view variant = {},
		const std::vector<std::filesystem::path>& logicalDependencies = {});

	// ResolveCacheで得たcachePathへの生成が成功したあとに呼ぶ。
	ENGINECORE_API void CommitCache(
		const std::filesystem::path& source,
		AssetType type,
		std::string_view cacheName,
		std::uint32_t cacheVersion,
		const std::filesystem::path& cachePath,
		const std::vector<std::filesystem::path>& validationDependencies = {},
		const std::vector<std::filesystem::path>& logicalDependencies = {});

	// Sceneの.scene.binなど、cache pathを呼び出し側で決めているものをmetaへ登録する。
	ENGINECORE_API void CommitExternalCache(
		const std::filesystem::path& source,
		AssetType type,
		std::string_view cacheName,
		std::uint32_t cacheVersion,
		const std::filesystem::path& cachePath,
		const std::vector<std::filesystem::path>& validationDependencies = {},
		const std::vector<std::filesystem::path>& logicalDependencies = {});

	// 既存metaに保存されているdependency pathを取得する。glTFの2回目以降で
	// sibling directory全走査を避けるために使う。
	ENGINECORE_API std::vector<std::filesystem::path> GetRecordedDependencies(
		const std::filesystem::path& source);


	// 拡張子から共通Asset種別を判定する。Scene/Model/Texture/Effect/Sound/Fontの
	// 判定を各ローダーで重複させないための共通入口。
	ENGINECORE_API AssetType GuessAssetType(const std::filesystem::path& source);

	ENGINECORE_API std::string GetGuid(const std::filesystem::path& source, AssetType type);
	ENGINECORE_API std::filesystem::path GetMetaPath(const std::filesystem::path& source);
	ENGINECORE_API const char* ToString(AssetType type);
}
