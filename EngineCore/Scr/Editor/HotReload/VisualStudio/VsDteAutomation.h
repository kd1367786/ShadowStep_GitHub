#pragma once

// 起動中のVisual Studio(DTE/COM)を操作してファイル追加・除外・オープンを行う。

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include <OleAuto.h>

namespace HotReloadTools
{

	bool CallDispatchMethod(IDispatch* disp, const wchar_t* name, VARIANT* outResult = nullptr, VARIANT* args = nullptr, UINT argCount = 0);


	bool TryGetRunningVsDteForSolution(const std::filesystem::path& solutionPath, IDispatch** outDte, std::string& outMessage);


	bool TryGetTopLevelProjectByName(IDispatch* dte, const wchar_t* projectName, IDispatch** outProject);


	bool TryFindTopLevelProjectItemByFile(IDispatch* project, const std::filesystem::path& filePath, IDispatch** outItem);


	bool TryRemoveFileFromRunningVisualStudioProject(const std::filesystem::path& solutionPath,
		const wchar_t* projectName,
		const std::filesystem::path& filePath,
		std::string& outMessage);


	bool TryOpenFileInRunningVisualStudio(const std::filesystem::path& solutionPath,
		const wchar_t* projectName,
		const std::filesystem::path& filePath,
		std::string& outMessage);


	bool TryAddFileToRunningVisualStudioProject(const std::filesystem::path& solutionPath,
		const wchar_t* projectName,
		const std::filesystem::path& filePath,
		bool openAfterAdd,
		std::string& outMessage);

}
