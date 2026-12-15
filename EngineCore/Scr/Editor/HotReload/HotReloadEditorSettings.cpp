#include "Editor/HotReload/HotReloadEditorSettings.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	namespace
	{
	// ---- プラグインビルド（MSBuild）とログ補助 ----
	const char* GetHotReloadConfigNameByIndex(int index)
	{
		return (index == 1) ? "Release" : "Debug";
	}

	int GetCurrentExecutableConfigIndex()
	{
	#if defined(_DEBUG)
		return 0;
	#else
		return 1;
	#endif
	}
	}

	std::string MakeHotReloadDllPathForConfigIndex(int index)
	{
		std::string path = "x64/";
		path += GetHotReloadConfigNameByIndex(index);
		path += "/" PROJECT_PLUGIN_NAME ".dll";
		return path;
	}
	bool IsDefaultHotReloadDllPath(const char* path)
	{
		if (!path || !*path)
			return true;

		const std::string p(path);
		return p == MakeHotReloadDllPathForConfigIndex(0)
			|| p == MakeHotReloadDllPathForConfigIndex(1)
			|| p == "x64\\Debug\\" PROJECT_PLUGIN_NAME ".dll"
			|| p == "x64\\Release\\" PROJECT_PLUGIN_NAME ".dll";
	}
	int& HotReloadBuildConfigIndex()
	{
		static int s = GetCurrentExecutableConfigIndex();
		return s;
	}
	bool& HotReloadBuildUnloadBeforeFlag()
	{
		// DLL は実体ではなく .hotreload.*.dll のコピーを読み込むため、
		// 通常のビルドでは先にアンロードする必要はない。
		// 先にアンロードするとビルド中だけSceneが空になりやすいため、既定はOFFにする。
		static bool s = false;
		return s;
	}
	bool& HotReloadBuildReloadAfterFlag()
	{
		// 自動再読込は Scene 保存/復元や ECS 再インストールを伴うため、
		// ビルド完了直後に実行すると固まったように見えることがある。
		// 既定では「ビルドだけ」を行い、反映は手動の再読込ボタンで行う。
		static bool s = false;
		return s;
	}
	bool& HotReloadBuildClearLogBeforeFlag()
	{
		static bool s = false;
		return s;
	}
	bool& HotReloadBuildUseSolutionFlag()
	{
		static bool s = false; // 既定は安全な .vcxproj 直接ビルド。必要な場合だけ .sln ビルドを使う。
		return s;
	}
	bool& HotReloadBuildSyncBeforeFlag()
	{
		// ゲームプラグイン/Scr 以下の実フォルダ構成と
		// ゲームプラグイン.vcxproj / .filters をビルド前に合わせる。
		// 新規ECSや移動したファイルが Visual Studio 上だけ別階層になる問題を避けるため、既定ONにする。
		static bool s = true;
		return s;
	}
	bool& HotReloadBuildSeparatePdbFlag()
	{
		// 実行中に読み込まれている DLL の PDB ロックを避けるための退避先。
		// OFFにすると増分ビルドは速くなるが、デバッガ実行中はLNK1201等が出ることがある。
		static bool s = true;
		return s;
	}
	bool& HotReloadBuildLowPriorityFlag()
	{
		// MSBuild が CPU を使い切ってゲーム側が止まったように見えるのを防ぐ。
		static bool s = true;
		return s;
	}
	bool& HotReloadAutoFlag()
	{
		// 実行中に ImGui からビルドした直後、自動監視が DLL の更新を拾うと、
		// 「ビルドだけ」のつもりでも Reload が走って固まる原因になる。
		// 既定は手動反映に寄せる。必要な場合だけ UI で ON にする。
		static bool s_auto = false;
		return s_auto;
	}
	float& HotReloadRuntimeCheckIntervalSecondsRef()
	{
		// 毎フレームのDLLタイムスタンプ確認は、開発中のFPSスパイク原因になりやすい。
		// 既定は0.5秒。UIから0.2～1.0秒で調整できる。
		static float s_interval = 0.5f;
		return s_interval;
	}
	float& HotReloadRuntimeCheckAccumulatorSecondsRef()
	{
		static float s_accumulator = 0.0f;
		return s_accumulator;
	}
	std::array<char, kHotReloadPathBufferSize>& HotReloadPathBuffer()
	{
		static std::array<char, kHotReloadPathBufferSize> s_dllPath = { 0 };
		static bool s_init = false;
		if (!s_init)
		{
			const std::string def = MakeHotReloadDllPathForConfigIndex(HotReloadBuildConfigIndex());
			std::memcpy(s_dllPath.data(), def.c_str(), (std::min)(def.size(), s_dllPath.size() - 1));
			s_init = true;
		}
		return s_dllPath;
	}
	std::array<char, 128>& HotReloadNewObjectNameBuffer()
	{
		static std::array<char, 128> s_name = { 0 };
		static bool s_init = false;
		if (!s_init)
		{
			const std::string def = GetGeneratedDefaultNameByKindIndex(0);
			std::memcpy(s_name.data(), def.c_str(), def.size());
			s_init = true;
		}
		return s_name;
	}
	std::array<char, 256>& HotReloadGeneratorSubdirBuffer()
	{
		static std::array<char, 256> s_subdir = { 0 };
		static bool s_init = false;
		if (!s_init)
		{
			const char* def = "";
			std::memcpy(s_subdir.data(), def, std::strlen(def));
			s_init = true;
		}
		return s_subdir;
	}
	std::array<char, 128>& HotReloadGeneratorFactoryKeyBuffer()
	{
		static std::array<char, 128> s_key = { 0 };
		return s_key; // 空の場合はクラス名・ファイル名を使う。
	}
	std::array<char, 128>& HotReloadGeneratorCategoryBuffer()
	{
		static std::array<char, 128> s_cat = { 0 };
		static bool s_init = false;
		if (!s_init)
		{
			const char* def = "HotReload";
			std::memcpy(s_cat.data(), def, std::strlen(def));
			s_init = true;
		}
		return s_cat;
	}
	bool& HotReloadGeneratorAddToVsProjectFlag()
	{
		static bool s = true;
		return s;
	}
	bool& HotReloadGeneratorAutoSpawnFlag()
	{
		static bool s = false;
		return s;
	}
	int& HotReloadGeneratorKindIndex()
	{
		static int s_kind = 0; // 0=obj,1=command,2=ecs,3=cmp,4=sys,5=scn,6=tra json,7=lod json
		return s_kind;
	}
	std::string& HotReloadGeneratorStatus()
	{
		static std::string s_msg = HR_U8("待機中");
		return s_msg;
	}
}
