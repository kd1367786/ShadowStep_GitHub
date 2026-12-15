#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <filesystem>
#include <string>

namespace Win32PathUtils
{
	ENGINECORE_API std::wstring Utf8ToWidePath(const char* utf8);
	ENGINECORE_API std::string WideToUtf8Path(const std::wstring& wide);
	ENGINECORE_API std::filesystem::path Utf8ToFsPath(const std::string& utf8);
	ENGINECORE_API std::string FsPathToUtf8Generic(const std::filesystem::path& path);
	ENGINECORE_API std::string NormalizeSlashes(std::string path);
	ENGINECORE_API std::string MakeRelativeUtf8PathNoThrow(const std::filesystem::path& path, const std::filesystem::path& base);
	ENGINECORE_API std::filesystem::path GetProjectRootPath();
	ENGINECORE_API std::string MakePortableProjectPathUtf8NoThrow(const char* pathUtf8);
	ENGINECORE_API std::string ResolvePortableProjectPathUtf8NoThrow(const char* pathUtf8);
	ENGINECORE_API bool ProjectFileExistsUtf8NoThrow(const char* pathUtf8);

	ENGINECORE_API bool FileExistsWideNoThrow(const std::wstring& path);
	ENGINECORE_API bool DirectoryExistsWideNoThrow(const std::wstring& path);
	ENGINECORE_API bool FileExistsUtf8NoThrow(const char* pathUtf8);

	ENGINECORE_API std::wstring GetModuleDirWide();
	ENGINECORE_API std::filesystem::path GetExeDirPath();
	ENGINECORE_API std::wstring ParentDirWide(const std::wstring& path);

	ENGINECORE_API std::wstring FindAssetSubDirectoryFrom(std::wstring base, const wchar_t* assetSubDirectory);
	ENGINECORE_API std::wstring GetAssetSubDirectoryWide(const wchar_t* assetSubDirectory);
	ENGINECORE_API std::wstring GetAssetEnvironmentDirWide();
	ENGINECORE_API std::wstring GetAssetColorGradingDirWide();
	ENGINECORE_API std::wstring GetAssetSoundDirWide();

	ENGINECORE_API std::wstring GetProjectDataRenderFilePathWide(const wchar_t* fileName);
	ENGINECORE_API std::string GetProjectDataRenderFilePathUtf8(const wchar_t* fileName);
}
