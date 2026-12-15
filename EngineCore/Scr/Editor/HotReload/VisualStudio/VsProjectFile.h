#pragma once

// .vcxproj / .vcxproj.filters のXMLを直接編集して生成ファイルを登録する。

#include "Editor/HotReload/HotReloadEditorCommon.h"

namespace HotReloadTools
{
	// 既存の engine 側 obj_*.cpp / ecs_*.cpp を誤って拾わないよう、
	// この生成器が作成したファイルだけを記録する。
	// ファイル形式は UTF-8 テキストで、1行につき絶対パスを1つ保存する。
	// 読み込み時は UTF-8 として保存されたパスを Utf8ToWide() で変換する。
	std::filesystem::path GetHotReloadExtraCppListPath(const std::filesystem::path& generatedRootDir);


	std::filesystem::path NormalizePathFast(std::filesystem::path p);


	std::wstring ToLowerW(std::wstring s);


	bool LoadHotReloadExtraCppList(const std::filesystem::path& listPath,
		std::vector<std::filesystem::path>& outPaths,
		std::string& outError);


	bool SaveHotReloadExtraCppList(const std::filesystem::path& listPath,
		const std::vector<std::filesystem::path>& paths,
		std::string& outError);


	bool SynchronizePluginProjectFiles(const std::filesystem::path& pluginProjectDir,
		std::string& outMessage);


	bool TryRegisterGeneratedFilesInVsProject(const std::filesystem::path& pluginProjectDir,
		const std::filesystem::path& hPath,
		const std::filesystem::path& cppPath,
		std::string& outMessage);

}
