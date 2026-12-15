#pragma once

// SceneNodes 各ノード群が共通で使う型・ヘルパー。
// ゲーム固有の型（Player / Goal / StageProgress 等）はここへ include しない。
// ゲーム固有ノードは Game 側（例: Scr/Game/Stage/StageNodes）で必要なヘッダーを自分で include する。
#include "Scr/Common/Node/sys_NodeGraphExecutor.h"
#include "Framework/Debug/CpuScopeProfiler.h"

#include <string>
#include <string_view>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <utility>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Common/Camera/FpsCamera/cmp_FpsCamera.h"
#include "Scr/Common/Camera/TpsCamera/cmp_TpsCamera.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Render/cmp_PointFogController.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Ui/cmp_SettingCheckBox2D.h"
#include "Scr/Common/Ui/cmp_SettingList2D.h"
#include "Scr/Common/Ui/cmp_SettingSlider2D.h"
#include "Framework/Camera/Camera.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Object/GameObject.h"
#include "Framework/Object/GameObjectFactory.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Scene/BaseScene.h"
#include "Framework/Scene/SceneFactory.h"
#include "Framework/Scene/SceneManager.h"
#include "Scr/Common/Node/NodeGraphExtensionHooks.h"
#include "Scr/Common/Ui/sys_UiGroup.h"


namespace SceneNodes
{
	static constexpr const char* kTypeKey = "sys_SceneNodeGraph";

	static constexpr const char* kDefaultEcsObjectLibraryFolder = "Data/Save/ECSObjects";

	static constexpr const char* kDefaultSceneJsonFolder = "Data/Scene";

	static constexpr const char* kDefaultTransitionFlowFolder = "Data/SceneTransition/Flow";

	static constexpr const char* kDefaultTransitionSceneFolder = "Data/SceneTransition/Transition";

	static constexpr const char* kDefaultLoadingSceneFolder = "Data/SceneTransition/Loading";

	struct PendingECSObjectLoad
	{
		ECS::World* world = nullptr;
		ECS::Entity caller{};
		std::string path;
		bool useCallerTransform = false;
	};

	std::vector<PendingECSObjectLoad>& PendingECSObjectLoadQueue();

	enum class SceneStartKind : int
	{
		FirstStart = 0,
		RetryStart = 1,
	};

	struct SceneStartRuntimeState
	{
		std::unordered_map<std::string, SceneStartKind> pendingBySceneKey;

		// Reloadのように「次に切り替わるSceneId」が確定している場合の一回予約。
		// JSONパス文字列には依存させない。Scene切替Serialが進んだ後、対象SceneIdで一度だけ消費する。
		bool hasNextSceneReservation = false;
		uint64_t reservationSourceSceneSerial = 0;
		SceneId reservationTargetSceneId{};
		SceneStartKind reservationKind = SceneStartKind::FirstStart;

		uint64_t emittedSceneSerial = ~uint64_t{ 0 };

		// 今のSceneが実際にどちらの開始種別で始まったか（最初に消費した時の結果）。
		// 開始演出（sys_StageIntro）がリトライ演出を出すかどうかを、推測ではなくこれで決める。
		uint64_t decidedSceneSerial = ~uint64_t{ 0 };
		SceneStartKind decidedKind = SceneStartKind::FirstStart;
	};

	SceneStartRuntimeState& SceneStartRuntime();

	bool ShouldRunSceneStartNodeGraph();

	std::string TrimSpacesAndQuotes(std::string value);

	bool EndsWithIgnoreCase(std::string_view text, std::string_view suffix);

	// NodeGraphNodeのサイズを変えないため、ECSObject.LoadSave専用設定は既存フィールドへ保存する。
	//   message            : Library Folder
	//   sceneKey           : Save JSON Path
	//   sceneUseTransition : ロードRootをこのEntityの位置に置く
	std::string ResolveEcsObjectLibraryFolder(const Debug::NodeGraph::NodeGraphNode& node);

	std::string ResolveEcsObjectSavePath(const Debug::NodeGraph::NodeGraphNode& node);

	std::filesystem::path ResolveProjectRelativeFolderPath(const std::string& folder);

	std::string MakePortableProjectPathFromFsPath(const std::filesystem::path& path);

	void RefreshEcsObjectJsonFileList(
		const std::string& folder,
		std::vector<std::pair<std::string, std::string>>& outFiles);

	void RefreshJsonFileList(
		const std::string& folder,
		std::vector<std::pair<std::string, std::string>>& outFiles);

	bool JsonFileExists(const std::string& path);

	bool EcsObjectSaveFileExists(const std::string& path);

	std::string FileNameFromUtf8Path(const std::string& path);

	std::string FolderFromUtf8PathOrDefault(const std::string& path, const char* fallbackFolder);

	std::filesystem::path GetProjectDataSceneFolder();

	std::string MakeSceneJsonPathPortable(std::string pathUtf8);

	std::string ResolveEffectiveSceneJsonPath(SceneId id, const std::string& sceneJsonPath);

	std::string MakeSceneStartRuntimeKey(SceneId id, const std::string& sceneJsonPath);

	void MarkNextSceneStartMode(SceneId id, const std::string& sceneJsonPath, SceneStartKind kind);

	void ReserveNextSceneStartMode(SceneId targetId, SceneStartKind kind);

	void MarkChangeSceneStartModeIfNeeded(SceneId targetId, const std::string& sceneJsonPath);

	SceneStartKind ConsumeCurrentSceneStartMode();

	// 今のSceneの開始種別が決まっていれば out に入れて true。
	// 開始種別は描画の準備ができた時に消費されるので、それまでは false。
	bool TryGetCurrentSceneStartKind(SceneStartKind& out);

	void EmitSceneStartSignalsToEntity(ECS::World& world, ECS::Entity entity, SceneStartKind kind);

	std::string MakeSceneJsonDialogPath(const std::string& pathUtf8);

	bool OpenSceneJsonFileDialog(std::string& pathUtf8);

}
