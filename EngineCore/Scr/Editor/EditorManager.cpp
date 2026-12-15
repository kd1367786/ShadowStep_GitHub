#include "EditorManager.h"
#include "ImGuiManager.h"
#include "Framework/Input/SoftwareCursor.h"

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/Systems/Move/TransformHierarchySystem.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Editor/Selection/EditorSelection.h"
#include "Framework/Core/EngineEvents.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Security/SecureStorage.h"

namespace
{
	const char* BoolText(bool value)
	{
		return value ? "ON" : "OFF";
	}

	void SyncObjectTreesFromEditorSelection(EditorManager& manager)
	{
		auto gameObjectTree = manager.GetEditor<GameObjectTree>();
		auto ecsObjectTree = manager.GetEditor<ECSObjectTree>();

		switch (EditorSelection::GetKind())
		{
		case EditorSelection::Kind::GameObject:
			if (gameObjectTree) gameObjectTree->SetSelected(EditorSelection::GetGameObject());
			if (ecsObjectTree) ecsObjectTree->ClearSelected();
			break;

		case EditorSelection::Kind::ECS:
		case EditorSelection::Kind::ECSBatchInstance:
			if (gameObjectTree) gameObjectTree->SetSelected(nullptr);
			if (ecsObjectTree) ecsObjectTree->SetSelected(EditorSelection::GetEcs());
			break;

		case EditorSelection::Kind::None:
		default:
			if (gameObjectTree) gameObjectTree->SetSelected(nullptr);
			if (ecsObjectTree) ecsObjectTree->ClearSelected();
			break;
		}
	}

	bool IsViewportDeleteShortcutPressed(const GameScreen* gameScreen)
	{
		if (!gameScreen) return false;
		const auto& viewport = gameScreen->GetViewportRect();
		if (!viewport.valid || !viewport.focused) return false;

		const ImGuiIO& io = ImGui::GetIO();
		if (io.WantTextInput) return false;
		if (ImGui::IsAnyItemActive()) return false;
		// Terrain/Patrolなどの専用Viewport編集が入力を所有している間は、
		// DeleteをEntity削除へ流さない。巡回Point削除と同時に敵本体が消えるのを防ぐ。
		if (EditorSelection::IsTransformGizmoSuppressed()) return false;
		return KEY.ButtonOne(VK_DELETE);
	}

	bool DeleteViewportSelection(EditorManager& manager)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || EditorSelection::GetSelectionCount() == 0) return false;

		const EditorSelection::DeleteResult result = EditorSelection::DeleteAllSelected(scene, false);
		if (result.TotalDeleted() <= 0) return false;

		SyncObjectTreesFromEditorSelection(manager);
		if (auto tree = manager.GetEditor<GameObjectTree>()) tree->MarkHierarchyDirty();
		if (auto tree = manager.GetEditor<ECSObjectTree>()) tree->MarkHierarchyDirty();
		return true;
	}

	size_t ApplyPlayModeTransformEdits(
		BaseScene& scene,
		const std::vector<EditorUndoRedo::EcsTransformEditPatch>& patches)
	{
		if (patches.empty()) return 0;

		auto& objects = scene.GetECSGameObjects();
		ECS::World& world = scene.GetECS();
		size_t applied = 0;
		for (const auto& patch : patches)
		{
			if (patch.ecsObjectOrdinal >= objects.size() || !patch.transformData.is_object()) continue;
			const ECS::Entity entity = objects[patch.ecsObjectOrdinal].Handle();
			if (!entity.IsValid() || !world.IsAlive(entity)) continue;
			auto* tr = world.Get<ECS::TransformComponent>(entity);
			if (!tr) continue;

			// ParentはStop後に復元されたEditor側の現在handleを維持し、
			// Play中に明示編集されたlocal TRS/matrixだけを持ち帰る。
			Json data = patch.transformData;
			data["hasParent"] = tr->hasParent;
			if (tr->hasParent && tr->parent.IsValid())
			{
				data["parent"] = { { "index", tr->parent.index }, { "generation", tr->parent.generation } };
			}
			else
			{
				data.erase("parent");
			}
			tr->LoadData(data);
			++applied;
		}

		if (applied > 0)
		{
			ECS::TransformHierarchySystem hierarchy;
			hierarchy.Update(world, 0.0f);
			SceneManager::Instance().NotifyCurrentSceneContentReloaded(&scene);
		}
		return applied;
	}

}

void EditorManager::Init()
{
	AddEditor<FreeCameraEditor>();

	// Game画面へドラッグ&ドロップするAsset一覧。
	// GameScreenより前に描画登録して、同一フレームのDragPayloadを安定して受けられるようにする。
	AddEditor<AssetBrowserEditor>();

	AddEditor<GameScreen>();
	AddEditor<TransformGizmoEditor>();
	AddEditor<SceneSwitch>();
	AddEditor<LogEditor>();
	AddEditor<HotReloadEditor>();
	AddEditor<WeatherHdriEditor>();
	AddEditor<Debug::NodeGraph::NodeGraphEditor>();
	AddEditor<CsvEditor>();

	AddEditor<GameObjectTree>();
	AddEditor<ECSObjectTree>();

	AddEditor<InspectorEditor>();

	// 基盤 (Scene / HotReload) からの通知で、古い Entity や GameObject を指す編集状態を捨てる。
	EngineEvents::AddListener(EngineEvents::Event::SceneReloaded, []()
		{
			EditorSelection::ResetForSceneReload();
			EditorUndoRedo::Instance().Clear();
		});
	EngineEvents::AddListener(EngineEvents::Event::SceneContentChangedExternally, []()
		{
			EditorUndoRedo::Instance().MarkExternalContentChanged();
		});
	EngineEvents::AddListener(EngineEvents::Event::PluginUnloading, []()
		{
			EditorSelection::Clear();
		});
	// プレイヤーの PC では、実行モードに入るまでの数フレームもエディタ UI を出さない。
	if (Security::SecureStorage::IsLockedDown())
	{
		m_showEditorUi = false;
		m_gameModeEditorHotkeyAllowed = false;
	}
	EditorRuntimeState::PublishEditorState(m_isPlayMode, m_showEditorUi);
}

void EditorManager::SetPlayModeState(bool playMode)
{
	m_isPlayMode = playMode;
	EditorRuntimeState::PublishEditorState(m_isPlayMode, m_showEditorUi);
}

void EditorManager::SetEditorUiVisibleState(bool visible)
{
	m_showEditorUi = visible;
	EditorRuntimeState::PublishEditorState(m_isPlayMode, m_showEditorUi);
}

bool EditorManager::StartPlayMode()
{
	if (m_isPlayMode) return true;
	if (SceneManager::Instance().IsSwitching())
	{
		m_playModeStatus = "Scene switching. Please wait one frame.";
		return false;
	}
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!scene)
	{
		m_playModeStatus = "No current scene.";
		return false;
	}

	// 前回Playが異常終了した場合でも、一時停止状態や再生中サウンドを次回へ持ち越さない。
	MyAudio::Instance().StopAll();
	ResetPlaySessionControlState(*scene);

	const auto playStartTime = std::chrono::steady_clock::now();
	const SceneId currentSceneId = SceneManager::Instance().GetCurrentSceneId();
	EditorUndoRedo& undoRedo = EditorUndoRedo::Instance();
	const uint64_t currentContentRevision = undoRedo.GetContentRevision();
	m_playModeStartContentRevision = currentContentRevision;
	m_playModeEditRecordSerial = undoRedo.GetRecordSerial();
	const bool reuseWarmSnapshot =
		m_playModeWarmRestartReady && m_playModeSnapshotValid && m_playModeSnapshot &&
		m_playModeSnapshotSceneId == currentSceneId &&
		m_playModeWarmSceneSerial == SceneManager::Instance().GetSceneChangeSerial() &&
		m_playModeWarmContentRevision == currentContentRevision;

	m_playModeSnapshotSceneJsonPath = scene->GetSceneJsonFilename();
	if (m_playModeSnapshotSceneJsonPath.empty()) m_playModeSnapshotSceneJsonPath = SceneManager::Instance().GetCurrentSceneJsonPath();
	if (!reuseWarmSnapshot) CapturePlayModeSnapshot(*scene, currentSceneId);
	const auto snapshotReadyTime = std::chrono::steady_clock::now();
	if (!m_playModeSnapshotValid)
	{
		m_playModeStatus = "Failed to capture play-mode snapshot.";
		return false;
	}
	RegisterPlaySessionSnapshot(*scene);

	// PhysicsCollider等がEditPreview→Playを初期化Pass中に正しく検知できるよう、
	// Scene準備より先にPlayフラグを立てる。失敗時は必ずfalseへ戻す。
	SetPlayModeState(true);
	bool usedFastStart = false;
	if (!PreparePlayModeScene(*scene, reuseWarmSnapshot, usedFastStart))
		return FailPlayModeStart("Failed to prepare the current scene for play mode.");
	scene = SceneManager::Instance().GetCurrentScene();
	if (!scene) return FailPlayModeStart("Play-mode scene preparation completed without a current scene.");

	// Stopが正常完了するまではwarm snapshotを再利用しない。
	m_playModeWarmRestartReady = false;
	// Play専用状態を開始点でもう一度確実に初期化する。
	ResetPlaySessionControlState(*scene);
	// Edit中や前回Playの日向判定結果は、Playerの開始位置と一致しない。
	// 持ち越すとPlay開始直後の数フレームだけ日向と誤判定され、
	// 影の中で始めても、日向判定に依存するゲーム側の処理が誤って進んでしまう。
	RuntimeShadowQuery::InvalidateResults();

	// F5 した瞬間を「ステージ開始」にする。Sceneを読み直さない速い経路（fast in-place / warm restart）では
	// Environment が読み直されず、ステージの時計の起点が前に開いた時のまま残る。その間に時刻が
	// 変わっていると（Edit中の操作・前回の終了時刻の読み込みなど）、経過時間に依存する処理だけがその差の分
	// 先に進んだ姿で始まり、リトライ（起点が読み直される）と食い違っていた。
	const char* startKind = usedFastStart ? (reuseWarmSnapshot ? "warm restart" : "fast in-place") : "full rebuild";
	{
		char line[200];
		std::snprintf(line, sizeof(line), "=== F5 play start (%s) hour=%.3f", startKind, GamePauseState::GetTimeOfDayHour());
		GamePauseState::AppendTimeLog(line);
		GamePauseState::SetSceneClockOrigin(GamePauseState::GetTimeOfDayHour());
	}

	// Scene準備中の停止時間を次フレームのdtへ混ぜない。
	FpsCounter::Instance().ResetTiming();
	Physics::PhysicsWorld::Instance().ResetSimulationClock(true);

	const auto playReadyTime = std::chrono::steady_clock::now();
	char status[256]{};
	std::snprintf(status, sizeof(status), "Play mode started (%s). Snapshot %.1f ms / prepare %.1f ms.",
		usedFastStart ? startKind : "full rebuild fallback",
		std::chrono::duration<double, std::milli>(snapshotReadyTime - playStartTime).count(),
		std::chrono::duration<double, std::milli>(playReadyTime - snapshotReadyTime).count());
	m_playModeStatus = status;

	if (auto freeCam = GetEditor<FreeCameraEditor>()) freeCam->SetActive(false);
	Camera::ClearActiveCamera();
	// Edit/Play で同じ Physics Debug 設定を維持する。
	// Debug wire の生成コストは PhysicsWorld 側の形状キャッシュで抑えるため、
	// Play へ入っただけで描画物を消さない。
	Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(m_physicsDebugDraw && m_editorHeavyWindows);
	return true;
}

// 一時停止・更新停止・保留中の Signal を消して、Play を新しいセッションとして始められる状態にする。
void EditorManager::ResetPlaySessionControlState(BaseScene& scene)
{
	scene.ResetRuntimeUpdateControl();
	Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending();
	GamePauseState::ClearAllStops();
}

void EditorManager::CapturePlayModeSnapshot(BaseScene& scene, SceneId sceneId)
{
	m_playModeSnapshotSceneId = sceneId;
	try
	{
		m_playModeSnapshot = std::make_shared<nlohmann::json>(scene.CaptureEditorJsonSnapshot());
		m_playModeSnapshotValid = m_playModeSnapshot && m_playModeSnapshot->is_object();
	}
	catch (...)
	{
		m_playModeSnapshot.reset();
		m_playModeSnapshotValid = false;
	}
}

// Play 中のリトライ（同じSceneの読み直し）も、F5 した時のこの状態から始める。
// 保存済みファイルと同じなら、速い .scene.bin の経路をそのまま使えるので登録しない。
void EditorManager::RegisterPlaySessionSnapshot(BaseScene& scene)
{
	const std::string playSceneJsonPath = scene.GetSceneJsonFilename();
	bool sameAsSaved = false;
	std::string firstDiff;
	try
	{
		if (const auto saved = SaveLoad::LoadJsonFileSharedCached(playSceneJsonPath))
		{
			sameAsSaved = (*saved == *m_playModeSnapshot);
			if (!sameAsSaved && Debug::CpuScopeProfiler::IsEnabled())
			{
				const nlohmann::json patch = nlohmann::json::diff(*saved, *m_playModeSnapshot);
				for (size_t i = 0; i < patch.size() && i < 3; ++i) firstDiff += patch[i].value("path", std::string()) + " ";
			}
		}
	}
	catch (...)
	{
		sameAsSaved = false;
	}
	BaseScene::SetPlaySessionSceneSnapshot(playSceneJsonPath, sameAsSaved ? nullptr : std::shared_ptr<const nlohmann::json>(m_playModeSnapshot));
	const std::string line = "F5 scene=" + playSceneJsonPath + (sameAsSaved ? " (same as saved file)" : " (unsaved changes: retry uses F5 state)");
	GamePauseState::AppendTimeLog(line.c_str());
	if (Debug::CpuScopeProfiler::IsEnabled())
		Debug::CpuScopeProfiler::Record(sameAsSaved ? "Event/Editor play: same as saved file" : "Event/Editor play: unsaved changes (retry uses F5 state)", 1.0, firstDiff.c_str());
}

// Snapshot から Play 用の Scene を用意する。
// 通常のECS主体Sceneは、Entity/Component構造が変わっていなければScene全破棄をしない。
// Terrain mesh/texture、Entity handle、Editor PreviewのColliderを維持したまま値とRuntime制御だけ
// 初期状態へ戻すため、F5開始で数MBのJSONをもう一度Load/GPU uploadする待ちを避けられる。
// GameObjectを含むSceneや、Play開始前に構造が食い違っているSceneだけ従来経路へfallback。
bool EditorManager::PreparePlayModeScene(BaseScene& scene, bool reuseWarmSnapshot, bool& outUsedFastStart)
{
	outUsedFastStart = scene.PreparePlayModeFromEditorSnapshot(*m_playModeSnapshot, reuseWarmSnapshot);
	if (outUsedFastStart) return true;
	const std::string playSceneJsonPath = scene.GetSceneJsonFilename();
	if (playSceneJsonPath.empty()) return scene.RestoreEditorJsonSnapshot(*m_playModeSnapshot, true);
	BaseScene::SetPreloadedJsonFile(playSceneJsonPath, *m_playModeSnapshot);
	const bool ready = SceneManager::Instance().ChangeSceneImmediateWithJson(m_playModeSnapshotSceneId, playSceneJsonPath);
	BaseScene::ClearPreloadedJsonFile(playSceneJsonPath);
	return ready;
}

bool EditorManager::FailPlayModeStart(const char* status)
{
	SetPlayModeState(false);
	m_playModeSnapshot.reset();
	m_playModeSnapshotValid = false;
	m_playModeWarmRestartReady = false;
	m_playModeStatus = status;
	Camera::ClearActiveCamera();
	Camera::EnsureFallbackCameraActive();
	return false;
}

bool EditorManager::StopPlayMode()
{
	if (!m_isPlayMode) return true;

	// Play中のMouseCursor ECSや旧RelativeMouseが残したOSカーソル状態を、
	// スナップショット復元より先に必ず戻す。
	MOUSE.ForceReleaseCursorCapture(true);
	ImGuiManager::Instance().ReleaseRelativeMouseForPlay();
	// Play中に鳴らしたSoundEffectInstanceはScene復元だけでは止まらないため、
	// 先にMyAudio全体を停止してEditへサウンドを繰り越さない。
	MyAudio::Instance().StopAll();
	BaseScene::ClearPlaySessionSceneSnapshot();
	// NodeGraphの停止状態はPlay中だけ有効。スナップショット復元に失敗しても残さない。
	SceneManager::Instance().ResetRuntimeUpdateControl();
	Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending();
	GamePauseState::ClearAllStops();

	if (!m_playModeSnapshotValid || !m_playModeSnapshot)
	{
		SetPlayModeState(false);
		m_playModeWarmRestartReady = false;
		m_playModeStatus = "Play mode stopped, but snapshot was missing.";
		return false;
	}

	// Play中にGizmo/Inspectorで明示編集したTransformだけをEditorへ持ち帰る。
	// GameplayによるPlayer/Enemy移動はUndo entryを作らないため除外される。
	std::vector<EditorUndoRedo::EcsTransformEditPatch> playTransformEdits;
	if (IsCurrentSceneThePlaySnapshotScene())
	{
		if (BaseScene* runtimeScene = SceneManager::Instance().GetCurrentScene())
			playTransformEdits = EditorUndoRedo::Instance().CaptureEcsTransformEditPatchesSince(m_playModeEditRecordSerial, runtimeScene);
	}

	SetPlayModeState(false);
	if (!IsCurrentSceneThePlaySnapshotScene() && !ReturnToPlaySnapshotScene())
	{
		m_playModeStatus = "Play mode stopped, but original scene switch failed.";
		return false;
	}
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!scene)
	{
		m_playModeStatus = "Play mode stopped, but original scene could not be restored.";
		return false;
	}

	const auto restoreBeginTime = std::chrono::steady_clock::now();
	const bool heavyEditorDataUnchanged =
		EditorUndoRedo::Instance().GetContentRevision() == m_playModeStartContentRevision &&
		!EditorUndoRedo::Instance().HasPendingTransaction();
	const bool usedFastStopRestore = scene->RestorePlayModeEditorSnapshot(*m_playModeSnapshot, heavyEditorDataUnchanged);
	const bool loaded = usedFastStopRestore || scene->RestoreEditorJsonSnapshot(*m_playModeSnapshot, true);
	const size_t preservedTransformEditCount = loaded ? ApplyPlayModeTransformEdits(*scene, playTransformEdits) : 0u;
	const double restoreMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - restoreBeginTime).count();

	// LoadJson内の初期化Systemが将来増えても、Play中の一時停止やSignalをEditへ持ち越さない。
	ResetPlaySessionControlState(*scene);
	MyAudio::Instance().StopAll();
	Camera::ClearActiveCamera();
	Camera::EnsureFallbackCameraActive();
	Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(m_physicsDebugDraw && m_editorHeavyWindows);
	if (auto freeCam = GetEditor<FreeCameraEditor>()) freeCam->SetActive(true);
	// JSON復元とGPUアップロード待ちにかかった時間を、Editへ戻った直後のdtへ持ち越さない。
	FpsCounter::Instance().ResetTiming();
	Physics::PhysicsWorld::Instance().ResetSimulationClock(true);

	if (!loaded)
	{
		m_playModeSnapshot.reset();
		m_playModeSnapshotValid = false;
		m_playModeWarmRestartReady = false;
		m_playModeStatus = "Failed to restore play-mode snapshot.";
		return false;
	}

	// 高速in-place復元に成功した場合はSnapshotを保持する。Editorで何も変更せず
	// 再度F5した時は数MBのSnapshot生成も全System初期化も不要になる。
	m_playModeSnapshotValid = m_playModeSnapshot && m_playModeSnapshot->is_object();
	// Play中のEditor Transformを持ち帰った場合、保持中SnapshotはPlay開始前のままなので
	// 次回F5だけは再Captureする。これで編集位置が古いwarm snapshotに戻されない。
	m_playModeWarmRestartReady = usedFastStopRestore && m_playModeSnapshotValid && preservedTransformEditCount == 0;
	m_playModeWarmSceneSerial = SceneManager::Instance().GetSceneChangeSerial();
	m_playModeWarmContentRevision = EditorUndoRedo::Instance().GetContentRevision();
	char status[256]{};
	std::snprintf(status, sizeof(status),
		"Play mode stopped (%s). Restore %.1f ms. Preserved editor transforms=%zu. Next F5 warm=%s.",
		usedFastStopRestore ? "delta in-place" : "full fallback", restoreMs, preservedTransformEditCount,
		m_playModeWarmRestartReady ? "yes" : "no");
	m_playModeStatus = status;
	return true;
}

// 今の Scene が F5 した時の Scene のままか。同じSceneIdでもJSONが違えば別のScene
// （同じSceneIdで別のJSONへ進んだ時など）。切り替え途中も別扱い。
bool EditorManager::IsCurrentSceneThePlaySnapshotScene() const
{
	auto& sceneManager = SceneManager::Instance();
	if (sceneManager.IsSwitching() || sceneManager.GetCurrentSceneId() != m_playModeSnapshotSceneId) return false;
	if (m_playModeSnapshotSceneJsonPath.empty()) return true;
	const auto normalize = [](std::string path)
	{
		std::replace(path.begin(), path.end(), '\\', '/');
		return path;
	};
	return normalize(sceneManager.GetCurrentSceneJsonPath()) == normalize(m_playModeSnapshotSceneJsonPath);
}

// Play中にSceneGraphやNodeGraphからSceneを切り替えた場合でも、
// Stop時はPlay開始前のSceneIdへ戻してから、そのSceneのスナップショットを復元する。
// 以前は「現在のScene」へ開始前スナップショットをLoadしていたため、
// 切替後Sceneへ前SceneのECS/Objectが混ざって表示される原因になっていた。
//
// SceneIdだけで戻すと、JSONのパスがそのSceneの既定（Data/Scene/<既定シーン>.json など）になる。
// 中身はステージのスナップショットなのにパスがステージでなくなり、次のF5で
// 「ステージではない」と判断されて開始演出・HUDが出ず、古い時間ゲージ（ImGui版）が出ていた。
// 保存先もそのパスになるため、Save Scene でステージの中身を別のファイルへ書く危険もあった。
// F5した時のJSONを一緒に指定して戻す。
bool EditorManager::ReturnToPlaySnapshotScene()
{
	if (m_playModeSnapshotSceneJsonPath.empty()) return SceneManager::Instance().ChangeSceneImmediate(m_playModeSnapshotSceneId);
	// ディスクのJSON/.scene.binではなく、F5した時の状態から作り直す（未保存の編集も残す）。
	BaseScene::SetPreloadedJsonFile(m_playModeSnapshotSceneJsonPath, *m_playModeSnapshot);
	const bool changed = SceneManager::Instance().ChangeSceneImmediateWithJson(m_playModeSnapshotSceneId, m_playModeSnapshotSceneJsonPath);
	BaseScene::ClearPreloadedJsonFile(m_playModeSnapshotSceneJsonPath);
	return changed;
}

bool EditorManager::SetPlayModePaused(bool paused)
{
	if (!m_isPlayMode)
	{
		GamePauseState::SetEditorPlayPaused(false);
		return !paused;
	}

	if (GamePauseState::IsEditorPlayPaused() == paused)
	{
		return true;
	}

	GamePauseState::SetEditorPlayPaused(paused);
	if (paused)
	{
		// F3の完全停止とF4の時間だけ流れるモードは排他にする。
		GamePauseState::SetEditorTimeOnly(false);
		// Play用の相対マウスを解放し、停止中のInspectorをそのまま操作できるようにする。
		MOUSE.ForceReleaseCursorCapture(true);
		ImGuiManager::Instance().ReleaseRelativeMouseForPlay();
		MyAudio::Instance().PauseAll();
		m_playModeStatus = "Play mode paused. ImGui editing remains available. Press F3 to resume.";
	}
	else
	{
		MyAudio::Instance().ResumeAll();
		m_playModeStatus = "Play mode resumed.";
	}

	// Pause中に経過した実時間を復帰直後のゲームdtへ混ぜない。
	FpsCounter::Instance().ResetTiming();
	Physics::PhysicsWorld::Instance().ResetSimulationClock(true);
	return true;
}

bool EditorManager::IsPlayModePaused() const
{
	return m_isPlayMode && GamePauseState::IsEditorPlayPaused();
}

bool EditorManager::SetPlayModeTimeOnly(bool enabled)
{
	if (!m_isPlayMode)
	{
		GamePauseState::SetEditorTimeOnly(false);
		return !enabled;
	}

	if (GamePauseState::IsEditorTimeOnly() == enabled)
	{
		return true;
	}

	if (enabled)
	{
		// F3の完全停止とは排他。時間だけ流れる状態へ切り替える。
		if (GamePauseState::IsEditorPlayPaused())
		{
			GamePauseState::SetEditorPlayPaused(false);
		}
		GamePauseState::SetEditorTimeOnly(true);
		// ゲーム更新・物理は止まるが時間は流れ続けるので、サウンドは鳴らしたままにする。
		MyAudio::Instance().ResumeAll();
		m_playModeStatus = "Time-only mode: gameplay and physics frozen, time of day keeps flowing. Press F4 to resume.";
	}
	else
	{
		GamePauseState::SetEditorTimeOnly(false);
		m_playModeStatus = "Play mode resumed.";
	}

	// 切替中に経過した実時間を復帰直後のゲームdtへ混ぜない。
	FpsCounter::Instance().ResetTiming();
	Physics::PhysicsWorld::Instance().ResetSimulationClock(true);
	return true;
}

bool EditorManager::IsPlayModeTimeOnly() const
{
	return m_isPlayMode && GamePauseState::IsEditorTimeOnly();
}


void EditorManager::SetFreeCameraSuppressedByExternalPreview(bool suppressed)
{
	// Play中はもともとFreeCameraを使わないので、状態だけ解除する。
	if (m_isPlayMode)
	{
		m_freeCameraSuppressedByExternalPreview = false;
		return;
	}

	auto freeCam = GetEditor<FreeCameraEditor>();
	if (!freeCam)
	{
		m_freeCameraSuppressedByExternalPreview = suppressed;
		return;
	}

	if (suppressed)
	{
		if (!m_freeCameraSuppressedByExternalPreview)
		{
			m_freeCameraActiveBeforeExternalPreview = freeCam->IsActive();
			m_freeCameraSuppressedByExternalPreview = true;
		}
		freeCam->SetActive(false);
		return;
	}

	if (m_freeCameraSuppressedByExternalPreview)
	{
		m_freeCameraSuppressedByExternalPreview = false;
		freeCam->SetActive(m_freeCameraActiveBeforeExternalPreview);
	}
}

namespace
{
	// Ctrl+Shift+F1: 実行（ゲーム）モード ⇔ エディタ の切り替えキー。
	// 通常の F1（UI表示切り替え）と区別するため、修飾キー付きにしている。
	bool IsGameModeToggleHotkeyPressed()
	{
		return KEY.ButtonOne(VK_F1) && KEY.ButtonPush(VK_CONTROL) && KEY.ButtonPush(VK_SHIFT);
	}
}

bool EditorManager::EnterGameMode()
{
	if (m_gameMode) return true;
	if (!m_isPlayMode && !StartPlayMode())
	{
		Debug::Logger::Instance().Warn("Editor", "Game mode: failed to start play mode (%s).", m_playModeStatus.c_str());
		return false;
	}

	m_gameMode = true;
	// デバッグ描画の抑止は Play 開始（SetDebugDrawEnabled を呼ぶ）の後に立てる。
	EditorRuntimeState::SetDebugDrawSuppressed(true);
	SetEditorUiVisibleState(false);
	if (auto freeCam = GetEditor<FreeCameraEditor>()) freeCam->SetActive(false);
	Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(false);
	Physics::PhysicsWorld::Instance().ClearQueuedDebugLines();
	Debug::Logger::Instance().Info("Editor", "Game mode started.%s",
		m_gameModeEditorHotkeyAllowed ? " Press Ctrl+Shift+F1 to open the editor." : "");
	return true;
}

void EditorManager::ExitGameModeToEditor()
{
	if (!m_gameMode) return;
	// プレイヤーの PC・配布ビルドではエディタへは戻れない（エディタ = 何でも書き換えられるチートツールになるため）。
	if (Security::SecureStorage::IsLockedDown()) return;
	m_gameMode = false;
	EditorRuntimeState::SetDebugDrawSuppressed(false);
	// Play 状態はそのまま残す（F5 で Edit へ戻ると、起動時のシーン状態へ復元される）。
	SetEditorUiVisibleState(true);
	Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(m_physicsDebugDraw && m_editorHeavyWindows);
	Debug::Logger::Instance().Info("Editor", "Game mode exited. Editor UI and debug drawing are enabled.");
}

void EditorManager::Update()
{
	// プレイヤーの PC: 実行モードに入るまで、エディタの操作は一切受け付けない
	// （実行モードへの移行は Application が起動シーンの準備完了後に行う）。
	if (!m_gameMode && Security::SecureStorage::IsLockedDown())
	{
		m_showEditorUi = false;
		m_gameModeToggleKeyMessage = false;
		return;
	}

	// 切り替えキーは 1 フレームに 1 回だけ判定する。
	// キー状態のポーリングに加え、WM_KEYDOWN で受けた分も見る（どちらかで取れれば反応する）。
	// 一度切り替えたら、F1 を離すまで次の切り替えを受け付けない（押しっぱなし・二重検出対策）。
	const bool rawToggleHotkeyPressed = IsGameModeToggleHotkeyPressed() || m_gameModeToggleKeyMessage;
	m_gameModeToggleKeyMessage = false;
	if (m_gameModeToggleLatched && !KEY.ButtonPush(VK_F1)) m_gameModeToggleLatched = false;
	const bool toggleHotkeyPressed = rawToggleHotkeyPressed && !m_gameModeToggleLatched;
	if (toggleHotkeyPressed) m_gameModeToggleLatched = true;

	// 実行（ゲーム）モード中は、エディタ操作キー（F1〜F5）と FreeCamera を無効にする。
	// 切り替えキーだけ受け付け、エディタへ入れるようにする。
	if (m_gameMode)
	{
		const bool lockedDown = Security::SecureStorage::IsLockedDown();
		if (toggleHotkeyPressed && m_gameModeEditorHotkeyAllowed && !lockedDown)
		{
			ExitGameModeToEditor();
		}
		else
		{
			if (toggleHotkeyPressed)
			{
				// 押されたのに戻れない時は理由を出す（VS の出力ウィンドウ / PROJECT1_LOG_FILE で確認できる）。
				Debug::Logger::Instance().Warn("Editor",
					"Ctrl+Shift+F1 ignored: %s",
					lockedDown
						? "this PC is treated as PLAYER PC (signing key %USERPROFILE%\\.Project1Dev\\content_signing.key missing or not matching the embedded public key, or PROJECT1_SHIPPING build)."
						: "allowEditorHotkey is false in Data/LaunchSettings.json.");
			}
			HotReloadEditor::RuntimeUpdate(SceneManager::Instance().GetCurrentScene(), DELTA_TIME);
			return;
		}
	}
	else if (toggleHotkeyPressed)
	{
		// エディタから実行モードへ（配布時の見た目を確認する用）。
		EnterGameMode();
		HotReloadEditor::RuntimeUpdate(SceneManager::Instance().GetCurrentScene(), DELTA_TIME);
		return;
	}

	if (KEY.ButtonOne(VK_F1) && !KEY.ButtonPush(VK_CONTROL))
	{
		// F1 は ImGui の表示/非表示だけを切り替える。
		// ここで Edit/Play 状態を変えると、F1だけでゲーム更新が走ってしまい、
		// F5 の Play/Stop と状態が競合する。
		SetEditorUiVisibleState(!m_showEditorUi);
	}

	if (KEY.ButtonOne(VK_F5))
	{
		if (m_isPlayMode)
		{
			StopPlayMode();
		}
		else
		{
			StartPlayMode();
		}
	}

	if (m_isPlayMode && KEY.ButtonOne(VK_F3))
	{
		SetPlayModePaused(!IsPlayModePaused());
	}

	if (m_isPlayMode && KEY.ButtonOne(VK_F4))
	{
		// F4: 「時間だけ流れる」モードのトグル。もう一度押すと通常状態へ戻る。
		SetPlayModeTimeOnly(!IsPlayModeTimeOnly());
	}

	HotReloadEditor::RuntimeUpdate(SceneManager::Instance().GetCurrentScene(), DELTA_TIME);

	// Play中はゲーム側のカメラ/キャラクター操作を優先する。
	// ただしFreeCameraだけはF2で切り替えられるよう、Play中も更新する。
	// （F3で一時停止しながら自由視点でシーンを確認できるようにするため。）
	if (m_isPlayMode)
	{
		if (auto freeCam = GetEditor<FreeCameraEditor>())
		{
			freeCam->Update();
		}
		return;
	}

	// FreeCameraは描画カメラそのものなので、重いEditorウィンドウを止めている時も更新する。
	// ここで止めると、入力/ActiveCamera/Velocityの基準がフレームによってずれて震えに見える。
	if (auto freeCam = GetEditor<FreeCameraEditor>())
	{
		freeCam->Update();
	}

	if (!m_editorHeavyWindows) return;

	for (auto edi : m_editor) {
		if (dynamic_cast<FreeCameraEditor*>(edi.get()) != nullptr) continue;
		edi->Update();
	}
}

void EditorManager::PreDraw()
{
	// FreeCameraは描画カメラ確定に関わるため、Editor Heavy WindowsのON/OFFに関係なくPreDrawする。
	// Play中もFreeCameraがActiveなら、ゲーム側カメラ確定後に最終描画カメラをFreeCameraへ上書きする。
	if (auto freeCam = GetEditor<FreeCameraEditor>())
	{
		freeCam->PreDraw();
	}

	// Play中はゲームプレイ描画を優先し、Editorウィンドウ群のPreDrawは行わない。
	if (m_isPlayMode) return;

	if (!m_editorHeavyWindows) return;

	for (auto edi : m_editor) {
		if (dynamic_cast<FreeCameraEditor*>(edi.get()) != nullptr) continue;
		edi->PreDraw();
	}
}

void EditorManager::Editor_Draw(ID3D12GraphicsCommandList* cmd)
{
	// ImGuiの入力IOはPlay中やUI非表示中も更新する。
	// ただしDockSpace/UI描画は表示時だけ行う。
	ImGuiManager::Instance().BeginFrame(m_showEditorUi);

	// Play中もUndo command自体は実行せず、Inspector/Gizmoの明示編集だけを記録する。
	// Gameplay更新だけではtransactionが始まらないため、Stop時にユーザー編集Transformだけを抽出できる。
	const bool undoRedoActive = m_showEditorUi && m_editorHeavyWindows;
	EditorUndoRedo::Instance().BeginFrame(undoRedoActive);
	EditorSelection::PruneInvalid(SceneManager::Instance().GetCurrentScene());

	EditorFrameState frame{};
	if (m_showEditorUi)
	{
		DrawDebugWindow();
		ImGuiManager::Instance().DrawRenderTechUi();
		if (m_editorHeavyWindows) DrawEditorWindows(frame);
	}

	// Play中、Editor Heavy Windows OFF、F1でImGui非表示のいずれでも、
	// cmp_CollisionNode2DのdebugDrawがONなら当たり判定を可視化する。
	// 通常Editor表示時はGameScreen直後にExportし、TransformGizmo直後にpickを確定する。
	// UI非表示などでその順序を通らない時だけ、ここでExport/確定を補完する。
	ExportEcsDebugToEditor(frame);
	FinalizeViewportPick(frame);

	EditorUndoRedo::Instance().EndFrame(undoRedoActive);
	// Scene遷移の暗転/ロードバーはEditor UI表示状態と独立して、最前面に描く。
	SceneManager::Instance().DrawTransitionOverlayImGui();
	// ゲーム専用のマウスカーソル（と消える演出）は、暗転よりもさらに手前に描く。
	SoftwareCursor::DrawImGui();
	ImGuiManager::Instance().EndFrame(cmd);
}

// 各 Editor ウィンドウ。GameScreen の直後に ECS のデバッグ描画を重ね、TransformGizmo の直後に直接選択を確定する。
void EditorManager::DrawEditorWindows(EditorFrameState& frame)
{
	const auto gameScreen = GetEditor<GameScreen>();
	const auto transformGizmo = GetEditor<TransformGizmoEditor>();
	for (auto edi : m_editor)
	{
		edi->DrawUI();
		// TransformGizmo / Inspector はこの後で Transform を編集する可能性がある。
		// GameScreenが表示されている時は、Image描画直後に2D判定オーバーレイを重ねる。
		if (gameScreen && edi.get() == gameScreen.get()) ExportEcsDebugToEditor(frame);
		// 直接選択候補はTransformGizmoが同じクリックを消費したか確認してから確定する。
		// ここで確定すれば、後続のObjectTree/Inspectorは同じフレームで新しい選択を参照できる。
		if (transformGizmo && edi.get() == transformGizmo.get()) FinalizeViewportPick(frame);
	}
}

// HotReload側のECSシステムが、ImGuiフレーム内でエディター用デバッグ描画を追加できるようにする。
// F1でImGuiを非表示にしている時やPlay中でも、当たり判定可視化やStringRenderはForegroundDrawListへ出せる。
void EditorManager::ExportEcsDebugToEditor(EditorFrameState& frame)
{
	if (frame.exportedEcsDebug) return;
	SceneManager& sceneManager = SceneManager::Instance();
	EditorSelection::BeginViewportPickFrame();
	// 以前は IsSwitching() 中の現在Scene ExportToEditorを丸ごと止めていた。
	// しかし cmp_StringRender はSprite2DではなくExportToEditorでGameScreen上へ描くため、
	// FadeOut/FadeIn中に本編Sceneを背面描画していても文字だけ消えてしまっていた。
	// 3D/2D本編レイヤーと同じ判定に揃え、Isolated Stage時だけ本編側Exportを止める。
	if (BaseScene* scene = sceneManager.GetCurrentScene(); scene && sceneManager.ShouldDrawMainSceneLayer())
		scene->GetECS().RunSystemPhase(ECS::SystemPhase::ExportToEditor, 0.0f);
	// SceneTransition専用World側のExportToEditorも通す。
	// cmp_IrisDirectionのようにSprite2DではなくGameScreen/Foregroundへ描く演出用。
	// 本編側の後に呼び、アイリスなどの遷移演出を最前面へ重ねる。
	sceneManager.ExportTransitionSceneToEditor();
	frame.exportedEcsDebug = true;
}

void EditorManager::FinalizeViewportPick(EditorFrameState& frame)
{
	if (!frame.exportedEcsDebug || frame.finalizedViewportPick) return;
	// TransformGizmoはGameScreenの後にDrawUIされる。
	// そのため直接選択の確定をTransformGizmoのDrawUI後まで遅らせ、
	// ギズモがBlockViewportPickForCurrentFrame()を設定できるようにする。
	EditorSelection::FinalizeViewportPickFrame();
	SyncObjectTreesFromEditorSelection(*this);

	// 右クリック対象が確定した時だけ、次のGameウィンドウ描画で
	// Object Treeと同じコンテキストメニューを開く。空クリックでは開かない。
	if (EditorSelection::ConsumeViewportContextMenuRequest())
	{
		if (auto gameScreen = GetEditor<GameScreen>())
		{
			const ImVec2 popupPos = ImGui::GetMousePos();
			gameScreen->RequestObjectContextPopup(popupPos.x, popupPos.y);
		}
	}
	// Game画面を直接クリックして選択した場合も、Object Treeへフォーカスを
	// 移さずDeleteで消せるようにする。削除処理は既存のBaseScene APIと
	// EditorUndoRedoを通すため、ツリー削除と同じUndo/親子解除仕様になる。
	if (IsViewportDeleteShortcutPressed(GetEditor<GameScreen>().get())) DeleteViewportSelection(*this);
	frame.finalizedViewportPick = true;
}

// Debug ウィンドウ: Play/Stop・Undo 表示・負荷切り替え。
void EditorManager::DrawDebugWindow()
{
	ImGui::Begin("デバッグ###Debug");
	const char* playSubState = IsPlayModePaused() ? "Play (Paused)" : (IsPlayModeTimeOnly() ? "Play (Time only)" : "Play");
	ImGui::Text("モード: %s", !m_isPlayMode ? "Edit" : playSubState);
	const char* simulationState = !m_isPlayMode ? "OFF" : (IsPlayModePaused() ? "Paused" : (IsPlayModeTimeOnly() ? "Time only" : "ON"));
	ImGui::Text("エディタUI: %s / シミュレーション: %s", BoolText(m_showEditorUi), simulationState);
	DrawPlayModeControls();
	if (ImGui::Button("実行モードで確認（Ctrl+Shift+F1）###Enter Game Mode")) EnterGameMode();
	ImGui::SameLine();
	ImGui::TextDisabled("エディタUIとデバッグ描画を隠して Play。Ctrl+Shift+F1 で戻る");
	if (!m_playModeStatus.empty()) ImGui::TextWrapped("%s", m_playModeStatus.c_str());

	ImGui::Separator();
	ImGui::Checkbox("負荷の高いエディターウィンドウ###Editor Heavy Windows", &m_editorHeavyWindows);
	if (ImGui::Button("FPSプロファイルモード###FPS Profiling Mode"))
	{
		m_editorHeavyWindows = false;
		m_physicsDebugDraw = false;
		Dx12Device::Instance().GetGpuProfiler().SetEnabled(false);
		HotReloadEditor::SetAutoReloadEnabled(false);
	}
	ImGui::SameLine();
	if (ImGui::Button("通常のエディターモード###Normal Editor Mode"))
	{
		m_editorHeavyWindows = true;
		m_physicsDebugDraw = true;
	}
	if (!m_editorHeavyWindows) ImGui::TextDisabled("FPS測定用: HotReload自動監視/重いEditor/PhysicsDebugを抑制中");
	ImGui::Checkbox("物理デバッグ線画・コライダープレビュー###Physics Debug Wireframe / Collider Preview", &m_physicsDebugDraw);
	// Edit/Play の表示状態を分離しない。描画コストは PhysicsWorld の static wire cache で削減する。
	if (!m_editorHeavyWindows) m_physicsDebugDraw = false;
	Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(m_physicsDebugDraw && m_editorHeavyWindows);

	bool gpuProfilerEnabled = Dx12Device::Instance().GetGpuProfiler().IsEnabled();
	if (ImGui::Checkbox("GPUタイムスタンプ計測###GPU Timestamp Profiler", &gpuProfilerEnabled))
		Dx12Device::Instance().GetGpuProfiler().SetEnabled(gpuProfilerEnabled);
	ImGui::SameLine();
	ImGui::TextDisabled("FPSの安定には無効を推奨します。");
	ImGui::End();
}

void EditorManager::DrawPlayModeControls()
{
	if (!m_isPlayMode)
	{
		EditorUndoRedo::Instance().DrawDebugUI();
		if (ImGui::Button("再生（F5）###Play  (F5)")) StartPlayMode();
		ImGui::SameLine();
		ImGui::TextDisabled("編集中はFreeCameraを使用します。");
		return;
	}

	ImGui::Separator();
	ImGui::TextDisabled("Playモード中は元に戻す・やり直す操作を無効にします。");
	if (ImGui::Button("停止（F5）###Stop  (F5)")) StopPlayMode();
	ImGui::SameLine();
	if (ImGui::Button(IsPlayModePaused() ? "Resume  (F3)" : "Pause  (F3)")) SetPlayModePaused(!IsPlayModePaused());
	ImGui::SameLine();
	if (ImGui::Button(IsPlayModeTimeOnly() ? "Time only: ON  (F4)" : "Time only  (F4)")) SetPlayModeTimeOnly(!IsPlayModeTimeOnly());
	ImGui::SameLine();
	ImGui::TextDisabled(IsPlayModePaused()
		? "Simulation is frozen; Inspector values can be edited."
		: (IsPlayModeTimeOnly()
			? "Gameplay/physics frozen; only time of day keeps flowing."
			: "Stopping restores the saved editor snapshot."));
}
