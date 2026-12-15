#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Renderer/RenderConfig.h"
#include "Framework/Core/ProjectSettingsBridge.h"

#include <windows.h>
#include <DirectXMath.h>
#include <cstdint>

class FrameRenderer;
struct AppSolarPosition;

// 時刻・太陽・天候・HDRI 空・環境の見た目プリセットをまとめて管理する。
// 所有者の FrameRenderer を通じて、ライト・フォグ・カラーグレーディングの描画設定を書き換える。
class ENGINECORE_API EnvironmentController
{
public:
	explicit EnvironmentController(FrameRenderer& renderer) : m_renderer(renderer) {}

	void MarkWeatherHdriDirty();
	void BeginWeatherHdriSkyCover();
	int  GetWeatherHdriLightSlot() const;
	void ResetWeatherHdriDefaults();
	void ResetSceneEnvironmentDefaults();
	void SaveSceneEnvironmentJson(Json& root) const;
	void LoadSceneEnvironmentJson(const Json& root);
	void RegisterSceneEnvironmentJsonHooks();
	void SaveWeatherHdriSettings();
	void LoadWeatherHdriSettings();
	void StartWeatherHdriVisualSwitch(int weather, int lightSlot, const char* pathUtf8, bool instant);
	void UpdateWeatherHdriVisualTransition(float deltaSeconds);
	void ApplyWeatherHdriSelection(bool forceApply = false);
	void UpdateTimeOfDayAuto(float deltaSeconds);
	void ApplyEnvironmentLookPreset(int preset);
	void ApplyTimeOfDayToLighting();

	float GetTimeOfDayHour() const { return m_timeOfDayHour; }
	void  SetTimeOfDayHour(float hour) { m_timeOfDayHour = hour; }

	// 起動時に一度呼ぶ。保存済みの時刻・天候を読み、最初の空 (HDRI / 手続き型 IBL) を用意する。
	void LoadStartupSky(HWND ownerWindow);
	// 実 IBL の再構築を次のフレーム境界で行うよう要求する。
	void RequestRealIblRebuild();

private:
	// LoadSceneEnvironmentJson の区画。
	void LoadSceneTimeOfDay(const Json& time);
	void LoadSceneVisualStyle(const Json& visualStyle);
	void LoadSceneSpaceSky(const Json& space);
	void LoadSceneWeather(const Json& weather);
	void LoadSceneWeatherHdri(const Json& hdri);
	void LoadScenePbr(const Json& pbr);
	void ResetWeatherHdriRuntimeForSceneLoad();
	void EnforceHybridShaderSkySettings();
	// ApplyWeatherHdriSelection の補助。
	void SetWeatherHdriStatus(const char* prefix, int weather, int lightSlot, const char* suffix = nullptr);
	bool IsWeatherHdriSettled(int targetWeather, int targetLightSlot) const;
	std::string ResolveWeatherHdriTargetPath(int targetWeather, int targetLightSlot, bool& outHasTargetPath);
	void ApplyWeatherHdriFile(int targetWeather, int targetLightSlot, const char* targetPath, bool instant, bool forceApply);
	void ApplyWeatherProceduralSky(int targetWeather, int targetLightSlot, bool instant, bool hasTargetPath);
	// 所有者の FrameRenderer と、値を直接編集するエディタの描画設定ウィンドウ。
	friend class FrameRenderer;
	friend class RenderSettingsWindow;
	// 天候/HDRI 編集画面は設定値を直接編集する (RenderSettingsWindow と同じ扱い)。
	friend class WeatherHdriEditor;

	// ApplyTimeOfDayToLighting の段階。値は TimeOfDayFrame (天候/Look) と SunState (太陽) で受け渡す。
	struct TimeOfDayFrame;
	struct SunState;
	struct DirectionalLightState;
	float ComputeHdriIblMapBlend(bool externalHdriActive) const;
	// HDRI 切り替え中なら、空を手続き型で覆う側へ skyOverlayBlend を寄せて true を返す。
	bool BlendHdriSwitchSkyCover(bool externalHdriActive, float& skyOverlayBlend) const;
	TimeOfDayFrame BuildTimeOfDayFrame(bool externalHdriActive);
	void ApplyEnvironmentShadowReadability(const TimeOfDayFrame& frame);
	// 0〜24 に正規化した現在時刻を公開し、宇宙の天体の時計を進める。
	float PublishTimeOfDayHour();
	// Time of Day 無効時の固定ライト。
	void ApplyStaticLighting(const TimeOfDayFrame& frame);
	AppSolarPosition CalculateSunPositionAt(float hour) const;
	SunState ComputeSunState(const TimeOfDayFrame& frame, float hour) const;
	// 光と影の濃さ・太陽の高さを固定時刻の値にするか（白夜のステージだけ）。
	bool IsLightingLookLocked() const;
	// 光と影の濃さを決める時刻。固定中は固定時刻、それ以外は現在時刻。
	float GetLightingLookHour() const;
	bool ShouldUseMoonLight(const TimeOfDayFrame& frame, const SunState& sun) const;
	DirectionalLightState ComputeDirectionalLight(const TimeOfDayFrame& frame, const SunState& sun) const;
	float ComputeAmbient(const TimeOfDayFrame& frame, const SunState& sun) const;
	void ApplyPbrEnvironment(const TimeOfDayFrame& frame, const SunState& sun);
	float ComputeSkyOverlayBlend(const TimeOfDayFrame& frame, const SunState& sun) const;
	void ApplyTimeOfDayFog(const TimeOfDayFrame& frame, const SunState& sun);
	void ApplyTimeOfDayColorGrading(const TimeOfDayFrame& frame, const SunState& sun);
	// 雲の時計を進め、空の描画定数を StandardShader へ渡す。
	void SubmitTimeOfDaySky(
		const TimeOfDayFrame& frame,
		const DirectX::XMFLOAT3& sceneToSun,
		const DirectX::XMFLOAT3& sunColor,
		const DirectX::XMFLOAT3& moonColor,
		float skyOverlayBlend,
		float sunHeight,
		float sunsetFactor,
		float nightFactor);

	FrameRenderer& m_renderer;
	// 天候 HDRI エディタのファイルダイアログの親ウィンドウ。
	HWND m_ownerWindow = nullptr;

	// PBR / IBL 設定。利用可能な場合は生成済みの実 IBL マップを StandardShader が使用する。
	float m_pbrIblDiffuseStrength = 0.64f;
	float m_pbrIblSpecularStrength = 0.42f;
	float m_pbrEnvironmentExposure = 0.86f;
	float m_pbrSkyboxIntensity = 0.72f;
	float m_pbrIblRotationYDegrees = 0.0f;
	DirectX::XMFLOAT3 m_pbrEnvGroundColor{ 0.055f, 0.060f, 0.065f };
	DirectX::XMFLOAT3 m_pbrEnvHorizonColor{ 0.54f, 0.66f, 0.78f };
	DirectX::XMFLOAT3 m_pbrEnvZenithColor{ 0.16f, 0.31f, 0.56f };
	bool m_pbrSkyboxEnabled = true;
	// 既定の空HDRはプロジェクト設定（Scr/ProjectConfig/ProjectSettings.h の PROJECT_DEFAULT_SKY_HDR）から取る。
	char m_pbrHdriPath[RenderConfig::kPathBufferSize] = PROJECT_DEFAULT_SKY_HDR;
	bool m_pbrHdriLoaded = false;

	// 時刻・太陽制御。
	// メイン平行光、手続き型スカイ、Ambient/IBL バランス、Fog 色、最終カラーグレーディングをまとめて動かす。
	bool  m_timeOfDayEnabled = true;
	bool  m_timeOfDayAutoPlay = false;
	bool  m_timeOfDayAffectsFog = true;
	bool  m_timeOfDayAffectsColorGrading = true;
	// Fixed Shadow Direction: 朝昼夜の空色・明るさ・IBLは通常通り動かし、
	// Directional Lightの方向だけ固定する。太陽は空を周回しても影の位置は動かない。
	bool  m_timeOfDaySkyOnlyFixedLighting = false;
	float m_timeOfDayFixedLightingHour = 12.0f;
	float m_timeOfDayHour = RenderConfig::kDefaultTimeOfDayHour;
	float m_timeOfDayAutoHoursPerSecond = RenderConfig::kDefaultTimeOfDayAutoHoursPerSecond;
	// 物理的な太陽軌道の調整。緯度と日付で太陽の弧を決める。
	// 方位角でワールドの東方向を回し、反転フラグでプロジェクトごとの軸向きに合わせる。
	float m_timeOfDayLatitudeDegrees = RenderConfig::kDefaultLatitudeDegrees;
	float m_timeOfDayDayOfYear = RenderConfig::kDefaultDayOfYear;
	// 白夜。ONの間は緯度・日付の代わりに平均高度で軌道を決め、太陽は地平線より上を周回し続ける。
	bool  m_timeOfDayMidnightSun = RenderConfig::kDefaultTimeOfDayMidnightSun;
	float m_timeOfDayMidnightSunElevationDegrees = RenderConfig::kDefaultMidnightSunElevationDegrees;
	float m_timeOfDayAzimuthDegrees = RenderConfig::kDefaultAzimuthDegrees; // 東方向のヨー角。0 の場合は +X が東、+Z が北。
	bool  m_timeOfDayFlipEastWest = false;
	bool  m_timeOfDayFlipNorthSouth = false;
	bool  m_timeOfDayInvertY = false;
	float m_timeOfDaySkyBlend = RenderConfig::kDefaultTimeOfDaySkyBlend;
	bool  m_timeOfDayPreserveHdriImage = true;
	float m_timeOfDayHdriOverlayBlend = RenderConfig::kDefaultTimeOfDayHdriOverlayBlend;

	// 昼夜・影の読みやすさの見た目プリセット。0=Realistic, 1=Cartoon, 2=High Contrast Shadow, 3=Bright Adventure, 4=Dark Fantasy, 5=Custom。
	int   m_environmentLookPreset = 0;
	float m_environmentNightVisibility = 0.48f;
	float m_environmentShadowContrast = 1.0f;
	float m_environmentTwilightContrast = 1.0f;
	float m_environmentSaturationScale = 1.0f;

	// 宇宙背景。空を大気の空から深宇宙へ寄せる。
	// 空に浮いたシーンを、青空の中に切り貼りしたように見せないための背景。
	// 太陽と月の扱いは変えないので、日向と影のギミックはそのまま動く。
	bool  m_spaceSkyEnabled = false;
	float m_spaceSkyAmount = 1.0f;
	float m_spaceSkyNebulaStrength = 1.0f;
	float m_spaceSkyStarDensity = 1.0f;
	// 0で完全な宇宙。少し残すと地面と空の境目が馴染む。
	float m_spaceSkyHorizonGlow = 0.25f;
	// 環境光・フォグも宇宙の色へ寄せる量。0ならライティングは元のまま。
	float m_spaceSkyAmbientTint = 0.80f;
	DirectX::XMFLOAT3 m_spaceSkyNebulaColorA{ 0.16f, 0.09f, 0.42f };
	DirectX::XMFLOAT3 m_spaceSkyNebulaColorB{ 0.05f, 0.35f, 0.52f };
	DirectX::XMFLOAT3 m_spaceSkyDeepColor{ 0.005f, 0.006f, 0.018f };
	// 宇宙に浮かぶ天体（輪のある惑星・衛星・遠くの星・流れ星）。0で出さない。
	float m_spaceSkyBodiesAmount = 1.0f;
	// 天体の配色と配置（0,1,2）。ワールドごとに変える。
	int   m_spaceSkyBodiesVariant = 0;
	// 天体の時計。ゲーム内時刻の進み（早送り・巻き戻しを含む）を積算する。保存しない。
	double m_spaceSkyCelestialHours = 0.0;
	float  m_spaceSkyLastHour = -1.0f;

	// Time of Day の上に重ねる天候状態。
	// 0=快晴、1=曇り、2=厚曇り、3=雨、4=嵐。
	int   m_weatherState = 0;
	bool  m_weatherEnabled = true;
	float m_weatherBlend = 1.0f;
	float m_weatherCloudinessCurrent = 0.0f;
	float m_weatherRainCurrent = 0.0f;
	// true の時は .hdr 画像ではなく、Skybox_PS.hlsl の手続き型天気空を使う。
	bool  m_weatherSkyUseShader = false;

	// 天候ごとの HDRI 割り当て。
	// [weather][0=明るい時間帯, 1=暗い時間帯]。
	bool  m_weatherHdriEnabled = true;
	bool  m_weatherHdriAutoApply = true;
	bool  m_weatherHdriUseProceduralIfMissing = true;
	bool  m_weatherHdriUseSunHeightSwitch = true;
	float m_weatherHdriBrightStartHour = RenderConfig::kDefaultWeatherHdriBrightStartHour;      // Time of Day または太陽高度切り替えが無効な場合のフォールバック。
	float m_weatherHdriDarkStartHour = RenderConfig::kDefaultWeatherHdriDarkStartHour;       // Time of Day または太陽高度切り替えが無効な場合のフォールバック。
	float m_weatherHdriDaySwitchSunHeight = RenderConfig::kDefaultWeatherHdriDaySwitchSunHeight; // 暗い時間帯から明るい時間帯へ切り替える太陽高度。おおよそ市民薄明。
	float m_weatherHdriNightSwitchSunHeight = RenderConfig::kDefaultWeatherHdriNightSwitchSunHeight; // 明るい時間帯から暗い時間帯へ切り替える太陽高度。夕焼けの橙色がほぼ薄れた後。
	int   m_weatherHdriEditWeather = 0;
	bool  m_weatherHdriSmoothSwitch = true;
	float m_weatherHdriTransitionSeconds = RenderConfig::kDefaultWeatherHdriTransitionSeconds;
	bool  m_weatherHdriForceInstantNextApply = false;
	int   m_weatherHdriLastAppliedWeather = -1;
	int   m_weatherHdriLastAppliedLight = -1;
	int   m_weatherHdriPendingWeather = -1;
	int   m_weatherHdriPendingLight = -1;
	int   m_weatherHdriLightingWeather = 0;
	int   m_weatherHdriLightingLight = 0;
	int   m_weatherHdriTransitionFromWeather = 0;
	int   m_weatherHdriTransitionToWeather = 0;
	int   m_weatherHdriTransitionFromLight = 0;
	int   m_weatherHdriTransitionToLight = 0;
	bool  m_weatherHdriTransitionActive = false;
	float m_weatherHdriTransitionTime = 0.0f;
	float m_weatherHdriTransitionProgress = 1.0f;
	bool  m_weatherHdriSkyCoverActive = false;
	float m_weatherHdriSkyCoverTime = 0.0f;
	float m_weatherHdriSkyCoverProgress = 0.0f;
	bool  m_weatherHdriIblBlendActive = false;
	bool  m_weatherHdriDirty = true;
	char  m_weatherHdriPaths[RenderConfig::kWeatherCount][RenderConfig::kWeatherLightSlotCount][RenderConfig::kPathBufferSize] = {};
	char  m_weatherHdriLastAppliedPath[RenderConfig::kPathBufferSize] = {};
	char  m_weatherHdriPendingPath[RenderConfig::kPathBufferSize] = {};
	char  m_weatherHdriLightingPath[RenderConfig::kPathBufferSize] = {};
	char  m_weatherHdriTransitionFromPath[RenderConfig::kPathBufferSize] = {};
	char  m_weatherHdriTransitionToPath[RenderConfig::kPathBufferSize] = {};
	bool  m_weatherHdriClearAtTransitionEnd = false;
	char  m_weatherHdriStatus[RenderConfig::kStatusBufferSize] = "Weather HDRI: not applied yet.";
};
