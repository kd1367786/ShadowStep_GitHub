#include "Editor/HotReload/ShellOpen.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include <shellapi.h>
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	bool ShellOpenPath(const std::filesystem::path& path, std::string& outStatus)
	{
		namespace fs = std::filesystem;
		if (path.empty())
		{
			outStatus = HR_U8("パスが空です。");
			return false;
		}

		std::error_code ec;
		const fs::path normalized = NormalizePathForCompare(path);
		if (normalized.empty())
		{
			outStatus = HR_U8("パスを正規化できませんでした。");
			return false;
		}
		if (!fs::exists(normalized, ec))
		{
			outStatus = std::string(HR_U8("パスが存在しません: ")) + WideToUtf8(normalized.wstring());
			return false;
		}
		ec.clear();
		if (fs::is_directory(normalized, ec))
		{
			const HINSTANCE h = ::ShellExecuteW(nullptr, L"open", normalized.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
			const auto code = reinterpret_cast<INT_PTR>(h);
			if (code <= 32)
			{
				outStatus = std::string(HR_U8("フォルダを開けませんでした: ")) + WideToUtf8(normalized.wstring());
				return false;
			}
			outStatus = std::string(HR_U8("フォルダを開きました: ")) + WideToUtf8(normalized.wstring());
			return true;
		}

		const auto exePath = NormalizePathForCompare(GetExePathW());
		fs::path solutionPath;
		if (!exePath.empty())
		{
			fs::path dir = exePath.parent_path();
			for (int i = 0; i < kSolutionSearchMaxDepth && !dir.empty(); ++i)
			{
				if (fs::exists(dir / "Project1.sln", ec))
				{
					solutionPath = dir / "Project1.sln";
					break;
				}
				ec.clear();
				for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
				{
					if (it->is_regular_file(ec) && it->path().extension() == ".sln")
					{
						solutionPath = it->path();
						break;
					}
				}
				ec.clear();
				if (!solutionPath.empty()) break;
				const fs::path parent = dir.parent_path();
				if (parent == dir) break;
				dir = parent;
			}
		}
		std::string vsMsg;
		if (!solutionPath.empty())
		{
			if (TryOpenFileInRunningVisualStudio(solutionPath, PROJECT_PLUGIN_NAME_W, normalized, vsMsg))
			{
				outStatus = vsMsg;
				return true;
			}
		}

		const std::wstring ext = ToLowerW(normalized.extension().wstring());
		const bool sourceLike =
			(ext == L".cpp" || ext == L".h" || ext == L".hpp" || ext == L".c" || ext == L".cxx" ||
			 ext == L".inl" || ext == L".hlsl" || ext == L".fx" || ext == L".txt");

		// .cpp/.h を ShellExecute で開くと、環境によって Visual Studio がテンプレート扱いし、
		// 「指定されたテンプレートが見つかりません」を出すことがある。
		// そのため、VS COM で開けなかったソース系ファイルは ShellExecute へ落とさず失敗扱いにする。
		if (sourceLike)
		{
			outStatus = std::string(HR_U8("Visual Studio の既存ウィンドウで開けませんでした: ")) +
				WideToUtf8(normalized.wstring()) +
				(vsMsg.empty() ? "" : (std::string(HR_U8(" / VS: ")) + vsMsg));
			return false;
		}

		const HINSTANCE h = ::ShellExecuteW(nullptr, L"open", normalized.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		const auto code = reinterpret_cast<INT_PTR>(h);
		if (code <= 32)
		{
			outStatus = std::string(HR_U8("開けませんでした: ")) + WideToUtf8(normalized.wstring()) + (vsMsg.empty() ? "" : (std::string(HR_U8(" / VS: ")) + vsMsg));
			return false;
		}
		outStatus = std::string(HR_U8("開きました: ")) + WideToUtf8(normalized.wstring()) + (vsMsg.empty() ? "" : (std::string(HR_U8(" / VS: ")) + vsMsg));
		return true;
	}
	bool ShellOpenFolderForPath(const std::filesystem::path& anyPath, std::string& outStatus)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		fs::path target = NormalizePathForCompare(anyPath);
		if (target.empty())
		{
			outStatus = HR_U8("フォルダパスが空です。");
			return false;
		}
		if (fs::is_regular_file(target, ec))
		{
			target = target.parent_path();
		}
		if (target.empty())
		{
			outStatus = HR_U8("フォルダパスが空です。");
			return false;
		}
		if (!fs::exists(target, ec))
		{
			outStatus = std::string(HR_U8("フォルダが存在しません: ")) + WideToUtf8(target.wstring());
			return false;
		}
		const HINSTANCE h = ::ShellExecuteW(nullptr, L"open", target.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		const auto code = reinterpret_cast<INT_PTR>(h);
		if (code <= 32)
		{
			outStatus = std::string(HR_U8("フォルダを開けませんでした: ")) + WideToUtf8(target.wstring());
			return false;
		}
		outStatus = std::string(HR_U8("フォルダを開きました: ")) + WideToUtf8(target.wstring());
		return true;
	}
}
