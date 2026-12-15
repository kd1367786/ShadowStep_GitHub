#pragma once

// エクスプローラ/既定アプリでパスを開く補助。

#include "Editor/HotReload/HotReloadEditorCommon.h"

namespace HotReloadTools
{
	bool ShellOpenPath(const std::filesystem::path& path, std::string& outStatus);


	bool ShellOpenFolderForPath(const std::filesystem::path& anyPath, std::string& outStatus);

}
