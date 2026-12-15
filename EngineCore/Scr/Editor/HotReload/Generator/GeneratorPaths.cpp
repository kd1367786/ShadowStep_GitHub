#include "Editor/HotReload/Generator/GeneratorPaths.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include <shobjidl.h>
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	GeneratorPickedPathState& HotReloadGeneratorPickedPathState()
	{
		static GeneratorPickedPathState s;
		return s;
	}
	std::filesystem::path ResolveHotReloadPluginProjectDirFromSolutionDir(const std::filesystem::path& solutionDir)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const fs::path root = NormalizePathForCompare(solutionDir);
		if (root.empty()) return {};

		const std::vector<fs::path> directCandidates = {
			root / PROJECT_PLUGIN_NAME / PROJECT_PLUGIN_NAME,
			root / PROJECT_PLUGIN_NAME,
			root
		};
		for (const auto& dir : directCandidates)
		{
			if (dir.empty()) continue;
			ec.clear();
			if (fs::exists(dir / PROJECT_PLUGIN_NAME ".vcxproj", ec) && fs::exists(dir / "Scr", ec))
			{
				return dir;
			}
		}

		if (fs::exists(root, ec))
		{
			for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
			{
				const fs::path cur = it->path();
				fs::path rel = fs::relative(cur, root, ec);
				if (ec) { ec.clear(); continue; }
				if (std::distance(rel.begin(), rel.end()) > 4)
				{
					it.disable_recursion_pending();
					continue;
				}
				if (!it->is_regular_file(ec))
				{
					ec.clear();
					continue;
				}
				if (cur.filename() == PROJECT_PLUGIN_NAME ".vcxproj")
				{
					const fs::path dir = cur.parent_path();
					ec.clear();
					if (fs::exists(dir / "Scr", ec))
					{
						return dir;
					}
				}
			}
		}
		return {};
	}
	std::filesystem::path ResolveHotReloadPluginProjectDirFromDllPath(const std::wstring& dllPathW)
	{
		const auto solutionDir = ResolveHotReloadSolutionDirFromDllPath(dllPathW);
		if (solutionDir.empty()) return {};
		return ResolveHotReloadPluginProjectDirFromSolutionDir(solutionDir);
	}
	std::filesystem::path GetHotReloadGeneratedRootDir(const std::wstring& dllPathW)
	{
		const auto pluginProjectDir = ResolveHotReloadPluginProjectDirFromDllPath(dllPathW);
		if (pluginProjectDir.empty()) return {};
		return pluginProjectDir / "Scr" / "Generated";
	}
	namespace
	{

	std::filesystem::path ResolveExistingOrPreferredPath(const std::filesystem::path& base, std::initializer_list<std::filesystem::path> candidates)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		for (const auto& rel : candidates)
		{
			const fs::path p = base / rel;
			if (fs::exists(p, ec))
			{
				return p;
			}
			ec.clear();
		}
		if (candidates.size() > 0)
		{
			return base / *candidates.begin();
		}
		return base;
	}
	}

	std::filesystem::path GetHotReloadTemplateBaseRootDir(const std::wstring& dllPathW, int kindIndex)
	{
		const auto pluginProjectDir = ResolveHotReloadPluginProjectDirFromDllPath(dllPathW);
		if (pluginProjectDir.empty()) return {};

		switch (static_cast<GeneratedTemplateKind>(kindIndex))
		{
		case GeneratedTemplateKind::PluginGameObject:
		case GeneratedTemplateKind::PluginCommandOnly:
			return pluginProjectDir / "Scr" / "Game" / "GameObject";
		// ゲーム固有の ECS は機能ごとのフォルダ (<ゲームのソースフォルダ>/<機能>) にまとめるため、基点は PROJECT_PLUGIN_GAME_SOURCE_DIR にする。
		case GeneratedTemplateKind::EcsInstaller:
		case GeneratedTemplateKind::EcsComponent:
		case GeneratedTemplateKind::EcsSystem:
			return pluginProjectDir / "Scr" / "Game";
		case GeneratedTemplateKind::PluginScene:
			return pluginProjectDir / "Scr" / "Game" / "Scene";
		case GeneratedTemplateKind::TransitionSceneJson:
			return pluginProjectDir.parent_path() / "Data" / "SceneTransition" / "Transition";
		case GeneratedTemplateKind::LoadingSceneJson:
			return pluginProjectDir.parent_path() / "Data" / "SceneTransition" / "Loading";
		default:
			return pluginProjectDir / "Scr" / "Generated";
		}
	}
	const char* GetHotReloadTemplateBaseRootLabel(int kindIndex)
	{
		switch (static_cast<GeneratedTemplateKind>(kindIndex))
		{
		case GeneratedTemplateKind::PluginGameObject:
		case GeneratedTemplateKind::PluginCommandOnly:
			return PROJECT_PLUGIN_GAME_SOURCE_DIR "/GameObject";
		case GeneratedTemplateKind::EcsInstaller:
			return PROJECT_PLUGIN_GAME_SOURCE_DIR;
		case GeneratedTemplateKind::EcsComponent:
			return PROJECT_PLUGIN_GAME_SOURCE_DIR;
		case GeneratedTemplateKind::EcsSystem:
			return PROJECT_PLUGIN_GAME_SOURCE_DIR;
		case GeneratedTemplateKind::PluginScene:
			return PROJECT_PLUGIN_GAME_SOURCE_DIR "/Scene";
		case GeneratedTemplateKind::TransitionSceneJson:
			return "Data/SceneTransition/Transition";
		case GeneratedTemplateKind::LoadingSceneJson:
			return "Data/SceneTransition/Loading";
		default:
			return "Scr/Generated";
		}
	}
	std::filesystem::path NormalizePathForCompare(std::filesystem::path p)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		if (p.empty()) return {};
		p = fs::absolute(p, ec);
		ec.clear();
		fs::path c = fs::weakly_canonical(p, ec);
		if (!ec) return c;
		return p.lexically_normal();
	}
	bool TryGetRelativePathIfUnderRoot(const std::filesystem::path& path,
		const std::filesystem::path& root,
		std::filesystem::path& outRel)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const fs::path p = NormalizePathForCompare(path);
		const fs::path r = NormalizePathForCompare(root);
		if (p.empty() || r.empty()) return false;

		fs::path rel = fs::relative(p, r, ec);
		if (ec) return false;
		for (const auto& part : rel)
		{
			const std::string s = part.generic_string();
			if (s == "..") return false;
		}
		outRel = rel;
		return true;
	}
	bool PickPathWithWindowsDialog(bool pickFolder, const std::filesystem::path& initialFolder, std::filesystem::path& outPath, std::string& outMessage)
	{
		HRESULT hrInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		const bool needUninit = SUCCEEDED(hrInit);

		IFileOpenDialog* dlg = nullptr;
		HRESULT hr = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
		if (FAILED(hr) || !dlg)
		{
			if (needUninit) ::CoUninitialize();
			outMessage = HR_U8("ファイル/フォルダ選択ダイアログを開けませんでした。");
			return false;
		}

		DWORD options = 0;
		dlg->GetOptions(&options);
		options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
		if (pickFolder)
			options |= FOS_PICKFOLDERS;
		else
			options |= FOS_FILEMUSTEXIST;
		dlg->SetOptions(options);

		if (!initialFolder.empty())
		{
			IShellItem* folderItem = nullptr;
			const auto initDir = NormalizePathForCompare(initialFolder);
			if (!initDir.empty() && SUCCEEDED(::SHCreateItemFromParsingName(initDir.wstring().c_str(), nullptr, IID_PPV_ARGS(&folderItem))) && folderItem)
			{
				dlg->SetFolder(folderItem);
				folderItem->Release();
			}
		}

		hr = dlg->Show(nullptr);
		if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
		{
			dlg->Release();
			if (needUninit) ::CoUninitialize();
			outMessage = HR_U8("キャンセルしました。");
			return false;
		}
		if (FAILED(hr))
		{
			dlg->Release();
			if (needUninit) ::CoUninitialize();
			outMessage = HR_U8("ダイアログの表示に失敗しました。");
			return false;
		}

		IShellItem* result = nullptr;
		hr = dlg->GetResult(&result);
		if (FAILED(hr) || !result)
		{
			dlg->Release();
			if (needUninit) ::CoUninitialize();
			outMessage = HR_U8("選択結果を取得できませんでした。");
			return false;
		}

		PWSTR ws = nullptr;
		hr = result->GetDisplayName(SIGDN_FILESYSPATH, &ws);
		if (SUCCEEDED(hr) && ws)
		{
			outPath = ws;
			::CoTaskMemFree(ws);
			outMessage = HR_U8("選択しました。");
			result->Release();
			dlg->Release();
			if (needUninit) ::CoUninitialize();
			return true;
		}

		if (ws) ::CoTaskMemFree(ws);
		result->Release();
		dlg->Release();
		if (needUninit) ::CoUninitialize();
		outMessage = HR_U8("選択パスを取得できませんでした。");
		return false;
	}
	namespace
	{

	bool TryConvertPickedPathToGeneratedSubdir(const std::wstring& dllPathW,
		const std::filesystem::path& pickedPath,
		bool pickedIsFolder,
		std::string& outSubdirUtf8,
		std::filesystem::path& outResolvedGeneratedDir,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		if (pickedPath.empty())
		{
			outMessage = HR_U8("先にファイルまたはフォルダを選択してください。");
			return false;
		}

		const fs::path generatedRoot = NormalizePathForCompare(GetHotReloadGeneratedRootDir(dllPathW));
		if (generatedRoot.empty())
		{
			outMessage = HR_U8("Generated フォルダが見つかりませんでした。DLL パスを確認してください。");
			return false;
		}

		fs::path baseDir = pickedIsFolder ? pickedPath : pickedPath.parent_path();
		baseDir = NormalizePathForCompare(baseDir);
		if (baseDir.empty())
		{
			outMessage = HR_U8("選択場所を正規化できませんでした。");
			return false;
		}

		std::error_code ec;
		fs::path rel = fs::relative(baseDir, generatedRoot, ec);
		if (ec)
		{
			ec.clear();
			outMessage = HR_U8("選択場所が Generated 配下ではありません。Generated フォルダ内のファイル/フォルダを選んでください。");
			return false;
		}

		for (const auto& part : rel)
		{
			const std::string s = part.generic_string();
			if (s == "..")
			{
				outMessage = HR_U8("選択場所が Generated 配下ではありません。Generated フォルダ内のファイル/フォルダを選んでください。");
				return false;
			}
		}

		fs::path safeRel;
		if (!(rel.empty() || rel == "."))
		{
			safeRel = SanitizeGeneratedRelativeSubdir(rel.generic_string().c_str());
		}
		outSubdirUtf8 = safeRel.empty() ? std::string() : safeRel.generic_string();
		outResolvedGeneratedDir = generatedRoot / safeRel;
		outMessage = HR_U8("更新しました。");
		return true;
	}
	}

	GeneratedSubdirCache& HotReloadGeneratedSubdirCache()
	{
		static GeneratedSubdirCache s;
		return s;
	}
	void RefreshGeneratedSubdirCache(const std::wstring& dllPathW, int kindIndex)
	{
		auto& cache = HotReloadGeneratedSubdirCache();
		cache.items.clear();
		cache.items.push_back("");
		cache.selectedIndex = 0;
		cache.lastDllPath = dllPathW;
		cache.lastBaseDir = std::filesystem::path();

		namespace fs = std::filesystem;
		std::error_code ec;
		const auto baseRootDir = GetHotReloadTemplateBaseRootDir(dllPathW, kindIndex);
		if (baseRootDir.empty()) return;
		cache.lastBaseDir = baseRootDir;
		if (!fs::exists(baseRootDir, ec)) return;

		std::set<std::string> uniq;
		for (const auto& e : fs::recursive_directory_iterator(baseRootDir, ec))
		{
			if (ec) break;
			if (!e.is_directory()) continue;
			fs::path rel = fs::relative(e.path(), baseRootDir, ec);
			if (ec) { ec.clear(); continue; }
			std::string relStr = rel.generic_string();
			if (relStr == "." || relStr.empty()) continue;
			uniq.insert(relStr);
		}
		for (const auto& v : uniq) cache.items.push_back(v);
	}
	bool GeneratedSubdirComboGetter(void* data, int idx, const char** outText)
	{
		auto* items = static_cast<std::vector<std::string>*>(data);
		if (!items || idx < 0 || idx >= static_cast<int>(items->size())) return false;
		if (idx == 0) *outText = HR_U8("(ルート)");
		else *outText = (*items)[static_cast<size_t>(idx)].c_str();
		return true;
	}
}
