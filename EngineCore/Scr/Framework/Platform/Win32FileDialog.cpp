#include "Pch.h"
#include "Framework/Platform/Win32FileDialog.h"

#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Core/ProjectSettingsBridge.h"

#include <commdlg.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <cwchar>

#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")

namespace
{
	constexpr size_t kDialogPathBufferChars = MAX_PATH * 4;
	constexpr int kHdrScorePreferredSky = 0;
	constexpr int kHdrScoreSky = 10;
	constexpr int kHdrScoreClearDay = 20;
	constexpr int kHdrScoreDusk = 30;
	constexpr int kHdrScoreNight = 80;
	constexpr int kHdrScoreOther = 500;
}

namespace Win32FileDialog
{

	bool OpenSingleFileDialog(
		HWND owner,
		std::string& pathUtf8,
		const std::filesystem::path& defaultDirIfEmpty,
		const wchar_t* filter,
		const wchar_t* defaultExtension,
		const wchar_t* title)
	{
		namespace fs = std::filesystem;

		try
		{
			std::error_code ec;
			fs::path current = fs::current_path(ec);
			if (ec) current.clear();

			const fs::path projectRoot = Win32PathUtils::GetProjectRootPath();
			const fs::path baseDir = !projectRoot.empty() ? projectRoot : current;

			auto makeAbsoluteFromProject = [&](fs::path value) -> fs::path
			{
				if (value.empty()) return fs::path();
				if (value.is_relative() && !baseDir.empty())
				{
					value = baseDir / value;
				}
				return value.lexically_normal();
			};

			fs::path currentPath;
			if (!pathUtf8.empty())
			{
				const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
				currentPath = Win32PathUtils::Utf8ToFsPath(resolved.empty() ? pathUtf8 : resolved);
				currentPath = makeAbsoluteFromProject(currentPath);
			}

			const bool currentFileExists = !currentPath.empty() && Win32PathUtils::FileExistsWideNoThrow(currentPath.wstring());
			const bool currentDirectoryExists = !currentPath.empty() && Win32PathUtils::DirectoryExistsWideNoThrow(currentPath.wstring());

			fs::path initialDirPath;
			if (currentFileExists)
			{
				initialDirPath = currentPath.parent_path();
			}
			else if (currentDirectoryExists)
			{
				initialDirPath = currentPath;
			}
			else if (!currentPath.empty())
			{
				const fs::path parent = currentPath.parent_path();
				if (!parent.empty() && Win32PathUtils::DirectoryExistsWideNoThrow(parent.wstring()))
				{
					initialDirPath = parent;
				}
			}

			if (initialDirPath.empty())
			{
				initialDirPath = makeAbsoluteFromProject(defaultDirIfEmpty);
			}
			if (initialDirPath.empty())
			{
				initialDirPath = baseDir.empty() ? current : baseDir;
			}

			// Asset/Model などの既定フォルダがまだ無い時に Explorer の Home へ落ちないよう、
			// 開ける場所を必ず実在するフォルダへ正規化する。
			if (!initialDirPath.empty())
			{
				fs::create_directories(initialDirPath, ec);
				ec.clear();
				if (!Win32PathUtils::DirectoryExistsWideNoThrow(initialDirPath.wstring()))
				{
					initialDirPath = baseDir.empty() ? current : baseDir;
				}
			}

			wchar_t fileName[kDialogPathBufferChars]{};
			if (currentFileExists)
			{
				// フルパスを lpstrFile に入れると、既存モデルのあるフォルダを開き、
				// そのファイル名を選択状態にできる。ファイル名だけだと環境によって Home に戻ることがある。
				const std::wstring currentWide = currentPath.wstring();
				wcsncpy_s(fileName, currentWide.c_str(), _TRUNCATE);
			}
			else if (!currentPath.empty())
			{
				const std::wstring fileOnlyWide = currentPath.filename().wstring();
				wcsncpy_s(fileName, fileOnlyWide.c_str(), _TRUNCATE);
			}

			const std::wstring initialDir = initialDirPath.wstring();

			OPENFILENAMEW ofn{};
			ofn.lStructSize = sizeof(ofn);
			ofn.hwndOwner = owner;
			ofn.lpstrInitialDir = initialDir.empty() ? nullptr : initialDir.c_str();
			ofn.lpstrFile = fileName;
			ofn.nMaxFile = static_cast<DWORD>(sizeof(fileName) / sizeof(fileName[0]));
			ofn.lpstrFilter = filter;
			ofn.lpstrDefExt = defaultExtension;
			ofn.lpstrTitle = title;
			ofn.nFilterIndex = 1;
			ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

			if (!::GetOpenFileNameW(&ofn))
			{
				return false;
			}

			const fs::path selectedPath = fs::path(std::wstring(fileName)).lexically_normal();
			const std::string selectedAbsoluteUtf8 = Win32PathUtils::FsPathToUtf8Generic(selectedPath);
			std::string selectedUtf8 = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(selectedAbsoluteUtf8.c_str());
			if (selectedUtf8.empty())
			{
				selectedUtf8 = Win32PathUtils::MakeRelativeUtf8PathNoThrow(selectedPath, baseDir);
			}
			if (selectedUtf8.empty()) return false;

			pathUtf8 = selectedUtf8;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool OpenFolderDialog(
		HWND owner,
		std::string& folderUtf8,
		const std::filesystem::path& defaultDirIfEmpty,
		const wchar_t* title)
	{
		namespace fs = std::filesystem;

		IFileOpenDialog* dialog = nullptr;
		IShellItem* initialFolder = nullptr;
		IShellItem* result = nullptr;
		PWSTR selectedPath = nullptr;
		bool coInitialized = false;

		auto cleanup = [&]()
		{
			if (selectedPath)
			{
				::CoTaskMemFree(selectedPath);
				selectedPath = nullptr;
			}
			if (result)
			{
				result->Release();
				result = nullptr;
			}
			if (initialFolder)
			{
				initialFolder->Release();
				initialFolder = nullptr;
			}
			if (dialog)
			{
				dialog->Release();
				dialog = nullptr;
			}
			if (coInitialized)
			{
				::CoUninitialize();
				coInitialized = false;
			}
		};

		try
		{
			std::error_code ec;
			const fs::path current = fs::current_path(ec);
			const fs::path projectRoot = Win32PathUtils::GetProjectRootPath();
			const fs::path baseDir = projectRoot.empty() ? current : projectRoot;

			fs::path initialDirPath;
			if (!folderUtf8.empty())
			{
				const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(folderUtf8.c_str());
				initialDirPath = Win32PathUtils::Utf8ToFsPath(resolved.empty() ? folderUtf8 : resolved);
				if (initialDirPath.is_relative()) initialDirPath = (baseDir / initialDirPath).lexically_normal();
			}
			if (initialDirPath.empty()) initialDirPath = (baseDir / defaultDirIfEmpty).lexically_normal();
			fs::create_directories(initialDirPath, ec);

			HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
			if (SUCCEEDED(hr)) coInitialized = true;
			else if (hr != RPC_E_CHANGED_MODE) return false;

			hr = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
			if (FAILED(hr) || !dialog)
			{
				cleanup();
				return false;
			}

			DWORD options = 0;
			if (SUCCEEDED(dialog->GetOptions(&options)))
			{
				dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
			}
			if (title) dialog->SetTitle(title);

			const std::wstring initialWide = initialDirPath.wstring();
			if (!initialWide.empty() && SUCCEEDED(::SHCreateItemFromParsingName(initialWide.c_str(), nullptr, IID_PPV_ARGS(&initialFolder))) && initialFolder)
			{
				dialog->SetFolder(initialFolder);
			}

			hr = dialog->Show(owner);
			if (FAILED(hr))
			{
				cleanup();
				return false;
			}

			hr = dialog->GetResult(&result);
			if (FAILED(hr) || !result)
			{
				cleanup();
				return false;
			}

			hr = result->GetDisplayName(SIGDN_FILESYSPATH, &selectedPath);
			if (FAILED(hr) || !selectedPath)
			{
				cleanup();
				return false;
			}

			const fs::path selectedFs = fs::path(std::wstring(selectedPath)).lexically_normal();
			const std::string selectedAbsoluteUtf8 = Win32PathUtils::FsPathToUtf8Generic(selectedFs);
			std::string selectedUtf8 = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(selectedAbsoluteUtf8.c_str());
			if (selectedUtf8.empty()) selectedUtf8 = Win32PathUtils::MakeRelativeUtf8PathNoThrow(selectedFs, baseDir);
			if (selectedUtf8.empty()) selectedUtf8 = selectedAbsoluteUtf8;
			folderUtf8 = selectedUtf8;

			cleanup();
			return true;
		}
		catch (...)
		{
			cleanup();
			return false;
		}
	}

	bool OpenFolderInExplorer(const std::string& folderUtf8)
	{
		try
		{
			std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(folderUtf8.c_str());
			if (resolved.empty()) resolved = folderUtf8;
			std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(resolved);
			if (path.empty()) return false;

			std::error_code ec;
			std::filesystem::create_directories(path, ec);
			const std::wstring wide = path.wstring();
			HINSTANCE result = ::ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			return reinterpret_cast<intptr_t>(result) > 32;
		}
		catch (...)
		{
			return false;
		}
	}

	bool OpenModelFileDialog(HWND owner, std::string& pathUtf8)
	{
		return OpenSingleFileDialog(
			owner,
			pathUtf8,
			std::filesystem::path("Asset") / "Model",
			L"3D Model (*.gltf;*.glb)\0*.gltf;*.glb\0All Files (*.*)\0*.*\0",
			L"gltf",
			L"モデルファイルを選択");
	}

	bool OpenTextureFileDialog(HWND owner, std::string& pathUtf8)
	{
		return OpenSingleFileDialog(
			owner,
			pathUtf8,
			std::filesystem::path("Asset") / "Texture",
			L"Texture (*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.dds;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.dds;*.tif;*.tiff\0All Files (*.*)\0*.*\0",
			L"png",
			L"テクスチャファイルを選択");
	}

	bool OpenSoundFileDialog(HWND owner, std::string& pathUtf8)
	{
		namespace fs = std::filesystem;

		try
		{
			std::error_code ec;
			const fs::path projectRoot = Win32PathUtils::GetProjectRootPath();

			fs::path currentResolved;
			if (!pathUtf8.empty())
			{
				const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
				if (!resolved.empty()) currentResolved = Win32PathUtils::Utf8ToFsPath(resolved);
			}

			fs::path initialDirPath;
			if (!currentResolved.empty() && Win32PathUtils::FileExistsWideNoThrow(currentResolved.wstring()))
			{
				initialDirPath = currentResolved.parent_path();
			}
			else
			{
				const std::wstring soundDir = Win32PathUtils::GetAssetSoundDirWide();
				if (!soundDir.empty()) initialDirPath = fs::path(soundDir);
				else if (!projectRoot.empty()) initialDirPath = projectRoot / "Asset" / "Sound";
			}

			if (!initialDirPath.empty())
			{
				fs::create_directories(initialDirPath, ec);
			}

			wchar_t fileName[kDialogPathBufferChars]{};
			if (!pathUtf8.empty())
			{
				const fs::path currentPath = Win32PathUtils::Utf8ToFsPath(pathUtf8);
				const std::wstring fileOnly = currentPath.filename().wstring();
				wcsncpy_s(fileName, fileOnly.c_str(), _TRUNCATE);
			}

			const std::wstring initialDir = initialDirPath.wstring();

			OPENFILENAMEW ofn{};
			ofn.lStructSize = sizeof(ofn);
			ofn.hwndOwner = owner;
			ofn.lpstrInitialDir = initialDir.empty() ? nullptr : initialDir.c_str();
			ofn.lpstrFile = fileName;
			ofn.nMaxFile = static_cast<DWORD>(sizeof(fileName) / sizeof(fileName[0]));
			ofn.lpstrFilter = L"Sound (*.wav;*.xwb)\0*.wav;*.xwb\0All Files (*.*)\0*.*\0";
			ofn.lpstrDefExt = L"wav";
			ofn.lpstrTitle = L"サウンドファイルを選択";
			ofn.nFilterIndex = 1;
			ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

			if (!::GetOpenFileNameW(&ofn))
			{
				return false;
			}

			const std::string selectedUtf8 = Win32PathUtils::WideToUtf8Path(std::wstring(fileName));
			if (selectedUtf8.empty()) return false;

			const std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(selectedUtf8.c_str());
			pathUtf8 = portable.empty() ? selectedUtf8 : portable;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool OpenHdrFileDialog(HWND owner, char* outPathUtf8, size_t outPathSize, bool keepCurrentFileName)
	{
		if (!outPathUtf8 || outPathSize == 0) return false;

		wchar_t fileName[1024] = {};
		if (keepCurrentFileName && outPathUtf8[0])
		{
			const std::wstring current = Win32PathUtils::Utf8ToWidePath(outPathUtf8);
			if (!current.empty())
				wcsncpy_s(fileName, current.c_str(), _TRUNCATE);
		}

		const std::wstring initialDir = Win32PathUtils::GetAssetEnvironmentDirWide();

		OPENFILENAMEW ofn{};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = owner;
		ofn.lpstrFile = fileName;
		ofn.nMaxFile = static_cast<DWORD>(sizeof(fileName) / sizeof(fileName[0]));
		ofn.lpstrInitialDir = initialDir.c_str();
		ofn.lpstrFilter = L"Radiance HDR (*.hdr)\0*.hdr\0All files (*.*)\0*.*\0";
		ofn.nFilterIndex = 1;
		ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		ofn.lpstrTitle = L"HDRI Environment を開く (.hdr)";

		if (!::GetOpenFileNameW(&ofn))
			return false;

		const std::string utf8 = Win32PathUtils::WideToUtf8Path(fileName);
		if (utf8.empty()) return false;

		const std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(utf8.c_str());
		strncpy_s(outPathUtf8, outPathSize, portable.empty() ? utf8.c_str() : portable.c_str(), _TRUNCATE);
		return true;
	}

	bool OpenColorGradingLutFileDialog(HWND owner, char* outPathUtf8, size_t outPathSize, bool keepCurrentFileName)
	{
		if (!outPathUtf8 || outPathSize == 0) return false;

		wchar_t fileName[1024] = {};
		if (keepCurrentFileName && outPathUtf8[0])
		{
			const std::wstring current = Win32PathUtils::Utf8ToWidePath(outPathUtf8);
			if (!current.empty())
				wcsncpy_s(fileName, current.c_str(), _TRUNCATE);
		}

		const std::wstring initialDir = Win32PathUtils::GetAssetColorGradingDirWide();

		OPENFILENAMEW ofn{};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = owner;
		ofn.lpstrFile = fileName;
		ofn.nMaxFile = static_cast<DWORD>(sizeof(fileName) / sizeof(fileName[0]));
		ofn.lpstrInitialDir = initialDir.c_str();
		ofn.lpstrFilter = L"2D LUT Images (*.png;*.jpg;*.jpeg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0All files (*.*)\0*.*\0";
		ofn.nFilterIndex = 1;
		ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		ofn.lpstrTitle = L"Color Grading 2D LUT を開く";

		if (!::GetOpenFileNameW(&ofn))
			return false;

		const std::string utf8 = Win32PathUtils::WideToUtf8Path(fileName);
		if (utf8.empty()) return false;

		strncpy_s(outPathUtf8, outPathSize, utf8.c_str(), _TRUNCATE);
		return true;
	}

	// プロジェクト設定の既定スカイのファイル名（小文字）。未設定なら空。
	const std::string& ProjectPreferredSkyFileNameLower()
	{
		static const std::string name = []()
		{
			const std::string path = PROJECT_DEFAULT_SKY_HDR;
			if (path.empty()) return std::string();
			const size_t slash = path.find_last_of("/\\");
			return StringUtil::ToLowerAsciiCopy(slash == std::string::npos ? path : path.substr(slash + 1));
		}();
		return name;
	}

	std::string FindBestHdrInAssetEnvironment()
	{
		const std::wstring assetEnv = Win32PathUtils::GetAssetEnvironmentDirWide();
		if (assetEnv.empty()) return std::string();

		std::error_code ec;
		std::filesystem::path bestPath;
		int bestScore = 1000000;
		std::string bestName;

		for (const auto& entry : std::filesystem::directory_iterator(assetEnv, ec))
		{
			if (ec) break;
			if (!entry.is_regular_file(ec)) continue;

			const std::filesystem::path path = entry.path();
			std::wstring ext = path.extension().wstring();
			std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c)
			{
				return static_cast<wchar_t>(std::towlower(c));
			});
			if (ext != L".hdr") continue;

			const std::string name = StringUtil::ToLowerAsciiCopy(Win32PathUtils::WideToUtf8Path(path.filename().wstring()));
			int score = kHdrScoreOther;
			if (!ProjectPreferredSkyFileNameLower().empty() && name == ProjectPreferredSkyFileNameLower()) score = kHdrScorePreferredSky;
			else if (name.find("sky") != std::string::npos || name.find("puresky") != std::string::npos) score = kHdrScoreSky;
			else if (name.find("clear") != std::string::npos || name.find("day") != std::string::npos) score = kHdrScoreClearDay;
			else if (name.find("dusk") != std::string::npos || name.find("sunset") != std::string::npos) score = kHdrScoreDusk;
			else if (name.find("night") != std::string::npos) score = kHdrScoreNight;

			if (score < bestScore || (score == bestScore && (bestName.empty() || name < bestName)))
			{
				bestScore = score;
				bestName = name;
				bestPath = path;
			}
		}

		return bestPath.empty() ? std::string() : Win32PathUtils::WideToUtf8Path(bestPath.wstring());
	}

	std::string ResolveDefaultHdrPath()
	{
		// プロジェクト設定の既定スカイ（PROJECT_DEFAULT_SKY_HDR）を優先する。
		const std::string projectSky = PROJECT_DEFAULT_SKY_HDR;
		if (!projectSky.empty())
		{
			const std::wstring assetEnv = Win32PathUtils::GetAssetEnvironmentDirWide();
			const std::wstring fileName = Win32PathUtils::Utf8ToFsPath(projectSky).filename().wstring();
			if (!assetEnv.empty() && !fileName.empty())
			{
				const std::wstring preferred = assetEnv + L"\\" + fileName;
				if (Win32PathUtils::FileExistsWideNoThrow(preferred))
					return Win32PathUtils::WideToUtf8Path(preferred);
			}
			if (Win32PathUtils::FileExistsUtf8NoThrow(projectSky.c_str()))
				return projectSky;
		}

		return FindBestHdrInAssetEnvironment();
	}

	std::string ResolveValidHdrFallback(const char* preferredUtf8)
	{
		const std::string resolvedPreferred = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(preferredUtf8);
		if (!resolvedPreferred.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolvedPreferred.c_str()))
			return resolvedPreferred;

		const std::string defaultHdr = ResolveDefaultHdrPath();
		const std::string resolvedDefault = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(defaultHdr.c_str());
		if (!resolvedDefault.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolvedDefault.c_str()))
			return resolvedDefault;

		return std::string();
	}
}
