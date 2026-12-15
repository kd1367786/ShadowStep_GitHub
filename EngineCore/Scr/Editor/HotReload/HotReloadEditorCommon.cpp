#include "Editor/HotReload/HotReloadEditorCommon.h"

#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"

namespace HotReloadTools
{
	HotReload::DllManager& HotReloadMgr()
	{
		return HotReload::DllManager::Instance();
	}
	bool TryGetLoadedHotReloadSourcePath(std::wstring& outDllPathW, std::string& outMessage)
	{
		outDllPathW.clear();
		auto& hr = HotReloadMgr();
		if (!hr.IsLoaded())
		{
			outMessage = HR_U8("DLL未読み込みです。先に ゲームプラグイン.dll を読み込んでください。");
			return false;
		}

		outDllPathW = hr.GetSourcePath();
		if (outDllPathW.empty())
		{
			outMessage = HR_U8("読み込み済みDLLの元パスを取得できませんでした。DLLを読み込み直してください。");
			return false;
		}

		std::error_code ec;
		if (!std::filesystem::exists(std::filesystem::path(outDllPathW), ec))
		{
			outMessage = std::string(HR_U8("読み込み済みDLLの元ファイルが見つかりません: ")) + WideToUtf8(outDllPathW);
			return false;
		}
		return true;
	}
	std::wstring Utf8ToWide(const char* s)
	{
		return Win32PathUtils::Utf8ToWidePath(s);
	}
	std::string WideToUtf8(const std::wstring& w)
	{
		return Win32PathUtils::WideToUtf8Path(w);
	}
	std::wstring GetExePathW()
	{
		wchar_t buf[MAX_PATH] = {};
		const DWORD n = ::GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
		if (n == 0 || n >= static_cast<DWORD>(std::size(buf))) return {};
		return std::wstring(buf, buf + n);
	}
}
