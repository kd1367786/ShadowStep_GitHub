#include "Pch.h"
#include "Scr/Game/TimeControl/sys_TimeControl.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"
#include "Scr/Game/TimeControl/Detail/TimeControlDial.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNodeFunctions.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNightDanger.h"

using namespace TimeControlRuntime;

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlayShader.h"
#include "Scr/Game/Ui/GameHudTimeUi.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Runtime/UserSettings.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"

// 時間操作のイベントのうち、既存のもの（Time.Mode.*.Enter / Time.Gauge.* / Time.Dial.*）では表せない2つ。
// 今のシーンでこのイベントの受信ノードを持つEntity（時計の Entity）へ送る。
NODEGRAPH_DEFINE_SIGNAL_KEY(kTimeDenied, "Time.Denied", "時間操作できなかった", "Time Control", "ゲージ切れなどで時間操作を使えない時に操作した瞬間。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kTimeDialTick, "Time.Dial.Tick", "時計が刻んだ", "Time Control", "ダイヤルを一目盛り回した時と、残りわずかで自動操作している間の刻み。")


void ECS::sys_TimeControl::TrackHistory::EnsureCapacity(size_t newCapacity)
{
	newCapacity = std::max<size_t>(1, newCapacity);
	if (capacity == newCapacity && samples.size() == newCapacity) return;
	samples.assign(newCapacity, Snapshot{});
	capacity = newCapacity;
	writeIndex = 0;
	count = 0;
	totalRecordedSeconds = 0.0f;
}

void ECS::sys_TimeControl::TrackHistory::Push(Snapshot snapshot)
{
	if (capacity == 0 || samples.size() != capacity) return;
	snapshot.recordedDeltaSeconds = std::clamp(
		std::isfinite(snapshot.recordedDeltaSeconds) ? snapshot.recordedDeltaSeconds : (1.0f / 60.0f),
		0.0001f,
		2.0f);

	if (count == capacity)
		totalRecordedSeconds = std::max(0.0f, totalRecordedSeconds - samples[writeIndex].recordedDeltaSeconds);

	samples[writeIndex] = std::move(snapshot);
	totalRecordedSeconds += samples[writeIndex].recordedDeltaSeconds;
	writeIndex = (writeIndex + 1) % capacity;
	count = std::min(capacity, count + 1);
}

bool ECS::sys_TimeControl::TrackHistory::PopLatest(Snapshot& out)
{
	if (capacity == 0 || count == 0 || samples.size() != capacity) return false;
	writeIndex = (writeIndex + capacity - 1) % capacity;
	out = samples[writeIndex];
	totalRecordedSeconds = std::max(0.0f, totalRecordedSeconds - out.recordedDeltaSeconds);
	--count;
	return true;
}

bool ECS::sys_TimeControl::TrackHistory::PeekLatest(Snapshot& out) const
{
	if (capacity == 0 || count == 0 || samples.size() != capacity) return false;
	const size_t latestIndex = (writeIndex + capacity - 1) % capacity;
	out = samples[latestIndex];
	return true;
}

void ECS::sys_TimeControl::TrackHistory::TrimToDuration(float maxSeconds)
{
	if (capacity == 0 || samples.size() != capacity) return;
	maxSeconds = std::max(0.001f, std::isfinite(maxSeconds) ? maxSeconds : 0.001f);
	while (count > 1 && totalRecordedSeconds > maxSeconds)
	{
		const size_t oldestIndex = (writeIndex + capacity - count) % capacity;
		totalRecordedSeconds = std::max(0.0f, totalRecordedSeconds - samples[oldestIndex].recordedDeltaSeconds);
		--count;
	}
}

namespace ECS
{
	// Shaderの実体をヘッダーへ出さない。HotReload DLLの再ビルド境界を跨がせないため。
	class sys_TimeControl::WarpShaderHolder
	{
	public:
		HRShader::TimeWarpOverlayShader shader;
	};
}

ECS::sys_TimeControl::sys_TimeControl()
	: m_warpShader(std::make_unique<WarpShaderHolder>())
{
}

bool ECS::sys_TimeControl::IsTimeWarpShaderReady() const
{
	return m_warpShader && m_warpShader->shader.IsReady();
}

ECS::sys_TimeControl::~sys_TimeControl()
{
	// 時間操作の音を残したままシーンを離れない。
	StopTimeAudioLoop();
	MyAudio::Instance().SetTimeMix(0.0f, 1.0f, 0.0f);
	RestoreNightShadowVisibility();
	GameSharedState::SetTimeManipulationInputCaptured(false);
	GameSharedState::SetTimeManipulationActive(false);
	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	// Scene切替中に旧Sceneのsys_TimeControlが後から破棄される場合がある。
	// ここでInput Gateをtrueへ戻すと、新Stage側が既にLock済みでも1frameだけ
	// 時間UI/入力が復活するため、Gateの所有権は新Sceneのcmp_TimeControllerへ残す。
}

void ECS::sys_TimeControl::ClearHistory()
{
	m_history.clear();
	m_presetRewindStates.clear();
	m_recordAccumulator = 0.0f;
	m_recordedGameplayAccumulator = 0.0f;
	m_rewindAccumulator = 0.0f;
	m_rewindHistoryEmptySignaled = false;
	m_rewindSessionActive = false;
}

bool ECS::sys_TimeControl::HasRewindHistory() const
{
	for (const auto& kv : m_history) if (kv.second.count > 1) return true;
	return false;
}

bool ECS::sys_TimeControl::HasRewindAvailable(World& world) const
{
	if (HasRewindHistory()) return true;

	bool presetAvailable = false;
	world.ViewAll<cmp_TimeRewindable>([&](Entity, cmp_TimeRewindable& rewindable)
		{
			rewindable.Sanitize();
			if (!rewindable.enabled) return;
			if (rewindable.rewindSource != static_cast<int>(cmp_TimeRewindable::RewindSource::PresetMotion)) return;
			if (rewindable.presetAffectPosition || rewindable.presetAffectRotation || rewindable.presetAffectScale)
				presetAvailable = true;
		});
	return presetAvailable;
}

size_t ECS::sys_TimeControl::GetRecordedSampleCount() const
{
	size_t total = 0;
	for (const auto& kv : m_history) total += kv.second.count;
	return total;
}

void ECS::sys_TimeControl::ApplyManipulationInputGate(World& world, bool allowed, const char* reason)
{
	const bool wasAllowed = GameSharedState::IsTimeManipulationInputAllowed();
	if (wasAllowed == allowed)
	{
		// NodeGraphのUnlock/Lockが同じ状態で繰り返し実行されても、
		// 進行中の自動操作・手動ダイアル・履歴を毎フレーム破棄しない。
		if (reason && *reason)
		{
			world.ViewAll<cmp_TimeController>([&](Entity, cmp_TimeController& controller)
				{
					controller.runtimeInputGateAllowed = allowed;
					if (controller.enabled
						&& controller.runtimeAutomaticMode == kAutomaticModeNone
						&& !controller.runtimeDialOpen)
					{
						controller.runtimeStatus = reason;
					}
				});
		}
		return;
	}

	GameSharedState::SetTimeManipulationInputAllowed(allowed);
	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GameSharedState::SetTimeManipulationInputCaptured(false);
	GameSharedState::SetTimeManipulationActive(false);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);

	world.ViewAll<cmp_TimeController>([&](Entity entity, cmp_TimeController& controller)
		{
			controller.runtimeInputGateAllowed = allowed;
			if (!controller.enabled) return;

			controller.runtimeHasPendingMode = false;
			controller.runtimePendingMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
			controller.runtimeAutomaticMode = kAutomaticModeNone;
			controller.runtimeAutomaticPresentationRemaining = 0.0f;
			controller.runtimeAutomaticEffectivePlaybackScale = 1.0f;
			controller.runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
			controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
			controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;
			if (controller.runtimeDialOpen)
			{
				CloseTimeDial(world, entity, controller, reason, false);
			}
			else
			{
				controller.runtimeDialDragging = false;
				controller.runtimeDialHasLastMouseAngle = false;
				controller.runtimeDialLastMouseAngleDegrees = 0.0f;
				controller.runtimeDialAngleDegrees = 0.0f;
				controller.runtimeDialNormalized = 0.0f;
				controller.runtimeDialRewindPlaybackSpeed = controller.rewindPlaybackSpeed;
				if (reason && *reason) controller.runtimeStatus = reason;
			}
		});

	// 演出前の状態を演出後へ巻き戻したり、演出Transformを履歴へ混ぜない。
	// Unlock時も履歴を切り、通常プレイの最初の状態から記録し直す。
	ClearHistory();
}

ECS::sys_TimeControl::ActiveController ECS::sys_TimeControl::FindController(World& world) const
{
	ActiveController out{};
	world.ViewAll<cmp_TimeController>([&](Entity e, cmp_TimeController& controller)
		{
			if (!controller.enabled) return;
			if (!out.component || e.index < out.entity.index)
			{
				out.entity = e;
				out.component = &controller;
			}
		});
	return out;
}

void ECS::sys_TimeControl::InitializePlayRuntime(cmp_TimeController& controller, bool preserveExistingRuntime)
{
	controller.Sanitize();

	// 時間操作の音は初めて鳴らした時に読み込まれ、その1フレームが止まっていた。ステージ開始時に読んでおく
	// （読み込み済みなら何もしない）。
	if (controller.timeAudioEnabled)
	{
		try
		{
			MyAudio::Instance().LoadSounds({
				controller.timeAudioRewindLoopPath, controller.timeAudioForwardLoopPath, controller.timeAudioPauseLoopPath });
		}
		catch (...)
		{
			Debug::LogCaughtExceptionNoThrow("sys_TimeControl", "時間操作SEの事前読み込み（再生時に再試行）");
		}
	}

	if (preserveExistingRuntime)
	{
		// DLL HotReloadではSystemの履歴だけ失われ、ComponentのRuntime値は残る。
		// 開始演出で一度Unlock済みのInput Gateを設定値から再ロックしない。
		GameSharedState::SetTimeManipulationInputAllowed(controller.runtimeInputGateAllowed);
		const int rewindNumpadKey = controller.automaticRewindKey == '1' ? VK_NUMPAD1 : 0;
		const int fastForwardNumpadKey = controller.automaticFastForwardKey == '2' ? VK_NUMPAD2 : 0;
		controller.runtimeAutomaticRewindKeyWasDown = KEY.ButtonPush(controller.automaticRewindKey)
			|| (rewindNumpadKey > 0 && KEY.ButtonPush(rewindNumpadKey))
			|| KEY.ControllerButtonPush(TimeControlRuntime::kPadRewindButtons);
		controller.runtimeAutomaticFastForwardKeyWasDown = KEY.ButtonPush(controller.automaticFastForwardKey)
			|| (fastForwardNumpadKey > 0 && KEY.ButtonPush(fastForwardNumpadKey))
			|| KEY.ControllerButtonPush(TimeControlRuntime::kPadFastForwardButtons);
		controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
		controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;

		const bool canRestoreAutomatic = controller.runtimeInputGateAllowed
			&& controller.runtimeAutomaticMode != kAutomaticModeNone
			&& AutomaticModeCanStart(controller, controller.runtimeAutomaticMode);
		if (canRestoreAutomatic)
		{
			controller.runtimeAutomaticEffectivePlaybackScale =
				AutomaticPlaybackScale(controller, controller.runtimeAutomaticMode);
			controller.runtimeAutomaticEffectiveSunHoursPerSecond =
				AutomaticSunRate(controller, controller.runtimeAutomaticMode);
			GameSharedState::SetTimeManipulationActive(true);
			GameSharedState::SetTimeManipulationInputCaptured(false);
			GamePauseState::SetTimeOfDayManipulationRate(controller.runtimeAutomaticEffectiveSunHoursPerSecond);
			if (controller.runtimeAutomaticMode == kAutomaticModeFastForward)
			{
				GamePauseState::SetFastForwardScale(controller.automaticFastForwardScale);
				GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::FastForward);
			}
			else
			{
				GamePauseState::SetFastForwardScale(controller.fastForwardScale);
				GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Rewind);
			}
			controller.runtimeStatus = "HotReload後も自動時間操作を継続 / 履歴は現在位置から再記録";
		}
		else
		{
			controller.runtimeAutomaticMode = kAutomaticModeNone;
			controller.runtimeAutomaticPresentationRemaining = 0.0f;
			controller.runtimeAutomaticEffectivePlaybackScale = 1.0f;
			controller.runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
			GameSharedState::SetTimeManipulationInputCaptured(false);
			GameSharedState::SetTimeManipulationActive(false);
			GamePauseState::SetTimeOfDayManipulationRate(0.0f);
			GamePauseState::SetFastForwardScale(controller.fastForwardScale);
			GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
			controller.runtimeStatus = controller.runtimeInputGateAllowed
				? "HotReload後の時間制御を復帰 / 履歴を現在位置から再記録"
				: "ステージ開始待機を維持 / Node Unlockまで時間操作入力をロック";
		}
		ClearHistory();
		return;
	}

	if (controller.resetGaugeOnPlay || !controller.runtimeInitialized)
		controller.runtimeGauge = controller.initialGauge;
	controller.runtimeInitialized = true;
	controller.runtimeLastMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
	controller.runtimePendingMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
	controller.runtimeHasPendingMode = false;
	controller.runtimeWasEmpty = controller.runtimeGauge <= 0.0001f;
	controller.runtimeWasFull = controller.runtimeGauge >= controller.gaugeMax - 0.0001f;
	controller.runtimeDialOpen = false;
	controller.runtimeDialDragging = false;
	controller.runtimeDialLeftMouseWasDown = false;
	controller.runtimeDialHasLastMouseAngle = false;
	controller.runtimeDialLastMouseAngleDegrees = 0.0f;
	controller.runtimeDialAngleDegrees = 0.0f;
	controller.runtimeDialNormalized = 0.0f;
	controller.runtimeDialRewindPlaybackSpeed = controller.rewindPlaybackSpeed;
	controller.runtimeAutomaticMode = kAutomaticModeNone;
	controller.runtimeAutomaticPresentationRemaining = 0.0f;
	controller.runtimeAutomaticEffectivePlaybackScale = 1.0f;
	controller.runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
	controller.runtimeAutomaticRewindKeyWasDown = false;
	controller.runtimeAutomaticFastForwardKeyWasDown = false;
	controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
	controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;
	controller.runtimeNightFactor = 0.0f;
	controller.runtimeNightWarningProgress = 0.0f;
	controller.runtimeNightExposure = 0.0f;
	controller.runtimeNightShadowVisibility = 1.0f;
	controller.runtimeNightShadowFade = 0.0f;
	controller.runtimeNightDamagePerSecond = 0.0f;
	controller.runtimeNightWarning = false;
	controller.runtimeNightDanger = false;
	controller.runtimeNightEvaluationValid = false;
	controller.runtimeNightGameOverFired = false;
	controller.runtimeNightPreviousSunElevationDegrees = 90.0f;
	controller.runtimeNightSunDirectionInitialized = false;
	controller.runtimeNightSunDescending = false;
	controller.runtimeGaugeDepletedLock = false;
	controller.runtimeGaugeDepletedHoldRemaining = 0.0f;
	controller.runtimeAutomaticCooldownRemaining = 0.0f;
	controller.runtimeAutomaticCooldownTotal = 0.0f;
	controller.runtimeGaugeDeniedFlash = 0.0f;
	controller.runtimeGaugeLowTickTimer = 0.0f;
	const bool inputAllowed = !controller.requireNodeUnlockForManipulation;
	controller.runtimeInputGateAllowed = inputAllowed;
	controller.runtimeStatus = !inputAllowed
		? "ステージ開始待機 / Node Unlockまで時間操作入力をロック"
		: "Time Controller実行中 / 時間操作可能 / 履歴記録開始";
	GameSharedState::SetTimeManipulationInputAllowed(inputAllowed);
	GameSharedState::SetTimeManipulationInputCaptured(false);
	GameSharedState::SetTimeManipulationActive(false);
	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GamePauseState::SetFastForwardScale(controller.fastForwardScale);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	ClearHistory();
}

void ECS::sys_TimeControl::OpenTimeDial(World& world, Entity controllerEntity, cmp_TimeController& controller)
{
	if (!GameSharedState::IsTimeManipulationInputAllowed()) return;
	if (!controller.dialUiEnabled || controller.runtimeDialOpen) return;
	if (controller.IsGaugeUseLocked())
	{
		controller.runtimeStatus = controller.runtimeGaugeDepletedHoldRemaining > 0.0001f
			? "時間ゲージ枯渇 / しばらく使用不能"
			: "時間ゲージ回復中 / 全回復まで再使用不可";
		return;
	}
	if (controller.runtimeGauge <= 0.0001f) return;

	controller.runtimeDialOpen = true;
	controller.runtimeDialDragging = false;
	controller.runtimeDialLeftMouseWasDown = false;
	controller.runtimeDialHasLastMouseAngle = false;
	controller.runtimeDialLastMouseAngleDegrees = 0.0f;
	controller.runtimeDialAngleDegrees = 0.0f;
	controller.runtimeDialNormalized = 0.0f;
	controller.runtimeDialRewindPlaybackSpeed = controller.rewindPlaybackSpeed;
	controller.runtimeStatus = "時間操作UIを起動 / つまみ中央で時間停止";

	GameSharedState::SetTimeManipulationActive(true);
	GameSharedState::SetTimeManipulationInputCaptured(true);
	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Paused);

	// 最初の実装と同じく、TPS/FPSの相対マウスを完全に解放してから
	// 次の左クリックを新しいダイアル操作として受け取る。
	MOUSE.ForceReleaseCursorCapture(true);
	MOUSE.ClearButtonStates();
	Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Dial.Opened", __FILE__, __LINE__);
}

void ECS::sys_TimeControl::CloseTimeDial(World& world, Entity controllerEntity, cmp_TimeController& controller, const char* reason, bool emitSignal)
{
	const bool wasOpen = controller.runtimeDialOpen;
	controller.runtimeDialOpen = false;
	controller.runtimeDialDragging = false;
	controller.runtimeDialLeftMouseWasDown = false;
	controller.runtimeDialHasLastMouseAngle = false;
	controller.runtimeDialLastMouseAngleDegrees = 0.0f;
	controller.runtimeDialAngleDegrees = 0.0f;
	controller.runtimeDialNormalized = 0.0f;
	controller.runtimeDialRewindPlaybackSpeed = controller.rewindPlaybackSpeed;

	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GameSharedState::SetTimeManipulationInputCaptured(false);
	GameSharedState::SetTimeManipulationActive(false);
	GamePauseState::SetFastForwardScale(controller.fastForwardScale);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	if (reason && *reason) controller.runtimeStatus = reason;

	if (wasOpen && emitSignal)
		Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Dial.Closed", __FILE__, __LINE__);
}

void ECS::sys_TimeControl::StartAutomaticMode(
	World& world,
	Entity controllerEntity,
	cmp_TimeController& controller,
	int automaticMode)
{
	automaticMode = std::clamp(automaticMode, kAutomaticModeRewind, kAutomaticModeFastForward);
	if (controller.IsGaugeUseLocked())
	{
		controller.runtimeGaugeDeniedFlash = 1.0f;
		if (controller.timeAudioEnabled) PlayTimeAudioOneShot(kTimeDenied);
		controller.runtimeStatus = controller.runtimeGaugeDepletedHoldRemaining > 0.0001f
			? "時間ゲージ枯渇 / 自動時間操作をしばらく禁止"
			: "時間ゲージ回復中 / 全回復まで自動時間操作を禁止";
		return;
	}
	// 次の操作までの待ち。操作中の巻き戻し⇔早送りの切替は1回の操作の続きなので止めない。
	if (controller.runtimeAutomaticMode == kAutomaticModeNone && controller.IsAutomaticCoolingDown())
	{
		controller.runtimeGaugeDeniedFlash = 1.0f;
		if (controller.timeAudioEnabled) PlayTimeAudioOneShot(kTimeDenied);
		controller.runtimeStatus = "時間操作の待ち中 / 少し待つと再び使える";
		return;
	}
	if (!controller.automaticKeySelectionEnabled || !AutomaticModeCanStart(controller, automaticMode))
	{
		controller.runtimeStatus = "自動時間操作を開始できません / ゲージ消費を0にするかゲージを回復してください";
		return;
	}

	if (controller.runtimeDialOpen)
		CloseTimeDial(world, controllerEntity, controller, "自動時間操作へ切り替え", true);

	controller.runtimeAutomaticMode = automaticMode;
	controller.runtimeAutomaticPresentationRemaining = controller.automaticModePresentationSeconds;
	controller.runtimeAutomaticEffectivePlaybackScale = AutomaticPlaybackScale(controller, automaticMode);
	controller.runtimeAutomaticEffectiveSunHoursPerSecond = AutomaticSunRate(controller, automaticMode);
	controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
	controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;
	controller.runtimeDialDragging = false;
	controller.runtimeDialHasLastMouseAngle = false;
	controller.runtimeDialAngleDegrees = 0.0f;
	controller.runtimeDialNormalized = 0.0f;

	// 自動巻き戻し中にPlayer履歴を適用すると、入力で進んだ直後に過去位置へ上書きされる。
	// 自動モード開始時だけPlayerの履歴を破棄し、手動ダイアル時の既存仕様は残す。
	if (automaticMode == kAutomaticModeRewind)
	{
		for (auto it = m_history.begin(); it != m_history.end();)
		{
			if (world.Get<cmp_Player>(it->first)) it = m_history.erase(it);
			else ++it;
		}
		for (auto it = m_presetRewindStates.begin(); it != m_presetRewindStates.end();)
		{
			if (world.Get<cmp_Player>(it->first)) it = m_presetRewindStates.erase(it);
			else ++it;
		}
	}

	// 自動操作中もApplicationのTime of Day更新対象にする。
	// 入力専有はfalseなので、Player/TPS/FPSカメラは通常操作へ戻る。
	GameSharedState::SetTimeManipulationActive(true);
	GameSharedState::SetTimeManipulationInputCaptured(false);
	if (automaticMode == kAutomaticModeRewind)
	{
		GamePauseState::SetFastForwardScale(controller.fastForwardScale);
		GamePauseState::SetTimeOfDayManipulationRate(controller.runtimeAutomaticEffectiveSunHoursPerSecond);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Rewind);
		controller.runtimeStatus = "自動巻き戻し開始 / 設定倍率と実時間履歴で再生";
	}
	else
	{
		GamePauseState::SetFastForwardScale(controller.automaticFastForwardScale);
		GamePauseState::SetTimeOfDayManipulationRate(controller.runtimeAutomaticEffectiveSunHoursPerSecond);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::FastForward);
		controller.runtimeStatus = "自動加速開始 / ゲームと太陽を設定倍率へ同期";
	}

	MOUSE.ClearRelativeMouseDelta();
}

void ECS::sys_TimeControl::StopAutomaticMode(
	World& world,
	Entity controllerEntity,
	cmp_TimeController& controller,
	const char* reason,
	bool emitSignal)
{
	const bool wasActive = controller.runtimeAutomaticMode != kAutomaticModeNone;
	controller.runtimeAutomaticMode = kAutomaticModeNone;
	controller.runtimeAutomaticPresentationRemaining = 0.0f;
	controller.runtimeAutomaticEffectivePlaybackScale = 1.0f;
	controller.runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
	controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
	controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;
	// 溜め方式の残り再生量もここで必ず捨てる。
	// ゲージ切れやNode停止など、カウントダウン以外の経路で止まった時に持ち越さない。
	controller.runtimeAutomaticPlaybackRemaining = 0.0f;
	controller.runtimeAutomaticPlaybackTotal = 0.0f;
	controller.runtimeAutomaticBurstScale = 1.0f;
	controller.runtimeAutomaticChargeSeconds = 0.0f;
	controller.runtimeAutomaticChargeMode = 0;
	GameSharedState::SetTimeManipulationInputCaptured(false);
	GameSharedState::SetTimeManipulationActive(false);
	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GamePauseState::SetFastForwardScale(controller.fastForwardScale);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	EndRewindSession();
	if (reason && *reason) controller.runtimeStatus = reason;
	if (wasActive)
	{
		controller.runtimeAutomaticCooldownTotal = controller.automaticCooldownSeconds;
		controller.runtimeAutomaticCooldownRemaining = controller.automaticCooldownSeconds;
	}
	controller.runtimeGaugeLowTickTimer = 0.0f;

	(void)world;
	(void)controllerEntity;
	(void)emitSignal;
}

void ECS::sys_TimeControl::UpdateTimeDialInput(World& world, Entity controllerEntity, cmp_TimeController& controller)
{
	const float inputDt = std::clamp(DELTA_TIME, 0.0f, 0.1f);

	const int rewindNumpadKey = controller.automaticRewindKey == '1' ? VK_NUMPAD1 : 0;
	const int fastForwardNumpadKey = controller.automaticFastForwardKey == '2' ? VK_NUMPAD2 : 0;
	const AutomaticShortcutState rewindShortcut = PollAutomaticShortcut(
		controller.automaticRewindKey, rewindNumpadKey, controller.runtimeAutomaticRewindKeyWasDown, kPadRewindButtons);
	const AutomaticShortcutState fastForwardShortcut = PollAutomaticShortcut(
		controller.automaticFastForwardKey, fastForwardNumpadKey, controller.runtimeAutomaticFastForwardKeyWasDown, kPadFastForwardButtons);

	if (controller.automaticChargeEnabled && controller.automaticKeySelectionEnabled &&
		UpdateAutomaticCharge(world, controllerEntity, controller, rewindShortcut.down, fastForwardShortcut.down, inputDt))
		return;

	// Node Unlockと同じフレームの短い押下を失わない。開始演出中に押し続けた場合は、
	// Unlockされた最初のフレームで1回だけ開始し、開始後の押しっぱなしでは再トグルしない。
	if (!controller.automaticChargeEnabled)
		BufferAutomaticRequests(controller, rewindShortcut.pressed, fastForwardShortcut.pressed);

	if (!GameSharedState::IsTimeManipulationInputAllowed())
	{
		BufferAutomaticRequests(controller, rewindShortcut.down, fastForwardShortcut.down);
		LockTimeManipulation(world, controllerEntity, controller,
			"ステージ演出中 / 自動時間操作を終了",
			"ステージ演出中 / 時間操作をロック",
			"ステージ演出中 / 時間操作をロック",
			false);
		return;
	}

	// 開始/リトライ演出のInput Gate中は押下予約を減らさない。
	// 演出開始直後に短く押した1/2も、Unlockされた最初のフレームで確実に実行する。
	controller.runtimeAutomaticRewindRequestRemaining =
		std::max(0.0f, controller.runtimeAutomaticRewindRequestRemaining - inputDt);
	controller.runtimeAutomaticFastForwardRequestRemaining =
		std::max(0.0f, controller.runtimeAutomaticFastForwardRequestRemaining - inputDt);

	const bool togglePressed = KEY.ButtonOne(controller.dialToggleKey);
	// 自動操作の1/2はImGuiのTextInput Focusから独立させる。入力は上で0.24秒保持済み。
	// 溜め方式では1/2のトグルを使わない (離した時に UpdateAutomaticCharge が開始する)。
	const bool toggleKeysEnabled = controller.automaticKeySelectionEnabled && !controller.automaticChargeEnabled;
	const bool rewindPressed = toggleKeysEnabled && controller.runtimeAutomaticRewindRequestRemaining > 0.0001f;
	const bool fastForwardPressed = toggleKeysEnabled && controller.runtimeAutomaticFastForwardRequestRemaining > 0.0001f;

	// 手動ダイアルの表示設定と、自動時間操作の数字キーを分離する。
	// 以前はここでreturnしていたため、ダイアルを閉じた通常操作中は1/2が一切処理されなかった。
	if (!controller.dialUiEnabled && controller.runtimeDialOpen)
		CloseTimeDial(world, controllerEntity, controller, "手動時間操作UIを無効化 / 通常時間へ復帰");

	if (controller.runtimeAutomaticMode != kAutomaticModeNone)
	{
		UpdateRunningAutomaticMode(world, controllerEntity, controller, togglePressed, rewindPressed, fastForwardPressed, inputDt);
		return;
	}
	if (TryStartAutomaticMode(world, controllerEntity, controller, rewindPressed, fastForwardPressed))
		return;

	if (togglePressed && controller.dialUiEnabled)
	{
		if (controller.runtimeDialOpen)
		{
			CloseTimeDial(world, controllerEntity, controller, "時間操作UIを閉じる / 通常時間へ復帰");
			return;
		}
		const bool textInputActive = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
		if (!textInputActive)
			OpenTimeDial(world, controllerEntity, controller);
	}
	if (controller.runtimeDialOpen)
		UpdateManualDial(controller);
}

// 溜め方式: 押している間だけ溜め、離した瞬間に「溜めた分だけ」再生する。
// トグル方式と違い、押しっぱなしの間は世界の時間を動かさない。このフレームの入力を処理しきったら true。
bool ECS::sys_TimeControl::UpdateAutomaticCharge(World& world, Entity controllerEntity, cmp_TimeController& controller,
	bool rewindDown, bool fastForwardDown, float inputDt)
{
	const bool chargeAllowed = GameSharedState::IsTimeManipulationInputAllowed();
	const int heldMode = rewindDown
		? kAutomaticModeRewind
		: (fastForwardDown ? kAutomaticModeFastForward : kAutomaticModeNone);
	// 再生中は新しい溜めを受け付けない。再生が終わってから次を溜める。
	const bool playbackRunning = controller.runtimeAutomaticPlaybackRemaining > 0.0f;

	if (chargeAllowed && !playbackRunning && heldMode != kAutomaticModeNone)
	{
		// 押す向きを変えたら溜め直す。
		if (controller.runtimeAutomaticChargeMode != heldMode)
		{
			controller.runtimeAutomaticChargeMode = heldMode;
			controller.runtimeAutomaticChargeSeconds = 0.0f;
		}

		const float maxCharge = std::max(controller.automaticChargeMaxSeconds, 0.05f);
		if (controller.runtimeAutomaticChargeSeconds < maxCharge)
		{
			// 実時間ではなく「溜まる速さ」で増やす。押しっぱなしの待ち時間を短くできる。
			const float gain = std::max(controller.automaticChargeGainPerSecond, 0.01f);
			const float step = std::min(inputDt * gain, maxCharge - controller.runtimeAutomaticChargeSeconds);
			// 溜め中の消費。0なら溜めるだけではゲージを使わない。
			// 「/秒」は実時間あたりの意味なので、溜まる速さではなく inputDt を使う。
			const float cost = controller.automaticChargeDrainPerSecond * inputDt;
			if (cost <= 0.0f || controller.HasGauge(cost))
			{
				if (cost > 0.0f) controller.AddGauge(-cost);
				controller.runtimeAutomaticChargeSeconds += step;
			}
			else
			{
				// ゲージが尽きたら、そこまでを溜め量として確定させる。
				controller.runtimeAutomaticChargeSeconds = maxCharge;
			}
		}
		controller.runtimeStatus = "時間操作を溜め中";
		return true;
	}

	// 離した。溜めた分だけ再生を始める。
	if (controller.runtimeAutomaticChargeMode == kAutomaticModeNone || heldMode != kAutomaticModeNone)
		return false;

	const int mode = controller.runtimeAutomaticChargeMode;
	const float charge = controller.runtimeAutomaticChargeSeconds;
	controller.runtimeAutomaticChargeMode = kAutomaticModeNone;
	controller.runtimeAutomaticChargeSeconds = 0.0f;
	ClearAutomaticRequests(controller);
	if (chargeAllowed && charge >= std::max(controller.automaticChargeMinSeconds, 0.0f))
	{
		controller.runtimeAutomaticPlaybackRemaining = charge * std::max(controller.automaticChargePlaybackRatio, 0.01f);
		// 進捗の分母。加速カーブの位置を出すのに使う。
		controller.runtimeAutomaticPlaybackTotal = controller.runtimeAutomaticPlaybackRemaining;
		controller.runtimeAutomaticBurstScale = 1.0f;
		StartAutomaticMode(world, controllerEntity, controller, mode);
	}
	return true;
}

// 1/2 の押下を一定時間覚えておく。操作できない間に押されても、操作できるようになった最初のフレームで実行する。
void ECS::sys_TimeControl::BufferAutomaticRequests(cmp_TimeController& controller, bool rewind, bool fastForward)
{
	if (!controller.automaticKeySelectionEnabled) return;
	if (rewind) controller.runtimeAutomaticRewindRequestRemaining = kAutomaticInputBufferSeconds;
	if (fastForward) controller.runtimeAutomaticFastForwardRequestRemaining = kAutomaticInputBufferSeconds;
}

void ECS::sys_TimeControl::ClearAutomaticRequests(cmp_TimeController& controller)
{
	controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
	controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;
}

// 時間操作できない状態。自動操作とダイアルを止め、通常時間へ戻す。
// alwaysApplyLockedState=false の時、ダイアルを閉じた場合は CloseTimeDial の後始末に任せる。
void ECS::sys_TimeControl::LockTimeManipulation(World& world, Entity controllerEntity, cmp_TimeController& controller,
	const char* automaticStopStatus, const char* dialCloseStatus, const char* lockedStatus, bool alwaysApplyLockedState)
{
	controller.runtimeHasPendingMode = false;
	controller.runtimePendingMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
	if (controller.runtimeAutomaticMode != kAutomaticModeNone)
		StopAutomaticMode(world, controllerEntity, controller, automaticStopStatus, false);

	const bool dialWasOpen = controller.runtimeDialOpen;
	if (dialWasOpen)
		CloseTimeDial(world, controllerEntity, controller, dialCloseStatus, false);
	if (dialWasOpen && !alwaysApplyLockedState)
		return;

	GamePauseState::SetTimeOfDayManipulationRate(0.0f);
	GameSharedState::SetTimeManipulationActive(false);
	GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	controller.runtimeStatus = lockedStatus;
}

// 同じキーなら終了、反対のキーなら即座に切り替える。
void ECS::sys_TimeControl::ToggleAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller,
	int automaticMode, const char* stopStatus)
{
	ClearAutomaticRequests(controller);
	if (controller.runtimeAutomaticMode == automaticMode)
		StopAutomaticMode(world, controllerEntity, controller, stopStatus);
	else
		StartAutomaticMode(world, controllerEntity, controller, automaticMode);
}

// 自動時間操作中。1/2 とダイアルキーを常時監視し、溜め方式なら溜めた分を使い切ったら止める。
void ECS::sys_TimeControl::UpdateRunningAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller,
	bool togglePressed, bool rewindPressed, bool fastForwardPressed, float inputDt)
{
	// ダイアルを使わない時、ダイアルのキー（R）では何もしない（巻き戻し・早送りを止めない）。
	if (togglePressed && controller.dialUiEnabled)
	{
		StopAutomaticMode(world, controllerEntity, controller, "自動時間操作を終了 / 手動ダイアルへ戻る", false);
		OpenTimeDial(world, controllerEntity, controller);
		return;
	}
	if (rewindPressed)
	{
		ToggleAutomaticMode(world, controllerEntity, controller, kAutomaticModeRewind, "自動巻き戻しを終了 / 通常時間へ復帰");
		return;
	}
	if (fastForwardPressed)
	{
		ToggleAutomaticMode(world, controllerEntity, controller, kAutomaticModeFastForward, "自動加速を終了 / 通常時間へ復帰");
		return;
	}

	// 溜め方式では、溜めた分を使い切ったら自動で止める。
	// トグル方式のときは runtimeAutomaticPlaybackRemaining が0のままなので何もしない。
	float burstScale = 1.0f;
	if (controller.automaticChargeEnabled && controller.runtimeAutomaticPlaybackRemaining > 0.0f)
	{
		const float total = std::max(controller.runtimeAutomaticPlaybackTotal, 1.0e-4f);
		const float progress = std::clamp(1.0f - controller.runtimeAutomaticPlaybackRemaining / total, 0.0f, 1.0f);
		burstScale = AutomaticBurstScale(controller, progress);
		controller.runtimeAutomaticBurstScale = burstScale;

		// 速度を上げたぶんだけ予算も速く減る。
		// 速度×時間の積分は予算そのものなので、進む時間の合計は溜めた量のまま変わらない。
		controller.runtimeAutomaticPlaybackRemaining -= inputDt * burstScale;
		if (controller.runtimeAutomaticPlaybackRemaining <= 0.0f)
		{
			controller.runtimeAutomaticPlaybackRemaining = 0.0f;
			controller.runtimeAutomaticBurstScale = 1.0f;
			StopAutomaticMode(world, controllerEntity, controller, "溜めた分を使い切って通常時間へ復帰");
			return;
		}
	}

	// 他のNodeやScene処理が共通状態を触っても、自動操作中は毎フレーム
	// Active=true / InputCaptured=falseを復元する。
	GameSharedState::SetTimeManipulationActive(true);
	GameSharedState::SetTimeManipulationInputCaptured(false);
	// 巻き戻し速度・加速倍率・太陽の進み方の3つすべてへ同じ加速を掛ける。
	// どれか1つでも掛け忘れると、絵と時刻の進み方がずれる。
	const bool rewinding = controller.runtimeAutomaticMode == kAutomaticModeRewind;
	controller.runtimeAutomaticEffectivePlaybackScale =
		AutomaticPlaybackScale(controller, controller.runtimeAutomaticMode) * burstScale;
	controller.runtimeAutomaticEffectiveSunHoursPerSecond =
		AutomaticSunRate(controller, controller.runtimeAutomaticMode) * burstScale;
	GamePauseState::SetFastForwardScale((rewinding ? controller.fastForwardScale : controller.automaticFastForwardScale) * burstScale);
	GamePauseState::SetTimeOfDayManipulationRate(controller.runtimeAutomaticEffectiveSunHoursPerSecond);
	GamePauseState::SetTimeFlowMode(rewinding ? GamePauseState::TimeFlowMode::Rewind : GamePauseState::TimeFlowMode::FastForward);
}

// 通常操作中から1/2だけで自動時間操作を開始する。
// ダイアル描画やGameView Hoverに依存させず、数字キーを独立した操作として扱う。開始 (または予約) したら true。
bool ECS::sys_TimeControl::TryStartAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller,
	bool rewindPressed, bool fastForwardPressed)
{
	if (rewindPressed)
	{
		// Play開始直後はまだ履歴が0件なので、現在状態を初期Snapshotとして即時登録する。
		// RecordedHistory対象がある場合は次のPostUpdateでもう1件記録されるまでNormalを維持し、
		// 1キーの予約を残したまま翌フレームから巻き戻す。これにより開始直後の不発を防ぐ。
		if (GetRecordedSampleCount() == 0)
			RecordTrackedEntities(world, controller, 1.0f / controller.historyRecordRateHz);
		if (GetRecordedSampleCount() > 0 && !HasRewindHistory())
		{
			controller.runtimeAutomaticRewindRequestRemaining = kAutomaticInputBufferSeconds;
			controller.runtimeStatus = "自動巻き戻し要求を受付 / 初期履歴を準備中";
			return true;
		}
		ClearAutomaticRequests(controller);
		StartAutomaticMode(world, controllerEntity, controller, kAutomaticModeRewind);
		return true;
	}
	if (fastForwardPressed)
	{
		ClearAutomaticRequests(controller);
		StartAutomaticMode(world, controllerEntity, controller, kAutomaticModeFastForward);
		return true;
	}
	return false;
}

// 手動ダイアル。ダイアルを開いている間だけマウスを専有し、回した角度で時間の流れを決める。
void ECS::sys_TimeControl::UpdateManualDial(cmp_TimeController& controller)
{
	// ImGuiのマウス座標とMouseクラスのButtonOne/ButtonPushを使い、
	// 掴み始め、ドラッグ量、離した瞬間の感触を最初の実装と同じにする。
	GameSharedState::SetTimeManipulationActive(true);
	GameSharedState::SetTimeManipulationInputCaptured(true);
	MOUSE.SetRelativeMouseMode(false, nullptr);
	::ClipCursor(nullptr);
	MOUSE.SetSystemCursorVisible(true);
	MOUSE.OverrideCurrentFrameDelta(0, 0);
	MOUSE.ClearRelativeMouseDelta();

	const TimeDialViewport viewport = ResolveTimeDialViewport();
	if (!viewport.valid)
	{
		controller.runtimeDialDragging = false;
		controller.runtimeDialHasLastMouseAngle = false;
		GamePauseState::SetTimeOfDayManipulationRate(0.0f);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Paused);
		return;
	}

	UpdateDialDrag(controller, viewport);
	// 手動ダイアルの絶対座標操作だけを使い、カメラへ相対差分を渡さない。
	MOUSE.OverrideCurrentFrameDelta(0, 0);
	MOUSE.ClearRelativeMouseDelta();
	ApplyDialTimeFlow(controller);
}

void ECS::sys_TimeControl::UpdateDialDrag(cmp_TimeController& controller, const TimeDialViewport& viewport)
{
	const float radius = controller.dialUiRadius * ResolveTimeDialUiScale(viewport);
	const ImVec2 center = ResolveTimeDialCenter(controller, viewport);
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	const float dx = mouse.x - center.x;
	const float dy = mouse.y - center.y;
	const float hitRadius = radius * 1.15f;

	// ダイアルの円の上で押したら掴む。
	if (MOUSE.ButtonOne(MouseButton::Left) && viewport.hovered && dx * dx + dy * dy <= hitRadius * hitRadius)
	{
		controller.runtimeDialDragging = true;
		controller.runtimeDialHasLastMouseAngle = true;
		controller.runtimeDialLastMouseAngleDegrees = MouseAngleFromDialUpClockwise(center, mouse);
	}
	if (!controller.runtimeDialDragging) return;

	if (!MOUSE.ButtonPush(MouseButton::Left))
	{
		controller.runtimeDialDragging = false;
		controller.runtimeDialHasLastMouseAngle = false;
		return;
	}
	// 前フレームからの角度差だけ回す。真上をまたいでも跳ばないよう ±180° に折り返す。
	const float mouseAngle = MouseAngleFromDialUpClockwise(center, mouse);
	if (controller.runtimeDialHasLastMouseAngle)
	{
		const float delta = WrapSignedDegrees(mouseAngle - controller.runtimeDialLastMouseAngleDegrees);
		controller.runtimeDialAngleDegrees = std::clamp(
			controller.runtimeDialAngleDegrees + delta,
			-controller.dialMaxAngleDegrees,
			controller.dialMaxAngleDegrees);
	}
	controller.runtimeDialLastMouseAngleDegrees = mouseAngle;
	controller.runtimeDialHasLastMouseAngle = true;
}

// ダイアルの角度で時間の流れを決める。中央で停止、時計回りで加速、反時計回りで巻き戻し。
void ECS::sys_TimeControl::ApplyDialTimeFlow(cmp_TimeController& controller)
{
	controller.runtimeDialNormalized = DialNormalized(controller);
	const float amount = std::fabs(controller.runtimeDialNormalized);
	if (amount <= 0.0001f)
	{
		controller.runtimeDialRewindPlaybackSpeed = controller.rewindPlaybackSpeed;
		GamePauseState::SetTimeOfDayManipulationRate(0.0f);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Paused);
		controller.runtimeStatus = "時間操作中 / 中央: 時間停止 / Q:自動巻き戻し / E:自動加速";
	}
	else if (controller.runtimeDialNormalized > 0.0f)
	{
		const float fastScale = 1.0f + (controller.dialMaxFastForwardScale - 1.0f) * amount;
		GamePauseState::SetFastForwardScale(fastScale);
		GamePauseState::SetTimeOfDayManipulationRate(controller.dialTimeHoursPerSecond * amount);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::FastForward);
		controller.runtimeStatus = "手動時間操作 / 時計回り: 未来へ加速 / 1・2で自動切替";
	}
	else
	{
		controller.runtimeDialRewindPlaybackSpeed = controller.rewindPlaybackSpeed
			+ (controller.dialMaxRewindPlaybackSpeed - controller.rewindPlaybackSpeed) * amount;
		controller.runtimeDialRewindPlaybackSpeed = std::clamp(controller.runtimeDialRewindPlaybackSpeed, 0.05f, 8.0f);
		GamePauseState::SetTimeOfDayManipulationRate(-controller.dialTimeHoursPerSecond * amount);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Rewind);
		controller.runtimeStatus = "手動時間操作 / 反時計回り: 過去へ巻き戻し / 1・2で自動切替";
	}
}

// ---------------------------------------------------------------------
// 時間操作の音
// ---------------------------------------------------------------------
void ECS::sys_TimeControl::PlayTimeAudioOneShot(const ::Debug::NodeGraph::ProgramSignalHandle& event) const
{
	// 音は、このイベントの受信ノード（時計の Entity の Audio.PlayCue）が出す。
	NodeGraphSignalRouting::BroadcastToCurrentScene(event);
}

// 残りわずかで自動操作している間、時計の刻む音を鳴らす。減るほど間隔が詰まり、
// 画面を見ていなくても「もうすぐ切れる」と分かるようにする。
void ECS::sys_TimeControl::UpdateGaugeLowTick(cmp_TimeController& controller, float unscaledDt) const
{
	const float low = controller.GaugeLowWeight();
	const bool ticking = controller.timeAudioEnabled && controller.gaugeLowTickEnabled
		&& controller.runtimeAutomaticMode != kAutomaticModeNone && low > 0.0001f;
	if (!ticking)
	{
		controller.runtimeGaugeLowTickTimer = 0.0f;
		return;
	}

	controller.runtimeGaugeLowTickTimer -= unscaledDt;
	if (controller.runtimeGaugeLowTickTimer > 0.0f) return;

	PlayTimeAudioOneShot(kTimeDialTick);
	controller.runtimeGaugeLowTickTimer = 0.50f - 0.32f * low;
}

void ECS::sys_TimeControl::StopTimeAudioLoop()
{
	if (m_audioLoop)
	{
		m_audioLoop->Stop();
		m_audioLoop.reset();
	}
	m_audioLoopMode = 0;
	m_audioLoopFade = 0.0f;
}

void ECS::sys_TimeControl::UpdateTimeAudio(const cmp_TimeController* controller, float unscaledDt, bool active)
{
	const float dt = std::clamp(std::isfinite(unscaledDt) ? unscaledDt : 0.0f, 0.0f, 0.1f);
	m_audioClock = std::fmod(m_audioClock + dt, 3600.0f);
	const bool enabled = active && controller && controller->timeAudioEnabled;

	// 0=通常 / 1=停止 / 2=巻き戻し / 3=早送り。ポーズメニューなどで全体が止まっている間は通常の音へ戻す。
	int mode = 0;
	if (enabled && GameSharedState::IsTimeManipulationActive() && !GamePauseState::IsStopPaused())
	{
		switch (GamePauseState::GetTimeFlowMode())
		{
		case GamePauseState::TimeFlowMode::Paused: mode = 1; break;
		case GamePauseState::TimeFlowMode::Rewind: mode = 2; break;
		case GamePauseState::TimeFlowMode::FastForward: mode = 3; break;
		default: break;
		}
	}

	float forwardAmount = 0.0f;
	if (mode == 3)
	{
		const float maxScale = std::max({ controller->dialMaxFastForwardScale, controller->automaticFastForwardScale, 1.01f });
		forwardAmount = std::clamp((GamePauseState::GetFastForwardScale() - 1.0f) / (maxScale - 1.0f), 0.0f, 1.0f);
	}

	// ---- 全体の音程・音量・こもり ----
	float targetPitch = 0.0f, targetVolume = 1.0f, targetMuffle = 0.0f, speed = 8.0f;
	if (mode == 1)
	{
		// テープが止まるように、音程を落としきる。
		targetPitch = controller->timeAudioPausePitch;
		targetVolume = controller->timeAudioPauseVolume;
		targetMuffle = controller->timeAudioPauseMuffle;
		speed = 3.0f / std::max(controller->timeAudioStopSeconds, 0.02f);
	}
	else if (mode == 2)
	{
		// 巻き戻しは低く、テープのようにゆらぐ。
		targetPitch = controller->timeAudioRewindPitch
			+ controller->timeAudioRewindFlutter * std::sin(m_audioClock * DirectX::XM_2PI * 5.5f);
		targetVolume = controller->timeAudioRewindVolume;
		targetMuffle = controller->timeAudioRewindMuffle;
		speed = 12.0f;
	}
	else if (mode == 3)
	{
		targetPitch = controller->timeAudioForwardPitchMax * (0.35f + 0.65f * forwardAmount);
		speed = 10.0f;
	}

	if (!active)
	{
		// Editor停止中などは、すぐ通常の音へ戻す。
		m_audioPitch = 0.0f;
		m_audioVolume = 1.0f;
		m_audioMuffle = 0.0f;
	}
	else
	{
		const float k = 1.0f - std::exp(-dt * speed);
		m_audioPitch += (targetPitch - m_audioPitch) * k;
		m_audioVolume += (targetVolume - m_audioVolume) * k;
		m_audioMuffle += (targetMuffle - m_audioMuffle) * (1.0f - std::exp(-dt * 9.0f));
		if (std::fabs(m_audioPitch) < 0.0005f && mode == 0) m_audioPitch = 0.0f;
		if (std::fabs(m_audioVolume - 1.0f) < 0.0005f && mode == 0) m_audioVolume = 1.0f;
		if (m_audioMuffle < 0.002f && mode == 0) m_audioMuffle = 0.0f;
	}
	MyAudio::Instance().SetTimeMix(m_audioPitch, m_audioVolume, m_audioMuffle);

	// ---- 切り替えの瞬間の効果音 ----
	// ポーズメニューなどで止まっている間は判定を保留する（開閉のたびに鳴り直さないように）。
	if (mode != m_audioMode && !GamePauseState::IsStopPaused())
	{
		if (enabled)
		{
			// 切り替わりの音は、時計の Entity に届く Time.Mode.*.Enter の受信ノード（Audio.PlayCue）が出す。
		}
		m_audioMode = mode;
	}

	// ---- 操作中の環境音（ループ） ----
	// MyAudio::StopAll（Editor停止など）で止められたループは捨てて、必要なら鳴らし直す。
	if (m_audioLoop && m_audioLoop->IsStopped())
	{
		m_audioLoop.reset();
		m_audioLoopMode = 0;
	}
	const int wantLoop = enabled ? mode : 0;
	if (wantLoop != m_audioLoopMode)
	{
		StopTimeAudioLoop();
		if (wantLoop != 0)
		{
			const std::string& path = wantLoop == 1 ? controller->timeAudioPauseLoopPath
				: wantLoop == 2 ? controller->timeAudioRewindLoopPath
				: controller->timeAudioForwardLoopPath;
			if (!path.empty())
			{
				try
				{
					m_audioLoop = MyAudio::Instance().Play(path, true);
					if (m_audioLoop)
					{
						m_audioLoop->SetTimeMixExempt(true);
						m_audioLoop->SetVolume(0.0f);
					}
				}
				catch (...) { m_audioLoop.reset(); }
			}
			m_audioLoopMode = wantLoop;
			m_audioLoopFade = 0.0f;
		}
	}
	if (m_audioLoop && controller)
	{
		m_audioLoopFade = std::min(1.0f, m_audioLoopFade + dt / 0.35f);
		m_audioLoop->SetVolume(controller->timeAudioLoopVolume * m_audioLoopFade * UserSettings::AudioCategoryScale(4));
		// 早送りは速いほど環境音も少し高く。
		m_audioLoop->SetPitch(m_audioLoopMode == 3 ? 0.30f * forwardAmount : 0.0f);
	}

	// ---- ダイアルのカチ ----
	if (enabled && controller->runtimeDialOpen && controller->timeAudioDialTickDegrees > 0.5f)
	{
		const int step = static_cast<int>(std::floor(controller->runtimeDialAngleDegrees / controller->timeAudioDialTickDegrees));
		if (m_audioDialWasOpen && step != m_audioDialTickStep)
			PlayTimeAudioOneShot(kTimeDialTick);
		m_audioDialTickStep = step;
		m_audioDialWasOpen = true;
	}
	else
	{
		m_audioDialWasOpen = false;
	}
}

// 時間操作の見た目だけを実時間で進める。世界が止まっても演出は流れ続ける。
void ECS::sys_TimeControl::UpdateTimeWarpPresentation(cmp_TimeController& controller, float unscaledDt) const
{
	float dt = unscaledDt;
	if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
	dt = std::min(dt, 0.1f);

	controller.runtimeWarpTime += dt;
	if (controller.runtimeWarpTime > 100000.0f)
	{
		controller.runtimeWarpTime = std::fmod(controller.runtimeWarpTime, 1000.0f);
	}

	int sourceMode = 0;        // 0=なし / 1=巻き戻し / 2=加速 / 3=停止
	float targetIntensity = 0.0f;
	float targetFlow = 0.0f;
	float targetSpeed01 = 0.0f;

	const auto normalizeSpeed = [](float value, float minValue, float maxValue)
		{
			if (!std::isfinite(value)) return 0.0f;
			const float span = std::max(0.0001f, maxValue - minValue);
			return std::clamp((value - minValue) / span, 0.0f, 1.0f);
		};

	if (controller.timeWarpEffectEnabled && controller.enabled)
	{
		if (controller.runtimeDialOpen)
		{
			// つまみの位置がそのまま演出の向きと強さになる。
			const float dial = std::clamp(controller.runtimeDialNormalized, -1.0f, 1.0f);
			targetIntensity = controller.timeWarpDialIntensity;
			targetFlow = dial;
			targetSpeed01 = std::fabs(dial);
			sourceMode = dial < -0.0001f ? 1 : dial > 0.0001f ? 2 : 3;
		}
		else if (controller.runtimeAutomaticMode == kAutomaticModeRewind)
		{
			targetIntensity = controller.timeWarpAutomaticIntensity;
			targetFlow = -1.0f;
			targetSpeed01 = normalizeSpeed(controller.automaticRewindPlaybackSpeed, 1.0f, 8.0f);
			sourceMode = 1;
		}
		else if (controller.runtimeAutomaticMode == kAutomaticModeFastForward)
		{
			targetIntensity = controller.timeWarpAutomaticIntensity;
			targetFlow = 1.0f;
			targetSpeed01 = normalizeSpeed(controller.automaticFastForwardScale, 1.0f, 8.0f);
			sourceMode = 2;
		}
		else if (controller.timeWarpFollowNodeMode)
		{
			// NodeGraphのSet Time Modeなど、UIを介さない切替も拾う。
			switch (GamePauseState::GetTimeFlowMode())
			{
			case GamePauseState::TimeFlowMode::Rewind:
				targetIntensity = controller.timeWarpAutomaticIntensity;
				targetFlow = -1.0f;
				targetSpeed01 = normalizeSpeed(controller.rewindPlaybackSpeed, 1.0f, 8.0f);
				sourceMode = 1;
				break;
			case GamePauseState::TimeFlowMode::FastForward:
				targetIntensity = controller.timeWarpAutomaticIntensity;
				targetFlow = 1.0f;
				targetSpeed01 = normalizeSpeed(GamePauseState::GetFastForwardScale(), 1.0f, 8.0f);
				sourceMode = 2;
				break;
			case GamePauseState::TimeFlowMode::Paused:
				targetIntensity = controller.timeWarpAutomaticIntensity * 0.80f;
				targetFlow = 0.0f;
				targetSpeed01 = 0.0f;
				sourceMode = 3;
				break;
			default:
				break;
			}
		}
	}

	// 開始と切替の瞬間だけ衝撃波を1回。停止からの解除では出さない。
	if (sourceMode != 0 && sourceMode != controller.runtimeWarpSourceMode)
	{
		controller.runtimeWarpFlash = 1.0f;
	}
	controller.runtimeWarpSourceMode = sourceMode;

	const float flashSeconds = std::max(0.0001f, controller.timeWarpFlashSeconds);
	controller.runtimeWarpFlash = std::max(0.0f, controller.runtimeWarpFlash - dt / flashSeconds);

	const auto smoothFactor = [](float speed, float delta)
		{
			if (speed <= 0.0f) return 1.0f;
			return 1.0f - std::exp(-speed * std::max(0.0f, delta));
		};

	const float intensitySpeed = (targetIntensity > controller.runtimeWarpIntensity)
		? controller.timeWarpFadeInSpeed
		: controller.timeWarpFadeOutSpeed;
	const float intensityT = smoothFactor(intensitySpeed, dt);
	controller.runtimeWarpIntensity += (targetIntensity - controller.runtimeWarpIntensity) * intensityT;
	if (std::fabs(controller.runtimeWarpIntensity - targetIntensity) <= 0.0015f)
	{
		controller.runtimeWarpIntensity = targetIntensity;
	}
	controller.runtimeWarpIntensity = std::clamp(controller.runtimeWarpIntensity, 0.0f, 1.0f);
	// 描く濃さは同じ速さでもう一段追う（2段の追従）。1段だけだと出だしの傾きが一番急で、
	// 早送り・巻き戻しを始めた最初の1フレームで画面の縁が一気に色づいていた。
	controller.runtimeWarpIntensityShown += (controller.runtimeWarpIntensity - controller.runtimeWarpIntensityShown) * intensityT;
	if (std::fabs(controller.runtimeWarpIntensityShown - controller.runtimeWarpIntensity) <= 0.0015f)
	{
		controller.runtimeWarpIntensityShown = controller.runtimeWarpIntensity;
	}
	controller.runtimeWarpIntensityShown = std::clamp(controller.runtimeWarpIntensityShown, 0.0f, 1.0f);

	// 向きと速さは追従を速くする。つまみを回した手応えが遅れないため。
	const float flowT = smoothFactor(14.0f, dt);
	controller.runtimeWarpFlow += (targetFlow - controller.runtimeWarpFlow) * flowT;
	controller.runtimeWarpFlow = std::clamp(controller.runtimeWarpFlow, -1.0f, 1.0f);
	controller.runtimeWarpSpeed01 += (targetSpeed01 - controller.runtimeWarpSpeed01) * flowT;
	controller.runtimeWarpSpeed01 = std::clamp(controller.runtimeWarpSpeed01, 0.0f, 1.0f);
}

void ECS::sys_TimeControl::DrawSprite2D(World& world)
{
	// 自動計測の切り分け用。PROJECT1_BENCH_SKIP_2D に名前が含まれていれば、この画面効果を描かない。
	static const bool s_benchSkip = []() { wchar_t v[256]{}; const DWORD n = ::GetEnvironmentVariableW(L"PROJECT1_BENCH_SKIP_2D", v, 256); return n > 0 && n < 256 && std::wstring(v).find(L"timewarp") != std::wstring::npos; }();
	if (s_benchSkip) return;
	if (!m_warpShader) return;
	// シェーダーは初めて時間を操作した時に作られるため、その1フレームが 100ms 以上止まっていた。
	// 何も出ていないうちに先に作っておく。作成済みなら即座に戻る。
	m_warpShader->shader.EnsureReady();
	if (!m_wasSimulationRunning) return;

	ActiveController active = FindController(world);
	if (!active.component) return;

	const cmp_TimeController& controller = *active.component;
	if (!controller.timeWarpEffectEnabled) return;
	if (controller.runtimeWarpIntensityShown <= 0.002f) return;

	HRShader::TimeWarpOverlayShader::Params params{};
	params.intensity = controller.runtimeWarpIntensityShown;
	params.flow = controller.runtimeWarpFlow;
	params.time = controller.runtimeWarpTime;
	params.gauge = controller.gaugeMax > 0.0001f
		? std::clamp(controller.runtimeGauge / controller.gaugeMax, 0.0f, 1.0f)
		: 0.0f;
	params.speed01 = controller.runtimeWarpSpeed01;
	// 衝撃波は1→0へ減っていく値。出だしの約0.08秒で立ち上げてから減らす（いきなり最大で出さない）。
	{
		const float flashSeconds = std::max(0.0001f, controller.timeWarpFlashSeconds);
		const float elapsed = (1.0f - controller.runtimeWarpFlash) * flashSeconds;
		const float rise = std::clamp(elapsed / 0.08f, 0.0f, 1.0f);
		params.flash = controller.runtimeWarpFlash * rise * rise * (3.0f - 2.0f * rise);
	}
	params.vignetteStart = controller.timeWarpVignetteStart;
	params.vignetteWidth = controller.timeWarpVignetteWidth;
	params.ringDensity = controller.timeWarpRingDensity;
	params.ringSpeed = controller.timeWarpRingSpeed;
	params.streakStrength = controller.timeWarpStreakStrength;
	// 手動ダイアルを開いている間は、Shaderの時計盤を出さない。
	// 画面に文字盤が2つ並んで、どちらを回すのか分からなくなるため。
	params.clockOpacity = controller.runtimeDialOpen ? 0.0f : controller.timeWarpClockOpacity;
	params.clockScale = controller.timeWarpClockScale;
	params.grainStrength = controller.timeWarpGrainStrength;
	params.alphaScale = controller.timeWarpAlphaScale;
	params.scanlineStrength = controller.timeWarpScanlineStrength;
	params.swirlStrength = controller.timeWarpSwirlStrength;

	// ダイアルを開いている間は、つまみと演出の中心を合わせる。
	if (controller.timeWarpFollowDialCenter && controller.runtimeDialOpen)
	{
		params.centerX = controller.dialUiCenterX;
		params.centerY = controller.dialUiCenterY;
	}
	else
	{
		params.centerX = 0.5f;
		params.centerY = 0.5f;
	}

	params.rewindEdgeColor = controller.timeWarpRewindEdgeColor;
	params.rewindCoreColor = controller.timeWarpRewindCoreColor;
	params.forwardEdgeColor = controller.timeWarpForwardEdgeColor;
	params.forwardCoreColor = controller.timeWarpForwardCoreColor;
	params.pauseColor = controller.timeWarpPauseColor;
	params.flashColor = controller.timeWarpFlashColor;
	params.lowGauge = controller.GaugeLowWeight();

	m_warpShader->shader.Draw(params);
}

void ECS::sys_TimeControl::DrawAutomaticModeOverlay(const cmp_TimeController& controller) const
{
	if (!controller.automaticModeOverlayEnabled || controller.runtimeAutomaticMode == kAutomaticModeNone) return;

	const TimeDialViewport viewport = ResolveTimeDialViewport();
	if (!viewport.valid || !viewport.drawList) return;

	const float uiScale = ResolveTimeDialUiScale(viewport);
	const float timeSeconds = static_cast<float>(ImGui::GetTime());
	const float pulse = 0.5f + 0.5f * std::sin(timeSeconds * DirectX::XM_2PI * 0.90f);
	const bool rewind = controller.runtimeAutomaticMode == kAutomaticModeRewind;

	const ImU32 edge = rewind
		? IM_COL32(76, 168, 255, static_cast<int>(125.0f + pulse * 68.0f))
		: IM_COL32(255, 178, 72, static_cast<int>(125.0f + pulse * 68.0f));
	const ImU32 fill = rewind
		? IM_COL32(10, 38, 66, 96)
		: IM_COL32(88, 44, 8, 96);
	const ImU32 accent = rewind
		? IM_COL32(120, 205, 255, static_cast<int>(74.0f + pulse * 36.0f))
		: IM_COL32(255, 206, 110, static_cast<int>(74.0f + pulse * 36.0f));
	const ImU32 arrowPrimary = rewind
		? IM_COL32(110, 198, 255, 92)
		: IM_COL32(255, 186, 92, 92);
	const ImU32 arrowSecondary = rewind
		? IM_COL32(110, 198, 255, 46)
		: IM_COL32(255, 186, 92, 46);
	const ImU32 centerGlow = rewind
		? IM_COL32(70, 170, 255, 34)
		: IM_COL32(255, 168, 70, 34);

	ImDrawList* draw = viewport.drawList;
	const ImVec2 min(viewport.x, viewport.y);
	const ImVec2 max(viewport.x + viewport.width, viewport.y + viewport.height);
	draw->PushClipRect(min, max, true);

	// Shaderが画面の雰囲気を作る間、ImGui側は「読む情報」だけに絞る。
	// 両方が枠と円を描くと、同じ絵が二重になって濁る。
	const bool shaderActive = controller.timeWarpEffectEnabled && IsTimeWarpShaderReady();

	const float presentationBoost = controller.runtimeAutomaticPresentationRemaining > 0.0001f ? 1.0f : 0.0f;
	if (!shaderActive)
	{
		const float border = (9.0f + pulse * 5.0f) * uiScale;
		draw->AddRectFilled(ImVec2(min.x, min.y), ImVec2(max.x, min.y + border), fill);
		draw->AddRectFilled(ImVec2(min.x, max.y - border), ImVec2(max.x, max.y), fill);
		draw->AddRectFilled(ImVec2(min.x, min.y), ImVec2(min.x + border, max.y), fill);
		draw->AddRectFilled(ImVec2(max.x - border, min.y), ImVec2(max.x, max.y), fill);
		draw->AddRect(min, max, edge, 0.0f, 0, std::max(2.0f, 3.0f * uiScale));
	}

	const ImVec2 center(viewport.x + viewport.width * 0.5f, viewport.y + viewport.height * 0.5f);
	const float baseRadius = std::min(viewport.width, viewport.height) * 0.165f;
	const float arrowRadius = std::clamp(baseRadius, 82.0f * uiScale, 170.0f * uiScale);
	const float arrowThickness = std::clamp(26.0f * uiScale, 18.0f, 42.0f * uiScale);
	const float rotationSpeed = rewind ? -96.0f : 96.0f;
	const float rotationDegrees = std::fmod(timeSeconds * rotationSpeed, 360.0f);

	if (!shaderActive)
	{
		draw->AddCircleFilled(center, arrowRadius * 0.88f, centerGlow, 72);
		draw->AddCircle(center, arrowRadius * 1.04f, accent, 72, 2.0f * uiScale);
		draw->AddCircle(center, arrowRadius * 1.22f, rewind ? IM_COL32(90, 165, 235, 24) : IM_COL32(245, 165, 72, 24), 72, 1.0f * uiScale);
	}

	bool drewTexture = false;
	const std::shared_ptr<Texture> modeTexture = controller.automaticOverlayUseTexture
		? ResolveAutomaticModeTexture(controller, rewind)
		: nullptr;
	if (modeTexture && modeTexture->GetSrvGpuHandle().ptr != 0)
	{
		const float textureScale = std::clamp(controller.automaticOverlayTextureScale, 0.50f, 2.0f);
		const float imageExtent = arrowRadius * 1.85f * textureScale;
		const float opacity = std::clamp(
			controller.automaticOverlayTextureOpacity * (0.88f + pulse * 0.12f) + (presentationBoost * 0.08f),
			0.0f, 1.0f);
		const int alpha = static_cast<int>(std::lround(opacity * 255.0f));
		ImVec2 corners[4];
		BuildRotatedQuad(center, imageExtent, imageExtent, rotationDegrees, corners);
		draw->AddImageQuad(
			(ImTextureID)modeTexture->GetSrvGpuHandle().ptr,
			corners[0], corners[1], corners[2], corners[3],
			ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f), ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f),
			IM_COL32(255, 255, 255, std::clamp(alpha, 0, 255)));
		drewTexture = true;
	}

	if (!drewTexture && !shaderActive)
	{
		const float headDegrees = rotationDegrees;
		DrawCircularArrow(draw, center, arrowRadius * 1.05f, arrowThickness * 0.82f, headDegrees - (rewind ? -36.0f : 36.0f), !rewind, arrowSecondary);
		DrawCircularArrow(draw, center, arrowRadius, arrowThickness, headDegrees, !rewind, arrowPrimary);
	}

	const char* title = rewind ? "AUTO REWIND" : "AUTO FAST FORWARD";
	const char* hint = rewind
		? "PLAYER CONTROL ACTIVE   1: STOP   2: SWITCH   E: MANUAL DIAL"
		: "PLAYER CONTROL ACTIVE   2: STOP   1: SWITCH   E: MANUAL DIAL";
	const ImVec2 titleSize = ImGui::CalcTextSize(title);
	const ImVec2 hintSize = ImGui::CalcTextSize(hint);
	const float titleY = viewport.y + 28.0f * uiScale;
	draw->AddText(ImVec2(viewport.x + viewport.width * 0.5f - titleSize.x * 0.5f + 2.0f, titleY + 2.0f), IM_COL32(0, 0, 0, 190), title);
	draw->AddText(ImVec2(viewport.x + viewport.width * 0.5f - titleSize.x * 0.5f, titleY), edge, title);
	draw->AddText(ImVec2(viewport.x + viewport.width * 0.5f - hintSize.x * 0.5f, titleY + 24.0f * uiScale), IM_COL32(230, 238, 246, 225), hint);

	const float badgeW = 300.0f * uiScale;
	const float badgeH = 78.0f * uiScale;
	const ImVec2 badgeMin(viewport.x + viewport.width * 0.5f - badgeW * 0.5f, viewport.y + viewport.height - 118.0f * uiScale);
	const ImVec2 badgeMax(badgeMin.x + badgeW, badgeMin.y + badgeH);
	draw->AddRectFilled(badgeMin, badgeMax, IM_COL32(5, 10, 18, 214), 12.0f * uiScale);
	draw->AddRect(badgeMin, badgeMax, edge, 12.0f * uiScale, 0, 2.0f * uiScale);

	char speedText[96]{};
	if (rewind)
		std::snprintf(speedText, sizeof(speedText), "REWIND x%.2f", controller.automaticRewindPlaybackSpeed);
	else
		std::snprintf(speedText, sizeof(speedText), "FORWARD x%.2f", controller.automaticFastForwardScale);
	const ImVec2 speedSize = ImGui::CalcTextSize(speedText);
	draw->AddText(ImVec2((badgeMin.x + badgeMax.x - speedSize.x) * 0.5f, badgeMin.y + 11.0f * uiScale), edge, speedText);

	const float gaugeRatio = controller.gaugeMax > 0.0001f
		? std::clamp(controller.runtimeGauge / controller.gaugeMax, 0.0f, 1.0f)
		: 0.0f;
	const ImVec2 gaugeMin(badgeMin.x + 18.0f * uiScale, badgeMax.y - 22.0f * uiScale);
	const ImVec2 gaugeMax(badgeMax.x - 18.0f * uiScale, badgeMax.y - 10.0f * uiScale);
	draw->AddRectFilled(gaugeMin, gaugeMax, IM_COL32(12, 18, 26, 245), 5.0f * uiScale);
	draw->AddRectFilled(gaugeMin, ImVec2(gaugeMin.x + (gaugeMax.x - gaugeMin.x) * gaugeRatio, gaugeMax.y), edge, 5.0f * uiScale);

	if (!shaderActive && controller.runtimeAutomaticPresentationRemaining > 0.0001f)
	{
		const float duration = std::max(0.0001f, controller.automaticModePresentationSeconds);
		const float t = std::clamp(controller.runtimeAutomaticPresentationRemaining / duration, 0.0f, 1.0f);
		draw->AddRectFilled(min, max, rewind
			? IM_COL32(50, 145, 255, static_cast<int>((52.0f + presentationBoost * 8.0f) * t))
			: IM_COL32(255, 145, 35, static_cast<int>((52.0f + presentationBoost * 8.0f) * t)));
	}
	draw->PopClipRect();
}

std::shared_ptr<Texture> ECS::sys_TimeControl::ResolveOptionalTexture(
	const std::string& requestedPath,
	std::shared_ptr<Texture>& texture,
	std::string& loadedPath) const
{
	if (requestedPath.empty())
	{
		texture.reset();
		loadedPath.clear();
		return {};
	}

	if (texture && loadedPath == requestedPath && texture->GetSrvGpuHandle().ptr != 0)
		return texture;

	loadedPath = requestedPath;
	texture.reset();
	try
	{
		std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(requestedPath);
		if (path.is_relative())
		{
			const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
			if (!projectRoot.empty()) path = projectRoot / path;
		}
		texture = AssetsDX12::Instance().LoadTexture(path.lexically_normal());
	}
	catch (...)
	{
		texture.reset();
	}

	if (!texture || texture->GetSrvGpuHandle().ptr == 0)
	{
		texture.reset();
		return {};
	}
	return texture;
}

std::shared_ptr<Texture> ECS::sys_TimeControl::ResolveAutomaticModeTexture(
	const cmp_TimeController& controller,
	bool rewind) const
{
	const std::string& requestedPath = rewind
		? controller.automaticRewindOverlayTexturePath
		: controller.automaticFastForwardOverlayTexturePath;
	std::shared_ptr<Texture>& texture = rewind
		? m_automaticRewindTexture
		: m_automaticFastForwardTexture;
	std::string& loadedPath = rewind
		? m_loadedAutomaticRewindTexturePath
		: m_loadedAutomaticFastForwardTexturePath;

	return ResolveOptionalTexture(requestedPath, texture, loadedPath);
}

std::shared_ptr<Texture> ECS::sys_TimeControl::ResolveDialUiTexture(const cmp_TimeController& controller) const
{
	return ResolveOptionalTexture(controller.dialUiTexturePath, m_dialUiTexture, m_loadedDialUiTexturePath);
}

namespace
{
	// 時間ダイヤル1枚を描く間の共通値。
	struct TimeDialDraw
	{
		ImDrawList* draw = nullptr;
		ImVec2 center{};
		float radius = 0.0f;
		float uiScale = 1.0f;
		ImU32 knobColor = 0;
	};

	// 時間操作中もPlayerの日向ダメージは実時間で進む。
	// ダイヤルの暗幕で既存の赤い危険UIが見えづらくならないよう、Player状態を直接読んで最前面に出す。
	struct TimeDialPlayerState
	{
		const cmp_Player* player = nullptr;
		float disappearanceGauge = 0.0f;
		bool gameOver = false;
		bool takingSunDamage = false;
	};

	TimeDialPlayerState ResolveTimeDialPlayerState(ECS::World& world)
	{
		TimeDialPlayerState state{};
		world.ViewAll<cmp_Player>([&](ECS::Entity, cmp_Player& player)
			{
				if (!state.player) state.player = &player;
			});
		if (!state.player) return state;
		const bool debugInvincible = GameSharedState::IsDebugPlayerInvincible();
		state.disappearanceGauge = std::clamp(state.player->m_disappearanceGauge, 0.0f, 1.0f);
		state.gameOver = state.player->m_gameOver && !debugInvincible;
		state.takingSunDamage = !state.player->m_shadow && !state.gameOver && !debugInvincible;
		return state;
	}

	// 文字盤: 画像 (無ければ円で代用)・巻き戻し/停止/早送りの弧・目盛り。
	void DrawTimeDialFace(const TimeDialDraw& d, const ECS::cmp_TimeController& controller, const Texture* dialTexture)
	{
		if (dialTexture && dialTexture->GetSrvGpuHandle().ptr != 0)
		{
			const float imageRadius = d.radius * 1.46f * controller.dialUiTextureScale;
			const int alpha = static_cast<int>(std::lround(controller.dialUiTextureOpacity * 255.0f));
			d.draw->AddImage(
				(ImTextureID)dialTexture->GetSrvGpuHandle().ptr,
				ImVec2(d.center.x - imageRadius, d.center.y - imageRadius),
				ImVec2(d.center.x + imageRadius, d.center.y + imageRadius),
				ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
				IM_COL32(255, 255, 255, std::clamp(alpha, 0, 255)));
		}
		else
		{
			// Asset未配置/ロード失敗時も操作不能にしないフォールバック。
			d.draw->AddCircleFilled(d.center, d.radius * 1.16f, IM_COL32(10, 16, 28, 235), 96);
			d.draw->AddCircle(d.center, d.radius * 1.16f, IM_COL32(130, 160, 200, 185), 96, 2.0f * d.uiScale);
			d.draw->AddCircle(d.center, d.radius, IM_COL32(55, 77, 105, 255), 96, 3.0f * d.uiScale);
		}

		constexpr float kDegToRad = 0.01745329251994329577f;
		const auto drawArc = [&](float fromDeg, float toDeg, ImU32 color)
		{
			d.draw->PathClear();
			d.draw->PathArcTo(d.center, d.radius * 0.91f, (fromDeg - 90.0f) * kDegToRad, (toDeg - 90.0f) * kDegToRad, 56);
			d.draw->PathStroke(color, 0, 5.0f * d.uiScale);
		};
		drawArc(-controller.dialMaxAngleDegrees, -controller.dialDeadZoneDegrees, IM_COL32(72, 151, 255, 255));
		drawArc(-controller.dialDeadZoneDegrees, controller.dialDeadZoneDegrees, IM_COL32(225, 232, 242, 255));
		drawArc(controller.dialDeadZoneDegrees, controller.dialMaxAngleDegrees, IM_COL32(255, 178, 74, 255));

		constexpr int kTickCount = 20;
		for (int i = 0; i <= kTickCount; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(kTickCount);
			const float deg = -controller.dialMaxAngleDegrees + controller.dialMaxAngleDegrees * 2.0f * t;
			const bool major = (i % 5) == 0;
			const ImVec2 a = DialPoint(d.center, d.radius * (major ? 0.78f : 0.83f), deg);
			const ImVec2 b = DialPoint(d.center, d.radius * 0.88f, deg);
			d.draw->AddLine(a, b, IM_COL32(168, 186, 210, major ? 220 : 125), (major ? 2.0f : 1.0f) * d.uiScale);
		}
	}

	// 針とつまみ。掴んでいる間は、発光リング・拡大・太い針・"GRABBED" で押下状態を明示する。
	void DrawTimeDialKnob(const TimeDialDraw& d, const ECS::cmp_TimeController& controller)
	{
		const ImVec2 knobEnd = DialPoint(d.center, d.radius * 0.72f, controller.runtimeDialAngleDegrees);
		const bool grabbed = controller.runtimeDialDragging;
		const float s = d.uiScale;
		if (grabbed)
		{
			d.draw->AddCircleFilled(knobEnd, 28.0f * s, IM_COL32(255, 255, 255, 24), 48);
			d.draw->AddCircle(knobEnd, 23.0f * s, d.knobColor, 48, 3.0f * s);
			d.draw->AddCircle(knobEnd, 18.0f * s, IM_COL32(255, 255, 255, 205), 48, 2.0f * s);
		}
		d.draw->AddLine(d.center, knobEnd, IM_COL32(0, 0, 0, 170), (grabbed ? 14.0f : 10.0f) * s);
		d.draw->AddLine(d.center, knobEnd, d.knobColor, (grabbed ? 7.0f : 5.0f) * s);
		d.draw->AddCircleFilled(d.center, 12.0f * s, IM_COL32(22, 30, 43, 255), 32);
		d.draw->AddCircle(d.center, 12.0f * s, d.knobColor, 32, 2.0f * s);
		d.draw->AddCircleFilled(knobEnd, (grabbed ? 14.0f : 10.0f) * s, d.knobColor, 32);
		if (!grabbed) return;

		d.draw->AddCircleFilled(knobEnd, 4.0f * s, IM_COL32(255, 255, 255, 255), 24);
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		d.draw->AddCircle(mouse, 13.0f * s, d.knobColor, 32, 2.0f * s);
		d.draw->AddCircle(mouse, 18.0f * s, IM_COL32(255, 255, 255, 115), 32, 1.0f * s);

		const char* grabbedText = "GRABBED";
		const ImVec2 textSize = ImGui::CalcTextSize(grabbedText);
		const ImVec2 textPos(knobEnd.x - textSize.x * 0.5f, knobEnd.y - 42.0f * s);
		const ImVec2 pad(7.0f * s, 4.0f * s);
		const ImVec2 boxMin(textPos.x - pad.x, textPos.y - pad.y);
		const ImVec2 boxMax(textPos.x + textSize.x + pad.x, textPos.y + textSize.y + pad.y);
		d.draw->AddRectFilled(boxMin, boxMax, IM_COL32(8, 13, 22, 220), 6.0f * s);
		d.draw->AddRect(boxMin, boxMax, d.knobColor, 6.0f * s, 0, 1.5f * s);
		d.draw->AddText(textPos, IM_COL32(255, 255, 255, 255), grabbedText);
	}

	void KeyLabel(int virtualKey, char* buffer, size_t size)
	{
		if (virtualKey >= 32 && virtualKey <= 126) std::snprintf(buffer, size, "%c", static_cast<char>(virtualKey));
		else std::snprintf(buffer, size, "VK %d", virtualKey);
	}

	void AddCenteredText(ImDrawList* draw, float centerX, float y, ImU32 color, const char* text)
	{
		const ImVec2 size = ImGui::CalcTextSize(text);
		draw->AddText(ImVec2(centerX - size.x * 0.5f, y), color, text);
	}

	// 速度の表示・操作説明・左右のラベル・時間ゲージ。
	void DrawTimeDialTexts(const TimeDialDraw& d, const ECS::cmp_TimeController& controller)
	{
		char status[96]{};
		if (controller.runtimeDialNormalized < -0.0001f)
			std::snprintf(status, sizeof(status), "REWIND  x%.2f   SUN %.2f h/s", controller.runtimeDialRewindPlaybackSpeed, GamePauseState::GetTimeOfDayManipulationRate());
		else if (controller.runtimeDialNormalized > 0.0001f)
			std::snprintf(status, sizeof(status), "FORWARD x%.2f   SUN +%.2f h/s", GamePauseState::GetFastForwardScale(), GamePauseState::GetTimeOfDayManipulationRate());
		else
			std::snprintf(status, sizeof(status), "PAUSE   SUN 0.00 h/s");
		AddCenteredText(d.draw, d.center.x, d.center.y + d.radius * 1.30f, IM_COL32(235, 240, 248, 255), status);

		char hint[128]{};
		if (controller.runtimeDialDragging)
		{
			std::snprintf(hint, sizeof(hint), "DRAGGING : ROTATE    RELEASE : LET GO");
		}
		else
		{
			char rewindLabel[16]{};
			char fastForwardLabel[16]{};
			char toggleLabel[16]{};
			KeyLabel(controller.automaticRewindKey, rewindLabel, sizeof(rewindLabel));
			KeyLabel(controller.automaticFastForwardKey, fastForwardLabel, sizeof(fastForwardLabel));
			KeyLabel(controller.dialToggleKey, toggleLabel, sizeof(toggleLabel));
			std::snprintf(hint, sizeof(hint), "LEFT DRAG : GRAB    %s:AUTO REWIND  %s:AUTO FAST    %s:CLOSE",
				rewindLabel, fastForwardLabel, toggleLabel);
		}
		AddCenteredText(d.draw, d.center.x, d.center.y + d.radius * 1.48f, IM_COL32(166, 182, 204, 255), hint);
		d.draw->AddText(ImVec2(d.center.x - d.radius * 1.42f, d.center.y - 7.0f * d.uiScale), IM_COL32(96, 170, 255, 255), "REWIND");
		d.draw->AddText(ImVec2(d.center.x + d.radius * 0.94f, d.center.y - 7.0f * d.uiScale), IM_COL32(255, 184, 78, 255), "FORWARD");

		const float gaugeT = controller.gaugeMax > 0.0001f ? std::clamp(controller.runtimeGauge / controller.gaugeMax, 0.0f, 1.0f) : 0.0f;
		const float barW = d.radius * 2.05f;
		const ImVec2 barMin(d.center.x - barW * 0.5f, d.center.y - d.radius * 1.42f);
		const ImVec2 barMax(d.center.x + barW * 0.5f, barMin.y + 8.0f * d.uiScale);
		d.draw->AddRectFilled(barMin, barMax, IM_COL32(22, 31, 45, 240), 4.0f * d.uiScale);
		d.draw->AddRectFilled(barMin, ImVec2(barMin.x + barW * gaugeT, barMax.y), d.knobColor, 4.0f * d.uiScale);
		d.draw->AddRect(barMin, barMax, IM_COL32(120, 145, 175, 210), 4.0f * d.uiScale, 0, 1.0f * d.uiScale);
	}

	// 画面上部の Player 状態パネル (日向ダメージ中か・消滅ゲージ)。
	void DrawTimeDialPlayerPanel(const TimeDialDraw& d, const TimeDialPlayerState& player, float viewportY, float viewportWidth)
	{
		const float s = d.uiScale;
		const float panelW = std::max(1.0f, std::min(viewportWidth - 36.0f * s, d.radius * 2.35f));
		const ImVec2 panelMin(d.center.x - panelW * 0.5f, viewportY + 18.0f * s);
		const ImVec2 panelMax(panelMin.x + panelW, panelMin.y + 54.0f * s);
		const bool danger = player.takingSunDamage || player.gameOver;
		const ImU32 accent = player.gameOver ? IM_COL32(255, 38, 28, 255)
			: player.takingSunDamage ? IM_COL32(255, 82, 42, 255)
			: IM_COL32(96, 225, 190, 255);
		d.draw->AddRectFilled(panelMin, panelMax, danger ? IM_COL32(42, 7, 5, 232) : IM_COL32(6, 28, 28, 224), 9.0f * s);
		d.draw->AddRect(panelMin, panelMax, accent, 9.0f * s, 0, 2.0f * s);

		const char* damageState = player.gameOver ? "PLAYER DISAPPEARED"
			: player.takingSunDamage ? "SUN DAMAGE ACTIVE"
			: "SAFE : IN SHADOW";
		AddCenteredText(d.draw, d.center.x, panelMin.y + 7.0f * s, accent, damageState);

		const float barW = panelW - 28.0f * s;
		const ImVec2 barMin(panelMin.x + 14.0f * s, panelMax.y - 18.0f * s);
		const ImVec2 barMax(barMin.x + barW, barMin.y + 9.0f * s);
		d.draw->AddRectFilled(barMin, barMax, IM_COL32(10, 13, 18, 245), 4.0f * s);
		d.draw->AddRectFilled(barMin, ImVec2(barMin.x + barW * player.disappearanceGauge, barMax.y), accent, 4.0f * s);
		d.draw->AddRect(barMin, barMax, IM_COL32(210, 220, 232, 165), 4.0f * s, 0, 1.0f * s);

		char damagePercent[64]{};
		std::snprintf(damagePercent, sizeof(damagePercent), "DISAPPEARANCE  %3.0f%%", player.disappearanceGauge * 100.0f);
		AddCenteredText(d.draw, d.center.x, panelMin.y + 26.0f * s, IM_COL32(232, 238, 246, 245), damagePercent);
	}
}

void ECS::sys_TimeControl::DrawTimeDialOverlay(World& world, const cmp_TimeController& controller) const
{
	if (!controller.runtimeDialOpen || !ImGui::GetCurrentContext()) return;
	const TimeDialViewport viewport = ResolveTimeDialViewport();
	if (!viewport.valid || !viewport.drawList) return;

	TimeDialDraw d{};
	d.draw = viewport.drawList;
	d.uiScale = ResolveTimeDialUiScale(viewport);
	d.radius = controller.dialUiRadius * d.uiScale;
	d.center = ResolveTimeDialCenter(controller, viewport);
	d.knobColor = controller.runtimeDialNormalized < -0.0001f ? IM_COL32(84, 169, 255, 255)
		: controller.runtimeDialNormalized > 0.0001f ? IM_COL32(255, 184, 78, 255)
		: IM_COL32(238, 242, 248, 255);
	const ImVec2 clipMin(viewport.x, viewport.y);
	const ImVec2 clipMax(viewport.x + viewport.width, viewport.y + viewport.height);
	d.draw->PushClipRect(clipMin, clipMax, true);

	// Shaderが画面端を暗く落とすため、全面の暗幕は薄くする。
	const bool dialShaderActive = controller.timeWarpEffectEnabled && IsTimeWarpShaderReady();
	d.draw->AddRectFilled(clipMin, clipMax, IM_COL32(4, 7, 13, dialShaderActive ? 62 : 118));

	const TimeDialPlayerState player = ResolveTimeDialPlayerState(world);
	if (player.takingSunDamage || player.gameOver)
	{
		// 日向ダメージ中・消滅時は画面の縁を赤く脈打たせる。
		const float pulse = 0.72f + 0.28f * std::sin(static_cast<float>(ImGui::GetTime()) * 9.0f);
		const int borderAlpha = static_cast<int>(std::lround((player.takingSunDamage ? 205.0f : 245.0f) * pulse));
		d.draw->AddRect(
			ImVec2(clipMin.x + 5.0f * d.uiScale, clipMin.y + 5.0f * d.uiScale),
			ImVec2(clipMax.x - 5.0f * d.uiScale, clipMax.y - 5.0f * d.uiScale),
			IM_COL32(255, 48, 28, std::clamp(borderAlpha, 0, 255)),
			12.0f * d.uiScale, 0, (player.takingSunDamage ? 5.0f : 7.0f) * d.uiScale);
	}

	const std::shared_ptr<Texture> dialTexture = ResolveDialUiTexture(controller);
	DrawTimeDialFace(d, controller, dialTexture.get());
	DrawTimeDialKnob(d, controller);
	DrawTimeDialTexts(d, controller);
	if (player.player) DrawTimeDialPlayerPanel(d, player, viewport.y, viewport.width);
	d.draw->PopClipRect();
}

void ECS::sys_TimeControl::DrawStageGaugeHud(const cmp_TimeController& controller) const
{
	if (!controller.stageGaugeHudEnabled) return;

	// Stageの開始/終了演出中はHUDだけを隠す。System/EntityのUpdateは止めない。
	// GamePauseStateはScene差し替え時に旧Systemの破棄順で一時的に変わる可能性があるため、
	// NodeGraphが直接更新するController側runtimeInputGateAllowedを表示の一次判定にする。
	if (!controller.runtimeInputGateAllowed) return;
	if (SceneManager::Instance().AreGameUpdatesStopped()) return;
	if (SceneManager::Instance().IsSwitching()) return;
	if (!GameSharedState::IsTimeManipulationInputAllowed()) return;

	const TimeDialViewport viewport = ResolveTimeDialViewport();
	if (!viewport.valid || !viewport.drawList) return;

	ImDrawList* draw = viewport.drawList;
	const float configuredGaugeScale = std::clamp(controller.stageGaugeHudScale, 0.35f, 3.0f);
	const float uiScale = ResolveTimeDialUiScale(viewport) * std::max(1.50f, configuredGaugeScale);
	const bool locked = controller.IsGaugeUseLocked();
	const bool holdZero = locked && controller.runtimeGaugeDepletedHoldRemaining > 0.0001f;
	const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * DirectX::XM_2PI * (locked ? 2.1f : 1.2f));
	const float gaugeRatio = controller.gaugeMax > 0.0001f ? std::clamp(controller.runtimeGauge / controller.gaugeMax, 0.0f, 1.0f) : 0.0f;

	const ImVec2 origin(viewport.x + controller.stageGaugeHudOffsetX * uiScale, viewport.y + controller.stageGaugeHudOffsetY * uiScale);
	const float iconSize = 34.0f * uiScale;
	const ImVec2 iconMin(origin.x, origin.y + 2.0f * uiScale);
	const ImVec2 iconMax(iconMin.x + iconSize, iconMin.y + iconSize);

	const float gaugeW = 250.0f * uiScale;
	const float gaugeH = 20.0f * uiScale;
	const ImVec2 gaugeMin(iconMax.x + 10.0f * uiScale, origin.y + 8.0f * uiScale);
	const ImVec2 gaugeMax(gaugeMin.x + gaugeW, gaugeMin.y + gaugeH);
	const float rounding = gaugeH * 0.5f;

	auto iconTex = ResolveOptionalTexture(controller.stageGaugeIconTexturePath, m_stageGaugeIconTexture, m_loadedStageGaugeIconTexturePath);
	if (iconTex && iconTex->GetSrvGpuHandle().ptr != 0)
	{
		draw->AddImage((ImTextureID)iconTex->GetSrvGpuHandle().ptr, iconMin, iconMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
			locked ? IM_COL32(255, 180, 180, 255) : IM_COL32(255, 255, 255, 250));
	}
	else
	{
		draw->AddCircleFilled(ImVec2((iconMin.x + iconMax.x) * 0.5f, (iconMin.y + iconMax.y) * 0.5f), iconSize * 0.42f,
			locked ? IM_COL32(235, 110, 110, 230) : IM_COL32(90, 210, 255, 230), 32);
	}

	// Soft shadow only. No black frame or label panel.
	draw->AddRectFilled(ImVec2(gaugeMin.x + 1.0f * uiScale, gaugeMin.y + 2.0f * uiScale),
		ImVec2(gaugeMax.x + 1.0f * uiScale, gaugeMax.y + 2.0f * uiScale), IM_COL32(0, 0, 0, 38), rounding);

	// faint track
	draw->AddRectFilled(gaugeMin, gaugeMax, IM_COL32(255, 255, 255, locked ? 36 : 28), rounding);

	const float fillW = (gaugeMax.x - gaugeMin.x) * gaugeRatio;
	if (fillW > 0.0f)
	{
		const ImVec2 fillEnd(gaugeMin.x + fillW, gaugeMax.y);
		if (locked)
		{
			const ImU32 left = holdZero ? IM_COL32(255, 72, 72, static_cast<int>(210.0f + pulse * 30.0f)) : IM_COL32(255, 86, 86, 220);
			const ImU32 right = holdZero ? IM_COL32(255, 124, 124, static_cast<int>(235.0f + pulse * 20.0f)) : IM_COL32(255, 110, 110, 228);
			draw->AddRectFilledMultiColor(gaugeMin, fillEnd, left, right, right, left);
		}
		else
		{
			// left red -> middle yellow -> right green; clipping to current value naturally shows remaining gauge state.
			const float midX = gaugeMin.x + fillW * 0.58f;
			draw->AddRectFilledMultiColor(gaugeMin, ImVec2(midX, gaugeMax.y),
				IM_COL32(255, 88, 88, 235), IM_COL32(255, 210, 92, 235), IM_COL32(255, 210, 92, 235), IM_COL32(255, 88, 88, 235));
			draw->AddRectFilledMultiColor(ImVec2(midX, gaugeMin.y), fillEnd,
				IM_COL32(255, 210, 92, 235), IM_COL32(82, 232, 122, 235), IM_COL32(82, 232, 122, 235), IM_COL32(255, 210, 92, 235));
		}
	}

	// subtle gloss only over the gauge itself
	draw->AddRectFilledMultiColor(gaugeMin, ImVec2(gaugeMax.x, gaugeMin.y + gaugeH * 0.45f),
		IM_COL32(255, 255, 255, 54), IM_COL32(255, 255, 255, 54), IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));

	if (locked)
	{
		const ImU32 glow = holdZero
			? IM_COL32(255, 60, 60, static_cast<int>(34.0f + pulse * 36.0f))
			: IM_COL32(255, 90, 90, static_cast<int>(18.0f + pulse * 18.0f));
		draw->AddRectFilled(gaugeMin, gaugeMax, glow, rounding);
	}

	// 残りわずか: 枠が赤く脈打ち、減るほど速くなる。
	const float low = controller.GaugeLowWeight();
	if (low > 0.0001f)
	{
		const float lowPulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * DirectX::XM_2PI * (1.4f + 2.2f * low));
		const int outlineAlpha = static_cast<int>((90.0f + 150.0f * lowPulse) * std::clamp(low * 2.0f, 0.0f, 1.0f));
		draw->AddRect(gaugeMin, gaugeMax, IM_COL32(255, 70, 60, outlineAlpha), rounding, 0, 2.0f * uiScale);
		const char* lowText = "LOW";
		draw->AddText(ImVec2(gaugeMax.x + 8.0f * uiScale, gaugeMin.y + (gaugeH - ImGui::GetFontSize()) * 0.5f),
			IM_COL32(255, 120, 110, outlineAlpha), lowText);
	}

	// 次の操作までの待ち: ゲージの下に細い線が右から縮む。
	if (controller.IsAutomaticCoolingDown() && controller.runtimeAutomaticCooldownTotal > 0.0001f)
	{
		const float left = std::clamp(controller.runtimeAutomaticCooldownRemaining / controller.runtimeAutomaticCooldownTotal, 0.0f, 1.0f);
		const float y = gaugeMax.y + 5.0f * uiScale;
		draw->AddRectFilled(ImVec2(gaugeMin.x, y), ImVec2(gaugeMin.x + gaugeW * left, y + 3.0f * uiScale), IM_COL32(235, 240, 248, 200), 1.5f * uiScale);
	}

	// 押せない時に押した合図。
	if (controller.runtimeGaugeDeniedFlash > 0.002f)
	{
		draw->AddRect(gaugeMin, gaugeMax, IM_COL32(255, 60, 60, static_cast<int>(230.0f * controller.runtimeGaugeDeniedFlash)), rounding, 0, 3.0f * uiScale);
	}
}

void ECS::sys_TimeControl::UpdateGaugeAndMode(World& world, Entity controllerEntity, cmp_TimeController& controller, float unscaledDt)
{
	(void)world;
	(void)controllerEntity;
	controller.Sanitize();

	auto forceNormalMode = [&controller]()
	{
		GameSharedState::SetTimeManipulationInputCaptured(false);
		GameSharedState::SetTimeManipulationActive(false);
		GamePauseState::SetTimeOfDayManipulationRate(0.0f);
		GamePauseState::SetFastForwardScale(controller.fastForwardScale);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	};

	if (controller.IsGaugeUseLocked())
	{
		forceNormalMode();
		if (controller.runtimeGaugeDepletedHoldRemaining > 0.0001f)
		{
			controller.runtimeGauge = 0.0f;
			controller.runtimeGaugeDepletedHoldRemaining = std::max(0.0f, controller.runtimeGaugeDepletedHoldRemaining - unscaledDt);
			controller.runtimeStatus = "時間ゲージ枯渇 / 少し待つと回復開始";
		}
		else
		{
			if (controller.rechargeInNormalTime)
				controller.AddGauge(controller.rechargePerSecond * unscaledDt);
			if (controller.runtimeGauge >= controller.gaugeMax - 0.0001f)
			{
				controller.runtimeGauge = controller.gaugeMax;
				controller.runtimeGaugeDepletedLock = false;
				// 満タンの音は鳴らさない（各ステージの Time.Gauge.Full 受信ノードを無効にしてある）。
				controller.runtimeStatus = "時間ゲージ全回復 / 再び時間操作可能";
			}
			else
			{
				controller.runtimeStatus = "時間ゲージ回復中 / 全回復まで時間操作禁止";
			}
		}
		return;
	}

	if (controller.runtimeAutomaticMode == kAutomaticModeFastForward)
		GamePauseState::SetFastForwardScale(controller.automaticFastForwardScale);
	else if (!controller.runtimeDialOpen)
		GamePauseState::SetFastForwardScale(controller.fastForwardScale);

	const GamePauseState::TimeFlowMode mode = GamePauseState::GetTimeFlowMode();
	float rate = 0.0f;
	switch (mode)
	{
	case GamePauseState::TimeFlowMode::Paused:
		rate = controller.pauseDrainPerSecond;
		break;
	case GamePauseState::TimeFlowMode::FastForward:
		rate = controller.runtimeAutomaticMode == kAutomaticModeFastForward
			? controller.automaticFastForwardDrainPerSecond
			: controller.fastForwardDrainPerSecond;
		break;
	case GamePauseState::TimeFlowMode::Rewind:
		rate = controller.runtimeAutomaticMode == kAutomaticModeRewind
			? controller.automaticRewindDrainPerSecond
			: controller.rewindDrainPerSecond;
		break;
	case GamePauseState::TimeFlowMode::Normal:
	default:
		if (controller.rechargeInNormalTime) controller.AddGauge(controller.rechargePerSecond * unscaledDt);
		break;
	}

	if (controller.runtimeDialOpen &&
		(mode == GamePauseState::TimeFlowMode::FastForward || mode == GamePauseState::TimeFlowMode::Rewind))
	{
		rate *= std::clamp(std::fabs(controller.runtimeDialNormalized), 0.0f, 1.0f);
	}

	if (rate > 0.0f && mode != GamePauseState::TimeFlowMode::Normal)
	{
		controller.AddGauge(-rate * unscaledDt);
		if (controller.runtimeGauge <= 0.0001f && controller.autoReturnToNormalWhenEmpty)
		{
			controller.runtimeGauge = 0.0f;
			controller.runtimeGaugeDepletedLock = controller.gaugeRequireFullRechargeAfterDepletion;
			// 空になった音は Time.Gauge.Empty の受信ノードが出す。
			controller.runtimeGaugeDepletedHoldRemaining = controller.gaugeDepletedHoldSeconds;
			forceNormalMode();
			controller.runtimeStatus = controller.gaugeRequireFullRechargeAfterDepletion
				? "時間ゲージ枯渇 / 全回復まで時間操作をロック"
				: "時間ゲージが空になったため通常時間へ復帰";
		}
	}
}

void ECS::sys_TimeControl::EmitRuntimeSignals(World& world, Entity controllerEntity, cmp_TimeController& controller)
{
	const auto mode = GamePauseState::GetTimeFlowMode();
	const int modeValue = static_cast<int>(mode);
	if (controller.runtimeLastMode != modeValue)
	{
		const char* key = mode == GamePauseState::TimeFlowMode::Paused ? "Time.Mode.Paused.Enter"
			: mode == GamePauseState::TimeFlowMode::FastForward ? "Time.Mode.FastForward.Enter"
			: mode == GamePauseState::TimeFlowMode::Rewind ? "Time.Mode.Rewind.Enter"
			: "Time.Mode.Normal.Enter";
		Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, key, __FILE__, __LINE__);
		controller.runtimeLastMode = modeValue;
	}

	const bool empty = controller.runtimeGauge <= 0.0001f;
	const bool full = controller.runtimeGauge >= controller.gaugeMax - 0.0001f;
	if (empty && !controller.runtimeWasEmpty)
		Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Gauge.Empty", __FILE__, __LINE__);
	if (full && !controller.runtimeWasFull)
		Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Gauge.Full", __FILE__, __LINE__);
	controller.runtimeWasEmpty = empty;
	controller.runtimeWasFull = full;
}

ECS::sys_TimeControl::Snapshot ECS::sys_TimeControl::CaptureSnapshot(World& world, Entity entity, const RecordOptions& options) const
{
	Snapshot s{};
	if (options.transform)
	{
		if (const auto* tr = world.Get<TransformComponent>(entity))
		{
			s.transformValid = true;
			s.position = tr->transform.position;
			s.rotation = tr->transform.rotation;
			s.scale = tr->transform.scale;
			s.matrixMode = tr->transform.matrixMode;
			s.localMatrix = tr->transform.localMatrix;
		}
	}

	if (options.playerRuntime)
	{
		if (const auto* p = world.Get<cmp_Player>(entity))
		{
			auto& d = s.player;
			d.valid = true;
			d.grounded = p->m_grounded; d.hitWall = p->m_hitWall;
			d.groundNormal = p->m_groundNormal; d.wallNormal = p->m_wallNormal;
			d.wallContactTimer = p->m_wallContactTimer; d.verticalVelocity = p->m_verticalVelocity;
			d.lastGroundHitDistance = p->m_lastGroundHitDistance; d.stableGroundYValid = p->m_stableGroundYValid; d.stableGroundY = p->m_stableGroundY;
			d.actionState = static_cast<int>(p->m_actionState); d.lastActionState = static_cast<int>(p->m_lastActionState);
			d.actionStateInitialized = p->m_actionStateInitialized; d.actionStateChanged = p->m_actionStateChanged;
			d.goal = p->m_goal; d.shadow = p->m_shadow; d.disappearanceGauge = p->m_disappearanceGauge; d.gameOver = p->m_gameOver;
			d.shadowHitDistance = p->m_shadowHitDistance; d.shadowBlockedSamples = p->m_shadowBlockedSamples; d.shadowTotalSamples = p->m_shadowTotalSamples;
		}
	}

	if (options.rigidBodyVelocity)
	{
		if (auto* physicsSystem = world.GetSystem<sys_PhysicsCollider>())
		{
			const Physics::BodyId bodyId = physicsSystem->GetBodyId(entity);
			if (bodyId != 0)
			{
				s.linearVelocityValid = true;
				s.linearVelocity = Physics::PhysicsWorld::Instance().GetLinearVelocity(bodyId);
			}
		}
	}

	if (options.gimmickRuntime)
	{
		if (const auto* wall = world.Get<::cmp_MovingWall>(entity))
		{
			auto& d = s.prop;
			d.valid = true;
			d.movingWallValid = true;
			d.movingWallCycleSeconds = wall->m_runtimeCycleSeconds;
			d.movingWallProgress01 = wall->m_runtimeProgress01;
			d.movingWallWaiting = wall->m_runtimeWaiting;
			d.movingWallFinished = wall->m_runtimeFinished;
		}
	}

	if (options.animation)
	{
		if (const auto* renderer = world.Get<cmp_ModelRenderer>(entity))
		{
			if (auto work = renderer->GetModelWorkShared())
			{
				auto& d = s.animation;
				d.valid = true;
				d.animationIndex = work->GetCurrentAnimationIndex();
				d.time = work->GetAnimationTime();
				d.loop = work->IsCurrentAnimationLooping();
			}
		}
	}
	return s;
}

void ECS::sys_TimeControl::RecordTrackedEntities(World& world, const cmp_TimeController& controller, float recordedDeltaSeconds)
{
	const size_t capacity = static_cast<size_t>(std::clamp(controller.historySeconds * controller.historyRecordRateHz, 1.0f, 14400.0f));
	std::unordered_map<Entity, RecordOptions, EntityHash> options;

	// 明示的な対象選択はcmp_TimeRewindableだけ。Playerや全Transformを暗黙登録しない。
	// 動く壁などのギミックだけは、この後のAuto Trackで自動登録する（Controllerの設定でOFFにできる）。
	world.ViewAll<cmp_TimeRewindable>([&](Entity e, cmp_TimeRewindable& rewindable)
		{
			rewindable.Sanitize();
			if (!rewindable.enabled) return;
			if (rewindable.rewindSource != static_cast<int>(cmp_TimeRewindable::RewindSource::RecordedHistory)) return;

			auto& o = options[e];
			o.transform = o.transform || rewindable.recordTransform;
			o.playerRuntime = o.playerRuntime || rewindable.recordPlayerRuntime;
			o.rigidBodyVelocity = o.rigidBodyVelocity || rewindable.recordRigidBodyVelocity;
			o.gimmickRuntime = o.gimmickRuntime || rewindable.recordGimmickRuntime;
			o.animation = o.animation || rewindable.recordAnimation;
		});

	// ギミックは、cmp_TimeRewindableを付け忘れてもそのまま巻き戻る方が事故が少ない。
	// 明示的にcmp_TimeRewindableを付けたEntityは、上のループで作った設定をそのまま使う。
	if (controller.autoTrackEnemiesAndGimmicks)
	{
		world.ViewAll<::cmp_MovingWall>([&](Entity e, ::cmp_MovingWall&)
			{
				if (world.Get<cmp_TimeRewindable>(e)) return;
				auto& o = options[e];
				o.transform = true;
				o.rigidBodyVelocity = true;
				o.animation = true;
				o.gimmickRuntime = true;
			});
	}

	std::unordered_set<Entity, EntityHash> current;
	current.reserve(options.size());
	for (const auto& kv : options)
	{
		if (!world.IsAlive(kv.first)) continue;
		current.insert(kv.first);
		TrackHistory& history = m_history[kv.first];
		history.EnsureCapacity(capacity);
		Snapshot snapshot = CaptureSnapshot(world, kv.first, kv.second);
		snapshot.recordedDeltaSeconds = recordedDeltaSeconds;
		history.Push(std::move(snapshot));
		history.TrimToDuration(controller.historySeconds);
	}

	for (auto it = m_history.begin(); it != m_history.end();)
	{
		if (!world.IsAlive(it->first) || current.find(it->first) == current.end()) it = m_history.erase(it);
		else ++it;
	}
}

Math::Matrix ECS::sys_TimeControl::BuildFreshWorldMatrix(World& world, Entity entity, const TransformComponent& transform, int depth)
{
	(void)entity;
	if (depth > 64) return transform.world;
	Math::Matrix parentWorld = Math::Matrix::Identity;
	if (transform.hasParent && transform.parent.IsValid() && world.IsAlive(transform.parent))
	{
		if (const auto* parent = world.Get<TransformComponent>(transform.parent))
			parentWorld = BuildFreshWorldMatrix(world, transform.parent, *parent, depth + 1);
	}
	return transform.transform.GetLocalMatrixSM() * parentWorld;
}

void ECS::sys_TimeControl::ApplyPlayerSnapshot(cmp_Player& p, const PlayerSnapshot& d)
{
	if (!d.valid) return;
	p.m_grounded = d.grounded; p.m_hitWall = d.hitWall;
	p.m_groundNormal = d.groundNormal; p.m_wallNormal = d.wallNormal;
	p.m_wallContactTimer = d.wallContactTimer; p.m_verticalVelocity = d.verticalVelocity;
	p.m_lastGroundHitDistance = d.lastGroundHitDistance; p.m_stableGroundYValid = d.stableGroundYValid; p.m_stableGroundY = d.stableGroundY;
	p.m_actionState = static_cast<PlayerActionState>(std::clamp(d.actionState, 0, 2));
	p.m_lastActionState = static_cast<PlayerActionState>(std::clamp(d.lastActionState, 0, 2));
	p.m_actionStateInitialized = d.actionStateInitialized; p.m_actionStateChanged = d.actionStateChanged;
	// ゴールは巻き戻さない。巻き戻しでゴールに触れた直後、次の履歴で m_goal=false に戻され、
	// 巻き戻し中はいつまでもクリアにならなかった。一度ゴールしたら履歴で取り消さない。
	p.m_goal = p.m_goal || d.goal;
	// つまみUI中は「過去に記録した影状態」ではなく、現在の太陽方向で判定する。
	// 消失ゲージ/gameOverも履歴から毎step上書きしないため、時間操作中の日向リスクが継続する。
	if (!GameSharedState::IsTimeManipulationActive())
	{
		p.m_shadow = d.shadow;
		if (GameSharedState::IsDebugPlayerInvincible())
		{
			p.m_disappearanceGauge = 0.0f;
			p.m_gameOver = false;
		}
		else
		{
			p.m_disappearanceGauge = d.disappearanceGauge;
			p.m_gameOver = d.gameOver;
		}
		p.m_shadowHitDistance = d.shadowHitDistance; p.m_shadowBlockedSamples = d.shadowBlockedSamples; p.m_shadowTotalSamples = d.shadowTotalSamples;
	}
}

void ECS::sys_TimeControl::ApplyPropSnapshot(World& world, Entity entity, const PropSnapshot& d)
{
	if (!d.valid) return;

	if (d.movingWallValid)
	{
		if (auto* wall = world.Get<::cmp_MovingWall>(entity))
		{
			// Transformは別途書き戻されるので、ここでは往復の位相だけ戻す。
			// これが無いと、通常時間へ復帰した瞬間に壁が現在位相の位置へ飛ぶ。
			wall->m_runtimeCycleSeconds = d.movingWallCycleSeconds;
			wall->m_runtimeProgress01 = d.movingWallProgress01;
			wall->m_runtimeWaiting = d.movingWallWaiting;
			wall->m_runtimeFinished = d.movingWallFinished;
			wall->m_runtimeStatus = "巻き戻し中";
		}
	}
}

void ECS::sys_TimeControl::ApplyAnimationSnapshot(World& world, Entity entity, const AnimationSnapshot& d)
{
	if (!d.valid || d.animationIndex < 0) return;

	auto* renderer = world.Get<cmp_ModelRenderer>(entity);
	if (!renderer) return;

	auto work = renderer->GetModelWorkShared();
	if (!work) return;

	// PlayAnimationは再生位置を直接指定できるので、記録した時刻へそのまま巻き戻せる。
	// dt=0でもModelWork::Updateがこの時刻のポーズを組み直すため、逆再生として見える。
	if (work->GetCurrentAnimationIndex() == d.animationIndex &&
		std::fabs(work->GetAnimationTime() - d.time) < 1.0e-5f)
	{
		return;
	}
	work->PlayAnimation(d.animationIndex, d.loop, d.time);
}

void ECS::sys_TimeControl::BeginRewindSession(World& world, bool skipPlayerEntities)
{
	m_presetRewindStates.clear();

	world.ViewAll<cmp_TimeRewindable>([&](Entity entity, cmp_TimeRewindable& rewindable)
		{
			rewindable.Sanitize();
			if (!rewindable.enabled) return;
			if (skipPlayerEntities && world.Get<cmp_Player>(entity)) return;
			if (rewindable.rewindSource != static_cast<int>(cmp_TimeRewindable::RewindSource::PresetMotion)) return;
			if (!rewindable.presetAffectPosition && !rewindable.presetAffectRotation && !rewindable.presetAffectScale) return;

			RecordOptions options{};
			options.transform = true;
			Snapshot startSnapshot = CaptureSnapshot(world, entity, options);
			if (!startSnapshot.transformValid) return;

			PresetRewindState state{};
			state.start = startSnapshot;
			state.target = BuildPresetTargetSnapshot(startSnapshot, rewindable);
			state.elapsedSeconds = 0.0f;
			state.durationSeconds = rewindable.presetDurationSeconds;
			state.easeMode = rewindable.presetEase;
			state.zeroRigidBodyVelocity = rewindable.presetZeroRigidBodyVelocity;
			state.finished = false;
			m_presetRewindStates[entity] = state;
		});
}

void ECS::sys_TimeControl::EndRewindSession()
{
	m_presetRewindStates.clear();
	m_rewindSessionActive = false;
}

ECS::sys_TimeControl::Snapshot ECS::sys_TimeControl::BuildPresetTargetSnapshot(
	const Snapshot& start,
	const cmp_TimeRewindable& rewindable) const
{
	Snapshot target = start;
	target.player = PlayerSnapshot{};
	target.matrixMode = false;
	target.localMatrix = Math::Matrix::Identity;

	const Math::Vector3 configuredPosition{
		rewindable.presetPosition.x,
		rewindable.presetPosition.y,
		rewindable.presetPosition.z };
	const Math::Vector3 configuredRotation{
		DirectX::XMConvertToRadians(rewindable.presetRotationDegrees.x),
		DirectX::XMConvertToRadians(rewindable.presetRotationDegrees.y),
		DirectX::XMConvertToRadians(rewindable.presetRotationDegrees.z) };
	const Math::Vector3 configuredScale{
		rewindable.presetScale.x,
		rewindable.presetScale.y,
		rewindable.presetScale.z };

	if (rewindable.presetAffectPosition)
	{
		target.position = rewindable.presetRelativeToRewindStart
			? start.position + configuredPosition
			: configuredPosition;
	}
	if (rewindable.presetAffectRotation)
	{
		target.rotation = rewindable.presetRelativeToRewindStart
			? start.rotation + configuredRotation
			: configuredRotation;
	}
	if (rewindable.presetAffectScale)
	{
		target.scale = rewindable.presetRelativeToRewindStart
			? Math::Vector3(
				start.scale.x * configuredScale.x,
				start.scale.y * configuredScale.y,
				start.scale.z * configuredScale.z)
			: configuredScale;
	}

	target.linearVelocityValid = rewindable.presetZeroRigidBodyVelocity;
	target.linearVelocity = DirectX::XMFLOAT3{ 0.0f, 0.0f, 0.0f };
	return target;
}

float ECS::sys_TimeControl::ApplyPresetEase(float t, int easeMode)
{
	t = std::clamp(std::isfinite(t) ? t : 0.0f, 0.0f, 1.0f);
	switch (std::clamp(easeMode, 0, 2))
	{
	case static_cast<int>(cmp_TimeRewindable::PresetEase::SmoothStep):
		return t * t * (3.0f - 2.0f * t);
	case static_cast<int>(cmp_TimeRewindable::PresetEase::Sine):
		return 0.5f - 0.5f * std::cos(DirectX::XM_PI * t);
	case static_cast<int>(cmp_TimeRewindable::PresetEase::Linear):
	default:
		return t;
	}
}

ECS::sys_TimeControl::Snapshot ECS::sys_TimeControl::InterpolatePresetSnapshot(
	const PresetRewindState& state,
	float normalizedTime)
{
	const float t = ApplyPresetEase(normalizedTime, state.easeMode);
	const auto lerp = [t](float a, float b) { return a + (b - a) * t; };
	const auto lerpAngle = [t](float a, float b)
		{
			const float delta = std::remainder(b - a, DirectX::XM_2PI);
			return a + delta * t;
		};

	Snapshot out{};
	out.transformValid = state.start.transformValid && state.target.transformValid;
	out.position = Math::Vector3(
		lerp(state.start.position.x, state.target.position.x),
		lerp(state.start.position.y, state.target.position.y),
		lerp(state.start.position.z, state.target.position.z));
	out.rotation = Math::Vector3(
		lerpAngle(state.start.rotation.x, state.target.rotation.x),
		lerpAngle(state.start.rotation.y, state.target.rotation.y),
		lerpAngle(state.start.rotation.z, state.target.rotation.z));
	out.scale = Math::Vector3(
		lerp(state.start.scale.x, state.target.scale.x),
		lerp(state.start.scale.y, state.target.scale.y),
		lerp(state.start.scale.z, state.target.scale.z));
	out.matrixMode = false;
	out.localMatrix = Math::Matrix::Identity;
	out.linearVelocityValid = state.zeroRigidBodyVelocity;
	out.linearVelocity = DirectX::XMFLOAT3{ 0.0f, 0.0f, 0.0f };
	return out;
}

float ECS::sys_TimeControl::ResolveNextRewindStepSeconds(float fallbackSeconds) const
{
	fallbackSeconds = std::clamp(
		std::isfinite(fallbackSeconds) ? fallbackSeconds : (1.0f / 60.0f),
		0.0001f,
		2.0f);

	for (const auto& kv : m_history)
	{
		Snapshot latest{};
		if (!kv.second.PeekLatest(latest)) continue;
		if (!std::isfinite(latest.recordedDeltaSeconds) || latest.recordedDeltaSeconds <= 0.0f) continue;
		return std::clamp(latest.recordedDeltaSeconds, 0.0001f, 2.0f);
	}
	return fallbackSeconds;
}

bool ECS::sys_TimeControl::ApplyRewindStep(World& world, float stepSeconds)
{
	struct Applied { Entity entity{}; Snapshot snapshot{}; };
	std::vector<Applied> applied;
	applied.reserve(m_history.size() + m_presetRewindStates.size());

	for (auto it = m_history.begin(); it != m_history.end();)
	{
		if (!world.IsAlive(it->first)) { it = m_history.erase(it); continue; }
		Snapshot snapshot{};
		if (it->second.PopLatest(snapshot))
		{
			applied.push_back(Applied{ it->first, snapshot });
		}
		++it;
	}

	const float safeStep = std::clamp(std::isfinite(stepSeconds) ? stepSeconds : 0.0f, 0.0f, 1.0f);
	for (auto it = m_presetRewindStates.begin(); it != m_presetRewindStates.end();)
	{
		if (!world.IsAlive(it->first))
		{
			it = m_presetRewindStates.erase(it);
			continue;
		}

		PresetRewindState& state = it->second;
		if (!state.finished)
		{
			state.elapsedSeconds = std::min(state.durationSeconds, state.elapsedSeconds + safeStep);
			const float normalized = state.durationSeconds > 0.0001f
				? state.elapsedSeconds / state.durationSeconds
				: 1.0f;
			applied.push_back(Applied{ it->first, InterpolatePresetSnapshot(state, normalized) });
			state.finished = normalized >= 0.999999f;
		}
		++it;
	}

	if (applied.empty()) return false;

	for (auto& item : applied)
	{
		if (item.snapshot.transformValid)
		{
			if (auto* tr = world.Get<TransformComponent>(item.entity))
			{
				tr->transform.position = item.snapshot.position;
				tr->transform.rotation = item.snapshot.rotation;
				tr->transform.scale = item.snapshot.scale;
				tr->transform.matrixMode = item.snapshot.matrixMode;
				tr->transform.localMatrix = item.snapshot.localMatrix;
				tr->transform.MarkDirty();
				tr->dirty = true;
			}
		}
		if (item.snapshot.player.valid)
		{
			if (auto* player = world.Get<cmp_Player>(item.entity)) ApplyPlayerSnapshot(*player, item.snapshot.player);
		}
		ApplyPropSnapshot(world, item.entity, item.snapshot.prop);
		ApplyAnimationSnapshot(world, item.entity, item.snapshot.animation);
	}

	auto* physicsSystem = world.GetSystem<sys_PhysicsCollider>();
	bool physicsTouched = false;
	for (auto& item : applied)
	{
		if (!item.snapshot.transformValid) continue;
		if (auto* tr = world.Get<TransformComponent>(item.entity))
		{
			tr->world = BuildFreshWorldMatrix(world, item.entity, *tr);
			tr->prevWorld = tr->world;
			tr->hasPrevWorld = true;
			tr->dirty = false;
			if (physicsSystem)
			{
				const DirectX::XMFLOAT3* velocity = item.snapshot.linearVelocityValid ? &item.snapshot.linearVelocity : nullptr;
				physicsTouched = physicsSystem->ApplyRewindTransform(item.entity, tr->world, velocity) || physicsTouched;
			}
		}
	}

	if (physicsTouched)
		Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(true);
	return true;
}

namespace
{
	// 時間操作をしていない状態 (通常時間・入力を取らない) へグローバル状態を戻す。
	void ResetTimeFlowToNormal()
	{
		GamePauseState::SetTimeOfDayManipulationRate(0.0f);
		GameSharedState::SetTimeManipulationInputCaptured(false);
		GameSharedState::SetTimeManipulationActive(false);
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
	}

	float UnscaledFrameSeconds()
	{
		return std::clamp(DELTA_TIME, 0.0f, 0.1f);
	}
}

void ECS::sys_TimeControl::PreUpdate(World& world, float dt)
{
	(void)dt;
	const SessionBoundary boundary = ObserveSessionBoundary();

	ActiveController active = FindController(world);
	if (!active.component)
	{
		RestoreNightShadowVisibility();
		ResetTimeFlowToNormal();
		GameSharedState::SetTimeManipulationInputAllowed(true);
		m_wasSimulationRunning = false;
		m_activeControllerEntity = {};
		ClearHistory();
		UpdateTimeAudio(nullptr, UnscaledFrameSeconds(), false);
		return;
	}

	cmp_TimeController& controller = *active.component;
	controller.Sanitize();
	GamePauseState::SetFastForwardScale(controller.runtimeAutomaticMode == kAutomaticModeFastForward
		? controller.automaticFastForwardScale
		: controller.fastForwardScale);

	if (!EditorRuntimeState::ShouldRunGameSimulation())
	{
		StopForEditorMode(world, active.entity, controller);
		return;
	}

	SyncPlaySession(active.entity, controller, boundary);

	// runtimeInputGateAllowedをこのSceneの正とする。
	// 旧Sceneのsys_TimeControl破棄が新Scene初期化より後になっても、次のPreUpdateで
	// グローバルGateを必ず現在StageのNodeGraph状態へ戻し、演出中の入力/UI復活を防ぐ。
	if (GameSharedState::IsTimeManipulationInputAllowed() != controller.runtimeInputGateAllowed)
		GameSharedState::SetTimeManipulationInputAllowed(controller.runtimeInputGateAllowed);

	ApplyPendingTimeMode(world, active.entity, controller);
	if (StopForGoalIfReached(world, active.entity, controller)) return;

	UpdateTimeDialInput(world, active.entity, controller);
	const float unscaledDt = UnscaledFrameSeconds();
	UpdateTimeAudio(&controller, unscaledDt, true);
	if (controller.runtimeAutomaticPresentationRemaining > 0.0f)
		controller.runtimeAutomaticPresentationRemaining = std::max(0.0f, controller.runtimeAutomaticPresentationRemaining - unscaledDt);
	// 待ちと拒否の合図は実時間で減らす。時間停止・巻き戻し中でも止まらない。
	controller.runtimeAutomaticCooldownRemaining = std::max(0.0f, controller.runtimeAutomaticCooldownRemaining - unscaledDt);
	controller.runtimeGaugeDeniedFlash = std::max(0.0f, controller.runtimeGaugeDeniedFlash - unscaledDt / 0.35f);

	const bool gameplayEnabled = GameSharedState::IsTimeManipulationInputAllowed();
	UpdateNightDangerSignals(world, active.entity, controller, unscaledDt, gameplayEnabled);
	if (!gameplayEnabled)
	{
		// Run Only This Entity中でもsys_TimeControl自体はPreUpdateされる。
		// 演出中はゲージ更新・巻き戻し処理・時間入力と夜の致死カウントを止める。
		m_rewindAccumulator = 0.0f;
		m_rewindHistoryEmptySignaled = false;
		EmitRuntimeSignals(world, active.entity, controller);
		return;
	}

	UpdateGaugeAndMode(world, active.entity, controller, unscaledDt);
	if (controller.runtimeAutomaticMode != kAutomaticModeNone
		&& controller.runtimeGauge <= 0.0001f
		&& controller.autoReturnToNormalWhenEmpty
		&& AutomaticDrainRate(controller, controller.runtimeAutomaticMode) > 0.0001f)
	{
		StopAutomaticMode(world, active.entity, controller, "時間ゲージが空 / 自動時間操作を終了");
	}
	UpdateGaugeLowTick(controller, unscaledDt);
	if (controller.runtimeDialOpen && controller.runtimeGauge <= 0.0001f && controller.dialCloseWhenGaugeEmpty)
		CloseTimeDial(world, active.entity, controller, "時間ゲージが空 / 時間操作UIを閉じて通常時間へ復帰");

	UpdateRewindPlayback(world, active.entity, controller, unscaledDt);
	EmitRuntimeSignals(world, active.entity, controller);
}

// Scene の読み直しと Checkpoint の切り替わりを検出する。どちらも時間履歴の境界になる。
ECS::sys_TimeControl::SessionBoundary ECS::sys_TimeControl::ObserveSessionBoundary()
{
	SessionBoundary boundary{};
	const uint64_t sceneChangeSerial = SceneManager::Instance().GetSceneChangeSerial();
	boundary.sceneContentReloaded = m_hasObservedSceneChangeSerial && sceneChangeSerial != m_observedSceneChangeSerial;
	m_observedSceneChangeSerial = sceneChangeSerial;
	m_hasObservedSceneChangeSerial = true;

	CheckpointRuntime::ActiveCheckpointInfo checkpointInfo{};
	boundary.checkpointActive = CheckpointRuntime::GetActiveCheckpoint(checkpointInfo);
	const uint64_t checkpointRevision = boundary.checkpointActive ? checkpointInfo.revision : 0ull;
	boundary.checkpointChanged = m_hasObservedCheckpointState
		&& (boundary.checkpointActive != m_observedCheckpointActive
			|| (boundary.checkpointActive && checkpointRevision != m_observedCheckpointRevision));
	boundary.checkpointName = checkpointInfo.checkpointName;
	m_observedCheckpointActive = boundary.checkpointActive;
	m_observedCheckpointRevision = checkpointRevision;
	m_hasObservedCheckpointState = true;
	return boundary;
}

// Editor (シミュレーション停止中)。時間操作を止め、次の Play を新しいセッションとして始められる状態にする。
void ECS::sys_TimeControl::StopForEditorMode(World& world, Entity controllerEntity, cmp_TimeController& controller)
{
	RestoreNightShadowVisibility();
	controller.runtimeNightShadowVisibility = 1.0f;
	controller.runtimeNightShadowFade = 0.0f;
	controller.runtimeNightDamagePerSecond = 0.0f;
	controller.runtimeNightEvaluationValid = false;
	controller.runtimeNightSunDirectionInitialized = false;
	controller.runtimeNightSunDescending = false;
	if (controller.runtimeDialOpen)
		CloseTimeDial(world, controllerEntity, controller, "Editor Mode / 時間操作UIを終了", false);
	ResetTimeFlowToNormal();
	controller.runtimeStatus = "Editor Mode / 時間制御停止中";
	// 次のPlay開始ではゲージ・Input Gateを新しいセッションとして初期化する。
	// DLL HotReload中はrunSimulation=trueなので、このフラグは保持される。
	controller.runtimeInitialized = false;
	controller.runtimeInputGateAllowed = !controller.requireNodeUnlockForManipulation;
	controller.runtimeAutomaticMode = kAutomaticModeNone;
	controller.runtimeAutomaticEffectivePlaybackScale = 1.0f;
	controller.runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
	m_wasSimulationRunning = false;
	m_activeControllerEntity = controllerEntity;
	UpdateTimeAudio(&controller, UnscaledFrameSeconds(), false);
}

// Play 開始・Controller の差し替え・Scene 読み直しでは実行状態を作り直し、Checkpoint 境界では履歴だけ捨てる。
void ECS::sys_TimeControl::SyncPlaySession(Entity controllerEntity, cmp_TimeController& controller, const SessionBoundary& boundary)
{
	const bool controllerChanged = m_activeControllerEntity != controllerEntity;
	const bool controllerRuntimeWasRecreated = !controller.runtimeInitialized;
	const bool preserveExistingRuntime = controller.runtimeInitialized && !boundary.sceneContentReloaded;
	if (!m_wasSimulationRunning || controllerChanged || controllerRuntimeWasRecreated || boundary.sceneContentReloaded)
	{
		m_activeControllerEntity = controllerEntity;
		InitializePlayRuntime(controller, preserveExistingRuntime);
		if (boundary.sceneContentReloaded)
			controller.runtimeStatus = "Scene Reloadを検出 / 古い巻き戻し履歴を破棄して再記録開始";
	}
	else if (boundary.checkpointChanged)
	{
		// CheckpointRuntimeはScene Reloadから独立している。
		// Checkpoint有効化前の履歴を残すと、巻き戻し位置だけが通過前へ戻り、
		// 復帰地点は通過後のままという時間状態の不整合が起きるため、ここを履歴境界にする。
		ClearHistory();
		controller.runtimeStatus = boundary.checkpointActive
			? std::string("Checkpoint '") + boundary.checkpointName + "' を時間履歴の開始点に設定"
			: "Checkpoint Clearを検出 / 時間履歴を再記録";
	}
	m_wasSimulationRunning = true;
}

// NodeGraphからのモード変更はここで反映する。sys_TimeControlはorder -1000なので、
// このフレームの残りECS Systemが「一部だけ動く」状態を作らない。
void ECS::sys_TimeControl::ApplyPendingTimeMode(World& world, Entity controllerEntity, cmp_TimeController& controller)
{
	if (!controller.runtimeHasPendingMode) return;
	if (controller.runtimeAutomaticMode != kAutomaticModeNone)
		StopAutomaticMode(world, controllerEntity, controller, "Nodeから時間モードを変更 / 自動操作を終了", false);
	const int pending = std::clamp(controller.runtimePendingMode,
		static_cast<int>(GamePauseState::TimeFlowMode::Normal),
		static_cast<int>(GamePauseState::TimeFlowMode::Rewind));
	GamePauseState::SetTimeFlowMode(static_cast<GamePauseState::TimeFlowMode>(pending));
	controller.runtimeHasPendingMode = false;
	controller.runtimeStatus = std::string("Time Mode -> ") + TimeModeName(GamePauseState::GetTimeFlowMode());
}

// ゴールしたら時間操作を終えて通常時間へ戻す。巻き戻し中にゴールした時、巻き戻しが続くと
// ゴール演出が書いたプレイヤーの姿勢を履歴が毎フレーム上書きし、動くギミックも止まったままになる。
// 以後の 1/2 キー・つまみUIも受け付けない（シーンが切り替わるまで）。ゴール済みなら true。
bool ECS::sys_TimeControl::StopForGoalIfReached(World& world, Entity controllerEntity, cmp_TimeController& controller)
{
	bool goalReached = false;
	world.ViewAll<cmp_Player>([&](Entity, cmp_Player& player) { if (player.m_goal) goalReached = true; });
	if (!goalReached) return false;

	if (controller.runtimeAutomaticMode != kAutomaticModeNone)
		StopAutomaticMode(world, controllerEntity, controller, "ゴール / 自動時間操作を終了", false);
	if (controller.runtimeDialOpen)
		CloseTimeDial(world, controllerEntity, controller, "ゴール / 時間操作UIを終了", false);
	controller.runtimeAutomaticChargeMode = kAutomaticModeNone;
	controller.runtimeAutomaticChargeSeconds = 0.0f;
	controller.runtimeAutomaticRewindRequestRemaining = 0.0f;
	controller.runtimeAutomaticFastForwardRequestRemaining = 0.0f;
	ResetTimeFlowToNormal();
	if (m_rewindSessionActive) EndRewindSession();
	m_rewindAccumulator = 0.0f;
	UpdateTimeAudio(&controller, UnscaledFrameSeconds(), true);
	EmitRuntimeSignals(world, controllerEntity, controller);
	return true;
}

// 巻き戻しセッションの開始・終了と、記録済み Snapshot の再生。
void ECS::sys_TimeControl::UpdateRewindPlayback(World& world, Entity controllerEntity, cmp_TimeController& controller, float unscaledDt)
{
	const bool rewindNow = GamePauseState::GetTimeFlowMode() == GamePauseState::TimeFlowMode::Rewind;
	if (rewindNow && !m_rewindSessionActive)
	{
		BeginRewindSession(world, controller.runtimeAutomaticMode == kAutomaticModeRewind);
		m_rewindSessionActive = true;
	}
	else if (!rewindNow && m_rewindSessionActive)
	{
		EndRewindSession();
	}
	if (!rewindNow)
	{
		m_rewindAccumulator = 0.0f;
		m_rewindHistoryEmptySignaled = false;
		return;
	}

	const float fallbackInterval = 1.0f / controller.historyRecordRateHz;
	const float rewindSpeed = controller.runtimeAutomaticMode == kAutomaticModeRewind
		? controller.automaticRewindPlaybackSpeed
		: controller.runtimeDialOpen
			? controller.runtimeDialRewindPlaybackSpeed
			: controller.rewindPlaybackSpeed;
	m_rewindAccumulator += unscaledDt * rewindSpeed;
	bool appliedAny = false;
	for (int guard = 0; guard < 64; ++guard)
	{
		// 設定Hzではなく、実際に記録されたSnapshot間のゲーム進行秒数を消費する。
		// 低FPSとFastForward履歴の両方で、x0.75が設定以上へ速くなることを防ぐ。
		const float rewindStepSeconds = ResolveNextRewindStepSeconds(fallbackInterval);
		if (m_rewindAccumulator + 0.000001f < rewindStepSeconds) break;
		m_rewindAccumulator = std::max(0.0f, m_rewindAccumulator - rewindStepSeconds);
		if (!ApplyRewindStep(world, rewindStepSeconds)) break;
		appliedAny = true;
	}

	if (appliedAny)
	{
		m_rewindHistoryEmptySignaled = false;
		controller.runtimeStatus = "巻き戻し中 / 実記録時間に基づく設定倍率";
		return;
	}
	if (HasRewindHistory()) return;

	if (!m_rewindHistoryEmptySignaled)
	{
		Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Rewind.HistoryEmpty", __FILE__, __LINE__);
		m_rewindHistoryEmptySignaled = true;
	}
	m_rewindAccumulator = 0.0f;
	if (controller.runtimeDialOpen)
	{
		// 世界履歴の先頭でも太陽のTime of Dayは独立して過去へ動かせる。
		controller.runtimeStatus = "巻き戻し対象の終点 / 太陽時刻のみ過去へ操作中 / 日向判定は継続";
	}
	else if (controller.runtimeAutomaticMode == kAutomaticModeRewind)
	{
		// 1キーが一瞬で解除されたように見えないよう、履歴終端でも自動モードは維持する。
		controller.runtimeStatus = "自動巻き戻し中 / Entity履歴の終点 / 太陽時刻は過去へ継続";
	}
	else
	{
		GamePauseState::SetTimeFlowMode(GamePauseState::TimeFlowMode::Normal);
		EndRewindSession();
		controller.runtimeStatus = "巻き戻し可能な状態の終点へ到達 / 通常時間へ復帰";
	}
}

void ECS::sys_TimeControl::PostUpdate(World& world, float dt)
{
	ActiveController active = FindController(world);
	if (!active.component || !m_wasSimulationRunning)
	{
		// Play停止中は演出を持ち越さない。次のPlayを前回の残光から始めない。
		if (active.component)
		{
			active.component->runtimeWarpIntensity = 0.0f;
			active.component->runtimeWarpIntensityShown = 0.0f;
			active.component->runtimeWarpFlash = 0.0f;
			active.component->runtimeWarpSourceMode = 0;
		}
		return;
	}

	cmp_TimeController& controller = *active.component;
	// 演出だけは実時間で進める。時間停止・巻き戻し中もフェードと回転を止めない。
	UpdateTimeWarpPresentation(controller, std::clamp(DELTA_TIME, 0.0f, 0.1f));

	if (!GameSharedState::IsTimeManipulationInputAllowed())
	{
		// ステージ開始/終了演出のTransformを巻き戻し履歴へ混ぜない。
		m_recordAccumulator = 0.0f;
		m_recordedGameplayAccumulator = 0.0f;
		return;
	}

	if (GamePauseState::GetTimeFlowMode() != GamePauseState::TimeFlowMode::Rewind && !GamePauseState::IsTimePaused())
	{
		const float interval = 1.0f / controller.historyRecordRateHz;
		const float unscaledFrameSeconds = std::clamp(DELTA_TIME, 0.0f, 0.1f);
		const float gameplayFrameSeconds = std::clamp(
			std::isfinite(dt) ? dt : GamePauseState::ScaleGameplayDelta(unscaledFrameSeconds),
			0.0f,
			0.8f);

		// 記録頻度は描画実時間、Snapshot間隔はSystemへ渡されたゲーム時間で管理する。
		// FastForward中に1.75倍進んだ履歴へ、巻き戻し時にさらに1.75倍を重ねない。
		m_recordAccumulator += unscaledFrameSeconds;
		m_recordedGameplayAccumulator += gameplayFrameSeconds;
		if (m_recordAccumulator >= interval)
		{
			const float recordedDeltaSeconds = std::clamp(
				m_recordedGameplayAccumulator > 0.0001f ? m_recordedGameplayAccumulator : interval,
				0.0001f,
				2.0f);
			m_recordAccumulator = 0.0f;
			m_recordedGameplayAccumulator = 0.0f;
			RecordTrackedEntities(world, controller, recordedDeltaSeconds);
		}
	}
	else
	{
		m_recordAccumulator = 0.0f;
		m_recordedGameplayAccumulator = 0.0f;
	}
}

void ECS::sys_TimeControl::ExportToEditor(World& world)
{
	// UI描画はScene Update/PreUpdate中に行わない。
	// EditorManager::Editor_Draw() -> ImGui::NewFrame() 後のExportToEditorフェーズでのみ
	// ImDrawListへ積むことで、GImGui->CurrentWindow == nullptr時のアクセス違反を防ぐ。
	ActiveController active = FindController(world);
	if (!active.component || !m_wasSimulationRunning) return;

	// ステージでは sys_GameHud が時間ゲージ・ダイアル・自動操作をスプライトで描く。
	// ここの ImGui 版は HUD の無い場面（ステージ以外）だけのフォールバック。
	// 以前は「直近 0.25 秒に HUD が描いたか」だけで決めていたため、ゲームオーバー・リトライの読み込み直し・
	// 一時停止などで HUD の更新が止まった瞬間に、古い ImGui 版の時間ゲージが代わりに出ていた。
	// ステージの中では、HUD がその瞬間に描いていなくても出さない。
	if (StageProgress::ResolveCurrent().IsPlayable()) return;
	if (GameHudTimeUi::IsSpriteHudActive()) return;

	DrawStageGaugeHud(*active.component);
	DrawAutomaticModeOverlay(*active.component);
	DrawTimeDialOverlay(world, *active.component);
}

namespace HRGen_sys_TimeControl
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TimeControl);
	static void InstallFeature(ECS::World& world) { world.AddSystem<ECS::sys_TimeControl>(); }
	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log) { const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested"); host.Log(message.c_str()); }
	}
}

void Register_sys_TimeControl(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// TransformHierarchy(order 0)より前。巻き戻しTransformを最初に復元してからPhysicsColliderへ渡す。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TimeControl, -1000, &HRGen_sys_TimeControl::InstallFeature);
	}
	RegisterTimeNodes(ownerId);
	RegisterTimeSignals(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_TimeControl, &HRGen_sys_TimeControl::Cmd_Rebuild);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TimeControl::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TimeControl::kTypeKey);
		host.Log(message.c_str());
		host.Log("Registered Time Control nodes and signals.");
	}
}
