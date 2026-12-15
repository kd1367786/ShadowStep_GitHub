#pragma once

// ホットリロード用ソース（GameObject/ECS/Scene等）の生成と生成リストの再構築。

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include <string_view>

namespace HotReloadTools
{

	// UTF-8(BOMなし)で書き込む。内容が同一なら書き込まず false を返す。
	bool WriteUtf8TextFileIfChanged(const std::filesystem::path& path, std::string_view textBody);
	void WriteUtf8TextFile(const std::filesystem::path& path, std::string_view textBody);



	struct LastGeneratedPathsState
	{
		std::filesystem::path generatedRootDir;
		std::filesystem::path generatedDir;
		std::filesystem::path hPath;
		std::filesystem::path cppPath;
		std::string name;
	};




	enum class GeneratedTemplateKind
	{
		PluginGameObject = 0,
		PluginCommandOnly = 1,
		EcsInstaller = 2,
		EcsComponent = 3,
		EcsSystem = 4,
		PluginScene = 5,
		TransitionSceneJson = 6,
		LoadingSceneJson = 7,
	};


	bool RemoveSceneIdEnumValue(const std::filesystem::path& sceneIdPath, const std::string& sceneName, std::string& outMessage);


	std::string TrimCopy(std::string s);


	const char* GetGeneratedNamePrefixByKindIndex(int kindIndex);


	std::string GetGeneratedDefaultNameByKindIndex(int kindIndex);


	std::string SanitizeGeneratedNameForKind(std::string name, int kindIndex);


	void UpdateGeneratedNameBufferForKindChange(std::array<char, 128>& buffer, int prevKindIndex, int nextKindIndex);


	std::filesystem::path SanitizeGeneratedRelativeSubdir(const char* requestedUtf8);



	std::filesystem::path ResolveHotReloadSolutionDirFromDllPath(const std::wstring& dllPathW);


	LastGeneratedPathsState& LastGeneratedPaths();


	void ReplaceAll(std::string& s, const std::string& from, const std::string& to);


	bool RebuildGeneratedHotReloadLists(const std::filesystem::path& generatedDir, std::string& outMessage);


	std::string EscapeForCppStringLiteral(const std::string& s);


	std::string XmlEscapeAttr(const std::string& s);


	bool ReadTextFileRaw(const std::filesystem::path& path, std::string& outText, std::string& outError);

	// === Generated 外へ作成した .cpp を HotReload 登録するための追加リスト ===
	bool CreateGeneratedHotReloadPluginFiles(const std::wstring& dllPathW,
		const char* requestedNameUtf8,
		const char* requestedSubdirUtf8,
		const char* requestedOutputDirUtf8,
		int kindIndex,
		const char* requestedFactoryKeyUtf8,
		const char* requestedCategoryUtf8,
		bool autoSpawn,
		bool addToVsProjectList,
		std::string& outMessage);

}
