#include "Pch.h"
#include "Framework/HotReload/HotReloadPluginLocator.h"
#include "Framework/Core/Logger.h"

#include "Framework/HotReload/HotReloadDllManager.h"
#include "Framework/Platform/Win32PathUtils.h"

#include "Framework/Core/ProjectSettingsBridge.h"

namespace
{
	std::wstring ToLowerWideLocal(std::wstring value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c)
		{
			return static_cast<wchar_t>(std::towlower(c));
		});
		return value;
	}

	std::wstring DetectCurrentBuildConfigNameFromExeDir()
	{
		std::filesystem::path path = Win32PathUtils::GetExeDirPath();
		for (int depth = 0; depth < 4 && !path.empty(); ++depth)
		{
			const std::wstring name = ToLowerWideLocal(path.filename().wstring());
			if (name == L"release") return L"Release";
			if (name == L"debug") return L"Debug";

			const auto parent = path.parent_path();
			if (parent.empty() || parent == path) break;
			path = parent;
		}

#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
		return L"Release";
#elif defined(_DEBUG)
		return L"Debug";
#else
		return L"Release";
#endif
	}

	void PushUniqueCandidate(std::vector<std::filesystem::path>& candidates, std::filesystem::path path)
	{
		if (path.empty()) return;
		path = path.lexically_normal();
		const auto found = std::find(candidates.begin(), candidates.end(), path);
		if (found == candidates.end()) candidates.push_back(std::move(path));
	}

	void PushDefaultPluginCandidates(std::vector<std::filesystem::path>& candidates,
		const std::filesystem::path& baseDir)
	{
		if (baseDir.empty())
			return;

		// 実行ファイルと同じフォルダにDLLを置いた配布/コピー構成。
		PushUniqueCandidate(candidates, baseDir / PROJECT_PLUGIN_NAME ".dll");

		// ソリューションルートやプロジェクトルートからの標準出力先。
		// ReleaseEditor は _DEBUG 付きでも x64/Release から起動するため、
		// プリプロセッサではなく exe の実行フォルダ名から現在構成を決める。
		const std::wstring currentBuildConfigName = DetectCurrentBuildConfigNameFromExeDir();
		PushUniqueCandidate(candidates, baseDir / "x64" / currentBuildConfigName / PROJECT_PLUGIN_NAME ".dll");

		// プロジェクト単体をコピーした場合の候補。
		PushUniqueCandidate(candidates, baseDir / PROJECT_PLUGIN_NAME / "x64" / currentBuildConfigName / PROJECT_PLUGIN_NAME ".dll");
		PushUniqueCandidate(candidates, baseDir / PROJECT_PLUGIN_NAME / PROJECT_PLUGIN_NAME ".dll");
	}

	std::filesystem::file_time_type SafeLastWriteTime(const std::filesystem::path& path)
	{
		std::error_code ec;
		const auto t = std::filesystem::last_write_time(path, ec);
		if (ec) return std::filesystem::file_time_type::min();
		return t;
	}

	std::filesystem::path GetModuleFilePath(HMODULE module)
	{
		std::vector<wchar_t> buffer(MAX_PATH);
		for (;;)
		{
			const DWORD length = ::GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
			if (length == 0) return {};
			if (length < buffer.size() - 1)
			{
				return std::filesystem::path(std::wstring(buffer.data(), buffer.data() + length));
			}
			buffer.resize(buffer.size() * 2u);
			if (buffer.size() > 32768u) return {};
		}
	}

	std::filesystem::path GetEngineCoreDllPath()
	{
		HMODULE engineModule = ::GetModuleHandleW(L"EngineCore.dll");
		if (!engineModule)
		{
			// 静的リンクや名前変更時の保険。通常は EngineCore.dll で取れる。
			return {};
		}
		return GetModuleFilePath(engineModule).lexically_normal();
	}

	std::string NarrowPath(const std::filesystem::path& path)
	{
		try
		{
			return Win32PathUtils::FsPathToUtf8Generic(path);
		}
		catch (...)
		{
			return "(path conversion failed)";
		}
	}

	void LogLocator(HotReload::DllManager& manager, const std::string& message)
	{
		manager.AddLogLine(message);
		Debug::Logger::Instance().Info("HotReloadLocator", "%s", message.c_str());
	}

	bool IsPluginOlderThanEngineCore(const std::filesystem::path& pluginPath, const std::filesystem::path& engineCorePath)
	{
		if (pluginPath.empty() || engineCorePath.empty()) return false;

		std::error_code ec;
		if (!std::filesystem::exists(pluginPath, ec) || !std::filesystem::exists(engineCorePath, ec))
			return false;

		const auto pluginTime = SafeLastWriteTime(pluginPath);
		const auto engineTime = SafeLastWriteTime(engineCorePath);
		if (pluginTime == std::filesystem::file_time_type::min() || engineTime == std::filesystem::file_time_type::min())
			return false;

		// ゲームプラグイン は EngineCore.lib/DLL に依存する。
		// Project1だけをビルドして EngineCore.dll だけが新しくなると、古いPluginの登録関数・型情報が
		// 新しいEngineCore側のFactory/ECSと食い違い、起動直後にSceneが作れず黒画面になりやすい。
		return pluginTime < engineTime;
	}


	std::vector<std::filesystem::path> CollectExistingPluginCandidatesInPriorityOrder(
		const std::vector<std::filesystem::path>& candidates,
		const std::filesystem::path& engineCorePath,
		HotReload::DllManager& manager)
	{
		std::vector<std::filesystem::path> existing;
		for (const auto& path : candidates)
		{
			std::error_code ec;
			if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec))
				continue;

			std::ostringstream oss;
			oss << "Plugin candidate: " << NarrowPath(path);
			if (IsPluginOlderThanEngineCore(path, engineCorePath))
			{
				oss << " (older than EngineCore.dll; will try only by priority, not by timestamp)";
			}
			LogLocator(manager, oss.str());
			existing.push_back(path);
		}

		if (existing.empty())
		{
			LogLocator(manager, PROJECT_PLUGIN_NAME ".dll was not found in the active project/output folders. Scene/ECS registration from the plugin will be unavailable.");
		}
		return existing;
	}

	bool TryLoadPluginCandidatesInPriorityOrder(const std::vector<std::filesystem::path>& candidates,
		const std::filesystem::path& engineCorePath,
		HotReload::DllManager& manager)
	{
		const auto existing = CollectExistingPluginCandidatesInPriorityOrder(candidates, engineCorePath, manager);
		for (const auto& path : existing)
		{
			LogLocator(manager, std::string("Trying plugin: ") + NarrowPath(path));
			if (manager.Load(path.wstring(), nullptr))
			{
				LogLocator(manager, std::string("Plugin load succeeded: ") + NarrowPath(path));
				return true;
			}

			LogLocator(manager, std::string("Plugin load failed, trying next candidate: ") + manager.GetLastError());
		}
		return false;
	}

}

namespace HotReload
{
	void TryAutoLoadDefaultPluginBeforeSceneLoad()
	{
		auto& manager = DllManager::Instance();
		if (manager.IsLoaded()) return;

		std::error_code ec;
		const auto currentDir = std::filesystem::current_path(ec);
		const auto exeDir = Win32PathUtils::GetExeDirPath();
		const auto projectRoot = Win32PathUtils::GetProjectRootPath();
		const auto engineCorePath = GetEngineCoreDllPath();
		const auto engineCoreDir = engineCorePath.empty() ? std::filesystem::path{} : engineCorePath.parent_path();

		std::vector<std::filesystem::path> candidates;

		// 重要:
		// 以前は「見つかった候補のうち一番新しいDLL」を選んでいたため、コピー環境が複数あると、
		// 親フォルダ側や別コピーの x64/Debug に残った ゲームプラグイン.dll を拾うことがあった。
		// Project1だけをビルドした時に黒画面になり、EngineCore→Plugin→Project1の順では動く症状は、
		// この「別コピー/古い構成のPluginを誤ロード」が原因になりやすい。
		// ここではタイムスタンプではなく、現在ロード済みの EngineCore.dll と同じ出力先を最優先する。
		PushDefaultPluginCandidates(candidates, engineCoreDir);
		PushDefaultPluginCandidates(candidates, exeDir);
		PushDefaultPluginCandidates(candidates, projectRoot);
		if (!currentDir.empty() && currentDir != exeDir && currentDir != projectRoot)
		{
			PushDefaultPluginCandidates(candidates, currentDir);
		}

		// 親ディレクトリを無差別に探索しない。
		// 125_... のようなコピーを並べている環境では、親の新しいDLLを拾って現在のEngineCoreとズレる。
		if (!TryLoadPluginCandidatesInPriorityOrder(candidates, engineCorePath, manager))
		{
			LogLocator(manager, std::string("All plugin load candidates failed. LastError: ") + manager.GetLastError());
		}
	}
}
