#pragma once

// 生成先フォルダ・テンプレートルート・ファイル選択ダイアログ等のパス解決。

#include "Editor/HotReload/HotReloadEditorCommon.h"

namespace HotReloadTools
{
	struct GeneratorPickedPathState
	{
		std::filesystem::path selectedPath;
		bool selectedIsFolder = false;
	};


	struct GeneratedSubdirCache
	{
		std::vector<std::string> items;
		int selectedIndex = 0;
		std::wstring lastDllPath;
		std::filesystem::path lastBaseDir;
	};


	GeneratorPickedPathState& HotReloadGeneratorPickedPathState();


	std::filesystem::path ResolveHotReloadPluginProjectDirFromSolutionDir(const std::filesystem::path& solutionDir);


	std::filesystem::path ResolveHotReloadPluginProjectDirFromDllPath(const std::wstring& dllPathW);


	std::filesystem::path GetHotReloadGeneratedRootDir(const std::wstring& dllPathW);


	std::filesystem::path GetHotReloadTemplateBaseRootDir(const std::wstring& dllPathW, int kindIndex);


	const char* GetHotReloadTemplateBaseRootLabel(int kindIndex);


	std::filesystem::path NormalizePathForCompare(std::filesystem::path p);


	bool TryGetRelativePathIfUnderRoot(const std::filesystem::path& path,
		const std::filesystem::path& root,
		std::filesystem::path& outRel);


	bool PickPathWithWindowsDialog(bool pickFolder, const std::filesystem::path& initialFolder, std::filesystem::path& outPath, std::string& outMessage);


	GeneratedSubdirCache& HotReloadGeneratedSubdirCache();


	void RefreshGeneratedSubdirCache(const std::wstring& dllPathW, int kindIndex);


	bool GeneratedSubdirComboGetter(void* data, int idx, const char** outText);

}
