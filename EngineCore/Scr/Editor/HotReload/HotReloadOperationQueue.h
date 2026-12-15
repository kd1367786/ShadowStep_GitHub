#pragma once

// DLLのLoad/Reload/UnloadをGPUアイドル時に安全に実行するための要求キュー。

#include "Editor/HotReload/HotReloadEditorCommon.h"
class BaseScene;

namespace HotReloadTools
{
	enum class HotReloadUiOperation
	{
		None,
		Load,
		Reload,
		Unload,
		ApplyBuildResult
	};


	bool HasPendingHotReloadUiOperation();


	void RequestHotReloadUiOperation(HotReloadUiOperation op, const std::wstring& dllPath = {});


	bool IsHotReloadGpuIdleForSceneMutation(std::string& outReason);


	bool ProcessPendingHotReloadUiOperation(BaseScene* scene);

}
