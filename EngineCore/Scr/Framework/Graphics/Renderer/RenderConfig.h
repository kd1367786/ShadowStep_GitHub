#pragma once
#include <cstddef>
#include <cstdint>

#include "Framework/Environment/SolarPosition.h"

// DirectX 12 Agility SDK runtime export.
// PROJECT1_USE_D3D12_AGILITY_SDK=1 にすると、exe から D3D12SDKVersion/D3D12SDKPath を公開し、
// .\D3D12\D3D12Core.dll を優先して使う。Mesh Shader の実行環境確認を分かりやすくするため既定で有効。
#ifndef PROJECT1_USE_D3D12_AGILITY_SDK
#define PROJECT1_USE_D3D12_AGILITY_SDK 1
#endif

#ifndef PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
#define PROJECT1_RELEASE_DIRECT_DEBUG_LIKE 0
#endif


// 描画パイプラインと環境制御で共有する既定値。
namespace RenderConfig
{
	inline constexpr float kDefaultRenderScale = 0.75f;
	inline constexpr size_t kPathBufferSize = 1024;
	inline constexpr size_t kStatusBufferSize = 512;
	inline constexpr int kWeatherCount = 5;
	inline constexpr int kWeatherMin = 0;
	inline constexpr int kWeatherMax = kWeatherCount - 1;
	inline constexpr int kWeatherLightSlotCount = 2;
	inline constexpr int kWeatherLightSlotMin = 0;
	inline constexpr int kWeatherLightSlotMax = kWeatherLightSlotCount - 1;
	inline constexpr int kTemporalHistoryBufferCount = 2;

	inline constexpr float kHoursPerDay = 24.0f;
	inline constexpr float kHourComparisonEpsilon = 0.01f;
	inline constexpr float kSunHeightSwitchMargin = 0.02f;
	inline constexpr float kMinSkyCoverTransitionSeconds = 0.01f;

	inline constexpr float kDefaultTimeOfDayHour = 12.0f;
	// ゲーム用の通常時刻速度。1実秒でゲーム内0.50時間進むため、
	// 24時間を約48秒で一周する。Stageごとの速度差で太陽が
	// 止まって見える差をなくし、未設定Sceneも同じ基準速度から開始する。
	inline constexpr float kRealtimeTimeOfDayHoursPerSecond = 1.0f / 3600.0f;
	inline constexpr float kDefaultTimeOfDayAutoHoursPerSecond = 0.50f;
	inline constexpr float kDefaultLatitudeDegrees = 35.0f;
	inline constexpr float kDefaultDayOfYear = 80.0f;
	// 白夜モード。太陽が沈まず周囲を一周し続ける。
	// 夜が来ないため夜間の暗転と夜ダメージも発生しない。
	inline constexpr bool  kDefaultTimeOfDayMidnightSun = true;
	inline constexpr float kDefaultMidnightSunElevationDegrees = AppSolarConfig::kDefaultMidnightSunElevationDegrees;
	inline constexpr float kDefaultAzimuthDegrees = 0.0f;
	inline constexpr float kDefaultTimeOfDaySkyBlend = 1.0f;
	inline constexpr float kDefaultTimeOfDayHdriOverlayBlend = 0.65f;

	inline constexpr float kDefaultWeatherHdriBrightStartHour = 6.0f;
	inline constexpr float kDefaultWeatherHdriDarkStartHour = 18.5f;
	inline constexpr float kDefaultWeatherHdriDaySwitchSunHeight = -0.08f;
	inline constexpr float kDefaultWeatherHdriNightSwitchSunHeight = -0.18f;
	inline constexpr float kMinWeatherHdriDaySwitchSunHeight = -0.30f;
	inline constexpr float kMaxWeatherHdriDaySwitchSunHeight = 0.15f;
	inline constexpr float kMinWeatherHdriNightSwitchSunHeight = -0.35f;
	inline constexpr float kMaxWeatherHdriNightSwitchSunHeight = 0.05f;
	inline constexpr float kDefaultWeatherHdriTransitionSeconds = 2.0f;
	inline constexpr float kMaxWeatherHdriTransitionSeconds = 20.0f;

	inline constexpr float kLatitudeLimitDegrees = 66.5f;
	inline constexpr float kMinDayOfYear = 1.0f;
	inline constexpr float kMaxDayOfYear = 365.0f;
	inline constexpr float kAzimuthLimitDegrees = 180.0f;
	inline constexpr float kMaxTimeOfDayDeltaSeconds = 0.25f;
	inline constexpr float kMinAutoHoursPerSecond = 0.00001f;

	inline constexpr float kDefaultFsrSharpnessOverride = 0.20f;
}

enum class FramePacingMode
{
	Unlimited = 0,
	Fixed30,
	Fixed60,
	Fixed120,
	Fixed144,
	VSync,
	LowLatency,
};

enum class DxgiFrameLatencyPreset
{
	LowLatency = 0,
	Balanced,
	Performance,
};

enum class RenderQualityPreset
{
	Low = 0,
	Medium,
	High,
	Ultra,
	Custom,
};

// 1 フレームの CPU 区間ごとの時間 (ms)。プロファイラ表示とベンチマークに使う。
struct CpuFrameProfile
{
	double frameRawMs = 0.0;
	double limiterWaitMs = 0.0;
	double beginFrameMs = 0.0;
	double dxgiFrameLatencyWaitMs = 0.0;
	double fenceWaitMs = 0.0;
	double sceneUpdateMs = 0.0;
	double physicsStepMs = 0.0;
	double sceneDrawMs = 0.0;
	double motionVectorMs = 0.0;
	double dxrBuildMs = 0.0;
	double dxrDispatchMs = 0.0;
	double dxrCompositeMs = 0.0;
	double presentMs = 0.0;
	double gpuTotalMs = 0.0;
};
