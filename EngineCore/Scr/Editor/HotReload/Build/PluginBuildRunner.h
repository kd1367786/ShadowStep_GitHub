#pragma once

// プラグインDLLのMSBuildビルド実行・ログ転送・完了監視。

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include <atomic>
#include <mutex>

namespace HotReloadTools
{
	struct PluginBuildTaskState
	{
		std::atomic<bool> running{ false };
		std::atomic<bool> finished{ false };
		std::atomic<int> exitCode{ -1 };
		std::atomic<bool> wantReloadAfterSuccess{ true };
		std::atomic<bool> wantLoadIfNotLoaded{ true };

		std::mutex metaMutex;
		std::wstring lastMsBuild;
		std::wstring lastTarget;
		std::wstring lastArgs;
		std::wstring lastWorkDir;
		std::wstring lastError;
	};


	PluginBuildTaskState& PluginBuildTask();


	uint64_t MakeHotReloadBuildStamp();


	bool TryConvertBytesToUtf8(std::string& outUtf8, const char* bytes, int len, UINT codePage, DWORD flags);


	bool RunProcessCaptureStdoutToString(const std::wstring& app, const std::wstring& args, const std::wstring& workDir, std::string& outRaw, std::wstring& outError);


	std::filesystem::path FindVsWhereExe();


	bool StartPluginBuildTask(BaseScene* scene, bool rebuild);


	void PollPluginBuildTaskAndMaybeReload(BaseScene* scene);

}
