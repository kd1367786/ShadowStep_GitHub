#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include "Editor/BaseEditor/BaseEditor.h"
#include <cstddef>
#include <windows.h>

class EnvironmentController;

class ENGINECORE_API WeatherHdriEditor : public BaseEditor
{
public:
	struct Context
	{
		void* userData = nullptr;

		// アプリケーション側が所有する時刻・空制御。
		bool* timeOfDayEnabled = nullptr;
		bool* timeOfDayAutoPlay = nullptr;
		bool* timeOfDayAffectsFog = nullptr;
		bool* timeOfDayAffectsColorGrading = nullptr;
		bool* timeOfDaySkyOnlyFixedLighting = nullptr;
		float* timeOfDayFixedLightingHour = nullptr;
		float* timeOfDayHour = nullptr;
		float* timeOfDayAutoHoursPerSecond = nullptr;
		float* timeOfDayLatitudeDegrees = nullptr;
		float* timeOfDayDayOfYear = nullptr;
		// 白夜（Midnight Sun）。ONの間は太陽が沈まず、周囲を24時間で一周する。
		bool* timeOfDayMidnightSun = nullptr;
		float* timeOfDayMidnightSunElevationDegrees = nullptr;
		float* timeOfDayAzimuthDegrees = nullptr;
		bool* timeOfDayFlipEastWest = nullptr;
		bool* timeOfDayFlipNorthSouth = nullptr;
		bool* timeOfDayInvertY = nullptr;
		float* timeOfDaySkyBlend = nullptr;
		bool* timeOfDayPreserveHdriImage = nullptr;
		float* timeOfDayHdriOverlayBlend = nullptr;

		int* environmentLookPreset = nullptr;
		float* environmentNightVisibility = nullptr;
		float* environmentShadowContrast = nullptr;
		float* environmentTwilightContrast = nullptr;
		float* environmentSaturationScale = nullptr;

		int* weatherState = nullptr;
		bool* weatherEnabled = nullptr;
		float* weatherBlend = nullptr;
		float* weatherCloudinessCurrent = nullptr;
		float* weatherRainCurrent = nullptr;

		// true: HDRI画像ではなく、天気シェーダーだけで空を描く。
		bool* weatherSkyUseShader = nullptr;

		// 宇宙背景。空を大気の空から深宇宙へ寄せる。
		// 色は XMFLOAT3 の先頭を指す float3。ColorEdit3 へそのまま渡す。
		bool* spaceSkyEnabled = nullptr;
		float* spaceSkyAmount = nullptr;
		float* spaceSkyNebulaStrength = nullptr;
		float* spaceSkyStarDensity = nullptr;
		float* spaceSkyHorizonGlow = nullptr;
		float* spaceSkyAmbientTint = nullptr;
		float* spaceSkyNebulaColorA = nullptr;
		float* spaceSkyNebulaColorB = nullptr;
		float* spaceSkyDeepColor = nullptr;
		float* spaceSkyBodiesAmount = nullptr;
		int* spaceSkyBodiesVariant = nullptr;

		bool* weatherHdriEnabled = nullptr;
		bool* weatherHdriAutoApply = nullptr;
		bool* weatherHdriUseProceduralIfMissing = nullptr;
		bool* weatherHdriUseSunHeightSwitch = nullptr;
		float* weatherHdriBrightStartHour = nullptr;
		float* weatherHdriDarkStartHour = nullptr;
		float* weatherHdriDaySwitchSunHeight = nullptr;
		float* weatherHdriNightSwitchSunHeight = nullptr;
		int* weatherHdriEditWeather = nullptr;
		bool* weatherHdriSmoothSwitch = nullptr;
		float* weatherHdriTransitionSeconds = nullptr;
		bool* weatherHdriTransitionActive = nullptr;
		float* weatherHdriTransitionProgress = nullptr;
		char* weatherHdriStatus = nullptr;
		size_t weatherHdriStatusCapacity = 0;

		char* pbrHdriPath = nullptr;
		size_t pbrHdriPathCapacity = 0;
		bool* pbrHdriLoaded = nullptr;
		bool* pbrSkyboxEnabled = nullptr;
		float* pbrIblDiffuseStrength = nullptr;
		float* pbrIblSpecularStrength = nullptr;
		float* pbrEnvironmentExposure = nullptr;
		float* pbrSkyboxIntensity = nullptr;
		float* pbrIblRotationYDegrees = nullptr;

		int (*getActiveLightSlot)(void* userData) = nullptr;
		const char* (*getCurrentHdriLabel)(void* userData) = nullptr;
		bool (*isHdriLoading)(void* userData) = nullptr;
		bool (*isRealIblReady)(void* userData) = nullptr;
		const char* (*getHdriStatus)(void* userData) = nullptr;
		char* (*getSlotPath)(void* userData, int weather, int lightSlot) = nullptr;
		size_t slotPathCapacity = 0;
		bool (*fileExists)(void* userData, const char* pathUtf8) = nullptr;

		bool (*selectHdrFile)(void* userData, char* outPath, size_t outPathCapacity) = nullptr;
		void (*markDirty)(void* userData) = nullptr;
		void (*applyActive)(void* userData) = nullptr;
		void (*applyActiveInstant)(void* userData) = nullptr;
		void (*save)(void* userData) = nullptr;
		void (*load)(void* userData) = nullptr;
		void (*reset)(void* userData) = nullptr;
		void (*applyManualHdri)(void* userData) = nullptr;
		void (*useProceduralSky)(void* userData) = nullptr;
		void (*rebuildRealIbl)(void* userData) = nullptr;
		void (*applyEnvironmentLookPreset)(void* userData, int preset) = nullptr;
	};

	void SetContext(const Context& context) { m_context = context; m_hasContext = true; }
	// EnvironmentController の値と操作をこの画面へつなぐ。ownerWindow はファイル選択ダイアログの親。
	void BindEnvironment(EnvironmentController& env, HWND ownerWindow);
	void ClearContext() { m_context = Context{}; m_hasContext = false; }
	void DrawUI() override;

private:
	static void BindTimeOfDaySettings(Context& c, EnvironmentController& env);
	static void BindWeatherSkySettings(Context& c, EnvironmentController& env);
	static void BindHdriSettings(Context& c, EnvironmentController& env);
	static void BindEnvironmentActions(Context& c, EnvironmentController& env);
	static void SetHdriStatusText(EnvironmentController& env, const char* text);
	static const char* WeatherName(int weather);
	static const char* LightSlotName(int slot);
	bool ContextReady() const;
	bool FileExists(const char* pathUtf8) const;
	void MarkDirty() const;

	// ウィンドウ描画開始時に読んだ状態。区画の途中で変わっても、このフレームの表示はこれで揃える。
	struct FrameView
	{
		bool hdriLoading = false;
		int activeLightSlot = 0;
		int activeWeather = 0;
		const char* currentHdri = nullptr;
		const char* shaderStatus = nullptr;
	};
	void DrawStatusSection(const FrameView& view);
	void DrawSkySourceSection(const FrameView& view);
	void DrawSpaceSkySection(const FrameView& view);
	void DrawWeatherSwitchSection(const FrameView& view);
	void DrawHdriSlotSection(const FrameView& view);
	void DrawTimePresetSection(const FrameView& view);
	// DrawTimePresetSection の区画。
	void DrawTimeOfDayToggles();
	void DrawEnvironmentLookControls();
	void DrawSunPathControls();
	void DrawHdriSlotSwitchControls();
	void DrawTimeJumpButtons();
	template <class Widget>
	bool EditTimeSetting(Widget&& widget);
	void DrawManualHdriSection(const FrameView& view);
	void DrawAdvancedSection(const FrameView& view);

	// 天候の適用。instant は遷移なしで即座に切り替える。
	void RequestActiveApply(bool instant);
	void QueueWeatherApply(bool instant);
	void SelectWeather(int weather);
	// 時刻だけを変えた時、昼夜の HDRI スロットが切り替わった場合だけ HDRI を選び直す。
	void NotifyTimeOnlyChanged(int oldLightSlot);
	// クイックボタンの天候切り替えを、遷移なしで即座に行うか。
	bool m_instantApplyMode = false;

	Context m_context{};
	bool m_hasContext = false;
};
