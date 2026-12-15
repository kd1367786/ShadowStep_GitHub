#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 日向と夜の環境危険を画面端へ重ねるUI。
	// Warning/DangerはPlayerへ公開された共通夜判定を自動で使い、
	// 影消失・ダメージ開始と同じフレームへ同期する。NodeGraphからの上書きも可能。
	struct cmp_SunBurnUI final : public IComponent
	{
		bool enabled = true;

		// true: Scene内の最初の cmp_Player を自動で参照する。
		// false: targetPlayerIndex / targetPlayerGeneration の Entity を参照する。
		bool autoFindPlayer = true;
		uint32_t targetPlayerIndex = UINT32_MAX;
		uint32_t targetPlayerGeneration = 0;

		// 危険判定とゲージの使い方。
		bool usePlayerShadow = true;
		bool nightNodeControlEnabled = true;
		bool useDisappearanceGauge = true;
		// 日なたダメージの赤い縁取り。既定では sys_GameHud の演出（熱の揺らぎ・火の粉・鼓動）に任せて出さない。
		// 夜の警告・危険（青紫）はこの設定に関係なく出す。
		bool drawSunDamageEdge = false;
		bool showWhenGameOver = true;
		float manualPreviewIntensity = 0.0f;
		bool manualPreviewNight = false;

		// 日向UI。
		float baseSunIntensity = 0.28f;
		float gaugeIntensityScale = 0.82f;
		float minGaugeToShow = 0.015f;

		// 夜UI。Playerの共通夜判定で自動表示し、DangerUI.Night* Node Functionでも上書きできる。
		float nightWarningIntensity = 0.30f;
		float nightDangerIntensity = 0.62f;
		float hazardBlendSpeed = 8.0f;
		bool nightApproachIndicatorEnabled = true;
		float nightApproachIndicatorOpacity = 1.0f;
		float nightApproachIndicatorScale = 1.12f;
		float nightApproachIndicatorY = 0.105f;

		float maxIntensity = 1.0f;
		float intensityPower = 1.0f;
		float fadeInSpeed = 10.0f;
		float fadeOutSpeed = 5.0f;

		// 共通シェーダー演出。
		float edgeWidth = 0.34f;
		float centerClear = 0.34f;
		float noiseScale = 18.0f;
		float flickerSpeed = 8.0f;
		float crackStrength = 0.55f;
		float heatStrength = 0.35f;
		float pulseStrength = 0.24f;
		float alphaScale = 1.08f;

		DirectX::XMFLOAT4 burnColor{ 1.0f, 0.24f, 0.02f, 1.0f };
		DirectX::XMFLOAT4 coreColor{ 1.0f, 0.92f, 0.28f, 1.0f };
		DirectX::XMFLOAT4 darkColor{ 0.10f, 0.018f, 0.0f, 1.0f };

		DirectX::XMFLOAT4 nightEdgeColor{ 0.12f, 0.34f, 0.88f, 1.0f };
		DirectX::XMFLOAT4 nightCoreColor{ 0.40f, 0.58f, 1.00f, 1.0f };
		DirectX::XMFLOAT4 nightDarkColor{ 0.030f, 0.040f, 0.140f, 1.0f };

		// 実行時状態。保存しない。
		float runtimeIntensity = 0.0f;
		// 実際に描く濃さ。描画側で実時間でなめらかに追う（ゲームの更新が止まっても急に消えたり出たりしない）。
		float runtimeDrawIntensity = 0.0f;
		float runtimeTargetIntensity = 0.0f;
		float runtimeGauge = 0.0f;
		float runtimeTime = 0.0f;
		float runtimeNightBlend = 0.0f;
		int runtimeNightState = 0; // 0=Off / 1=Warning / 2=Danger。Playerの共通夜判定を自動で合成する。
		int runtimeEffectiveNightState = 0;
		float runtimeNightWarningProgress = 0.0f;
		float runtimeNightDangerProgress = 0.0f;
		bool runtimePlayerFound = false;
		bool runtimePlayerInSun = false;

		void ExposeToEditor() override;

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;
	};
}

void Register_cmp_SunBurnUI(HotReload::HostContext& host, HotReload::SceneContext& scene);
