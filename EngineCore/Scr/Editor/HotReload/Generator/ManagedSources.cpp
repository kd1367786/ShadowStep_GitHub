#include "Editor/HotReload/Generator/ManagedSources.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	HotReloadManagedSourceState& HotReloadManagedSources()
	{
		static HotReloadManagedSourceState s;
		return s;
	}
	namespace
	{

	std::string GetManagedKindLabelFromNameAndPath(const std::string& name, const std::filesystem::path& path)
	{
		std::string p = path.generic_string();
		std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (name.rfind("obj_", 0) == 0) return "GameObject";
		if (name.rfind("cmp_", 0) == 0) return "ECS Component";
		if (name.rfind("sys_", 0) == 0) return "ECS System";
		if (name.rfind("ecs_", 0) == 0) return "ECS Installer";
		if (name.rfind("scn_", 0) == 0) return "Scene";
		if (p.find("/gameobject/") != std::string::npos) return "GameObject";
		if (p.find("/component") != std::string::npos) return "ECS Component";
		if (p.find("/system") != std::string::npos) return "ECS System";
		if (p.find("/installer") != std::string::npos) return "ECS Installer";
		if (p.find("/scene/") != std::string::npos) return "Scene";
		if (p.find("/generated/") != std::string::npos) return "Generated";
		return "Other";
	}

	bool IsManagedGeneratedSourceName(const std::string& stem)
	{
		return stem.rfind("obj_", 0) == 0
			|| stem.rfind("cmp_", 0) == 0
			|| stem.rfind("sys_", 0) == 0
			|| stem.rfind("ecs_", 0) == 0
			|| stem.rfind("scn_", 0) == 0;
	}
	}

	bool RefreshHotReloadManagedSourceList(const std::wstring& dllPathW, std::string& outMessage)
	{
		namespace fs = std::filesystem;
		auto& state = HotReloadManagedSources();
		state.items.clear();
		state.selectedIndex = -1;
		state.hasRefreshedOnce = true;
		state.lastRefreshDllPath = dllPathW;

		const fs::path pluginProjectDir = ResolveHotReloadPluginProjectDirFromDllPath(dllPathW);
		if (pluginProjectDir.empty())
		{
			outMessage = HR_U8("ゲームプラグイン プロジェクトフォルダを解決できませんでした。");
			return false;
		}

		const fs::path scrRoot = pluginProjectDir / "Scr";
		std::error_code ec;
		if (!fs::exists(scrRoot, ec))
		{
			outMessage = HR_U8("Scr フォルダが見つかりません。");
			return false;
		}

		std::map<std::string, HotReloadManagedSourceItem> byKey;
		auto AddFile = [&](const fs::path& filePath, bool isHeader)
		{
			const std::string stem = filePath.stem().generic_string();
			if (!IsManagedGeneratedSourceName(stem)) return;
			fs::path rel = fs::relative(filePath, pluginProjectDir, ec);
			if (ec) { ec.clear(); rel = filePath; }
			std::string key = rel.parent_path().generic_string() + "/" + stem;
			auto& item = byKey[key];
			item.name = stem;
			item.dir = filePath.parent_path();
			item.kindLabel = GetManagedKindLabelFromNameAndPath(stem, rel);
			if (isHeader) { item.hPath = filePath; item.hasHeader = true; }
			else { item.cppPath = filePath; item.hasCpp = true; }
		};

		for (fs::recursive_directory_iterator it(scrRoot, ec), end; !ec && it != end; it.increment(ec))
		{
			const fs::path cur = it->path();
			const std::string filename = cur.filename().generic_string();
			if (filename == ".HotReloadTrash" || filename == ".vs")
			{
				it.disable_recursion_pending();
				continue;
			}
			if (!it->is_regular_file(ec)) { ec.clear(); continue; }
			const std::string ext = cur.extension().generic_string();
			if (ext == ".h" || ext == ".hpp") AddFile(cur, true);
			else if (ext == ".cpp") AddFile(cur, false);
		}

		for (auto& kv : byKey)
		{
			state.items.push_back(std::move(kv.second));
		}
		std::sort(state.items.begin(), state.items.end(), [](const HotReloadManagedSourceItem& a, const HotReloadManagedSourceItem& b)
		{
			if (a.kindLabel != b.kindLabel) return a.kindLabel < b.kindLabel;
			return a.name < b.name;
		});

		outMessage = std::string(HR_U8("一覧を更新しました: ")) + std::to_string(state.items.size()) + HR_U8(" 件");
		return true;
	}
	namespace
	{

	std::string MakeHotReloadTrashStampString()
	{
		SYSTEMTIME st{};
		::GetLocalTime(&st);
		char buf[64]{};
		std::snprintf(buf, sizeof(buf), "%04u%02u%02u_%02u%02u%02u",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		return buf;
	}

	bool MoveOrDeleteManagedFile(const std::filesystem::path& filePath,
		const std::filesystem::path& pluginProjectDir,
		const std::filesystem::path& trashRoot,
		bool moveToTrash,
		std::string& ioMessage)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		if (filePath.empty() || !fs::exists(filePath, ec)) return true;
		ec.clear();
		if (moveToTrash)
		{
			fs::path rel = fs::relative(filePath, pluginProjectDir, ec);
			if (ec) { ec.clear(); rel = filePath.filename(); }
			const fs::path dst = trashRoot / rel;
			fs::create_directories(dst.parent_path(), ec);
			if (ec)
			{
				ioMessage += HR_U8(" / ゴミ箱フォルダ作成失敗: ") + WideToUtf8(dst.parent_path().wstring());
				return false;
			}
			fs::rename(filePath, dst, ec);
			if (ec)
			{
				ec.clear();
				fs::copy_file(filePath, dst, fs::copy_options::overwrite_existing, ec);
				if (!ec) fs::remove(filePath, ec);
			}
			if (ec)
			{
				ioMessage += HR_U8(" / 移動失敗: ") + WideToUtf8(filePath.wstring());
				return false;
			}
		}
		else
		{
			fs::remove(filePath, ec);
			if (ec)
			{
				ioMessage += HR_U8(" / 削除失敗: ") + WideToUtf8(filePath.wstring());
				return false;
			}
		}
		return true;
	}

	void RemoveManagedCppFromExtraList(const std::filesystem::path& generatedRootDir,
		const std::filesystem::path& cppPath,
		std::string& ioMessage)
	{
		namespace fs = std::filesystem;
		const fs::path listPath = GetHotReloadExtraCppListPath(generatedRootDir);
		std::vector<fs::path> paths;
		std::string err;
		if (!LoadHotReloadExtraCppList(listPath, paths, err)) return;

		const fs::path target = NormalizePathForCompare(cppPath);
		const size_t before = paths.size();
		paths.erase(std::remove_if(paths.begin(), paths.end(), [&](const fs::path& p)
		{
			return NormalizePathForCompare(p) == target;
		}), paths.end());
		if (paths.size() != before)
		{
			if (SaveHotReloadExtraCppList(listPath, paths, err))
			{
				ioMessage += HR_U8(" / ExtraCppList から削除");
			}
		}
	}

	bool TryRemoveManagedFileFromRunningVs(const std::wstring& dllPathW,
		const std::filesystem::path& filePath,
		std::string& ioMessage)
	{
		if (filePath.empty()) return true;
		const auto solutionDir = ResolveHotReloadSolutionDirFromDllPath(dllPathW);
		if (solutionDir.empty())
		{
			ioMessage += HR_U8(" / SolutionDir不明のためVSライブ削除はスキップ");
			return false;
		}

		std::error_code ec;
		std::filesystem::path actualSolution;
		for (std::filesystem::directory_iterator it(solutionDir, ec), end; !ec && it != end; it.increment(ec))
		{
			if (it->is_regular_file(ec) && it->path().extension() == L".sln")
			{
				actualSolution = it->path();
				break;
			}
		}
		ec.clear();
		if (actualSolution.empty())
		{
			ioMessage += HR_U8(" / .sln不明のためVSライブ削除はスキップ");
			return false;
		}

		std::string vsMsg;
		if (TryRemoveFileFromRunningVisualStudioProject(actualSolution, PROJECT_PLUGIN_NAME_W, filePath, vsMsg))
		{
			ioMessage += HR_U8(" / VSから除去: ") + WideToUtf8(filePath.filename().wstring());
			return true;
		}
		if (!vsMsg.empty())
		{
			ioMessage += HR_U8(" / VSライブ除去失敗: ") + vsMsg;
		}
		return false;
	}
	}

	bool DeleteHotReloadManagedSourceItem(const std::wstring& dllPathW,
		const HotReloadManagedSourceItem& item,
		bool deleteHeader,
		bool deleteCpp,
		bool moveToTrash,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		const fs::path pluginProjectDir = ResolveHotReloadPluginProjectDirFromDllPath(dllPathW);
		if (pluginProjectDir.empty())
		{
			outMessage = HR_U8("ゲームプラグイン プロジェクトフォルダを解決できませんでした。");
			return false;
		}
		const fs::path generatedRootDir = pluginProjectDir / "Scr" / "Generated";
		const fs::path trashRoot = pluginProjectDir / ".HotReloadTrash" / MakeHotReloadTrashStampString();

		bool ok = true;
		std::string msg = std::string(HR_U8("削除対象: ")) + item.name;
		if (deleteCpp && item.hasCpp)
		{
			TryRemoveManagedFileFromRunningVs(dllPathW, item.cppPath, msg);
			RemoveManagedCppFromExtraList(generatedRootDir, item.cppPath, msg);
			ok &= MoveOrDeleteManagedFile(item.cppPath, pluginProjectDir, trashRoot, moveToTrash, msg);
		}
		if (deleteHeader && item.hasHeader)
		{
			TryRemoveManagedFileFromRunningVs(dllPathW, item.hPath, msg);
			ok &= MoveOrDeleteManagedFile(item.hPath, pluginProjectDir, trashRoot, moveToTrash, msg);
		}

		if (item.kindLabel == "Scene" && item.name.rfind("scn_", 0) == 0 && (deleteHeader || deleteCpp))
		{
			const fs::path solutionDir = ResolveHotReloadSolutionDirFromDllPath(dllPathW);
			if (!solutionDir.empty())
			{
				const fs::path sceneIdPath = solutionDir / "Scr" / "ProjectConfig" / "ProjectSceneIds.inl";
				std::string sceneIdMsg;
				if (RemoveSceneIdEnumValue(sceneIdPath, item.name, sceneIdMsg))
				{
					msg += " / " + sceneIdMsg;
				}
				else
				{
					msg += std::string(HR_U8(" / SceneId削除失敗: ")) + sceneIdMsg;
					ok = false;
				}

				const fs::path sceneDataPath = solutionDir / "Data" / "Scene" / (item.name + ".json");
				std::error_code sceneDataEc;
				if (fs::exists(sceneDataPath, sceneDataEc))
				{
					if (moveToTrash)
					{
						const fs::path dst = trashRoot / "Data" / "Scene" / sceneDataPath.filename();
						fs::create_directories(dst.parent_path(), sceneDataEc);
						if (!sceneDataEc)
						{
							fs::rename(sceneDataPath, dst, sceneDataEc);
							if (sceneDataEc)
							{
								sceneDataEc.clear();
								fs::copy_file(sceneDataPath, dst, fs::copy_options::overwrite_existing, sceneDataEc);
								if (!sceneDataEc) fs::remove(sceneDataPath, sceneDataEc);
							}
						}
					}
					else
					{
						fs::remove(sceneDataPath, sceneDataEc);
					}

					if (sceneDataEc)
					{
						msg += HR_U8(" / Scene保存Json削除失敗: ") + WideToUtf8(sceneDataPath.wstring());
						ok = false;
					}
					else
					{
						msg += HR_U8(" / Scene保存Jsonを削除: ") + WideToUtf8(sceneDataPath.filename().wstring());
					}
				}
			}
			else
			{
				msg += HR_U8(" / SolutionDir不明のためSceneId削除はスキップ");
			}
		}

		std::string rebuildMsg;
		if (fs::exists(generatedRootDir) && RebuildGeneratedHotReloadLists(generatedRootDir, rebuildMsg))
		{
			msg += " / " + rebuildMsg;
		}
		else if (!rebuildMsg.empty())
		{
			msg += " / " + rebuildMsg;
		}

		std::string syncMsg;
		if (SynchronizePluginProjectFiles(pluginProjectDir, syncMsg))
		{
			msg += " / " + syncMsg;
		}
		else
		{
			msg += std::string(HR_U8(" / VS同期失敗: ")) + syncMsg;
			ok = false;
		}

		if (moveToTrash)
		{
			msg += std::string(HR_U8(" / 移動先: ")) + WideToUtf8(trashRoot.wstring());
		}
		outMessage = msg;
		return ok;
	}
}
