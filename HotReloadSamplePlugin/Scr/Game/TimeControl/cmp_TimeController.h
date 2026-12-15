#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/Runtime/GamePauseState.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// Sceneに原則1つ置く時間制御マネージャー。
	// ゲージ、消費量、加速倍率、巻き戻し履歴長をまとめて設定する。
	struct cmp_TimeController final : public IComponent
	{
		bool enabled = true;

		// ゲージの調整値の版。保存済みSceneの値が古い版なら、読み込み時に今の版の値へ置き換える。
		// ヘッダーの既定値を変えても保存済みSceneはJSONの値で上書きされるため、ここで一度だけ移行する。
		static constexpr int kGaugeBalanceVersion = 2;
		int gaugeBalanceVersion = kGaugeBalanceVersion;

		float gaugeMax = 100.0f;
		float initialGauge = 100.0f;
		float rechargePerSecond = 14.0f;
		bool rechargeInNormalTime = true;
		float pauseDrainPerSecond = 12.0f;
		float fastForwardDrainPerSecond = 18.0f;
		float rewindDrainPerSecond = 25.0f;
		bool autoReturnToNormalWhenEmpty = true;
		bool resetGaugeOnPlay = true;

		float fastForwardScale = 2.0f;
		float rewindPlaybackSpeed = 1.0f;
		float historySeconds = 6.0f;
		float historyRecordRateHz = 60.0f;

		// 巻き戻し対象は原則cmp_TimeRewindableを付けたEntityだけ。
		// Controllerは対象Entityを暗黙選択せず、履歴長と記録Hzだけを管理する。
		//
		// 例外がこのフラグ。ギミック(cmp_MovingWall)は
		// ステージ中に大量に置かれ、1体ずつ手で登録すると付け忘れがそのまま
		// 「巻き戻らないギミック」になる。ONの間は自動で履歴対象に含める。
		// cmp_TimeRewindableを明示的に付けたEntityは、常にそちらの設定が優先される。
		bool autoTrackEnemiesAndGimmicks = true;

		// Eで開く、つまみ式時間操作UI。中央=停止 / 時計回り=加速 / 反時計回り=巻き戻し。
		bool dialUiEnabled = false; // 時のダイアルは使わない（早送り E・巻き戻し Q だけ）
		// trueならPlay/Scene Reload開始時はロック。NodeGraphのUnlockノードで通常プレイ開始を明示する。
		bool requireNodeUnlockForManipulation = false;
		int dialToggleKey = 82; // 'R'（Eは自動加速キーへ割り当てたため移動）
		float dialUiCenterX = 0.5f;
		float dialUiCenterY = 0.78f;
		float dialUiRadius = 105.0f;
		float dialMaxAngleDegrees = 145.0f;
		float dialDeadZoneDegrees = 8.0f;
		float dialTimeHoursPerSecond = 3.6f;
		float dialMaxFastForwardScale = 5.0f;
		float dialMaxRewindPlaybackSpeed = 4.0f;
		bool dialCloseWhenGaugeEmpty = true;
		std::string dialUiTexturePath = "Asset/Texture/MyGame/TimeControl/time_dial_frame.png";
		float dialUiTextureScale = 1.0f;
		float dialUiTextureOpacity = 1.0f;

		// 手動ダイアルとは独立した自動操作。通常操作中でもQ/Eから直接開始でき、
		// Player操作へ戻したまま世界だけを巻き戻し / 加速する。
		bool automaticKeySelectionEnabled = true;
		int automaticRewindKey = 81;      // 'Q'
		int automaticFastForwardKey = 69; // 'E'
		// 押している間だけ溜めて、離した瞬間に溜めた分だけ進む / 戻す。
		// OFFにすると従来どおり、1回押すと開始・もう1回押すと終了のトグルになる。
		// 既定はOFF。溜め方式は操作感が重くなるため、通常はトグルを使う。
		bool automaticChargeEnabled = false;
		// 溜められる上限（溜め量）。
		float automaticChargeMaxSeconds = 3.00f;
		// 押している実1秒あたり、どれだけ溜まるか。
		// 2.5なら実1.2秒で上限3.0まで溜まる。押しっぱなしの待ち時間を短くしたい時に上げる。
		float automaticChargeGainPerSecond = 2.50f;
		// 溜め1秒あたり、何秒ぶん再生するか。1.0なら押した時間と同じだけ進む。
		float automaticChargePlaybackRatio = 1.00f;
		// これ未満の溜めは暴発とみなして捨てる。
		float automaticChargeMinSeconds = 0.06f;
		// 溜めている間のゲージ消費 / 秒。0なら溜めるだけならゲージを使わない。
		float automaticChargeDrainPerSecond = 0.0f;
		// 再生の速度カーブ。1.0で等速。
		// 1.0より大きくすると、離した瞬間に最高速で飛び出して徐々に減速する。
		// 進む時間の合計はどちらでも溜めた量のままで、速度プロファイルだけが変わる。
		float automaticChargeBurstPeak = 1.00f;
		// 減速の効き。1.0で線形、大きいほど最初の落ち方が急で、後半に長い尾を引く。
		float automaticChargeBurstDecayPower = 1.00f;

		float automaticRewindPlaybackSpeed = 5.00f;
		float automaticFastForwardScale = 5.00f;
		// ONならEnvironmentの通常AutoTime速度へ上記倍率を1回だけ掛ける。
		// Stage1-1基準の通常速度0.50 hour/secと自動再生倍率を共有することで、
		// ゲーム側の早送り/巻き戻しと太陽の移動速度を同じ比率に揃える。
		bool automaticSyncSunToPlaybackSpeed = true;
		// 同期OFF時に使う絶対速度（ゲーム内時間 / 実秒）。
		float automaticTimeHoursPerSecond = 2.00f;
		// 自動操作は手動ダイアルとは別のゲージ消費量を使う。
		// 0にすると、その自動操作ではゲージを消費しない。
		// 満タンから連続で約6.7秒。
		float automaticRewindDrainPerSecond = 15.0f;
		float automaticFastForwardDrainPerSecond = 15.0f;
		// 自動操作を終えてから、次の操作を始められるまでの待ち（実秒）。巻き戻し⇔早送りの切替には掛けない。
		float automaticCooldownSeconds = 0.80f;
		bool automaticModeOverlayEnabled = true;
		float automaticModePresentationSeconds = 0.90f;
		std::string automaticRewindOverlayTexturePath = "Asset/Texture/MyGame/TimeControl/auto_rewind_overlay.png";
		std::string automaticFastForwardOverlayTexturePath = "Asset/Texture/MyGame/TimeControl/auto_fast_forward_overlay.png";
		float automaticOverlayTextureScale = 1.85f;
		float automaticOverlayTextureOpacity = 0.90f;

		// 時間操作中の全画面演出。Textureを貼らず、時計盤・時環・流線・粒までを
		// すべてPixel Shader（TimeWarpOverlayShader）で組み立てる。
		bool timeWarpEffectEnabled = true;
		// 旧仕様の回転Texture。既定はOFF。Shaderを切りたい時だけONへ戻す。
		bool automaticOverlayUseTexture = false;
		// NodeGraphのSet Time Modeなど、ダイアル/自動操作以外の切替でも演出を出す。
		bool timeWarpFollowNodeMode = true;
		// ダイアルを開いている間は、ダイアルの中心へ演出の中心を寄せる。
		bool timeWarpFollowDialCenter = true;
		float timeWarpDialIntensity = 1.00f;
		float timeWarpAutomaticIntensity = 0.82f;
		float timeWarpFadeInSpeed = 11.0f;
		float timeWarpFadeOutSpeed = 5.0f;
		// 開始・切替の瞬間に走る衝撃波の長さ。
		float timeWarpFlashSeconds = 0.42f;
		// 画面端のうねり。中央は常に抜けたままにする。
		float timeWarpVignetteStart = 0.52f;
		float timeWarpVignetteWidth = 0.60f;
		// 同心の時環。密度と流れる速さ。
		float timeWarpRingDensity = 7.0f;
		float timeWarpRingSpeed = 0.55f;
		// 放射する流線。巻き戻しは内向き、加速は外向きへ流れる。
		float timeWarpStreakStrength = 0.85f;
		// 中央の時計盤。0にすると文字盤と針を出さない。
		float timeWarpClockOpacity = 0.55f;
		float timeWarpClockScale = 1.00f;
		float timeWarpGrainStrength = 0.30f;
		// 巻き戻し中のフィルム走査線とトラッキング帯。
		float timeWarpScanlineStrength = 0.65f;
		float timeWarpSwirlStrength = 0.70f;
		float timeWarpAlphaScale = 1.00f;
		DirectX::XMFLOAT4 timeWarpRewindEdgeColor{ 0.08f, 0.32f, 0.72f, 1.0f };
		DirectX::XMFLOAT4 timeWarpRewindCoreColor{ 0.52f, 0.86f, 1.00f, 1.0f };
		DirectX::XMFLOAT4 timeWarpForwardEdgeColor{ 0.62f, 0.26f, 0.03f, 1.0f };
		DirectX::XMFLOAT4 timeWarpForwardCoreColor{ 1.00f, 0.82f, 0.38f, 1.0f };
		DirectX::XMFLOAT4 timeWarpPauseColor{ 0.34f, 0.46f, 0.62f, 1.0f };
		DirectX::XMFLOAT4 timeWarpFlashColor{ 0.92f, 0.97f, 1.00f, 1.0f };

		// 常時表示の時間ゲージHUD。左上に描画し、現在量・枯渇ロック・使用可能状態を示す。
		bool stageGaugeHudEnabled = true;
		float stageGaugeHudOffsetX = 24.0f;
		float stageGaugeHudOffsetY = 24.0f;
		float stageGaugeHudScale = 0.78f;
		std::string stageGaugeFrameTexturePath = "Asset/Texture/MyGame/TimeControl/time_gauge_frame.png";
		std::string stageGaugeFillTexturePath = "Asset/Texture/MyGame/TimeControl/time_gauge_fill.png";
		std::string stageGaugeDepletedFillTexturePath = "Asset/Texture/MyGame/TimeControl/time_gauge_fill_depleted.png";
		std::string stageGaugeIconTexturePath = "Asset/Texture/MyGame/TimeControl/time_gauge_icon.png";
		std::string stageGaugeLockIconTexturePath = "Asset/Texture/MyGame/TimeControl/time_gauge_lock.png";
		float gaugeDepletedHoldSeconds = 0.55f;
		bool gaugeRequireFullRechargeAfterDepletion = true;
		// 残りわずかの警告。ゲージ割合がこれを下回るとHUDが赤く脈打ち、操作中は画面演出も赤く明滅する。
		bool gaugeLowWarningEnabled = true;
		float gaugeLowThreshold = 0.30f;
		// 残りわずかで操作している間、時計の刻む音を鳴らす。減るほど間隔が詰まる。
		bool gaugeLowTickEnabled = true;

		// ---- 時間操作の音 ----
		// 止める・戻す・進めている間、全ての音（BGM・効果音。メニューの音を除く）の音程と音量を変え、
		// 停止と巻き戻しでは高い音を削ってこもらせる。切り替えの瞬間の効果音と、操作中の環境音も鳴らす。
		bool timeAudioEnabled = true;
		float timeAudioRewindPitch = -0.40f;      // 巻き戻し中の音程（オクターブ）
		float timeAudioRewindFlutter = 0.035f;    // 巻き戻し中のテープのゆらぎ（オクターブ）
		float timeAudioForwardPitchMax = 0.35f;   // 早送り最速時の音程（オクターブ）
		float timeAudioPausePitch = -0.65f;       // 時間停止中の音程（オクターブ）
		float timeAudioPauseVolume = 0.55f;       // 時間停止中の音量
		float timeAudioRewindVolume = 0.85f;      // 巻き戻し中の音量
		float timeAudioPauseMuffle = 0.85f;       // 時間停止中のこもり（0〜1）
		float timeAudioRewindMuffle = 0.50f;      // 巻き戻し中のこもり（0〜1）
		float timeAudioStopSeconds = 0.35f;       // 停止した時に音程が落ちきるまで（テープが止まる感じ）
		float timeAudioSeVolume = 0.80f;          // 切り替えの効果音
		float timeAudioLoopVolume = 0.32f;        // 操作中の環境音
		float timeAudioDialTickDegrees = 12.0f;   // ダイアルを何度回すごとにカチと鳴らすか（0で鳴らさない）
		std::string timeAudioRewindLoopPath = "Asset/Sound/SE/時間操作/time_loop_rewind.wav";
		std::string timeAudioForwardLoopPath = "Asset/Sound/SE/時間操作/time_loop_forward.wav";
		std::string timeAudioPauseLoopPath = "Asset/Sound/SE/時間操作/time_loop_pause.wav";

		// 夜の環境危険。太陽高度角で開始位置を決める。
		// 0度=地平線（太陽方向Y=0）、正数=地平線より上、負数=地平線より下。
		bool nightDangerEnabled = true;
		float nightDangerSunElevationDegrees = 0.0f;
		float nightWarningLeadDegrees = 12.0f;
		// trueなら警告域に入っただけでは表示せず、太陽高度が下降している
		// 「日没へ向かう時」だけWarningを有効にする。Danger自体は方向に関係なく有効。
		bool nightWarningOnlyWhenApproaching = true;
		// 旧Sceneデータ互換用。現在の判定には使用しない。
		float nightWarningStartFactor = 0.08f;
		float nightDangerStartFactor = 0.55f;
		float nightDangerSeconds = 1.10f;
		// 旧データ互換用。影は現在、Danger成立フレームに即時消失してDamageと完全同期する。
		float nightShadowFadeSeconds = 0.22f;

		// Runtime only
		float runtimeGauge = 100.0f;
		bool runtimeInitialized = false;
		// HotReloadでSystemだけ再生成されても、開始演出のInput Gate状態を保持する。
		bool runtimeInputGateAllowed = true;
		int runtimeLastMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
		int runtimePendingMode = static_cast<int>(GamePauseState::TimeFlowMode::Normal);
		bool runtimeHasPendingMode = false;
		bool runtimeWasEmpty = false;
		bool runtimeWasFull = true;
		bool runtimeDialOpen = false;
		bool runtimeDialDragging = false;
		bool runtimeDialLeftMouseWasDown = false;
		bool runtimeDialHasLastMouseAngle = false;
		float runtimeDialLastMouseAngleDegrees = 0.0f;
		float runtimeDialAngleDegrees = 0.0f;
		float runtimeDialNormalized = 0.0f;
		float runtimeDialRewindPlaybackSpeed = 1.0f;
		// 0=None / 1=Automatic Rewind / 2=Automatic Fast Forward
		int runtimeAutomaticMode = 0;
		float runtimeAutomaticPresentationRemaining = 0.0f;
		float runtimeAutomaticEffectivePlaybackScale = 1.0f;
		float runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
		bool runtimeAutomaticRewindKeyWasDown = false;
		bool runtimeAutomaticFastForwardKeyWasDown = false;
		// 短い押下やImGui/Input更新順の差を吸収する自動操作入力バッファ。
		// 溜め方式のRuntime。保存しない。
		float runtimeAutomaticChargeSeconds = 0.0f;
		int runtimeAutomaticChargeMode = 0;      // 0=なし / 1=巻き戻し / 2=加速
		float runtimeAutomaticPlaybackRemaining = 0.0f;
		float runtimeAutomaticPlaybackTotal = 0.0f;
		float runtimeAutomaticBurstScale = 1.0f;

		float runtimeAutomaticRewindRequestRemaining = 0.0f;
		float runtimeAutomaticFastForwardRequestRemaining = 0.0f;
		float runtimeNightFactor = 0.0f;
		float runtimeNightWarningProgress = 0.0f;
		float runtimeNightExposure = 0.0f;
		float runtimeNightShadowVisibility = 1.0f;
		float runtimeNightShadowFade = 0.0f;
		float runtimeNightDamagePerSecond = 0.0f;
		bool runtimeNightWarning = false;
		bool runtimeNightDanger = false;
		bool runtimeNightEvaluationValid = false;
		bool runtimeNightGameOverFired = false;
		float runtimeNightPreviousSunElevationDegrees = 90.0f;
		bool runtimeNightSunDirectionInitialized = false;
		bool runtimeNightSunDescending = false;
		bool runtimeGaugeDepletedLock = false;
		float runtimeGaugeDepletedHoldRemaining = 0.0f;
		float runtimeAutomaticCooldownRemaining = 0.0f;
		float runtimeAutomaticCooldownTotal = 0.0f;
		// 使えない時にキーを押した合図。1→0へ落とし、HUDが赤く弾む。
		float runtimeGaugeDeniedFlash = 0.0f;
		float runtimeGaugeLowTickTimer = 0.0f;
		std::string runtimeStatus = "Time Controller待機中";
		// 時間操作演出のRuntime。実時間で進め、時間が止まっても流れ続ける。
		float runtimeWarpIntensity = 0.0f;
		// 画面に描く濃さ。runtimeWarpIntensity をもう一段なめらかに追い、出だしの1フレームで濃く出ないようにする。
		float runtimeWarpIntensityShown = 0.0f;
		float runtimeWarpFlow = 0.0f;
		float runtimeWarpSpeed01 = 0.0f;
		float runtimeWarpTime = 0.0f;
		float runtimeWarpFlash = 0.0f;
		// 0=なし / 1=巻き戻し / 2=加速 / 3=停止
		int runtimeWarpSourceMode = 0;

		void Sanitize()
		{
			auto finite = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
			gaugeMax = std::clamp(finite(gaugeMax, 100.0f), 0.001f, 1000000.0f);
			initialGauge = std::clamp(finite(initialGauge, gaugeMax), 0.0f, gaugeMax);
			rechargePerSecond = std::clamp(finite(rechargePerSecond, 14.0f), 0.0f, 1000000.0f);
			pauseDrainPerSecond = std::clamp(finite(pauseDrainPerSecond, 12.0f), 0.0f, 1000000.0f);
			fastForwardDrainPerSecond = std::clamp(finite(fastForwardDrainPerSecond, 18.0f), 0.0f, 1000000.0f);
			rewindDrainPerSecond = std::clamp(finite(rewindDrainPerSecond, 25.0f), 0.0f, 1000000.0f);
			fastForwardScale = std::clamp(finite(fastForwardScale, 2.0f), 1.0f, 8.0f);
			rewindPlaybackSpeed = std::clamp(finite(rewindPlaybackSpeed, 1.0f), 0.05f, 8.0f);
			historySeconds = std::clamp(finite(historySeconds, 6.0f), 0.25f, 60.0f);
			historyRecordRateHz = std::clamp(finite(historyRecordRateHz, 60.0f), 10.0f, 240.0f);
			dialToggleKey = std::clamp(dialToggleKey, 1, 255);
			dialUiCenterX = std::clamp(finite(dialUiCenterX, 0.5f), 0.0f, 1.0f);
			dialUiCenterY = std::clamp(finite(dialUiCenterY, 0.78f), 0.0f, 1.0f);
			dialUiRadius = std::clamp(finite(dialUiRadius, 105.0f), 40.0f, 400.0f);
			dialMaxAngleDegrees = std::clamp(finite(dialMaxAngleDegrees, 145.0f), 45.0f, 175.0f);
			dialDeadZoneDegrees = std::clamp(finite(dialDeadZoneDegrees, 8.0f), 0.0f, dialMaxAngleDegrees - 1.0f);
			dialTimeHoursPerSecond = std::clamp(finite(dialTimeHoursPerSecond, 3.6f), 0.0f, 24.0f);
			dialMaxFastForwardScale = std::clamp(finite(dialMaxFastForwardScale, 5.0f), 1.0f, 8.0f);
			dialMaxRewindPlaybackSpeed = std::clamp(finite(dialMaxRewindPlaybackSpeed, 4.0f), 0.05f, 8.0f);
			dialUiTextureScale = std::clamp(finite(dialUiTextureScale, 1.0f), 0.25f, 3.0f);
			dialUiTextureOpacity = std::clamp(finite(dialUiTextureOpacity, 1.0f), 0.0f, 1.0f);
			automaticRewindKey = std::clamp(automaticRewindKey, 1, 255);
			automaticFastForwardKey = std::clamp(automaticFastForwardKey, 1, 255);
			automaticRewindPlaybackSpeed = std::clamp(finite(automaticRewindPlaybackSpeed, 5.00f), 0.05f, 8.0f);
			automaticFastForwardScale = std::clamp(finite(automaticFastForwardScale, 5.00f), 1.0f, 8.0f);
			automaticTimeHoursPerSecond = std::clamp(finite(automaticTimeHoursPerSecond, 2.00f), 0.0f, 24.0f);
			automaticRewindDrainPerSecond = std::clamp(finite(automaticRewindDrainPerSecond, 15.0f), 0.0f, 1000000.0f);
			automaticFastForwardDrainPerSecond = std::clamp(finite(automaticFastForwardDrainPerSecond, 15.0f), 0.0f, 1000000.0f);
			automaticCooldownSeconds = std::clamp(finite(automaticCooldownSeconds, 0.80f), 0.0f, 10.0f);
			automaticModePresentationSeconds = std::clamp(finite(automaticModePresentationSeconds, 0.90f), 0.05f, 5.0f);
			automaticOverlayTextureScale = std::clamp(finite(automaticOverlayTextureScale, 1.85f), 0.50f, 2.0f);
			automaticOverlayTextureOpacity = std::clamp(finite(automaticOverlayTextureOpacity, 0.90f), 0.0f, 1.0f);
			timeWarpDialIntensity = std::clamp(finite(timeWarpDialIntensity, 1.00f), 0.0f, 1.0f);
			timeWarpAutomaticIntensity = std::clamp(finite(timeWarpAutomaticIntensity, 0.82f), 0.0f, 1.0f);
			timeWarpFadeInSpeed = std::clamp(finite(timeWarpFadeInSpeed, 11.0f), 0.0f, 60.0f);
			timeWarpFadeOutSpeed = std::clamp(finite(timeWarpFadeOutSpeed, 5.0f), 0.0f, 60.0f);
			timeWarpFlashSeconds = std::clamp(finite(timeWarpFlashSeconds, 0.42f), 0.0f, 3.0f);
			timeWarpVignetteStart = std::clamp(finite(timeWarpVignetteStart, 0.52f), 0.02f, 0.95f);
			timeWarpVignetteWidth = std::clamp(finite(timeWarpVignetteWidth, 0.60f), 0.05f, 1.50f);
			timeWarpRingDensity = std::clamp(finite(timeWarpRingDensity, 7.0f), 0.5f, 48.0f);
			timeWarpRingSpeed = std::clamp(finite(timeWarpRingSpeed, 0.55f), 0.0f, 6.0f);
			timeWarpStreakStrength = std::clamp(finite(timeWarpStreakStrength, 0.85f), 0.0f, 3.0f);
			timeWarpClockOpacity = std::clamp(finite(timeWarpClockOpacity, 0.55f), 0.0f, 1.0f);
			timeWarpClockScale = std::clamp(finite(timeWarpClockScale, 1.00f), 0.30f, 2.50f);
			timeWarpGrainStrength = std::clamp(finite(timeWarpGrainStrength, 0.30f), 0.0f, 2.0f);
			timeWarpScanlineStrength = std::clamp(finite(timeWarpScanlineStrength, 0.65f), 0.0f, 2.0f);
			timeWarpSwirlStrength = std::clamp(finite(timeWarpSwirlStrength, 0.70f), 0.0f, 3.0f);
			timeWarpAlphaScale = std::clamp(finite(timeWarpAlphaScale, 1.00f), 0.0f, 2.0f);
			runtimeWarpIntensity = std::clamp(finite(runtimeWarpIntensity, 0.0f), 0.0f, 1.0f);
			runtimeWarpFlow = std::clamp(finite(runtimeWarpFlow, 0.0f), -1.0f, 1.0f);
			runtimeWarpSpeed01 = std::clamp(finite(runtimeWarpSpeed01, 0.0f), 0.0f, 1.0f);
			runtimeWarpFlash = std::clamp(finite(runtimeWarpFlash, 0.0f), 0.0f, 1.0f);
			if (!std::isfinite(runtimeWarpTime)) runtimeWarpTime = 0.0f;
			runtimeWarpSourceMode = std::clamp(runtimeWarpSourceMode, 0, 3);
			stageGaugeHudOffsetX = std::clamp(finite(stageGaugeHudOffsetX, 24.0f), 0.0f, 4096.0f);
			stageGaugeHudOffsetY = std::clamp(finite(stageGaugeHudOffsetY, 24.0f), 0.0f, 4096.0f);
			stageGaugeHudScale = std::clamp(finite(stageGaugeHudScale, 0.78f), 0.35f, 3.0f);
			timeAudioRewindPitch = std::clamp(finite(timeAudioRewindPitch, -0.40f), -1.0f, 1.0f);
			timeAudioRewindFlutter = std::clamp(finite(timeAudioRewindFlutter, 0.035f), 0.0f, 0.3f);
			timeAudioForwardPitchMax = std::clamp(finite(timeAudioForwardPitchMax, 0.35f), -1.0f, 1.0f);
			timeAudioPausePitch = std::clamp(finite(timeAudioPausePitch, -0.65f), -1.0f, 1.0f);
			timeAudioPauseVolume = std::clamp(finite(timeAudioPauseVolume, 0.55f), 0.0f, 2.0f);
			timeAudioRewindVolume = std::clamp(finite(timeAudioRewindVolume, 0.85f), 0.0f, 2.0f);
			timeAudioPauseMuffle = std::clamp(finite(timeAudioPauseMuffle, 0.85f), 0.0f, 1.0f);
			timeAudioRewindMuffle = std::clamp(finite(timeAudioRewindMuffle, 0.50f), 0.0f, 1.0f);
			timeAudioStopSeconds = std::clamp(finite(timeAudioStopSeconds, 0.35f), 0.02f, 3.0f);
			timeAudioSeVolume = std::clamp(finite(timeAudioSeVolume, 0.80f), 0.0f, 2.0f);
			timeAudioLoopVolume = std::clamp(finite(timeAudioLoopVolume, 0.32f), 0.0f, 2.0f);
			timeAudioDialTickDegrees = std::clamp(finite(timeAudioDialTickDegrees, 12.0f), 0.0f, 90.0f);
			gaugeDepletedHoldSeconds = std::clamp(finite(gaugeDepletedHoldSeconds, 0.55f), 0.0f, 20.0f);
			gaugeLowThreshold = std::clamp(finite(gaugeLowThreshold, 0.30f), 0.0f, 0.95f);
			nightDangerSunElevationDegrees = std::clamp(finite(nightDangerSunElevationDegrees, 0.0f), -89.0f, 89.0f);
			nightWarningLeadDegrees = std::clamp(finite(nightWarningLeadDegrees, 12.0f), 0.0f, 45.0f);
			nightWarningStartFactor = std::clamp(finite(nightWarningStartFactor, 0.08f), 0.0f, 0.99f);
			nightDangerStartFactor = std::clamp(finite(nightDangerStartFactor, 0.55f), nightWarningStartFactor, 1.0f);
			nightDangerSeconds = std::clamp(finite(nightDangerSeconds, 1.10f), 0.05f, 60.0f);
			nightShadowFadeSeconds = std::clamp(finite(nightShadowFadeSeconds, 0.22f), 0.05f, 2.0f);
			if (!std::isfinite(runtimeGauge)) runtimeGauge = initialGauge;
			runtimeGauge = std::clamp(runtimeGauge, 0.0f, gaugeMax);
			if (!std::isfinite(runtimeDialAngleDegrees)) runtimeDialAngleDegrees = 0.0f;
			runtimeDialAngleDegrees = std::clamp(runtimeDialAngleDegrees, -dialMaxAngleDegrees, dialMaxAngleDegrees);
			if (!std::isfinite(runtimeDialNormalized)) runtimeDialNormalized = 0.0f;
			runtimeDialNormalized = std::clamp(runtimeDialNormalized, -1.0f, 1.0f);
			if (!std::isfinite(runtimeDialRewindPlaybackSpeed)) runtimeDialRewindPlaybackSpeed = rewindPlaybackSpeed;
			runtimeDialRewindPlaybackSpeed = std::clamp(runtimeDialRewindPlaybackSpeed, 0.05f, 8.0f);
			runtimeAutomaticMode = std::clamp(runtimeAutomaticMode, 0, 2);
			if (!std::isfinite(runtimeAutomaticPresentationRemaining)) runtimeAutomaticPresentationRemaining = 0.0f;
			runtimeAutomaticPresentationRemaining = std::max(0.0f, runtimeAutomaticPresentationRemaining);
			if (!std::isfinite(runtimeAutomaticEffectivePlaybackScale)) runtimeAutomaticEffectivePlaybackScale = 1.0f;
			runtimeAutomaticEffectivePlaybackScale = std::clamp(runtimeAutomaticEffectivePlaybackScale, 0.0f, 8.0f);
			if (!std::isfinite(runtimeAutomaticEffectiveSunHoursPerSecond)) runtimeAutomaticEffectiveSunHoursPerSecond = 0.0f;
			runtimeAutomaticEffectiveSunHoursPerSecond = std::clamp(runtimeAutomaticEffectiveSunHoursPerSecond, -24.0f, 24.0f);
			if (!std::isfinite(runtimeAutomaticRewindRequestRemaining)) runtimeAutomaticRewindRequestRemaining = 0.0f;
			if (!std::isfinite(runtimeAutomaticFastForwardRequestRemaining)) runtimeAutomaticFastForwardRequestRemaining = 0.0f;
			runtimeAutomaticRewindRequestRemaining = std::clamp(runtimeAutomaticRewindRequestRemaining, 0.0f, 1.0f);
			runtimeAutomaticFastForwardRequestRemaining = std::clamp(runtimeAutomaticFastForwardRequestRemaining, 0.0f, 1.0f);
			if (!std::isfinite(runtimeNightFactor)) runtimeNightFactor = 0.0f;
			runtimeNightFactor = std::clamp(runtimeNightFactor, 0.0f, 1.0f);
			if (!std::isfinite(runtimeNightWarningProgress)) runtimeNightWarningProgress = 0.0f;
			runtimeNightWarningProgress = std::clamp(runtimeNightWarningProgress, 0.0f, 1.0f);
			if (!std::isfinite(runtimeNightExposure)) runtimeNightExposure = 0.0f;
			runtimeNightExposure = std::clamp(runtimeNightExposure, 0.0f, 1.0f);
			if (!std::isfinite(runtimeNightShadowVisibility)) runtimeNightShadowVisibility = 1.0f;
			runtimeNightShadowVisibility = std::clamp(runtimeNightShadowVisibility, 0.0f, 1.0f);
			if (!std::isfinite(runtimeNightShadowFade)) runtimeNightShadowFade = 0.0f;
			runtimeNightShadowFade = std::clamp(runtimeNightShadowFade, 0.0f, 1.0f);
			if (!std::isfinite(runtimeNightDamagePerSecond)) runtimeNightDamagePerSecond = 0.0f;
			runtimeNightDamagePerSecond = std::max(0.0f, runtimeNightDamagePerSecond);
			if (!std::isfinite(runtimeNightPreviousSunElevationDegrees))
				runtimeNightPreviousSunElevationDegrees = 90.0f;
			runtimeNightPreviousSunElevationDegrees = std::clamp(runtimeNightPreviousSunElevationDegrees, -90.0f, 90.0f);
			if (!std::isfinite(runtimeGaugeDepletedHoldRemaining)) runtimeGaugeDepletedHoldRemaining = 0.0f;
			runtimeGaugeDepletedHoldRemaining = std::max(0.0f, runtimeGaugeDepletedHoldRemaining);
			if (!std::isfinite(runtimeAutomaticCooldownRemaining)) runtimeAutomaticCooldownRemaining = 0.0f;
			runtimeAutomaticCooldownRemaining = std::max(0.0f, runtimeAutomaticCooldownRemaining);
			if (!std::isfinite(runtimeAutomaticCooldownTotal)) runtimeAutomaticCooldownTotal = 0.0f;
			runtimeAutomaticCooldownTotal = std::max(0.0f, runtimeAutomaticCooldownTotal);
			if (!std::isfinite(runtimeGaugeDeniedFlash)) runtimeGaugeDeniedFlash = 0.0f;
			runtimeGaugeDeniedFlash = std::clamp(runtimeGaugeDeniedFlash, 0.0f, 1.0f);
			if (!std::isfinite(runtimeGaugeLowTickTimer)) runtimeGaugeLowTickTimer = 0.0f;
		}

		float GaugeRatio() const noexcept
		{
			return gaugeMax > 0.0001f ? std::clamp(runtimeGauge / gaugeMax, 0.0f, 1.0f) : 0.0f;
		}

		// 0=余裕あり / 1=空。閾値を下回った分だけ上がる。枯渇ロック中は「回復待ち」の表示に任せて0。
		float GaugeLowWeight() const noexcept
		{
			if (!gaugeLowWarningEnabled || IsGaugeUseLocked() || gaugeLowThreshold <= 0.0001f) return 0.0f;
			return std::clamp(1.0f - GaugeRatio() / gaugeLowThreshold, 0.0f, 1.0f);
		}

		bool IsAutomaticCoolingDown() const noexcept
		{
			return runtimeAutomaticCooldownRemaining > 0.0001f;
		}

		bool IsGaugeUseLocked() const noexcept
		{
			return runtimeGaugeDepletedLock && gaugeRequireFullRechargeAfterDepletion;
		}

		void SetGauge(float value)
		{
			Sanitize();
			runtimeGauge = std::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, gaugeMax);
		}

		void AddGauge(float delta)
		{
			if (!std::isfinite(delta)) return;
			SetGauge(runtimeGauge + delta);
		}

		bool HasGauge(float amount = 0.001f) const
		{
			const float need = std::max(0.0f, std::isfinite(amount) ? amount : 0.0f);
			return runtimeGauge + 0.0001f >= need;
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;
		// LoadData の区画。
		void LoadTimeSettings_Gauge(const Json& json);
		void LoadTimeSettings_Dial(const Json& json);
		void LoadTimeSettings_Automatic(const Json& json);
		void LoadTimeSettings_TimeWarp(const Json& json);
		void LoadTimeSettings_Hud(const Json& json);
		void LoadTimeSettings_Audio(const Json& json);
		void LoadTimeSettings_Night(const Json& json);
		void ResetRuntimeState();

		void ExposeToEditor() override;
		// ExposeToEditor の区画。
		void EditorTime_Gauge();
		void EditorTime_Dial();
		void EditorTime_Automatic();
		void EditorTime_TimeWarp();
		void EditorTime_Hud();
		void EditorTime_Audio();
		void EditorTime_Night();
		void EditorTime_Runtime();
	};

	// 夜の影表示とPlayerダメージが別々の条件を持たないための、ゲーム側共通評価結果。
	// EngineCoreはこの型を参照しない。HotReloadSamplePlugin内だけで共有する。
	struct NightDangerEvaluation
	{
		float nightFactor = 0.0f;
		float sunHeight = 1.0f;
		float sunElevationDegrees = 90.0f;
		float shadowVisibility = 1.0f;
		float damagePerSecond = 0.0f;
		float warningProgress = 0.0f;
		bool warning = false;
		bool danger = false;
		bool valid = false;
	};

	inline NightDangerEvaluation EvaluateNightDanger(const cmp_TimeController& controller, bool gameplayEnabled) noexcept
	{
		NightDangerEvaluation result{};
		const float rawNightFactor = GamePauseState::GetTimeOfDayNightFactor();
		result.nightFactor = std::clamp(std::isfinite(rawNightFactor) ? rawNightFactor : 0.0f, 0.0f, 1.0f);

		const float rawSunHeight = GamePauseState::GetTimeOfDaySunHeight();
		result.sunHeight = std::clamp(std::isfinite(rawSunHeight) ? rawSunHeight : 1.0f, -1.0f, 1.0f);
		constexpr float kRadiansToDegrees = 57.29577951308232f;
		result.sunElevationDegrees = std::asin(result.sunHeight) * kRadiansToDegrees;

		const float dangerElevation = std::clamp(
			std::isfinite(controller.nightDangerSunElevationDegrees)
				? controller.nightDangerSunElevationDegrees
				: 0.0f,
			-89.0f, 89.0f);
		const float warningLead = std::clamp(
			std::isfinite(controller.nightWarningLeadDegrees)
				? controller.nightWarningLeadDegrees
				: 12.0f,
			0.0f, 45.0f);
		const float warningElevation = std::min(89.0f, dangerElevation + warningLead);
		const float dangerSeconds = std::clamp(
			std::isfinite(controller.nightDangerSeconds) ? controller.nightDangerSeconds : 1.10f,
			0.05f, 60.0f);

		result.valid = controller.enabled && controller.nightDangerEnabled;
		const bool enabled = result.valid && gameplayEnabled;
		result.danger = enabled && result.sunElevationDegrees <= dangerElevation;
		result.warning = enabled && result.sunElevationDegrees <= warningElevation;
		if (result.warning)
		{
			const float warningSpan = (std::max)(0.0001f, warningElevation - dangerElevation);
			result.warningProgress = result.danger
				? 1.0f
				: std::clamp((warningElevation - result.sunElevationDegrees) / warningSpan, 0.0f, 1.0f);
		}
		result.damagePerSecond = result.danger ? (1.0f / dangerSeconds) : 0.0f;

		// 太陽高度角の単一比較結果で「影消失」と「damagePerSecond開始」を同時決定する。
		// 初期値0度では太陽方向Yが0以下になったフレームから両方が成立する。
		result.shadowVisibility = result.danger ? 0.0f : 1.0f;

		return result;
	}

	inline NightDangerEvaluation GetPublishedNightDanger(const cmp_TimeController& controller) noexcept
	{
		if (!controller.runtimeNightEvaluationValid) return {};

		NightDangerEvaluation result{};
		result.sunHeight = GamePauseState::GetTimeOfDaySunHeight();
		result.sunHeight = std::clamp(std::isfinite(result.sunHeight) ? result.sunHeight : 1.0f, -1.0f, 1.0f);
		constexpr float kRadiansToDegrees = 57.29577951308232f;
		result.sunElevationDegrees = std::asin(result.sunHeight) * kRadiansToDegrees;
		result.nightFactor = std::clamp(
			std::isfinite(controller.runtimeNightFactor) ? controller.runtimeNightFactor : 0.0f,
			0.0f, 1.0f);
		result.shadowVisibility = std::clamp(
			std::isfinite(controller.runtimeNightShadowVisibility) ? controller.runtimeNightShadowVisibility : 1.0f,
			0.0f, 1.0f);
		result.damagePerSecond = std::max(0.0f,
			std::isfinite(controller.runtimeNightDamagePerSecond) ? controller.runtimeNightDamagePerSecond : 0.0f);
		result.warningProgress = std::clamp(
			std::isfinite(controller.runtimeNightWarningProgress) ? controller.runtimeNightWarningProgress : 0.0f,
			0.0f, 1.0f);
		result.warning = controller.runtimeNightWarning;
		result.danger = controller.runtimeNightDanger;
		result.valid = controller.enabled && controller.nightDangerEnabled;
		return result;
	}
}

void Register_cmp_TimeController(HotReload::HostContext& host, HotReload::SceneContext& scene);
