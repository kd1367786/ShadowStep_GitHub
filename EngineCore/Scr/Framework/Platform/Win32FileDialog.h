#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <Windows.h>
#include <filesystem>
#include <string>

namespace Win32FileDialog
{
	ENGINECORE_API bool OpenSingleFileDialog(
		HWND owner,
		std::string& pathUtf8,
		const std::filesystem::path& defaultDirIfEmpty,
		const wchar_t* filter,
		const wchar_t* defaultExtension,
		const wchar_t* title);
	ENGINECORE_API bool OpenFolderDialog(
		HWND owner,
		std::string& folderUtf8,
		const std::filesystem::path& defaultDirIfEmpty,
		const wchar_t* title);
	ENGINECORE_API bool OpenFolderInExplorer(const std::string& folderUtf8);
	ENGINECORE_API bool OpenModelFileDialog(HWND owner, std::string& pathUtf8);
	ENGINECORE_API bool OpenTextureFileDialog(HWND owner, std::string& pathUtf8);
	ENGINECORE_API bool OpenSoundFileDialog(HWND owner, std::string& pathUtf8);
	ENGINECORE_API bool OpenHdrFileDialog(HWND owner, char* outPathUtf8, size_t outPathSize, bool keepCurrentFileName = false);
	ENGINECORE_API bool OpenColorGradingLutFileDialog(HWND owner, char* outPathUtf8, size_t outPathSize, bool keepCurrentFileName = false);

	ENGINECORE_API std::string FindBestHdrInAssetEnvironment();
	ENGINECORE_API std::string ResolveDefaultHdrPath();
	ENGINECORE_API std::string ResolveValidHdrFallback(const char* preferredUtf8);
}
