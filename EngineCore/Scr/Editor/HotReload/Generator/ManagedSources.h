#pragma once

// 生成済みソースの一覧取得と削除（ゴミ箱退避・プロジェクトからの除外）。

#include "Editor/HotReload/HotReloadEditorCommon.h"

namespace HotReloadTools
{
	struct HotReloadManagedSourceItem
	{
		std::string name;
		std::string kindLabel;
		std::filesystem::path hPath;
		std::filesystem::path cppPath;
		std::filesystem::path dir;
		bool hasHeader = false;
		bool hasCpp = false;
	};


	struct HotReloadManagedSourceState
	{
		std::vector<HotReloadManagedSourceItem> items;
		int selectedIndex = -1;
		bool moveToTrash = true;
		bool deleteHeader = true;
		bool deleteCpp = true;
		bool showOnlyBrokenPair = false;
		int kindFilter = 0;
		char searchText[128] = {};
		std::string status;
		bool hasRefreshedOnce = false;
		std::wstring lastRefreshDllPath;
	};


	HotReloadManagedSourceState& HotReloadManagedSources();


	bool RefreshHotReloadManagedSourceList(const std::wstring& dllPathW, std::string& outMessage);


	bool DeleteHotReloadManagedSourceItem(const std::wstring& dllPathW,
		const HotReloadManagedSourceItem& item,
		bool deleteHeader,
		bool deleteCpp,
		bool moveToTrash,
		std::string& outMessage);

}
