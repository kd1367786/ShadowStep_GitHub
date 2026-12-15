#pragma once
#include <memory>
#include <vector>
#include <type_traits>
#include <utility>
#include <string>
#include <cstdint>
#include <json.hpp>

#include "Editor/BaseEditor/BaseEditor.h"
#include "Editor.h"
#include "Framework/Scene/SceneId.h"


struct ID3D12GraphicsCommandList;

class BaseScene;

class EditorManager
{
public:
	void Init();
	void Update();
	void PreDraw();
	void Editor_Draw(ID3D12GraphicsCommandList* cmd);

	// Editor上の再生状態。Edit中はゲーム更新/物理を止め、Play中だけ通常更新する。
	// F1 は UI 表示、F5 は Edit/Play、F3 は Play中の一時停止、
	// F4 は Play中の「時間だけ流れる」モードを切り替える。
	bool IsPlayMode() const { return m_isPlayMode; }
	bool IsEditorMode() const { return !m_isPlayMode; }
	bool IsEditorUiVisible() const { return m_showEditorUi; }
	// 状態を変えたら EditorRuntimeState へも公開する (基盤側はそちらを読む)。
	void SetPlayModeState(bool playMode);
	void SetEditorUiVisibleState(bool visible);
	bool ShouldRunGameSimulation() const { return m_isPlayMode; }
	bool StartPlayMode();
	bool StopPlayMode();

	// 実行（ゲーム）モード。配布用の起動設定で使う。
	// Play を開始し、エディタUIを隠し、デバッグ描画（物理ワイヤ・コライダー・判定線など）を一切出さない。
	// F1〜F5 などのエディタ操作キーは無効になり、Ctrl+Shift+F1 だけでエディタへ戻れる（allowEditorHotkey=false なら無効）。
	bool EnterGameMode();
	// 実行モードを抜けてエディタへ切り替える。Play 状態はそのまま残し、エディタUIとデバッグ描画を戻す。
	void ExitGameModeToEditor();
	bool IsGameMode() const { return m_gameMode; }
	void SetGameModeEditorHotkeyAllowed(bool allowed) { m_gameModeEditorHotkeyAllowed = allowed; }
	// ウィンドウメッセージ（WM_KEYDOWN）で Ctrl+Shift+F1 を受けた時に呼ぶ。
	// 毎フレームのキー状態ポーリングで取りこぼしても、次の Update で切り替えられるようにする。
	void NotifyGameModeToggleKeyMessage() { m_gameModeToggleKeyMessage = true; }

	bool SetPlayModePaused(bool paused);
	bool IsPlayModePaused() const;
	// F4「時間だけ流れる」モード。ゲーム更新・物理は止めたままTime of Dayだけ進める。
	// F3の完全停止とは排他。
	bool SetPlayModeTimeOnly(bool enabled);
	bool IsPlayModeTimeOnly() const;

	// ECSカメラのEditor Preview中だけFreeCameraを外部から一時停止する。
	// Preview解除時は、Preview開始前のFreeCamera有効状態へ戻す。
	void SetFreeCameraSuppressedByExternalPreview(bool suppressed);
	bool IsFreeCameraSuppressedByExternalPreview() const { return m_freeCameraSuppressedByExternalPreview; }

	using ExtraDrawCallback = void(*)(void*);
	void SetExtraDrawCallback(ExtraDrawCallback callback, void* userData) { m_extraDrawCallback = callback; m_extraDrawUserData = userData; }


	// エディターを生成し、Init() まで実行して登録する。
	template<class TEditor, class... TArgs>
	std::shared_ptr<TEditor> AddEditor(TArgs&&... args)
	{
		static_assert(std::is_base_of_v<BaseEditor, TEditor>, "TEditor は BaseEditor を継承してください。");

		auto editor = std::make_shared<TEditor>(std::forward<TArgs>(args)...);
		editor->Init();
		m_editor.push_back(editor);
		return editor;
	}


	// 型が一致する最初のエディターを取得する。
	template<class TEditor>
	std::shared_ptr<TEditor> GetEditor()
	{
		for (auto& e : m_editor)
		{
			auto casted = std::dynamic_pointer_cast<TEditor>(e);
			if (casted) return casted;
		}
		return nullptr;
	}


public:
	// エディターUIの表示状態。F1 で切り替える。
	// 実行状態とは分離し、UIを非表示にしても勝手にPlay扱いにはしない。
	bool m_showEditorUi = true;
	bool m_isPlayMode = false;
	bool m_fleeCamera = false;

	// FPS測定時に重いエディタウィンドウ更新/描画を止める。
	bool m_editorHeavyWindows = true;
	bool m_physicsDebugDraw = true;

	bool m_freeCameraSuppressedByExternalPreview = false;
	bool m_freeCameraActiveBeforeExternalPreview = true;

	// 実行（ゲーム）モード中か。
	bool m_gameMode = false;
	// 実行モード中に Ctrl+Shift+F1 でエディタへ戻れるか。
	bool m_gameModeEditorHotkeyAllowed = true;
	// WM_KEYDOWN で受けた Ctrl+Shift+F1（Update で消費する）。
	bool m_gameModeToggleKeyMessage = false;
	// 切り替え直後、F1 を離すまでは再度切り替えない。
	// 押しっぱなしのキーリピートや、ポーリングとメッセージの両方で同じ押下を拾って
	// 「エディタに戻った次のフレームで実行モードへ戻る」のを防ぐ。
	bool m_gameModeToggleLatched = false;

	std::vector<std::shared_ptr<BaseEditor>> m_editor;

private:
	// StartPlayMode の段階。
	void ResetPlaySessionControlState(BaseScene& scene);
	void CapturePlayModeSnapshot(BaseScene& scene, SceneId sceneId);
	void RegisterPlaySessionSnapshot(BaseScene& scene);
	bool PreparePlayModeScene(BaseScene& scene, bool reuseWarmSnapshot, bool& outUsedFastStart);
	bool FailPlayModeStart(const char* status);
	// StopPlayMode の段階。
	bool IsCurrentSceneThePlaySnapshotScene() const;
	bool ReturnToPlaySnapshotScene();

	// Editor_Draw の1フレーム分の進み具合。
	struct EditorFrameState
	{
		bool exportedEcsDebug = false;
		bool finalizedViewportPick = false;
	};
	void DrawEditorWindows(EditorFrameState& frame);
	void ExportEcsDebugToEditor(EditorFrameState& frame);
	void FinalizeViewportPick(EditorFrameState& frame);
	void DrawDebugWindow();
	void DrawPlayModeControls();

	std::shared_ptr<nlohmann::json> m_playModeSnapshot;
	std::string m_playModeStatus;
	SceneId m_playModeSnapshotSceneId = kDefaultSceneId;
	// F5した時に開いていたJSON（例: 同じSceneIdで読み分けている別のJSON）。Stopで同じSceneIdへ戻すだけだと
	// パスが既定（Data/Scene/<既定シーン>.json など）に戻り、ステージとして扱われなくなるため一緒に覚える。
	std::string m_playModeSnapshotSceneJsonPath;
	bool m_playModeSnapshotValid = false;
	// Stop→F5をまたいで同じEditor状態ならSnapshotと重いRuntimeを再利用する。
	bool m_playModeWarmRestartReady = false;
	uint64_t m_playModeWarmSceneSerial = 0;
	uint64_t m_playModeWarmContentRevision = 0;
	uint64_t m_playModeStartContentRevision = 0;
	uint64_t m_playModeEditRecordSerial = 0;

	ExtraDrawCallback m_extraDrawCallback = nullptr;
	void* m_extraDrawUserData = nullptr;

};


// エディターはここでまとめて管理し、描画は ImGuiManager 側から呼び出す。
