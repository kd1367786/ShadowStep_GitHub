#include "Pch.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"

#include "Scr/Game/Shared/GameSharedState.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_TimeController::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["gaugeBalanceVersion"] = gaugeBalanceVersion;
	json["gaugeMax"] = gaugeMax;
	json["initialGauge"] = initialGauge;
	json["rechargePerSecond"] = rechargePerSecond;
	json["rechargeInNormalTime"] = rechargeInNormalTime;
	json["pauseDrainPerSecond"] = pauseDrainPerSecond;
	json["fastForwardDrainPerSecond"] = fastForwardDrainPerSecond;
	json["rewindDrainPerSecond"] = rewindDrainPerSecond;
	json["autoReturnToNormalWhenEmpty"] = autoReturnToNormalWhenEmpty;
	json["resetGaugeOnPlay"] = resetGaugeOnPlay;
	json["fastForwardScale"] = fastForwardScale;
	json["rewindPlaybackSpeed"] = rewindPlaybackSpeed;
	json["historySeconds"] = historySeconds;
	json["historyRecordRateHz"] = historyRecordRateHz;
	json["autoTrackEnemiesAndGimmicks"] = autoTrackEnemiesAndGimmicks;
	json["dialUiEnabled"] = dialUiEnabled;
	json["requireNodeUnlockForManipulation"] = requireNodeUnlockForManipulation;
	json["dialToggleKey"] = dialToggleKey;
	json["dialUiCenterX"] = dialUiCenterX;
	json["dialUiCenterY"] = dialUiCenterY;
	json["dialUiRadius"] = dialUiRadius;
	json["dialMaxAngleDegrees"] = dialMaxAngleDegrees;
	json["dialDeadZoneDegrees"] = dialDeadZoneDegrees;
	json["dialTimeHoursPerSecond"] = dialTimeHoursPerSecond;
	json["dialMaxFastForwardScale"] = dialMaxFastForwardScale;
	json["dialMaxRewindPlaybackSpeed"] = dialMaxRewindPlaybackSpeed;
	json["dialCloseWhenGaugeEmpty"] = dialCloseWhenGaugeEmpty;
	json["dialUiTexturePath"] = dialUiTexturePath;
	json["dialUiTextureScale"] = dialUiTextureScale;
	json["dialUiTextureOpacity"] = dialUiTextureOpacity;
	json["automaticKeySelectionEnabled"] = automaticKeySelectionEnabled;
	json["automaticRewindKey"] = automaticRewindKey;
	json["automaticFastForwardKey"] = automaticFastForwardKey;
	json["automaticChargeEnabled"] = automaticChargeEnabled;
	json["automaticChargeMaxSeconds"] = automaticChargeMaxSeconds;
	json["automaticChargeGainPerSecond"] = automaticChargeGainPerSecond;
	json["automaticChargePlaybackRatio"] = automaticChargePlaybackRatio;
	json["automaticChargeMinSeconds"] = automaticChargeMinSeconds;
	json["automaticChargeDrainPerSecond"] = automaticChargeDrainPerSecond;
	json["automaticChargeBurstPeak"] = automaticChargeBurstPeak;
	json["automaticChargeBurstDecayPower"] = automaticChargeBurstDecayPower;
	json["automaticRewindPlaybackSpeed"] = automaticRewindPlaybackSpeed;
	json["automaticFastForwardScale"] = automaticFastForwardScale;
	json["automaticSyncSunToPlaybackSpeed"] = automaticSyncSunToPlaybackSpeed;
	json["automaticTimeHoursPerSecond"] = automaticTimeHoursPerSecond;
	json["automaticRewindDrainPerSecond"] = automaticRewindDrainPerSecond;
	json["automaticFastForwardDrainPerSecond"] = automaticFastForwardDrainPerSecond;
	json["automaticCooldownSeconds"] = automaticCooldownSeconds;
	json["automaticModeOverlayEnabled"] = automaticModeOverlayEnabled;
	json["automaticModePresentationSeconds"] = automaticModePresentationSeconds;
	json["automaticRewindOverlayTexturePath"] = automaticRewindOverlayTexturePath;
	json["automaticFastForwardOverlayTexturePath"] = automaticFastForwardOverlayTexturePath;
	json["automaticOverlayTextureScale"] = automaticOverlayTextureScale;
	json["automaticOverlayTextureOpacity"] = automaticOverlayTextureOpacity;
	json["timeWarpEffectEnabled"] = timeWarpEffectEnabled;
	json["automaticOverlayUseTexture"] = automaticOverlayUseTexture;
	json["timeWarpFollowNodeMode"] = timeWarpFollowNodeMode;
	json["timeWarpFollowDialCenter"] = timeWarpFollowDialCenter;
	json["timeWarpDialIntensity"] = timeWarpDialIntensity;
	json["timeWarpAutomaticIntensity"] = timeWarpAutomaticIntensity;
	json["timeWarpFadeInSpeed"] = timeWarpFadeInSpeed;
	json["timeWarpFadeOutSpeed"] = timeWarpFadeOutSpeed;
	json["timeWarpFlashSeconds"] = timeWarpFlashSeconds;
	json["timeWarpVignetteStart"] = timeWarpVignetteStart;
	json["timeWarpVignetteWidth"] = timeWarpVignetteWidth;
	json["timeWarpRingDensity"] = timeWarpRingDensity;
	json["timeWarpRingSpeed"] = timeWarpRingSpeed;
	json["timeWarpStreakStrength"] = timeWarpStreakStrength;
	json["timeWarpClockOpacity"] = timeWarpClockOpacity;
	json["timeWarpClockScale"] = timeWarpClockScale;
	json["timeWarpGrainStrength"] = timeWarpGrainStrength;
	json["timeWarpScanlineStrength"] = timeWarpScanlineStrength;
	json["timeWarpSwirlStrength"] = timeWarpSwirlStrength;
	json["timeWarpAlphaScale"] = timeWarpAlphaScale;
	const auto writeWarpColor = [&json](const char* key, const DirectX::XMFLOAT4& c)
		{
			json[key] = Json::array({ c.x, c.y, c.z, c.w });
		};
	writeWarpColor("timeWarpRewindEdgeColor", timeWarpRewindEdgeColor);
	writeWarpColor("timeWarpRewindCoreColor", timeWarpRewindCoreColor);
	writeWarpColor("timeWarpForwardEdgeColor", timeWarpForwardEdgeColor);
	writeWarpColor("timeWarpForwardCoreColor", timeWarpForwardCoreColor);
	writeWarpColor("timeWarpPauseColor", timeWarpPauseColor);
	writeWarpColor("timeWarpFlashColor", timeWarpFlashColor);
	json["stageGaugeHudEnabled"] = stageGaugeHudEnabled;
	json["stageGaugeHudOffsetX"] = stageGaugeHudOffsetX;
	json["stageGaugeHudOffsetY"] = stageGaugeHudOffsetY;
	json["stageGaugeHudScale"] = stageGaugeHudScale;
	json["stageGaugeFrameTexturePath"] = stageGaugeFrameTexturePath;
	json["stageGaugeFillTexturePath"] = stageGaugeFillTexturePath;
	json["stageGaugeDepletedFillTexturePath"] = stageGaugeDepletedFillTexturePath;
	json["stageGaugeIconTexturePath"] = stageGaugeIconTexturePath;
	json["stageGaugeLockIconTexturePath"] = stageGaugeLockIconTexturePath;
	json["gaugeDepletedHoldSeconds"] = gaugeDepletedHoldSeconds;
	json["gaugeRequireFullRechargeAfterDepletion"] = gaugeRequireFullRechargeAfterDepletion;
	json["gaugeLowWarningEnabled"] = gaugeLowWarningEnabled;
	json["gaugeLowThreshold"] = gaugeLowThreshold;
	json["gaugeLowTickEnabled"] = gaugeLowTickEnabled;
	json["timeAudioEnabled"] = timeAudioEnabled;
	json["timeAudioRewindPitch"] = timeAudioRewindPitch;
	json["timeAudioRewindFlutter"] = timeAudioRewindFlutter;
	json["timeAudioForwardPitchMax"] = timeAudioForwardPitchMax;
	json["timeAudioPausePitch"] = timeAudioPausePitch;
	json["timeAudioPauseVolume"] = timeAudioPauseVolume;
	json["timeAudioRewindVolume"] = timeAudioRewindVolume;
	json["timeAudioPauseMuffle"] = timeAudioPauseMuffle;
	json["timeAudioRewindMuffle"] = timeAudioRewindMuffle;
	json["timeAudioStopSeconds"] = timeAudioStopSeconds;
	json["timeAudioSeVolume"] = timeAudioSeVolume;
	json["timeAudioLoopVolume"] = timeAudioLoopVolume;
	json["timeAudioDialTickDegrees"] = timeAudioDialTickDegrees;
	json["timeAudioRewindLoopPath"] = timeAudioRewindLoopPath;
	json["timeAudioForwardLoopPath"] = timeAudioForwardLoopPath;
	json["timeAudioPauseLoopPath"] = timeAudioPauseLoopPath;
	json["nightDangerEnabled"] = nightDangerEnabled;
	json["nightDangerSunElevationDegrees"] = nightDangerSunElevationDegrees;
	json["nightWarningLeadDegrees"] = nightWarningLeadDegrees;
	json["nightWarningOnlyWhenApproaching"] = nightWarningOnlyWhenApproaching;
	json["nightWarningStartFactor"] = nightWarningStartFactor;
	json["nightDangerStartFactor"] = nightDangerStartFactor;
	json["nightDangerSeconds"] = nightDangerSeconds;
	json["nightShadowFadeSeconds"] = nightShadowFadeSeconds;
}

void ECS::cmp_TimeController::LoadData(const Json& json)
{
	LoadTimeSettings_Gauge(json);
	LoadTimeSettings_Dial(json);
	LoadTimeSettings_Automatic(json);
	LoadTimeSettings_TimeWarp(json);
	LoadTimeSettings_Hud(json);
	LoadTimeSettings_Audio(json);
	LoadTimeSettings_Night(json);
	// 版1（保存済みの全Stage: 消費5 / 回復36）は連続20秒使えて攻略が楽すぎたため、版2の値へ移行する。
	// ゲージ以外の値（ステージごとの調整）には触れない。保存し直すと版2になり、以後はInspectorの値がそのまま残る。
	if (json.value("gaugeBalanceVersion", 1) < 2)
	{
		rechargePerSecond = 14.0f;
		automaticRewindDrainPerSecond = 15.0f;
		automaticFastForwardDrainPerSecond = 15.0f;
	}
	gaugeBalanceVersion = kGaugeBalanceVersion;
	Sanitize();
	ResetRuntimeState();
}

// 時間ゲージ・時間効果 (倍率・巻き戻し履歴)。
void ECS::cmp_TimeController::LoadTimeSettings_Gauge(const Json& json)
{
	enabled = json.value("enabled", enabled);
	gaugeMax = json.value("gaugeMax", gaugeMax);
	initialGauge = json.value("initialGauge", initialGauge);
	rechargePerSecond = json.value("rechargePerSecond", rechargePerSecond);
	rechargeInNormalTime = json.value("rechargeInNormalTime", rechargeInNormalTime);
	pauseDrainPerSecond = json.value("pauseDrainPerSecond", pauseDrainPerSecond);
	fastForwardDrainPerSecond = json.value("fastForwardDrainPerSecond", fastForwardDrainPerSecond);
	rewindDrainPerSecond = json.value("rewindDrainPerSecond", rewindDrainPerSecond);
	autoReturnToNormalWhenEmpty = json.value("autoReturnToNormalWhenEmpty", autoReturnToNormalWhenEmpty);
	resetGaugeOnPlay = json.value("resetGaugeOnPlay", resetGaugeOnPlay);
	fastForwardScale = json.value("fastForwardScale", fastForwardScale);
	rewindPlaybackSpeed = json.value("rewindPlaybackSpeed", rewindPlaybackSpeed);
	historySeconds = json.value("historySeconds", historySeconds);
	historyRecordRateHz = json.value("historyRecordRateHz", historyRecordRateHz);
	autoTrackEnemiesAndGimmicks = json.value("autoTrackEnemiesAndGimmicks", autoTrackEnemiesAndGimmicks);
}

// つまみ式の手動時間操作UI。
void ECS::cmp_TimeController::LoadTimeSettings_Dial(const Json& json)
{
	dialUiEnabled = json.value("dialUiEnabled", dialUiEnabled);
	requireNodeUnlockForManipulation = json.value("requireNodeUnlockForManipulation", requireNodeUnlockForManipulation);
	dialToggleKey = json.value("dialToggleKey", dialToggleKey);
	dialUiCenterX = json.value("dialUiCenterX", dialUiCenterX);
	dialUiCenterY = json.value("dialUiCenterY", dialUiCenterY);
	dialUiRadius = json.value("dialUiRadius", dialUiRadius);
	dialMaxAngleDegrees = json.value("dialMaxAngleDegrees", dialMaxAngleDegrees);
	dialDeadZoneDegrees = json.value("dialDeadZoneDegrees", dialDeadZoneDegrees);
	dialTimeHoursPerSecond = json.value("dialTimeHoursPerSecond", dialTimeHoursPerSecond);
	dialMaxFastForwardScale = json.value("dialMaxFastForwardScale", dialMaxFastForwardScale);
	dialMaxRewindPlaybackSpeed = json.value("dialMaxRewindPlaybackSpeed", dialMaxRewindPlaybackSpeed);
	dialCloseWhenGaugeEmpty = json.value("dialCloseWhenGaugeEmpty", dialCloseWhenGaugeEmpty);
	dialUiTexturePath = json.value("dialUiTexturePath", dialUiTexturePath);
	dialUiTextureScale = json.value("dialUiTextureScale", dialUiTextureScale);
	dialUiTextureOpacity = json.value("dialUiTextureOpacity", dialUiTextureOpacity);
}

// 1/2 キーの自動時間操作。
void ECS::cmp_TimeController::LoadTimeSettings_Automatic(const Json& json)
{
	automaticKeySelectionEnabled = json.value("automaticKeySelectionEnabled", automaticKeySelectionEnabled);
	automaticRewindKey = json.value("automaticRewindKey", automaticRewindKey);
	automaticFastForwardKey = json.value("automaticFastForwardKey", automaticFastForwardKey);
	automaticChargeEnabled = json.value("automaticChargeEnabled", automaticChargeEnabled);
	automaticChargeMaxSeconds = json.value("automaticChargeMaxSeconds", automaticChargeMaxSeconds);
	automaticChargeGainPerSecond = json.value("automaticChargeGainPerSecond", automaticChargeGainPerSecond);
	automaticChargePlaybackRatio = json.value("automaticChargePlaybackRatio", automaticChargePlaybackRatio);
	automaticChargeMinSeconds = json.value("automaticChargeMinSeconds", automaticChargeMinSeconds);
	automaticChargeDrainPerSecond = json.value("automaticChargeDrainPerSecond", automaticChargeDrainPerSecond);
	automaticChargeBurstPeak = json.value("automaticChargeBurstPeak", automaticChargeBurstPeak);
	automaticChargeBurstDecayPower = json.value("automaticChargeBurstDecayPower", automaticChargeBurstDecayPower);
	automaticRewindPlaybackSpeed = json.value("automaticRewindPlaybackSpeed", automaticRewindPlaybackSpeed);
	automaticFastForwardScale = json.value("automaticFastForwardScale", automaticFastForwardScale);
	automaticSyncSunToPlaybackSpeed = json.value("automaticSyncSunToPlaybackSpeed", automaticSyncSunToPlaybackSpeed);
	automaticTimeHoursPerSecond = json.value("automaticTimeHoursPerSecond", automaticTimeHoursPerSecond);
	automaticRewindDrainPerSecond = json.value("automaticRewindDrainPerSecond", automaticRewindDrainPerSecond);
	automaticFastForwardDrainPerSecond = json.value("automaticFastForwardDrainPerSecond", automaticFastForwardDrainPerSecond);
	automaticCooldownSeconds = json.value("automaticCooldownSeconds", automaticCooldownSeconds);
	automaticModeOverlayEnabled = json.value("automaticModeOverlayEnabled", automaticModeOverlayEnabled);
	automaticModePresentationSeconds = json.value("automaticModePresentationSeconds", automaticModePresentationSeconds);
	automaticRewindOverlayTexturePath = json.value("automaticRewindOverlayTexturePath", automaticRewindOverlayTexturePath);
	automaticFastForwardOverlayTexturePath = json.value("automaticFastForwardOverlayTexturePath", automaticFastForwardOverlayTexturePath);
	automaticOverlayTextureScale = json.value("automaticOverlayTextureScale", automaticOverlayTextureScale);
	automaticOverlayTextureOpacity = json.value("automaticOverlayTextureOpacity", automaticOverlayTextureOpacity);
	automaticOverlayUseTexture = json.value("automaticOverlayUseTexture", automaticOverlayUseTexture);
}

// 時間操作中の画面演出 (Shader)。
void ECS::cmp_TimeController::LoadTimeSettings_TimeWarp(const Json& json)
{
	timeWarpEffectEnabled = json.value("timeWarpEffectEnabled", timeWarpEffectEnabled);
	timeWarpFollowNodeMode = json.value("timeWarpFollowNodeMode", timeWarpFollowNodeMode);
	timeWarpFollowDialCenter = json.value("timeWarpFollowDialCenter", timeWarpFollowDialCenter);
	timeWarpDialIntensity = json.value("timeWarpDialIntensity", timeWarpDialIntensity);
	timeWarpAutomaticIntensity = json.value("timeWarpAutomaticIntensity", timeWarpAutomaticIntensity);
	timeWarpFadeInSpeed = json.value("timeWarpFadeInSpeed", timeWarpFadeInSpeed);
	timeWarpFadeOutSpeed = json.value("timeWarpFadeOutSpeed", timeWarpFadeOutSpeed);
	timeWarpFlashSeconds = json.value("timeWarpFlashSeconds", timeWarpFlashSeconds);
	timeWarpVignetteStart = json.value("timeWarpVignetteStart", timeWarpVignetteStart);
	timeWarpVignetteWidth = json.value("timeWarpVignetteWidth", timeWarpVignetteWidth);
	timeWarpRingDensity = json.value("timeWarpRingDensity", timeWarpRingDensity);
	timeWarpRingSpeed = json.value("timeWarpRingSpeed", timeWarpRingSpeed);
	timeWarpStreakStrength = json.value("timeWarpStreakStrength", timeWarpStreakStrength);
	timeWarpClockOpacity = json.value("timeWarpClockOpacity", timeWarpClockOpacity);
	timeWarpClockScale = json.value("timeWarpClockScale", timeWarpClockScale);
	timeWarpGrainStrength = json.value("timeWarpGrainStrength", timeWarpGrainStrength);
	timeWarpScanlineStrength = json.value("timeWarpScanlineStrength", timeWarpScanlineStrength);
	timeWarpSwirlStrength = json.value("timeWarpSwirlStrength", timeWarpSwirlStrength);
	timeWarpAlphaScale = json.value("timeWarpAlphaScale", timeWarpAlphaScale);
	const auto readWarpColor = [&json](const char* key, DirectX::XMFLOAT4& out)
		{
			const auto it = json.find(key);
			if (it == json.end() || !it->is_array() || it->size() < 4) return;
			out = {
				it->at(0).get<float>(), it->at(1).get<float>(),
				it->at(2).get<float>(), it->at(3).get<float>() };
		};
	readWarpColor("timeWarpRewindEdgeColor", timeWarpRewindEdgeColor);
	readWarpColor("timeWarpRewindCoreColor", timeWarpRewindCoreColor);
	readWarpColor("timeWarpForwardEdgeColor", timeWarpForwardEdgeColor);
	readWarpColor("timeWarpForwardCoreColor", timeWarpForwardCoreColor);
	readWarpColor("timeWarpPauseColor", timeWarpPauseColor);
	readWarpColor("timeWarpFlashColor", timeWarpFlashColor);
}

// 左上の時間ゲージHUDと、ゲージ枯渇・残量警告。
void ECS::cmp_TimeController::LoadTimeSettings_Hud(const Json& json)
{
	stageGaugeHudEnabled = json.value("stageGaugeHudEnabled", stageGaugeHudEnabled);
	stageGaugeHudOffsetX = json.value("stageGaugeHudOffsetX", stageGaugeHudOffsetX);
	stageGaugeHudOffsetY = json.value("stageGaugeHudOffsetY", stageGaugeHudOffsetY);
	stageGaugeHudScale = json.value("stageGaugeHudScale", stageGaugeHudScale);
	stageGaugeFrameTexturePath = json.value("stageGaugeFrameTexturePath", stageGaugeFrameTexturePath);
	stageGaugeFillTexturePath = json.value("stageGaugeFillTexturePath", stageGaugeFillTexturePath);
	stageGaugeDepletedFillTexturePath = json.value("stageGaugeDepletedFillTexturePath", stageGaugeDepletedFillTexturePath);
	stageGaugeIconTexturePath = json.value("stageGaugeIconTexturePath", stageGaugeIconTexturePath);
	stageGaugeLockIconTexturePath = json.value("stageGaugeLockIconTexturePath", stageGaugeLockIconTexturePath);
	gaugeDepletedHoldSeconds = json.value("gaugeDepletedHoldSeconds", gaugeDepletedHoldSeconds);
	gaugeRequireFullRechargeAfterDepletion = json.value("gaugeRequireFullRechargeAfterDepletion", gaugeRequireFullRechargeAfterDepletion);
	gaugeLowWarningEnabled = json.value("gaugeLowWarningEnabled", gaugeLowWarningEnabled);
	gaugeLowThreshold = json.value("gaugeLowThreshold", gaugeLowThreshold);
	gaugeLowTickEnabled = json.value("gaugeLowTickEnabled", gaugeLowTickEnabled);
}

// 時間操作の音。
void ECS::cmp_TimeController::LoadTimeSettings_Audio(const Json& json)
{
	timeAudioEnabled = json.value("timeAudioEnabled", timeAudioEnabled);
	timeAudioRewindPitch = json.value("timeAudioRewindPitch", timeAudioRewindPitch);
	timeAudioRewindFlutter = json.value("timeAudioRewindFlutter", timeAudioRewindFlutter);
	timeAudioForwardPitchMax = json.value("timeAudioForwardPitchMax", timeAudioForwardPitchMax);
	timeAudioPausePitch = json.value("timeAudioPausePitch", timeAudioPausePitch);
	timeAudioPauseVolume = json.value("timeAudioPauseVolume", timeAudioPauseVolume);
	timeAudioRewindVolume = json.value("timeAudioRewindVolume", timeAudioRewindVolume);
	timeAudioPauseMuffle = json.value("timeAudioPauseMuffle", timeAudioPauseMuffle);
	timeAudioRewindMuffle = json.value("timeAudioRewindMuffle", timeAudioRewindMuffle);
	timeAudioStopSeconds = json.value("timeAudioStopSeconds", timeAudioStopSeconds);
	timeAudioSeVolume = json.value("timeAudioSeVolume", timeAudioSeVolume);
	timeAudioLoopVolume = json.value("timeAudioLoopVolume", timeAudioLoopVolume);
	timeAudioDialTickDegrees = json.value("timeAudioDialTickDegrees", timeAudioDialTickDegrees);
	timeAudioRewindLoopPath = json.value("timeAudioRewindLoopPath", timeAudioRewindLoopPath);
	timeAudioForwardLoopPath = json.value("timeAudioForwardLoopPath", timeAudioForwardLoopPath);
	timeAudioPauseLoopPath = json.value("timeAudioPauseLoopPath", timeAudioPauseLoopPath);
}

// 夜の危険。
void ECS::cmp_TimeController::LoadTimeSettings_Night(const Json& json)
{
	nightDangerEnabled = json.value("nightDangerEnabled", nightDangerEnabled);
	nightDangerSunElevationDegrees = json.value("nightDangerSunElevationDegrees", nightDangerSunElevationDegrees);
	nightWarningLeadDegrees = json.value("nightWarningLeadDegrees", nightWarningLeadDegrees);
	nightWarningOnlyWhenApproaching = json.value("nightWarningOnlyWhenApproaching", nightWarningOnlyWhenApproaching);
	nightWarningStartFactor = json.value("nightWarningStartFactor", nightWarningStartFactor);
	nightDangerStartFactor = json.value("nightDangerStartFactor", nightDangerStartFactor);
	nightDangerSeconds = json.value("nightDangerSeconds", nightDangerSeconds);
	nightShadowFadeSeconds = json.value("nightShadowFadeSeconds", nightShadowFadeSeconds);
}

// Play 中の状態を読み込み直後の初期値へ戻す。
void ECS::cmp_TimeController::ResetRuntimeState()
{
	runtimeGauge = initialGauge;
	runtimeInitialized = false;
	runtimeInputGateAllowed = !requireNodeUnlockForManipulation;
	runtimeLastMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
	runtimePendingMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
	runtimeHasPendingMode = false;
	runtimeWasEmpty = runtimeGauge <= 0.0001f;
	runtimeWasFull = runtimeGauge >= gaugeMax - 0.0001f;
	runtimeDialOpen = false;
	runtimeDialDragging = false;
	runtimeDialLeftMouseWasDown = false;
	runtimeDialHasLastMouseAngle = false;
	runtimeDialLastMouseAngleDegrees = 0.0f;
	runtimeDialAngleDegrees = 0.0f;
	runtimeDialNormalized = 0.0f;
	runtimeDialRewindPlaybackSpeed = rewindPlaybackSpeed;
	runtimeAutomaticMode = 0;
	runtimeAutomaticPresentationRemaining = 0.0f;
	runtimeAutomaticEffectivePlaybackScale = 1.0f;
	runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
	runtimeAutomaticRewindKeyWasDown = false;
	runtimeAutomaticFastForwardKeyWasDown = false;
	runtimeAutomaticChargeSeconds = 0.0f;
	runtimeAutomaticChargeMode = 0;
	runtimeAutomaticPlaybackRemaining = 0.0f;
	runtimeAutomaticPlaybackTotal = 0.0f;
	runtimeAutomaticBurstScale = 1.0f;
	runtimeAutomaticRewindRequestRemaining = 0.0f;
	runtimeAutomaticFastForwardRequestRemaining = 0.0f;
	runtimeNightFactor = 0.0f;
	runtimeNightWarningProgress = 0.0f;
	runtimeNightExposure = 0.0f;
	runtimeNightShadowVisibility = 1.0f;
	runtimeNightShadowFade = 0.0f;
	runtimeNightDamagePerSecond = 0.0f;
	runtimeNightWarning = false;
	runtimeNightDanger = false;
	runtimeNightEvaluationValid = false;
	runtimeNightGameOverFired = false;
	runtimeNightPreviousSunElevationDegrees = 90.0f;
	runtimeNightSunDirectionInitialized = false;
	runtimeNightSunDescending = false;
	runtimeGaugeDepletedLock = false;
	runtimeGaugeDepletedHoldRemaining = 0.0f;
	runtimeAutomaticCooldownRemaining = 0.0f;
	runtimeAutomaticCooldownTotal = 0.0f;
	runtimeGaugeDeniedFlash = 0.0f;
	runtimeGaugeLowTickTimer = 0.0f;
	runtimeStatus = enabled ? "Time Controller待機中" : "Time Controller無効";
}

void ECS::cmp_TimeController::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	EditorTime_Gauge();
	EditorTime_Dial();
	EditorTime_Automatic();
	EditorTime_TimeWarp();
	EditorTime_Hud();
	EditorTime_Audio();
	EditorTime_Night();
	EditorTime_Runtime();
}

// 時間ゲージと時間効果 (倍率・巻き戻し履歴)。
void ECS::cmp_TimeController::EditorTime_Gauge()
{
	ImGui::SeparatorText("時間ゲージ");
	ImGui::DragFloat("ゲージ最大値###Gauge Max", &gaugeMax, 0.5f, 0.001f, 1000000.0f, "%.2f");
	ImGui::DragFloat("初期ゲージ###Initial Gauge", &initialGauge, 0.5f, 0.0f, gaugeMax, "%.2f");
	ImGui::Checkbox("通常時間で自動回復", &rechargeInNormalTime);
	ImGui::DragFloat("回復 / 秒", &rechargePerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	ImGui::DragFloat("停止 消費 / 秒", &pauseDrainPerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	ImGui::DragFloat("加速 消費 / 秒", &fastForwardDrainPerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	ImGui::DragFloat("巻き戻し 消費 / 秒", &rewindDrainPerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	ImGui::Checkbox("空になったら通常時間へ戻す", &autoReturnToNormalWhenEmpty);
	ImGui::Checkbox("Play開始時にゲージを初期化", &resetGaugeOnPlay);

	ImGui::SeparatorText("時間効果");
	ImGui::DragFloat("加速倍率", &fastForwardScale, 0.05f, 1.0f, 8.0f, "x%.2f");
	ImGui::DragFloat("巻き戻し再生速度", &rewindPlaybackSpeed, 0.05f, 0.05f, 8.0f, "x%.2f");
	ImGui::DragFloat("履歴秒数", &historySeconds, 0.1f, 0.25f, 60.0f, "%.2f sec");
	ImGui::DragFloat("履歴記録Hz", &historyRecordRateHz, 1.0f, 10.0f, 240.0f, "%.0f Hz");
	ImGui::Checkbox("ギミックを自動で巻き戻し対象にする", &autoTrackEnemiesAndGimmicks);
	ImGui::SetItemTooltip("cmp_MovingWall を持つEntityを、cmp_TimeRewindable無しでも履歴へ記録します。");
	ImGui::TextWrapped("上記以外の巻き戻し対象はcmp_TimeRewindableを追加したEntityだけです。Playerや全Transformを自動登録する例外処理はありません。対象選択がComponentで明示されるため、意図しないEntityは巻き戻りません。");
	ImGui::TextWrapped("Scene ReloadとCheckpointの有効化/解除は時間履歴の境界です。中間地点復帰後に死亡前へ巻き戻る不整合を防ぐため、古い履歴を自動破棄します。");
}

// つまみ式の手動時間操作UI。
void ECS::cmp_TimeController::EditorTime_Dial()
{
	ImGui::SeparatorText("つまみ式時間操作UI");
	ImGui::Checkbox("E/指定キーで時間操作UI", &dialUiEnabled);
	ImGui::Checkbox("Play開始時はNode Unlockまで時間操作を禁止", &requireNodeUnlockForManipulation);
	ImGui::TextWrapped("ステージ開始/リトライ演出があるSceneではON推奨。演出終了ノードから Unlock Time Manipulation Input を接続してください。");
	ImGui::DragInt("UI Toggle キー (VK)###UI Toggle Key (VK)", &dialToggleKey, 1.0f, 1, 255);
	ImGui::DragFloat("UI 中央 X###UI Center X", &dialUiCenterX, 0.005f, 0.0f, 1.0f, "%.3f");
	ImGui::DragFloat("UI 中央 Y###UI Center Y", &dialUiCenterY, 0.005f, 0.0f, 1.0f, "%.3f");
	ImGui::DragFloat("ダイヤル半径###Dial Radius", &dialUiRadius, 1.0f, 40.0f, 400.0f, "%.0f px");
	ImGui::DragFloat("ダイヤル最大角度###Dial Max Angle", &dialMaxAngleDegrees, 1.0f, 45.0f, 175.0f, "%.0f deg");
	ImGui::DragFloat("ダイヤルのデッドゾーン###Dial Dead Zone", &dialDeadZoneDegrees, 0.5f, 0.0f, dialMaxAngleDegrees - 1.0f, "%.1f deg");
	ImGui::DragFloat("太陽時刻 最大速度", &dialTimeHoursPerSecond, 0.1f, 0.0f, 24.0f, "%.2f hour/sec");
	ImGui::DragFloat("つまみ最大 加速倍率", &dialMaxFastForwardScale, 0.05f, 1.0f, 8.0f, "x%.2f");
	ImGui::DragFloat("つまみ最大 巻き戻し速度", &dialMaxRewindPlaybackSpeed, 0.05f, 0.05f, 8.0f, "x%.2f");
	ImGui::Checkbox("ゲージ0でUIを閉じる", &dialCloseWhenGaugeEmpty);
	ImGui::InputText("ダイヤル UI テクスチャ###Dial UI Texture", &dialUiTexturePath);
	ImGui::DragFloat("ダイヤルテクスチャ拡大率###Dial Texture Scale", &dialUiTextureScale, 0.01f, 0.25f, 3.0f, "x%.2f");
	ImGui::SliderFloat("ダイヤルテクスチャ不透明度###Dial Texture Opacity", &dialUiTextureOpacity, 0.0f, 1.0f, "%.2f");
	ImGui::TextWrapped("中央=時間停止 / 時計回り=未来へ加速 / 反時計回り=過去へ巻き戻し。時間操作UI中はTPS/FPSとMouseCursorの中央固定を遮断し、絶対座標カーソルでつまみを操作します。UI中もPlayerの日向判定と消失ゲージは現在の太陽方向で更新します。");
}

// 1/2 キーの自動時間操作 (溜め・速度・ゲージ消費・演出)。
void ECS::cmp_TimeController::EditorTime_Automatic()
{
	ImGui::SeparatorText("自動時間操作（手動機能へ追加）");
	ImGui::Checkbox("1/2で自動時間操作", &automaticKeySelectionEnabled);
	ImGui::DragInt("自動巻き戻し Key (VK)", &automaticRewindKey, 1.0f, 1, 255);
	ImGui::DragInt("自動加速 Key (VK)", &automaticFastForwardKey, 1.0f, 1, 255);
	ImGui::Checkbox("溜めた分だけ進む", &automaticChargeEnabled);
	ImGui::TextWrapped("ONの間、1/2は押しっぱなしで溜めて、離した瞬間に溜めた分だけ再生します。OFFなら従来どおり1回押すと開始・もう1回で終了のトグルです。");
	ImGui::DragFloat("溜め上限", &automaticChargeMaxSeconds, 0.05f, 0.05f, 30.0f, "%.2f");
	ImGui::DragFloat("溜まる速さ / 実秒", &automaticChargeGainPerSecond, 0.05f, 0.05f, 20.0f, "x%.2f");
	ImGui::TextDisabled("上限%.2f を %.2f 秒の押しっぱなしで溜めきります。",
		automaticChargeMaxSeconds,
		automaticChargeMaxSeconds / std::max(automaticChargeGainPerSecond, 0.01f));
	ImGui::DragFloat("溜め1秒あたりの再生秒", &automaticChargePlaybackRatio, 0.01f, 0.05f, 10.0f, "x%.2f");
	ImGui::DragFloat("暴発とみなす溜め (秒)", &automaticChargeMinSeconds, 0.01f, 0.0f, 1.0f, "%.2f");
	ImGui::DragFloat("溜め中の消費 / 秒", &automaticChargeDrainPerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	ImGui::DragFloat("出だしの速さ (倍)", &automaticChargeBurstPeak, 0.05f, 1.0f, 30.0f, "x%.2f");
	ImGui::SliderFloat("減速の効き", &automaticChargeBurstDecayPower, 0.20f, 4.0f, "%.2f");
	ImGui::TextWrapped("離した瞬間に最高速で飛び出し、そこから徐々に減速して止まります。進む時間の合計は溜めた量のままで、速度カーブだけが変わります。1.0で線形、大きいほど出だしの落ち方が急になります。");
	ImGui::Text("溜め: %.2f 秒 (mode %d) / 残り再生: %.2f / %.2f 秒 / 現在 x%.2f",
		runtimeAutomaticChargeSeconds, runtimeAutomaticChargeMode,
		runtimeAutomaticPlaybackRemaining, runtimeAutomaticPlaybackTotal, runtimeAutomaticBurstScale);
	ImGui::DragFloat("自動巻き戻し速度", &automaticRewindPlaybackSpeed, 0.01f, 0.05f, 8.0f, "x%.2f");
	ImGui::DragFloat("自動加速倍率", &automaticFastForwardScale, 0.01f, 1.0f, 8.0f, "x%.2f");
	ImGui::Checkbox("太陽時刻も自動速度倍率に同期", &automaticSyncSunToPlaybackSpeed);
	ImGui::BeginDisabled(automaticSyncSunToPlaybackSpeed);
	ImGui::DragFloat("自動 太陽時刻絶対速度（同期OFF）", &automaticTimeHoursPerSecond, 0.01f, 0.0f, 24.0f, "%.2f hour/sec");
	ImGui::EndDisabled();
	ImGui::TextWrapped("同期ONではEnvironmentの通常AutoTime速度に、自動巻き戻し/加速の倍率を1回だけ掛けます。設定倍率より太陽だけ速く進む状態を防ぎます。");
	ImGui::SeparatorText("自動操作のゲージ消費");
	ImGui::DragFloat("自動巻き戻し 消費 / 秒", &automaticRewindDrainPerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	ImGui::DragFloat("自動加速 消費 / 秒", &automaticFastForwardDrainPerSecond, 0.1f, 0.0f, 1000000.0f, "%.2f");
	{
		const float drain = std::max(automaticRewindDrainPerSecond, automaticFastForwardDrainPerSecond);
		if (drain > 0.0001f)
			ImGui::TextDisabled("満タンから連続 %.1f 秒 / 空から全回復 %.1f 秒",
				gaugeMax / drain,
				rechargePerSecond > 0.0001f ? gaugeMax / rechargePerSecond + gaugeDepletedHoldSeconds : 0.0f);
	}
	ImGui::DragFloat("次の操作までの待ち", &automaticCooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f sec");
	ImGui::SetItemTooltip("自動操作を終えてから、次の巻き戻し/早送りを始められるまでの実秒。操作中の巻き戻し⇔早送りの切替には掛かりません。");
	ImGui::Text("待ち残り: %.2f sec", runtimeAutomaticCooldownRemaining);
	ImGui::TextWrapped("自動操作だけに使う消費量です。手動ダイアルの『巻き戻し/加速 消費 / 秒』とは独立しています。0にすると消費しません。");
	ImGui::Checkbox("自動操作中の画面演出", &automaticModeOverlayEnabled);
	ImGui::DragFloat("自動操作 開始演出秒数", &automaticModePresentationSeconds, 0.05f, 0.05f, 5.0f, "%.2f sec");
	ImGui::Checkbox("旧仕様: 回転テクスチャを貼る###旧仕様: 回転Textureを貼る", &automaticOverlayUseTexture);
	ImGui::BeginDisabled(!automaticOverlayUseTexture);
	ImGui::InputText("自動巻き戻しのオーバーレイテクスチャ", &automaticRewindOverlayTexturePath);
	ImGui::InputText("自動加速のオーバーレイテクスチャ", &automaticFastForwardOverlayTexturePath);
	ImGui::DragFloat("自動演出テクスチャの拡大率", &automaticOverlayTextureScale, 0.01f, 0.50f, 2.0f, "x%.2f");
	ImGui::SliderFloat("自動演出テクスチャの不透明度", &automaticOverlayTextureOpacity, 0.0f, 1.0f, "%.2f");
	ImGui::EndDisabled();
	ImGui::TextWrapped("通常操作中でも1で自動巻き戻し、2で自動加速を直接開始できます。自動操作中はPlayerとカメラを通常速度で操作できます。同じ数字キーで終了、反対キーで切替、Eで手動ダイアルへ移行します。");
}

// 時間操作中の画面演出 (Pixel Shader)。
void ECS::cmp_TimeController::EditorTime_TimeWarp()
{
	ImGui::SeparatorText("時間操作の画面演出（Shader）");
	ImGui::Checkbox("時間操作中の画面演出を出す", &timeWarpEffectEnabled);
	ImGui::TextWrapped("時計盤・時環・流線・粒までをPixel Shaderで組み立てます。巻き戻しは内向きに青、加速は外向きに金、停止は霜の色へ寄ります。Textureは使いません。");
	ImGui::BeginDisabled(!timeWarpEffectEnabled);
	ImGui::Checkbox("NodeGraphのモード切替でも出す", &timeWarpFollowNodeMode);
	ImGui::Checkbox("ダイアル中心へ寄せる", &timeWarpFollowDialCenter);
	ImGui::SliderFloat("手動ダイアル中の強さ", &timeWarpDialIntensity, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("自動操作中の強さ", &timeWarpAutomaticIntensity, 0.0f, 1.0f, "%.2f");
	ImGui::DragFloat("フェードイン速さ", &timeWarpFadeInSpeed, 0.1f, 0.0f, 60.0f, "%.1f");
	ImGui::DragFloat("フェードアウト速さ", &timeWarpFadeOutSpeed, 0.1f, 0.0f, 60.0f, "%.1f");
	ImGui::DragFloat("切替の衝撃波 秒数", &timeWarpFlashSeconds, 0.01f, 0.0f, 3.0f, "%.2f sec");
	ImGui::SliderFloat("画面端の開始半径", &timeWarpVignetteStart, 0.02f, 0.95f, "%.2f");
	ImGui::SliderFloat("画面端の幅", &timeWarpVignetteWidth, 0.05f, 1.50f, "%.2f");
	ImGui::DragFloat("時環の密度", &timeWarpRingDensity, 0.1f, 0.5f, 48.0f, "%.1f");
	ImGui::DragFloat("時環の流れる速さ", &timeWarpRingSpeed, 0.01f, 0.0f, 6.0f, "%.2f");
	ImGui::SliderFloat("流線の強さ", &timeWarpStreakStrength, 0.0f, 3.0f, "%.2f");
	ImGui::SliderFloat("時計盤の濃さ", &timeWarpClockOpacity, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("時計盤の大きさ", &timeWarpClockScale, 0.30f, 2.50f, "x%.2f");
	ImGui::SliderFloat("粒の強さ", &timeWarpGrainStrength, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("巻き戻しの走査線", &timeWarpScanlineStrength, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("輪郭のうねり", &timeWarpSwirlStrength, 0.0f, 3.0f, "%.2f");
	ImGui::SliderFloat("全体の不透明度", &timeWarpAlphaScale, 0.0f, 2.0f, "x%.2f");
	ImGui::ColorEdit4("巻き戻し 外周色", &timeWarpRewindEdgeColor.x);
	ImGui::ColorEdit4("巻き戻し 芯色", &timeWarpRewindCoreColor.x);
	ImGui::ColorEdit4("加速 外周色", &timeWarpForwardEdgeColor.x);
	ImGui::ColorEdit4("加速 芯色", &timeWarpForwardCoreColor.x);
	ImGui::ColorEdit4("停止色", &timeWarpPauseColor.x);
	ImGui::ColorEdit4("衝撃波の色", &timeWarpFlashColor.x);
	ImGui::EndDisabled();
}

// 左上の時間ゲージHUDと、ゲージ枯渇・残量警告。
void ECS::cmp_TimeController::EditorTime_Hud()
{
	ImGui::SeparatorText("左上の時間ゲージHUD");
	ImGui::Checkbox("常時表示HUD", &stageGaugeHudEnabled);
	ImGui::DragFloat("HUD オフセット X###HUD Offset X", &stageGaugeHudOffsetX, 1.0f, 0.0f, 4096.0f, "%.0f px");
	ImGui::DragFloat("HUD オフセット Y###HUD Offset Y", &stageGaugeHudOffsetY, 1.0f, 0.0f, 4096.0f, "%.0f px");
	ImGui::DragFloat("HUD 拡大率###HUD Scale", &stageGaugeHudScale, 0.01f, 0.35f, 3.0f, "x%.2f");
	ImGui::InputText("HUD フレームテクスチャ###HUD Frame Texture", &stageGaugeFrameTexturePath);
	ImGui::InputText("HUD 塗りテクスチャ###HUD Fill Texture", &stageGaugeFillTexturePath);
	ImGui::InputText("HUD Depleted 塗りテクスチャ###HUD Depleted Fill Texture", &stageGaugeDepletedFillTexturePath);
	ImGui::InputText("HUD Icon テクスチャ###HUD Icon Texture", &stageGaugeIconTexturePath);
	ImGui::InputText("HUD 固定 Icon テクスチャ###HUD Lock Icon Texture", &stageGaugeLockIconTexturePath);
	ImGui::DragFloat("ゲージ枯渇 0固定秒数", &gaugeDepletedHoldSeconds, 0.05f, 0.0f, 20.0f, "%.2f sec");
	ImGui::Checkbox("枯渇後は全回復まで再使用禁止", &gaugeRequireFullRechargeAfterDepletion);
	ImGui::Checkbox("残りわずかの警告", &gaugeLowWarningEnabled);
	ImGui::BeginDisabled(!gaugeLowWarningEnabled);
	ImGui::SliderFloat("警告を出す残量", &gaugeLowThreshold, 0.0f, 0.95f, "%.2f");
	ImGui::Checkbox("残りわずかで刻む音", &gaugeLowTickEnabled);
	ImGui::EndDisabled();
}

// 時間操作の音 (音程・音量・効果音ファイル)。
void ECS::cmp_TimeController::EditorTime_Audio()
{
	ImGui::SeparatorText("時間操作の音");
	ImGui::Checkbox("時間操作で音を変える", &timeAudioEnabled);
	ImGui::BeginDisabled(!timeAudioEnabled);
	ImGui::TextDisabled("音程はオクターブ（-1 で1オクターブ下、+1 で1オクターブ上）。メニューの音には掛けません。");
	ImGui::SliderFloat("巻き戻しの音程", &timeAudioRewindPitch, -1.0f, 1.0f, "%.2f oct");
	ImGui::SliderFloat("巻き戻しのゆらぎ", &timeAudioRewindFlutter, 0.0f, 0.3f, "%.3f oct");
	ImGui::SliderFloat("巻き戻しの音量", &timeAudioRewindVolume, 0.0f, 2.0f, "x%.2f");
	ImGui::SliderFloat("巻き戻しのこもり", &timeAudioRewindMuffle, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("早送り最速の音程", &timeAudioForwardPitchMax, -1.0f, 1.0f, "%.2f oct");
	ImGui::SliderFloat("停止の音程", &timeAudioPausePitch, -1.0f, 1.0f, "%.2f oct");
	ImGui::SliderFloat("停止の音量", &timeAudioPauseVolume, 0.0f, 2.0f, "x%.2f");
	ImGui::SliderFloat("停止のこもり", &timeAudioPauseMuffle, 0.0f, 1.0f, "%.2f");
	ImGui::DragFloat("停止で音程が落ちきる秒数", &timeAudioStopSeconds, 0.01f, 0.02f, 3.0f, "%.2f 秒");
	ImGui::SliderFloat("切り替えの効果音の音量", &timeAudioSeVolume, 0.0f, 2.0f, "x%.2f");
	ImGui::SliderFloat("操作中の環境音の音量", &timeAudioLoopVolume, 0.0f, 2.0f, "x%.2f");
	ImGui::DragFloat("ダイアルのカチ音の間隔", &timeAudioDialTickDegrees, 0.5f, 0.0f, 90.0f, "%.1f 度");
	if (ImGui::TreeNode("操作中の環境音ファイル（ループ。切り替えの効果音は時計の cmp_SoundEmitter の Cue とノードで鳴らす）"))
	{
		ImGui::InputText("巻き戻し中（ループ）", &timeAudioRewindLoopPath);
		ImGui::InputText("早送り中（ループ）", &timeAudioForwardLoopPath);
		ImGui::InputText("停止中（ループ）", &timeAudioPauseLoopPath);
		ImGui::TreePop();
	}
	ImGui::EndDisabled();
}

// 夜の危険 (日没後の致死カウント)。
void ECS::cmp_TimeController::EditorTime_Night()
{
	ImGui::SeparatorText("夜の危険 / Node Signal");
	ImGui::Checkbox("夜危険有効###Night Danger Enabled", &nightDangerEnabled);
	ImGui::DragFloat("夜 Damage 太陽 Elevation (度)###Night Damage Sun Elevation (deg)", &nightDangerSunElevationDegrees, 0.25f, -89.0f, 89.0f, "%.2f deg");
	ImGui::DragFloat("夜警告 Lead 角度 (度)###Night Warning Lead Angle (deg)", &nightWarningLeadDegrees, 0.25f, 0.0f, 45.0f, "%.2f deg");
	ImGui::Checkbox("警告のみ中夜 Approaches###Warning Only While Night Approaches", &nightWarningOnlyWhenApproaching);
	ImGui::DragFloat("夜 GameOver 秒###Night GameOver Seconds", &nightDangerSeconds, 0.05f, 0.05f, 60.0f, "%.2f sec");
	ImGui::BeginDisabled();
	ImGui::DragFloat("夜影フェード秒 (Legacy)###Night Shadow Fade Seconds (Legacy)", &nightShadowFadeSeconds, 0.01f, 0.05f, 2.0f, "%.2f sec");
	ImGui::EndDisabled();
	ImGui::TextWrapped("0度は太陽が地平線上（方向Y=0）です。初期値0度ではYが0以下になったフレームに影を即時0%へ切り替え、同じフレームから夜ダメージを開始します。警告 Only While 夜間 ApproachesをONにすると、朝日が昇って危険域から抜ける途中では接近警告を再表示しません。");
}

// 実行中の状態表示。
void ECS::cmp_TimeController::EditorTime_Runtime()
{
	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("ゲージ: %.2f / %.2f", runtimeGauge, gaugeMax);
	ImGui::ProgressBar(gaugeMax > 0.0f ? runtimeGauge / gaugeMax : 0.0f, ImVec2(-1.0f, 0.0f));
	ImGui::Text("ゲージロック: %s / 保持: %.2f秒", runtimeGaugeDepletedLock ? "LOCKED" : "READY", runtimeGaugeDepletedHoldRemaining);
	const auto mode = GamePauseState::GetTimeFlowMode();
	const char* modeText = mode == GamePauseState::TimeFlowMode::Paused ? "Paused"
		: mode == GamePauseState::TimeFlowMode::FastForward ? "Fast Forward"
		: mode == GamePauseState::TimeFlowMode::Rewind ? "Rewind" : "Normal";
	ImGui::Text("モード: %s", modeText);
	ImGui::Text("入力許可: %s", GameSharedState::IsTimeManipulationInputAllowed() ? "UNLOCKED" : "LOCKED");
	ImGui::Text("ダイヤル: %s / %.1f deg / %.2f", runtimeDialOpen ? "OPEN" : "CLOSED", runtimeDialAngleDegrees, runtimeDialNormalized);
	ImGui::Text("自動: %s", runtimeAutomaticMode == 1 ? "REWIND" : runtimeAutomaticMode == 2 ? "FAST FORWARD" : "OFF");
	ImGui::Text("自動適用値: x%.2f / Sun %.3f hour/sec", runtimeAutomaticEffectivePlaybackScale, runtimeAutomaticEffectiveSunHoursPerSecond);
	ImGui::Text("ワープ: %s / %.2f / flow %.2f / speed %.2f",
		runtimeWarpSourceMode == 1 ? "REWIND" : runtimeWarpSourceMode == 2 ? "FAST FORWARD" : runtimeWarpSourceMode == 3 ? "PAUSE" : "OFF",
		runtimeWarpIntensity, runtimeWarpFlow, runtimeWarpSpeed01);
	ImGui::Text("時刻進行速度: %.3f hour/sec / Base: %.3f hour/sec", GamePauseState::GetTimeOfDayManipulationRate(), GamePauseState::GetTimeOfDayBaseAutoRate());
	const float runtimeSunHeight = GamePauseState::GetTimeOfDaySunHeight();
	constexpr float kRadiansToDegrees = 57.29577951308232f;
	const float runtimeSunElevationDegrees = std::asin(std::clamp(runtimeSunHeight, -1.0f, 1.0f)) * kRadiansToDegrees;
	ImGui::Text("太陽高度Y: %.4f / Elevation: %.2f deg / Threshold: %.2f deg",
		runtimeSunHeight, runtimeSunElevationDegrees, nightDangerSunElevationDegrees);
	ImGui::Text("夜間係数: %.3f / 警告: %s (%.2f) / 危険: %s",
		runtimeNightFactor, runtimeNightWarning ? "true" : "false", runtimeNightWarningProgress, runtimeNightDanger ? "true" : "false");
	ImGui::Text("太陽方向: %s / 前回の太陽高度: %.2f deg",
		runtimeNightSunDirectionInitialized
			? (runtimeNightSunDescending ? "DESCENDING (night approaching)" : "ASCENDING / STABLE")
			: "INITIALIZING",
		runtimeNightPreviousSunElevationDegrees);
	ImGui::Text("影の可視率: %.3f / ダメージ: %.3f per sec / 通知済み: %s",
		runtimeNightShadowVisibility, runtimeNightDamagePerSecond, runtimeNightEvaluationValid ? "true" : "false");
	ImGui::ProgressBar(runtimeNightExposure, ImVec2(-1.0f, 0.0f), "Night Exposure");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
}

namespace HRGen_cmp_TimeController
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TimeController);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1020;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_TimeController>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_TimeController>(e)) w.Emplace<ECS::cmp_TimeController>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_TimeController>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_TimeController>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_TimeController>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_TimeController>(e); if (!c) c = w.Emplace<ECS::cmp_TimeController>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_TimeController(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(host, cmp_TimeController,
		HRGen_cmp_TimeController::kCategory, HRGen_cmp_TimeController::kOrder,
		&HRGen_cmp_TimeController::Has, &HRGen_cmp_TimeController::Add, &HRGen_cmp_TimeController::Remove, &HRGen_cmp_TimeController::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(HRGen_cmp_TimeController::kTypeKey, HRGen_cmp_TimeController::kOrder, ownerId,
		&HRGen_cmp_TimeController::Has, &HRGen_cmp_TimeController::Add, &HRGen_cmp_TimeController::Save, &HRGen_cmp_TimeController::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TimeController::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TimeController::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
