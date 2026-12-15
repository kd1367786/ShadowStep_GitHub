#pragma once

// HotReloadエディタのUI設定値（ビルド構成・各種フラグ・入力バッファ）。

#include "Editor/HotReload/HotReloadEditorCommon.h"

namespace HotReloadTools
{

	std::string MakeHotReloadDllPathForConfigIndex(int index);


	bool IsDefaultHotReloadDllPath(const char* path);


	int& HotReloadBuildConfigIndex();

	bool& HotReloadBuildUnloadBeforeFlag();

	bool& HotReloadBuildReloadAfterFlag();

	bool& HotReloadBuildClearLogBeforeFlag();

	bool& HotReloadBuildUseSolutionFlag();

	bool& HotReloadBuildSyncBeforeFlag();

	bool& HotReloadBuildSeparatePdbFlag();

	bool& HotReloadBuildLowPriorityFlag();



	// -----------------------------------------------

	bool& HotReloadAutoFlag();


	float& HotReloadRuntimeCheckIntervalSecondsRef();


	float& HotReloadRuntimeCheckAccumulatorSecondsRef();


	std::array<char, kHotReloadPathBufferSize>& HotReloadPathBuffer();


	std::array<char, 128>& HotReloadNewObjectNameBuffer();


	std::array<char, 256>& HotReloadGeneratorSubdirBuffer();


	std::array<char, 128>& HotReloadGeneratorFactoryKeyBuffer();


	std::array<char, 128>& HotReloadGeneratorCategoryBuffer();


	bool& HotReloadGeneratorAddToVsProjectFlag();


	bool& HotReloadGeneratorAutoSpawnFlag();


	int& HotReloadGeneratorKindIndex();


	std::string& HotReloadGeneratorStatus();

}
