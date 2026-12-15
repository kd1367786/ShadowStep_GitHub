#include "Application/Debug/GameplayDebugHotkeys.h"

#include "Editor/ImGuiManager.h"
#include "Framework/Runtime/GamePauseState.h"
#include "HotReloadSamplePlugin/Scr/Game/Shared/GameSharedState.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/SecureStorage.h"

namespace
{
	SceneTransitionDesc BuildGameplayDebugWorldTransition()
	{
		SceneTransitionDesc desc{};
		desc.type = SceneTransitionType::FadeBlack;
		desc.fadeOutSeconds = 0.35f;
		desc.minLoadingSeconds = 0.05f;
		desc.fadeInSeconds = 0.35f;
		desc.asyncCpuLoad = true;
		desc.pauseSimulation = true;
		desc.showLoadingBar = false;
		desc.loadingText.clear();
		desc.drawStandardFadeOverlay = false;
		desc.flowSceneJsonPath = "Data/SceneTransition/Flow/flw_IrisOutIn.json";
		desc.transitionSceneDraw3D = false;
		desc.transitionSceneDraw2D = true;
		desc.keepLoadingSceneThroughFadeIn = true;
		desc.waitForFadeOutSignal = true;
		desc.waitForLoadingSignal = true;
		desc.waitForFinishSignal = true;
		desc.isolateTransitionScene = false;
		return desc;
	}

	bool RequestGameplayDebugWorld(int worldIndex)
	{
		SceneId targetScene{};
		std::string targetJson;
		switch (worldIndex)
		{
		case 1:
			targetScene = SceneId::scn_StageSelect;
			targetJson = "Data/World/scn_World1.json";
			break;
		case 2:
			targetScene = SceneId::scn_StageSelect;
			targetJson = "Data/World/scn_World2.json";
			break;
		case 3:
			targetScene = SceneId::scn_StageSelect;
			targetJson = "Data/World/scn_World3.json";
			break;
		default:
			return false;
		}

		SceneManager& manager = SceneManager::Instance();
		if (manager.IsSwitching())
		{
			Debug::Logger::Instance().Warn(
				"DebugGameplay",
				"World%d debug jump ignored because a scene transition is already running.",
				worldIndex);
			return false;
		}

		manager.RequestChangeSceneWithJson(targetScene, targetJson, BuildGameplayDebugWorldTransition());
		Debug::Logger::Instance().Info(
			"DebugGameplay",
			"World%d debug jump requested: %s",
			worldIndex,
			targetJson.c_str());
		return true;
	}

	int DetectGameplayDebugStageCount(int worldIndex, int maxStages = 32)
	{
		if (worldIndex <= 0) return 0;
		maxStages = std::clamp(maxStages, 1, 128);

		int count = 0;
		for (int stage = 1; stage <= maxStages; ++stage)
		{
			const std::string stageJson =
				"Data/Stage/scn_Stage" + std::to_string(worldIndex) + "-" + std::to_string(stage) + ".json";
			std::error_code ec;
			if (!std::filesystem::exists(stageJson, ec) || ec) break;
			count = stage;
		}
		if (count > 0) return count;

		auto& database = GameData::CsvDatabase::Instance();
		const std::string csv = "Data/CSV/World" + std::to_string(worldIndex) + "_Clear.csv";
		constexpr const char* kMissing = "__DEBUG_STAGE_PROGRESS_MISSING__";
		for (int stage = 1; stage <= maxStages; ++stage)
		{
			const std::string key = "Stage" + std::to_string(stage);
			const std::string value = database.GetByKey(csv, "Stage", key, "Clear 0:1", kMissing);
			if (value == kMissing) break;
			count = stage;
		}
		return count;
	}

	bool SetGameplayDebugAllStagesCleared()
	{
		auto& database = GameData::CsvDatabase::Instance();
		bool foundWorld = false;
		bool allOk = true;
		int changedStages = 0;

		for (int worldIndex = 1; worldIndex <= 16; ++worldIndex)
		{
			const std::string worldJson = "Data/World/scn_World" + std::to_string(worldIndex) + ".json";
			const std::string csv = "Data/CSV/World" + std::to_string(worldIndex) + "_Clear.csv";

			std::error_code worldEc;
			std::error_code csvEc;
			const bool hasWorldJson = std::filesystem::exists(worldJson, worldEc) && !worldEc;
			const bool hasProgressCsv = std::filesystem::exists(csv, csvEc) && !csvEc;
			if (!hasWorldJson && !hasProgressCsv) continue;

			const int stageCount = DetectGameplayDebugStageCount(worldIndex);
			if (stageCount <= 0) continue;
			foundWorld = true;

			bool worldOk = true;
			for (int stage = 1; stage <= stageCount; ++stage)
			{
				const std::string key = "Stage" + std::to_string(stage);
				const bool clearOk = database.SetByKey(csv, "Stage", key, "Clear 0:1", "1");
				// Debug全Clearでは初回霧晴れ演出を再生しない。次回World表示時から完成状態にする。
				const bool firstClearOk = database.SetByKey(csv, "Stage", key, "初回クリア", "0");
				worldOk = worldOk && clearOk && firstClearOk;
				if (clearOk && firstClearOk) ++changedStages;
			}

			worldOk = database.Save(csv) && worldOk;
			allOk = allOk && worldOk;
		}

		if (!foundWorld)
		{
			Debug::Logger::Instance().Warn(
				"DebugGameplay",
				"M All Clear failed: no World progress data was found.");
			return false;
		}

		if (allOk)
		{
			Debug::Logger::Instance().Info(
				"DebugGameplay",
				"M All Clear: %d stage(s) marked cleared. First-clear reveal flags were disabled.",
				changedStages);
		}
		else
		{
			Debug::Logger::Instance().Warn(
				"DebugGameplay",
				"M All Clear finished with one or more CSV write/save failures.");
		}
		return allOk;
	}
}

void GameplayDebugHotkeys::Update()
{
	// 数字キーのデバッグ操作はPlay中だけ有効にする。
	// Inspectorなどのテキスト入力中に 8 / 9 を入力しても切り替わらない。
	auto& gameplayDebugImGui = ImGuiManager::Instance();
	const HWND gameplayDebugWindow = gameplayDebugImGui.GetWindowHandle();
	// K/L/M/9/8 はそのままチートになるので、配布ビルドと
	// 「実行モード起動 + allowEditorHotkey=false」では無効にする。
	const bool gameplayDebugKeyInputAllowed =
		Security::SecureStorage::AreDebugCheatsAllowed() &&
		gameplayDebugImGui.GetPlayMode() &&
		(!gameplayDebugWindow || ::GetForegroundWindow() == gameplayDebugWindow) &&
		(!ImGui::GetCurrentContext() || !ImGui::GetIO().WantTextInput);


	// K: World1へ直接移動。通常のWorld JSONとアイリス遷移を使う。
	if (gameplayDebugKeyInputAllowed && KEY.ButtonOne('K'))
	{
		RequestGameplayDebugWorld(1);
	}

	// L: World2へ直接移動。WorldTravelの海演出は省略し、デバッグ確認を優先する。
	if (gameplayDebugKeyInputAllowed && KEY.ButtonOne('L'))
	{
		RequestGameplayDebugWorld(2);
	}

	// M: 存在する全Worldの全Stageをクリア済みにする。
	// 初回クリアフラグは0にして、デバッグ操作だけで霧晴れ演出が再発しないようにする。
	if (gameplayDebugKeyInputAllowed && KEY.ButtonOne('M'))
	{
		SetGameplayDebugAllStagesCleared();
	}

	// 9: Player無敵。日向・夜・危険光・Enemy・Projectile・NodeGraphの
	// すべてのPlayerダメージ入口で共通状態を参照する。
	if (gameplayDebugKeyInputAllowed && (KEY.ButtonOne('9') || KEY.ButtonOne(VK_NUMPAD9)))
	{
		const bool enabled = !GameSharedState::IsDebugPlayerInvincible();
		GameSharedState::SetDebugPlayerInvincible(enabled);
		Debug::Logger::Instance().Info(
			"DebugGameplay",
			"9 Player Invincible: %s",
			enabled ? "ON" : "OFF");
	}

	// 8: ゲームや物理は動かしたまま、現在の太陽時刻だけを固定する。
	// 時間操作UIを開いている最中もTime of Dayは進めない。
	if (gameplayDebugKeyInputAllowed && (KEY.ButtonOne('8') || KEY.ButtonOne(VK_NUMPAD8)))
	{
		const bool paused = !GamePauseState::IsDebugSunTimePaused();
		GamePauseState::SetDebugSunTimePaused(paused);
		Debug::Logger::Instance().Info(
			"DebugGameplay",
			"8 Sun Time Pause: %s (hour=%.2f)",
			paused ? "ON" : "OFF",
			GamePauseState::GetTimeOfDayHour());
	}
}
