#include "Pch.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include "Framework/Core/ProjectSettingsBridge.h"

namespace
{
	constexpr DWORD kMaxWin32PathChars = MAX_PATH;
	constexpr int kAssetDirectorySearchDepth = 8;
	constexpr int kProjectRootSearchDepth = 12;

	bool FileExistsLocalNoThrow(const std::filesystem::path& path)
	{
		const DWORD attr = ::GetFileAttributesW(path.wstring().c_str());
		return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
	}

	bool DirectoryExistsLocalNoThrow(const std::filesystem::path& path)
	{
		const DWORD attr = ::GetFileAttributesW(path.wstring().c_str());
		return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
	}

	std::wstring GetCurrentDirectoryWideDynamic()
	{
		const DWORD required = ::GetCurrentDirectoryW(0, nullptr);
		if (required == 0) return std::wstring();
		std::wstring buffer(static_cast<size_t>(required), L'\0');
		const DWORD length = ::GetCurrentDirectoryW(required, buffer.data());
		if (length == 0 || length >= required) return std::wstring();
		buffer.resize(length);
		return buffer;
	}

	std::wstring GetModuleFileNameWideDynamic()
	{
		std::vector<wchar_t> buffer(kMaxWin32PathChars);
		for (;;)
		{
			const DWORD length = ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
			if (length == 0) return std::wstring();
			if (length < buffer.size() - 1)
			{
				return std::wstring(buffer.data(), buffer.data() + length);
			}
			buffer.resize(buffer.size() * 2u);
			if (buffer.size() > 32768u) return std::wstring();
		}
	}

	std::wstring ToLowerWideLocal(std::wstring value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c)
		{
			return static_cast<wchar_t>(std::towlower(c));
		});
		return value;
	}

	bool NameEqualsIgnoreCase(const std::filesystem::path& path, const wchar_t* name)
	{
		return ToLowerWideLocal(path.filename().wstring()) == ToLowerWideLocal(name ? std::wstring(name) : std::wstring());
	}

	bool IsGeneratedBuildOutputDirectory(const std::filesystem::path& dir)
	{
		if (dir.empty()) return false;
		const auto leaf = ToLowerWideLocal(dir.filename().wstring());
		const auto parent = ToLowerWideLocal(dir.parent_path().filename().wstring());

		// Visual Studio標準の x64/Debug, x64/Release, Win32/Debug, Win32/Release は、
		// Data/Scene が残っていてもプロジェクトルートではない。
		if ((leaf == L"debug" || leaf == L"release") &&
			(parent == L"x64" || parent == L"win32" || parent == L"obj" || parent == L"bin"))
		{
			return true;
		}

		// exe/DLLだけがある生成物フォルダも、ソースルート探索では一段上へ登る。
		if ((FileExistsLocalNoThrow(dir / L"Project1.exe") || FileExistsLocalNoThrow(dir / L"EngineCore.dll")) &&
			!FileExistsLocalNoThrow(dir / L"Project1.vcxproj") &&
			!FileExistsLocalNoThrow(dir / L"EngineCore" / L"EngineCore.vcxproj"))
		{
			if (parent == L"x64" || parent == L"win32" || DirectoryExistsLocalNoThrow(dir / L"D3D12"))
				return true;
		}

		return false;
	}

	bool HasSolutionFile(const std::filesystem::path& dir)
	{
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
		{
			if (ec) break;
			if (entry.is_regular_file(ec) && entry.path().extension() == L".sln")
			{
				return true;
			}
		}
		return false;
	}

	bool HasDevelopmentProjectMarkers(const std::filesystem::path& dir)
	{
		return FileExistsLocalNoThrow(dir / L"Project1.vcxproj") ||
			FileExistsLocalNoThrow(dir / L"EngineCore" / L"EngineCore.vcxproj") ||
			FileExistsLocalNoThrow(dir / PROJECT_PLUGIN_NAME_W / PROJECT_PLUGIN_NAME_W L".vcxproj") ||
			HasSolutionFile(dir);
	}

	bool LooksLikeProjectRoot(const std::filesystem::path& dir)
	{
		if (dir.empty()) return false;

		// ソース一式がある場所を最優先で本物のプロジェクトルートにする。
		if (HasDevelopmentProjectMarkers(dir)) return true;

		// x64/Release や x64/Debug は古い Data/Scene が残りやすいので、
		// そこをルートにするとコピー元だけ黒画面になる。
		if (IsGeneratedBuildOutputDirectory(dir)) return false;

		// 配布・コピー先では Asset/Data だけで動く場合がある。
		if (DirectoryExistsLocalNoThrow(dir / L"Asset") && DirectoryExistsLocalNoThrow(dir / L"Data")) return true;

		// 最小コピー環境では Data/Scene だけがルート印になることがある。
		// ただし上の生成物フォルダ除外を通った場合だけ許可する。
		if (DirectoryExistsLocalNoThrow(dir / L"Data" / L"Scene")) return true;

		return false;
	}

	std::filesystem::path FindProjectRootFrom(std::filesystem::path base)
	{
		if (base.empty()) return std::filesystem::path();
		std::error_code ec;
		base = std::filesystem::absolute(base, ec).lexically_normal();
		if (ec) base = base.lexically_normal();

		for (int depth = 0; depth < kProjectRootSearchDepth && !base.empty(); ++depth)
		{
			if (LooksLikeProjectRoot(base)) return base.lexically_normal();
			const auto parent = base.parent_path();
			if (parent.empty() || parent == base) break;
			base = parent;
		}
		return std::filesystem::path();
	}
}

namespace Win32PathUtils
{
	std::wstring Utf8ToWidePath(const char* utf8)
	{
		if (!utf8 || !utf8[0]) return std::wstring();

		const int length = ::MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
		if (length <= 1) return std::wstring();

		std::wstring out(static_cast<size_t>(length), L'\0');
		::MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), length);
		if (!out.empty() && out.back() == L'\0') out.pop_back();
		return out;
	}

	std::string WideToUtf8Path(const std::wstring& wide)
	{
		if (wide.empty()) return std::string();

		const int length = ::WideCharToMultiByte(
			CP_UTF8,
			0,
			wide.c_str(),
			static_cast<int>(wide.size()),
			nullptr,
			0,
			nullptr,
			nullptr);
		if (length <= 0) return std::string();

		std::string out(static_cast<size_t>(length), '\0');
		::WideCharToMultiByte(
			CP_UTF8,
			0,
			wide.c_str(),
			static_cast<int>(wide.size()),
			out.data(),
			length,
			nullptr,
			nullptr);
		return out;
	}


	std::filesystem::path Utf8ToFsPath(const std::string& utf8)
	{
#if defined(_WIN32)
		return std::filesystem::path(Utf8ToWidePath(utf8.c_str()));
#else
		return std::filesystem::path(utf8);
#endif
	}

	std::string FsPathToUtf8Generic(const std::filesystem::path& path)
	{
#if defined(_WIN32)
		auto utf8 = path.generic_u8string();
		return std::string(utf8.begin(), utf8.end());
#else
		return path.generic_string();
#endif
	}

	std::string NormalizeSlashes(std::string path)
	{
		for (char& ch : path)
		{
			if (ch == '\\') ch = '/';
		}
		return path;
	}

	std::string MakeRelativeUtf8PathNoThrow(const std::filesystem::path& path, const std::filesystem::path& base)
	{
		try
		{
			std::error_code ec;
			const std::filesystem::path relative = std::filesystem::relative(path, base, ec);
			if (!ec && !relative.empty())
			{
				return NormalizeSlashes(FsPathToUtf8Generic(relative.lexically_normal()));
			}
			return NormalizeSlashes(FsPathToUtf8Generic(path.lexically_normal()));
		}
		catch (...)
		{
			return std::string();
		}
	}

	namespace
	{
		std::string ToLowerAsciiLocal(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
			{
				return static_cast<char>(std::tolower(c));
			});
			return value;
		}

		bool IsRelativeInsideProject(const std::filesystem::path& relative)
		{
			if (relative.empty()) return false;
			for (const auto& part : relative)
			{
				if (part.wstring() == L"..") return false;
			}
			return true;
		}

		std::string ExtractAssetRelativePath(std::string pathUtf8)
		{
			pathUtf8 = NormalizeSlashes(std::move(pathUtf8));
			const std::string lower = ToLowerAsciiLocal(pathUtf8);

			const char* markers[] = { "/asset/", "asset/", "/assets/", "assets/" };
			for (const char* marker : markers)
			{
				const std::string markerString(marker);
				const size_t pos = lower.find(markerString);
				if (pos == std::string::npos) continue;

				size_t begin = pos;
				if (!markerString.empty() && markerString.front() == '/')
				{
					begin += 1;
				}

				std::string relative = pathUtf8.substr(begin);
				if (!relative.empty())
				{
					return relative;
				}
			}

			return std::string();
		}
	}

	std::filesystem::path GetProjectRootPath()
	{
		try
		{
			// 以前は Asset/Environment を探す過程で見つからない場合に作成していたため、
			// コピー先や x64/Debug をカレントにして起動した時に空の Asset を作り、
			// Data/Scene を誤った場所から読んで黒画面になりやすかった。
			// ここでは副作用なしで「既に存在するプロジェクト印」だけを上方向に探す。
			const std::wstring currentDir = GetCurrentDirectoryWideDynamic();
			if (!currentDir.empty())
			{
				const auto root = FindProjectRootFrom(std::filesystem::path(currentDir));
				if (!root.empty()) return root;
			}

			const std::filesystem::path exeDir = GetExeDirPath();
			if (!exeDir.empty())
			{
				const auto root = FindProjectRootFrom(exeDir);
				if (!root.empty()) return root;
			}

			if (!currentDir.empty()) return std::filesystem::path(currentDir).lexically_normal();
			if (!exeDir.empty()) return exeDir.lexically_normal();
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("Win32PathUtils", "プロジェクトルート探索"); }

		std::error_code ec;
		const std::filesystem::path current = std::filesystem::current_path(ec);
		if (!ec && !current.empty()) return current.lexically_normal();
		return std::filesystem::path();
	}

	std::string MakePortableProjectPathUtf8NoThrow(const char* pathUtf8)
	{
		if (!pathUtf8 || !pathUtf8[0]) return std::string();

		try
		{
			const std::filesystem::path projectRoot = GetProjectRootPath();
			std::filesystem::path path = Utf8ToFsPath(pathUtf8).lexically_normal();

			if (!projectRoot.empty() && path.is_absolute())
			{
				std::error_code ec;
				const std::filesystem::path relative = std::filesystem::relative(path, projectRoot, ec).lexically_normal();
				if (!ec && IsRelativeInsideProject(relative))
				{
					return NormalizeSlashes(FsPathToUtf8Generic(relative));
				}
			}

			const std::string assetRelative = ExtractAssetRelativePath(FsPathToUtf8Generic(path));
			if (!assetRelative.empty())
			{
				if (!projectRoot.empty())
				{
					const std::filesystem::path rebased = (projectRoot / Utf8ToFsPath(assetRelative)).lexically_normal();
					if (FileExistsWideNoThrow(rebased.wstring()))
					{
						return assetRelative;
					}
				}

				// 古いコピー元プロジェクトの絶対パスが既に存在しない場合は、
				// Asset 以下の相対パスだけを保存して次回の再配置解決に使う。
				if (!FileExistsWideNoThrow(path.wstring()))
				{
					return assetRelative;
				}
			}

			return NormalizeSlashes(FsPathToUtf8Generic(path));
		}
		catch (...)
		{
			return NormalizeSlashes(std::string(pathUtf8));
		}
	}

	std::string ResolvePortableProjectPathUtf8NoThrow(const char* pathUtf8)
	{
		if (!pathUtf8 || !pathUtf8[0]) return std::string();

		try
		{
			const std::filesystem::path projectRoot = GetProjectRootPath();
			const std::filesystem::path path = Utf8ToFsPath(pathUtf8).lexically_normal();

			if (path.is_relative() && !projectRoot.empty())
			{
				const std::filesystem::path projectPath = (projectRoot / path).lexically_normal();
				if (FileExistsWideNoThrow(projectPath.wstring()))
				{
					return FsPathToUtf8Generic(projectPath);
				}
			}

			if (FileExistsWideNoThrow(path.wstring()))
			{
				return NormalizeSlashes(FsPathToUtf8Generic(path));
			}

			const std::string assetRelative = ExtractAssetRelativePath(FsPathToUtf8Generic(path));
			if (!assetRelative.empty() && !projectRoot.empty())
			{
				const std::filesystem::path rebased = (projectRoot / Utf8ToFsPath(assetRelative)).lexically_normal();
				if (FileExistsWideNoThrow(rebased.wstring()))
				{
					return FsPathToUtf8Generic(rebased);
				}
			}

			return NormalizeSlashes(FsPathToUtf8Generic(path));
		}
		catch (...)
		{
			return NormalizeSlashes(std::string(pathUtf8));
		}
	}

	bool ProjectFileExistsUtf8NoThrow(const char* pathUtf8)
	{
		const std::string resolved = ResolvePortableProjectPathUtf8NoThrow(pathUtf8);
		return !resolved.empty() && FileExistsUtf8NoThrow(resolved.c_str());
	}

	bool FileExistsWideNoThrow(const std::wstring& path)
	{
		if (path.empty()) return false;
		const DWORD attr = ::GetFileAttributesW(path.c_str());
		return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
	}

	bool DirectoryExistsWideNoThrow(const std::wstring& path)
	{
		if (path.empty()) return false;
		const DWORD attr = ::GetFileAttributesW(path.c_str());
		return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
	}

	bool FileExistsUtf8NoThrow(const char* pathUtf8)
	{
		return FileExistsWideNoThrow(Utf8ToWidePath(pathUtf8));
	}

	std::wstring GetModuleDirWide()
	{
		const std::wstring modulePath = GetModuleFileNameWideDynamic();
		if (modulePath.empty()) return std::wstring();
		return std::filesystem::path(modulePath).parent_path().wstring();
	}

	std::filesystem::path GetExeDirPath()
	{
		const std::wstring modulePath = GetModuleFileNameWideDynamic();
		if (modulePath.empty()) return std::filesystem::path();
		return std::filesystem::path(modulePath).parent_path();
	}

	std::wstring ParentDirWide(const std::wstring& path)
	{
		if (path.empty()) return std::wstring();

		const size_t end = path.find_last_not_of(L"\\/");
		if (end == std::wstring::npos) return std::wstring();

		const size_t pos = path.find_last_of(L"\\/", end);
		if (pos == std::wstring::npos) return std::wstring();
		return path.substr(0, pos);
	}

	std::wstring FindAssetSubDirectoryFrom(std::wstring base, const wchar_t* assetSubDirectory)
	{
		if (!assetSubDirectory || !assetSubDirectory[0]) return std::wstring();

		for (int depth = 0; depth < kAssetDirectorySearchDepth && !base.empty(); ++depth)
		{
			const std::wstring candidate = base + L"\\Asset\\" + assetSubDirectory;
			if (DirectoryExistsWideNoThrow(candidate))
				return candidate;

			const std::wstring parent = ParentDirWide(base);
			if (parent.empty() || parent == base) break;
			base = parent;
		}

		return std::wstring();
	}

	std::wstring GetAssetSubDirectoryWide(const wchar_t* assetSubDirectory)
	{
		if (!assetSubDirectory || !assetSubDirectory[0]) return std::wstring();

		try
		{
			const std::filesystem::path projectRoot = GetProjectRootPath();
			if (!projectRoot.empty())
			{
				const std::filesystem::path assetRoot = projectRoot / L"Asset";
				const std::filesystem::path target = assetRoot / assetSubDirectory;
				std::error_code ec;
				std::filesystem::create_directories(target, ec);
				return target.lexically_normal().wstring();
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("Win32PathUtils", "アセットディレクトリの解決"); }

		const std::wstring currentDir = GetCurrentDirectoryWideDynamic();
		if (!currentDir.empty())
		{
			const std::wstring found = FindAssetSubDirectoryFrom(currentDir, assetSubDirectory);
			if (!found.empty()) return found;
		}

		const std::wstring exeDir = GetModuleDirWide();
		if (!exeDir.empty())
		{
			const std::wstring found = FindAssetSubDirectoryFrom(exeDir, assetSubDirectory);
			if (!found.empty()) return found;
		}

		::CreateDirectoryW(L"Asset", nullptr);
		const std::wstring relative = std::wstring(L"Asset\\") + assetSubDirectory;
		::CreateDirectoryW(relative.c_str(), nullptr);

		wchar_t fullPath[kMaxWin32PathChars] = {};
		const DWORD length = ::GetFullPathNameW(relative.c_str(), kMaxWin32PathChars, fullPath, nullptr);
		if (length > 0 && length < kMaxWin32PathChars)
			return std::wstring(fullPath);
		return relative;
	}

	std::wstring GetAssetEnvironmentDirWide()
	{
		return GetAssetSubDirectoryWide(L"Environment");
	}

	std::wstring GetAssetColorGradingDirWide()
	{
		return GetAssetSubDirectoryWide(L"ColorGrading");
	}

	std::wstring GetAssetSoundDirWide()
	{
		return GetAssetSubDirectoryWide(L"Sound");
	}

	std::wstring GetProjectDataRenderFilePathWide(const wchar_t* fileName)
	{
		if (!fileName || !fileName[0]) return std::wstring();

		try
		{
			const std::filesystem::path projectRoot = GetProjectRootPath();
			if (!projectRoot.empty())
			{
				const std::filesystem::path renderDir = projectRoot / L"Data" / L"Render";
				std::error_code ec;
				std::filesystem::create_directories(renderDir, ec);
				return (renderDir / fileName).lexically_normal().wstring();
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("Win32PathUtils", "レンダリング設定保存先の解決"); }

		::CreateDirectoryW(L"Data", nullptr);
		::CreateDirectoryW(L"Data\\Render", nullptr);

		const std::wstring relative = std::wstring(L"Data\\Render\\") + fileName;
		wchar_t fullPath[kMaxWin32PathChars] = {};
		const DWORD length = ::GetFullPathNameW(relative.c_str(), kMaxWin32PathChars, fullPath, nullptr);
		if (length > 0 && length < kMaxWin32PathChars)
			return std::wstring(fullPath);
		return relative;
	}

	std::string GetProjectDataRenderFilePathUtf8(const wchar_t* fileName)
	{
		return WideToUtf8Path(GetProjectDataRenderFilePathWide(fileName));
	}
}
