#include "Framework/Environment/EnvironmentController.h"
#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Renderer/FrameRenderer.h"
#include "Framework/Core/AppMath.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Environment/SolarPosition.h"
#include "Framework/Environment/WeatherProfile.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"

namespace
{
	// 光と影の濃さを固定する時刻。白夜のステージで、この時刻の光の強さ・色・霧を常に使う。
	// 太陽の向き（影の向き）は現在時刻のまま動く。false にすると従来どおり時刻で変化する。
	constexpr bool  kLockLightingLookToHour = true;
	constexpr float kLockedLightingLookHour = 3.0f;

	bool LoadHdriFromPathForUi(HWND owner, char* path, size_t pathSize, bool openDialogFirst, bool keepCurrentFileName, bool& outLoaded)
	{
		outLoaded = false;
		if (openDialogFirst)
		{
			if (!Win32FileDialog::OpenHdrFileDialog(owner, path, pathSize, keepCurrentFileName))
				return false;
		}

		try
		{
			const std::string runtimePath = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(path);
			const char* loadPath = runtimePath.empty() ? path : runtimePath.c_str();
			auto& pbrShader = ShaderManager::Instance().Standard();
			outLoaded = pbrShader.LoadHdriEnvironment(loadPath);
			if (outLoaded)
			{
				const std::string portablePath = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(loadPath);
				if (!portablePath.empty())
				{
					strncpy_s(path, pathSize, portablePath.c_str(), _TRUNCATE);
				}
			}
			return true;
		}
		catch (const std::exception& e)
		{
			Debug::Logger::Instance().Error("HDRI", "Exception while loading HDRI: %s", e.what());
			outLoaded = false;
			return false;
		}
		catch (...)
		{
			Debug::Logger::Instance().Error("HDRI", "Unknown exception while loading HDRI.");
			outLoaded = false;
			return false;
		}
	}

	float g_proceduralSkyCloudTimeSec = 0.0f;
	const char* AppGetLightSlotName(int slot)
	{
		return slot == 1 ? "Dark" : "Bright";
	}

	std::string AppResolveHdriRuntimePath(const char* pathUtf8)
	{
		return Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8);
	}

	std::string AppMakePortableHdriPath(const char* pathUtf8)
	{
		return Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8);
	}

	bool AppHdriFileExists(const char* pathUtf8)
	{
		return Win32PathUtils::ProjectFileExistsUtf8NoThrow(pathUtf8);
	}

	void AppCopyPortableHdriPath(char* dst, size_t dstSize, const char* pathUtf8)
	{
		const std::string portable = AppMakePortableHdriPath(pathUtf8);
		StringUtil::CopyUtf8ToFixed(dst, dstSize, portable.empty() ? std::string(pathUtf8 ? pathUtf8 : "") : portable);
	}

	const Json* AppFindObject(const Json& parent, const char* key)
	{
		if (!parent.is_object() || !key) return nullptr;
		auto it = parent.find(key);
		if (it == parent.end() || !it->is_object()) return nullptr;
		return &(*it);
	}

	const Json* AppFindSceneEnvironmentJson(const Json& root)
	{
		if (const Json* env = AppFindObject(root, "environment")) return env;
		// 旧名や実験名で保存されていた場合にも一応対応する。
		if (const Json* env = AppFindObject(root, "sceneEnvironment")) return env;
		return nullptr;
	}

	bool AppJsonBool(const Json& obj, const char* key, bool fallback)
	{
		if (!obj.is_object() || !key) return fallback;
		auto it = obj.find(key);
		if (it == obj.end()) return fallback;
		if (it->is_boolean()) return it->get<bool>();
		if (it->is_number_integer()) return it->get<int>() != 0;
		if (it->is_string()) return StringUtil::ParseBool01(it->get<std::string>(), fallback);
		return fallback;
	}

	int AppJsonInt(const Json& obj, const char* key, int fallback)
	{
		if (!obj.is_object() || !key) return fallback;
		auto it = obj.find(key);
		if (it == obj.end()) return fallback;
		if (it->is_number_integer()) return it->get<int>();
		if (it->is_number_float()) return static_cast<int>(it->get<float>());
		if (it->is_string()) return StringUtil::ParseIntSafe(it->get<std::string>(), fallback);
		return fallback;
	}

	float AppJsonFloat(const Json& obj, const char* key, float fallback)
	{
		if (!obj.is_object() || !key) return fallback;
		auto it = obj.find(key);
		if (it == obj.end()) return fallback;
		if (it->is_number()) return it->get<float>();
		if (it->is_string()) return StringUtil::ParseFloatSafe(it->get<std::string>(), fallback);
		return fallback;
	}

	std::string AppJsonString(const Json& obj, const char* key, const char* fallback)
	{
		if (!obj.is_object() || !key) return fallback ? fallback : "";
		auto it = obj.find(key);
		if (it == obj.end() || !it->is_string()) return fallback ? fallback : "";
		return it->get<std::string>();
	}
}

void EnvironmentController::MarkWeatherHdriDirty()
{
	m_weatherHdriDirty = true;
	m_weatherHdriPendingWeather = -1;
	m_weatherHdriPendingLight = -1;
	m_weatherHdriPendingPath[0] = '\0';
}

void EnvironmentController::BeginWeatherHdriSkyCover()
{
	if (!m_weatherHdriSmoothSwitch || m_weatherHdriTransitionSeconds <= RenderConfig::kMinSkyCoverTransitionSeconds)
	{
		return;
	}

	// 非同期HDRI切り替えが見える前に、短い手続き型スカイカバーを開始する。
	// 対象HDRIの準備ができるまで、実際の天候ライティングは保持する。
	// キューブマップの読み込み完了時に起きていた1フレームのポップを抑える。
	if (!m_weatherHdriSkyCoverActive)
	{
		m_weatherHdriSkyCoverActive = true;
		m_weatherHdriSkyCoverTime = 0.0f;
		m_weatherHdriSkyCoverProgress = 0.0f;
	}
}

int EnvironmentController::GetWeatherHdriLightSlot() const
{
	// 固定影モードでもIBL/HDRIは現在時刻へ追従させる。
	// 固定するのはDirectional Lightの「方向」だけで、朝昼夕夜の環境反射と
	// シーン全体の明暗は空と一緒に変化させる。
	// 白夜のステージでは光の濃さと同じ固定時刻で選ぶ（時間で空の明るさ・IBL が切り替わらないように）。
	float hour = std::fmod(GetLightingLookHour(), RenderConfig::kHoursPerDay);
	if (hour < 0.0f) hour += RenderConfig::kHoursPerDay;

	// Time of Day有効時は、物理的な太陽高度からBright/Darkを選ぶ。
	// 以前の固定時刻切り替えでは、季節や緯度で日の出/日の入りがずれたときに、
	// 昼なのに夜HDRIを選ぶことがあった。また、夕焼けの橙色オーバーレイが
	// 最も強いタイミングでキューブマップを差し替えることもあった。
	if (m_timeOfDayEnabled && m_weatherHdriUseSunHeightSwitch)
	{
		const AppSolarPosition solarPosition = AppCalculatePhysicalSunPosition(
			hour,
			m_timeOfDayLatitudeDegrees,
			m_timeOfDayDayOfYear,
			m_timeOfDayAzimuthDegrees,
			m_timeOfDayFlipEastWest,
			m_timeOfDayFlipNorthSouth,
			m_timeOfDayInvertY,
			m_timeOfDayMidnightSun,
			m_timeOfDayMidnightSunElevationDegrees);

		float daySwitch = std::clamp(m_weatherHdriDaySwitchSunHeight, RenderConfig::kMinWeatherHdriDaySwitchSunHeight, RenderConfig::kMaxWeatherHdriDaySwitchSunHeight);
		float nightSwitch = std::clamp(m_weatherHdriNightSwitchSunHeight, RenderConfig::kMinWeatherHdriNightSwitchSunHeight, RenderConfig::kMaxWeatherHdriNightSwitchSunHeight);
		if (daySwitch <= nightSwitch + RenderConfig::kSunHeightSwitchMargin)
		{
			daySwitch = nightSwitch + RenderConfig::kSunHeightSwitchMargin;
		}

		const int currentStableSlot = m_weatherHdriTransitionActive
			? std::clamp(m_weatherHdriTransitionToLight, 0, 1)
			: std::clamp(m_weatherHdriLightingLight, 0, 1);

		// ヒステリシス。夜明け付近でBrightへ切り替え、日没後に太陽が十分下がるまで
		// Darkへ戻さない。これにより地平線付近での頻繁なスロット反転を防ぎ、
		// 橙色の帯を突然のHDRIリソース変更ではなく、ライブなオーバーレイとして維持する。
		if (currentStableSlot == 1)
		{
			return (solarPosition.sunHeight >= daySwitch) ? 0 : 1;
		}
		return (solarPosition.sunHeight <= nightSwitch) ? 1 : 0;
	}

	float brightStart = std::clamp(m_weatherHdriBrightStartHour, 0.0f, RenderConfig::kHoursPerDay);
	float darkStart = std::clamp(m_weatherHdriDarkStartHour, 0.0f, RenderConfig::kHoursPerDay);
	if (std::abs(brightStart - darkStart) < RenderConfig::kHourComparisonEpsilon)
	{
		brightStart = RenderConfig::kDefaultWeatherHdriBrightStartHour;
		darkStart = RenderConfig::kDefaultWeatherHdriDarkStartHour;
	}

	bool brightTime = true;
	if (brightStart < darkStart)
	{
		brightTime = (hour >= brightStart && hour < darkStart);
	}
	else
	{
		// 24:00をまたぐ範囲にも対応する。例: brightStart=20, darkStart=6。
		brightTime = (hour >= brightStart || hour < darkStart);
	}
	return brightTime ? 0 : 1;
}

void EnvironmentController::ResetWeatherHdriDefaults()
{
	for (int w = 0; w < RenderConfig::kWeatherCount; ++w)
	{
		for (int s = 0; s < RenderConfig::kWeatherLightSlotCount; ++s)
		{
			m_weatherHdriPaths[w][s][0] = '\0';
		}
	}

	const std::string defaultHdr = Win32FileDialog::ResolveValidHdrFallback(nullptr);
	if (!defaultHdr.empty())
	{
		for (int w = 0; w < RenderConfig::kWeatherCount; ++w)
		{
			AppCopyPortableHdriPath(m_weatherHdriPaths[w][0], sizeof(m_weatherHdriPaths[w][0]), defaultHdr.c_str());
		}
	}

	m_weatherSkyUseShader = false;
	m_weatherHdriEnabled = true;
	m_weatherHdriAutoApply = true;
	m_weatherHdriUseProceduralIfMissing = true;
	m_weatherHdriUseSunHeightSwitch = true;
	m_weatherHdriBrightStartHour = RenderConfig::kDefaultWeatherHdriBrightStartHour;
	m_weatherHdriDarkStartHour = RenderConfig::kDefaultWeatherHdriDarkStartHour;
	m_weatherHdriDaySwitchSunHeight = RenderConfig::kDefaultWeatherHdriDaySwitchSunHeight;
	m_weatherHdriNightSwitchSunHeight = RenderConfig::kDefaultWeatherHdriNightSwitchSunHeight;
	m_weatherHdriEditWeather = 0;
	m_weatherHdriSmoothSwitch = true;
	m_weatherHdriTransitionSeconds = RenderConfig::kDefaultWeatherHdriTransitionSeconds;
	m_timeOfDayLatitudeDegrees = RenderConfig::kDefaultLatitudeDegrees;
	m_timeOfDayDayOfYear = RenderConfig::kDefaultDayOfYear;
	m_timeOfDayMidnightSun = RenderConfig::kDefaultTimeOfDayMidnightSun;
	m_timeOfDayMidnightSunElevationDegrees = RenderConfig::kDefaultMidnightSunElevationDegrees;
	m_timeOfDayAzimuthDegrees = RenderConfig::kDefaultAzimuthDegrees;
	m_timeOfDayFlipEastWest = false;
	m_timeOfDayFlipNorthSouth = false;
	m_timeOfDayInvertY = false;
	m_timeOfDayPreserveHdriImage = true;
	m_timeOfDayHdriOverlayBlend = RenderConfig::kDefaultTimeOfDayHdriOverlayBlend;
	m_weatherHdriTransitionActive = false;
	m_weatherHdriTransitionProgress = 1.0f;
	m_weatherHdriSkyCoverActive = false;
	m_weatherHdriSkyCoverTime = 0.0f;
	m_weatherHdriSkyCoverProgress = 0.0f;
	m_weatherHdriIblBlendActive = false;
	m_weatherHdriLightingWeather = std::clamp(m_weatherEnabled ? m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherHdriLightingLight = GetWeatherHdriLightSlot();
	m_weatherHdriLightingPath[0] = '\0';
	m_weatherHdriTransitionFromPath[0] = '\0';
	m_weatherHdriTransitionToPath[0] = '\0';
	m_weatherHdriClearAtTransitionEnd = false;
	MarkWeatherHdriDirty();
	StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Weather HDRI の既定値をリセットしました。Bright は既定 HDRI、Dark は未設定時に手続き型スカイを使用します。昼夜判定は物理的な太陽高度に従います。");
}

void EnvironmentController::ResetSceneEnvironmentDefaults()
{
	ResetWeatherHdriDefaults();

	m_timeOfDayEnabled = true;
	m_timeOfDayAutoPlay = false;
	m_timeOfDayAffectsFog = true;
	m_timeOfDayAffectsColorGrading = true;
	m_timeOfDaySkyOnlyFixedLighting = false;
	m_timeOfDayFixedLightingHour = 12.0f;
	m_timeOfDayHour = RenderConfig::kDefaultTimeOfDayHour;
	m_timeOfDayAutoHoursPerSecond = RenderConfig::kDefaultTimeOfDayAutoHoursPerSecond;
	m_timeOfDayLatitudeDegrees = RenderConfig::kDefaultLatitudeDegrees;
	m_timeOfDayDayOfYear = RenderConfig::kDefaultDayOfYear;
	m_timeOfDayMidnightSun = RenderConfig::kDefaultTimeOfDayMidnightSun;
	m_timeOfDayMidnightSunElevationDegrees = RenderConfig::kDefaultMidnightSunElevationDegrees;
	m_timeOfDayAzimuthDegrees = RenderConfig::kDefaultAzimuthDegrees;
	m_timeOfDayFlipEastWest = false;
	m_timeOfDayFlipNorthSouth = false;
	m_timeOfDayInvertY = false;
	m_timeOfDaySkyBlend = RenderConfig::kDefaultTimeOfDaySkyBlend;
	m_timeOfDayPreserveHdriImage = true;
	m_timeOfDayHdriOverlayBlend = RenderConfig::kDefaultTimeOfDayHdriOverlayBlend;
	ApplyEnvironmentLookPreset(0);

	m_spaceSkyEnabled = false;
	m_spaceSkyAmount = 1.0f;
	m_spaceSkyNebulaStrength = 1.0f;
	m_spaceSkyStarDensity = 1.0f;
	m_spaceSkyHorizonGlow = 0.25f;
	m_spaceSkyAmbientTint = 0.80f;
	m_spaceSkyNebulaColorA = DirectX::XMFLOAT3(0.16f, 0.09f, 0.42f);
	m_spaceSkyNebulaColorB = DirectX::XMFLOAT3(0.05f, 0.35f, 0.52f);
	m_spaceSkyDeepColor = DirectX::XMFLOAT3(0.005f, 0.006f, 0.018f);
	m_spaceSkyBodiesAmount = 1.0f;
	m_spaceSkyBodiesVariant = 0;

	m_weatherState = 0;
	m_weatherEnabled = true;
	m_weatherBlend = 1.0f;
	m_weatherCloudinessCurrent = 0.0f;
	m_weatherRainCurrent = 0.0f;
	m_weatherSkyUseShader = false;
	m_weatherHdriEditWeather = 0;

	m_pbrSkyboxEnabled = true;
	m_pbrIblDiffuseStrength = 0.64f;
	m_pbrIblSpecularStrength = 0.42f;
	m_pbrEnvironmentExposure = 0.86f;
	m_pbrSkyboxIntensity = 0.72f;
	m_pbrIblRotationYDegrees = 0.0f;

	m_weatherHdriTransitionActive = false;
	m_weatherHdriTransitionTime = 0.0f;
	m_weatherHdriTransitionProgress = 1.0f;
	m_weatherHdriSkyCoverActive = false;
	m_weatherHdriSkyCoverTime = 0.0f;
	m_weatherHdriSkyCoverProgress = 0.0f;
	m_weatherHdriIblBlendActive = false;
	m_weatherHdriLastAppliedWeather = -1;
	m_weatherHdriLastAppliedLight = -1;
	m_weatherHdriLastAppliedPath[0] = '\0';
	m_weatherHdriPendingWeather = -1;
	m_weatherHdriPendingLight = -1;
	m_weatherHdriPendingPath[0] = '\0';
	m_weatherHdriLightingWeather = std::clamp(m_weatherEnabled ? m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherHdriLightingLight = GetWeatherHdriLightSlot();
	m_weatherHdriLightingPath[0] = '\0';
	m_weatherHdriForceInstantNextApply = true;
	m_renderer.m_pendingProceduralSkyRequest = false;
	m_renderer.m_pendingRealIblRebuildRequest = false;

	MarkWeatherHdriDirty();
	m_renderer.ApplyShadowSettingsToStandardShader();
	m_renderer.InvalidateTemporalHistories();
	StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Scene Environment を初期値へリセットしました。Weather / Time of Day / AutoTime は次のシーン保存で JSON に保存されます。");
}

void EnvironmentController::SaveSceneEnvironmentJson(Json& root) const
{
	Json env = Json::object();
	env["version"] = 1;

	Json time = Json::object();
	time["enabled"] = m_timeOfDayEnabled;
	time["autoTime"] = m_timeOfDayAutoPlay;
	time["affectsFog"] = m_timeOfDayAffectsFog;
	time["affectsColorGrading"] = m_timeOfDayAffectsColorGrading;
	time["skyOnlyFixedLighting"] = m_timeOfDaySkyOnlyFixedLighting;
	time["fixedLightingHour"] = m_timeOfDayFixedLightingHour;
	time["hour"] = m_timeOfDayHour;
	time["autoHoursPerSecond"] = m_timeOfDayAutoHoursPerSecond;
	time["latitudeDegrees"] = m_timeOfDayLatitudeDegrees;
	time["dayOfYear"] = m_timeOfDayDayOfYear;
	time["midnightSun"] = m_timeOfDayMidnightSun;
	time["midnightSunElevationDegrees"] = m_timeOfDayMidnightSunElevationDegrees;
	time["eastAxisDegrees"] = m_timeOfDayAzimuthDegrees;
	time["flipEastWest"] = m_timeOfDayFlipEastWest;
	time["flipNorthSouth"] = m_timeOfDayFlipNorthSouth;
	time["invertY"] = m_timeOfDayInvertY;
	time["skyBlend"] = m_timeOfDaySkyBlend;
	time["preserveHdriImage"] = m_timeOfDayPreserveHdriImage;
	time["hdriOverlayBlend"] = m_timeOfDayHdriOverlayBlend;
	env["timeOfDay"] = std::move(time);

	Json visualStyle = Json::object();
	visualStyle["preset"] = m_environmentLookPreset;
	visualStyle["nightVisibility"] = m_environmentNightVisibility;
	visualStyle["shadowContrast"] = m_environmentShadowContrast;
	visualStyle["twilightContrast"] = m_environmentTwilightContrast;
	visualStyle["saturationScale"] = m_environmentSaturationScale;
	env["visualStyle"] = std::move(visualStyle);

	Json space = Json::object();
	space["enabled"] = m_spaceSkyEnabled;
	space["amount"] = m_spaceSkyAmount;
	space["nebulaStrength"] = m_spaceSkyNebulaStrength;
	space["starDensity"] = m_spaceSkyStarDensity;
	space["horizonGlow"] = m_spaceSkyHorizonGlow;
	space["ambientTint"] = m_spaceSkyAmbientTint;
	space["nebulaColorA"] = Json::array({ m_spaceSkyNebulaColorA.x, m_spaceSkyNebulaColorA.y, m_spaceSkyNebulaColorA.z });
	space["nebulaColorB"] = Json::array({ m_spaceSkyNebulaColorB.x, m_spaceSkyNebulaColorB.y, m_spaceSkyNebulaColorB.z });
	space["deepColor"] = Json::array({ m_spaceSkyDeepColor.x, m_spaceSkyDeepColor.y, m_spaceSkyDeepColor.z });
	space["bodies"] = m_spaceSkyBodiesAmount;
	space["bodiesVariant"] = m_spaceSkyBodiesVariant;
	env["spaceSky"] = std::move(space);

	Json weather = Json::object();
	weather["state"] = m_weatherState;
	weather["enabled"] = m_weatherEnabled;
	weather["blend"] = m_weatherBlend;
	weather["skySource"] = m_weatherSkyUseShader ? "ShaderWeatherSky" : "HdriImage";
	weather["useShaderSky"] = m_weatherSkyUseShader;
	env["weather"] = std::move(weather);

	Json hdri = Json::object();
	hdri["enabled"] = m_weatherHdriEnabled;
	hdri["autoApply"] = m_weatherHdriAutoApply;
	hdri["useProceduralIfMissing"] = m_weatherHdriUseProceduralIfMissing;
	hdri["useSunHeightSwitch"] = m_weatherHdriUseSunHeightSwitch;
	hdri["brightStartHour"] = m_weatherHdriBrightStartHour;
	hdri["darkStartHour"] = m_weatherHdriDarkStartHour;
	hdri["daySwitchSunHeight"] = m_weatherHdriDaySwitchSunHeight;
	hdri["nightSwitchSunHeight"] = m_weatherHdriNightSwitchSunHeight;
	hdri["editWeather"] = m_weatherHdriEditWeather;
	hdri["smoothSwitch"] = m_weatherHdriSmoothSwitch;
	hdri["transitionSeconds"] = m_weatherHdriTransitionSeconds;

	Json slots = Json::array();
	for (int w = 0; w < RenderConfig::kWeatherCount; ++w)
	{
		Json row = Json::array();
		for (int slot = 0; slot < RenderConfig::kWeatherLightSlotCount; ++slot)
		{
			row.push_back(AppMakePortableHdriPath(m_weatherHdriPaths[w][slot]));
		}
		slots.push_back(std::move(row));
	}
	hdri["slots"] = std::move(slots);
	env["weatherHdri"] = std::move(hdri);

	Json pbr = Json::object();
	pbr["currentHdriPath"] = AppMakePortableHdriPath(m_pbrHdriPath);
	pbr["skyboxEnabled"] = m_pbrSkyboxEnabled;
	pbr["iblDiffuseStrength"] = m_pbrIblDiffuseStrength;
	pbr["iblSpecularStrength"] = m_pbrIblSpecularStrength;
	pbr["environmentExposure"] = m_pbrEnvironmentExposure;
	pbr["skyboxIntensity"] = m_pbrSkyboxIntensity;
	pbr["iblRotationYDegrees"] = m_pbrIblRotationYDegrees;
	env["pbr"] = std::move(pbr);

	root["environment"] = std::move(env);
}

void EnvironmentController::LoadSceneEnvironmentJson(const Json& root)
{
	// Scene JSON は差分設定ではなく、そのSceneの完全な環境設定として扱う。
	// 先に既定値へ戻さないと visualStyle など省略された項目が前Sceneから残り、
	// 前のシーンの強い Look 設定が、次のシーンへ漏れる。
	ResetSceneEnvironmentDefaults();

	const Json* env = AppFindSceneEnvironmentJson(root);
	GamePauseState::AppendTimeLog(env ? (AppFindObject(*env, "timeOfDay") ? "scene environment: has time of day" : "scene environment: no time of day (reset to defaults)") : "scene environment: missing (reset to defaults, 12:00)");
	if (!env)
	{
		// environment自体が無い古いSceneでも、前Sceneの露出・影・HDRIを残さない。
		ApplyTimeOfDayToLighting();
		m_renderer.ApplyShadowSettingsToStandardShader(false);
		return;
	}

	if (const Json* time = AppFindObject(*env, "timeOfDay")) LoadSceneTimeOfDay(*time);
	if (const Json* visualStyle = AppFindObject(*env, "visualStyle")) LoadSceneVisualStyle(*visualStyle);
	if (const Json* space = AppFindObject(*env, "spaceSky")) LoadSceneSpaceSky(*space);
	if (const Json* weather = AppFindObject(*env, "weather")) LoadSceneWeather(*weather);
	if (const Json* hdri = AppFindObject(*env, "weatherHdri")) LoadSceneWeatherHdri(*hdri);
	if (const Json* pbr = AppFindObject(*env, "pbr")) LoadScenePbr(*pbr);

	if (m_weatherSkyUseShader)
	{
		EnforceHybridShaderSkySettings();
		m_weatherHdriDirty = true;
	}

	ResetWeatherHdriRuntimeForSceneLoad();

	m_renderer.ApplyShadowSettingsToStandardShader();
	m_renderer.InvalidateTemporalHistories();
	StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Scene JSON から Weather / Time of Day / AutoTime を読み込みました。");
}

// 時刻と太陽の位置。読んだ時刻がシーンの時計の起点になる。
void EnvironmentController::LoadSceneTimeOfDay(const Json& time)
{
	m_timeOfDayEnabled = AppJsonBool(time, "enabled", m_timeOfDayEnabled);
	m_timeOfDayAutoPlay = AppJsonBool(time, "autoTime", AppJsonBool(time, "autoPlay", m_timeOfDayAutoPlay));
	m_timeOfDayAffectsFog = AppJsonBool(time, "affectsFog", m_timeOfDayAffectsFog);
	m_timeOfDayAffectsColorGrading = AppJsonBool(time, "affectsColorGrading", m_timeOfDayAffectsColorGrading);
	m_timeOfDaySkyOnlyFixedLighting = AppJsonBool(time, "skyOnlyFixedLighting", m_timeOfDaySkyOnlyFixedLighting);
	m_timeOfDayFixedLightingHour = std::clamp(AppJsonFloat(time, "fixedLightingHour", m_timeOfDayFixedLightingHour), 0.0f, RenderConfig::kHoursPerDay);
	m_timeOfDayHour = std::clamp(AppJsonFloat(time, "hour", m_timeOfDayHour), 0.0f, RenderConfig::kHoursPerDay);
	// ここがシーンの時計の起点（経過時間が要る処理はここから時間を測る）。
	GamePauseState::SetSceneClockOrigin(m_timeOfDayHour);
	GamePauseState::SetTimeOfDayHour(m_timeOfDayHour);
	m_timeOfDayAutoHoursPerSecond = std::clamp(AppJsonFloat(time, "autoHoursPerSecond", m_timeOfDayAutoHoursPerSecond), -RenderConfig::kHoursPerDay, RenderConfig::kHoursPerDay);
	m_timeOfDayLatitudeDegrees = std::clamp(AppJsonFloat(time, "latitudeDegrees", m_timeOfDayLatitudeDegrees), -RenderConfig::kLatitudeLimitDegrees, RenderConfig::kLatitudeLimitDegrees);
	m_timeOfDayDayOfYear = std::clamp(AppJsonFloat(time, "dayOfYear", m_timeOfDayDayOfYear), RenderConfig::kMinDayOfYear, RenderConfig::kMaxDayOfYear);
	m_timeOfDayMidnightSun = AppJsonBool(time, "midnightSun", m_timeOfDayMidnightSun);
	m_timeOfDayMidnightSunElevationDegrees = std::clamp(AppJsonFloat(time, "midnightSunElevationDegrees", m_timeOfDayMidnightSunElevationDegrees), AppSolarConfig::kMinMidnightSunElevationDegrees, AppSolarConfig::kMaxMidnightSunElevationDegrees);
	m_timeOfDayAzimuthDegrees = std::clamp(AppJsonFloat(time, "eastAxisDegrees", AppJsonFloat(time, "azimuthDegrees", m_timeOfDayAzimuthDegrees)), -RenderConfig::kAzimuthLimitDegrees, RenderConfig::kAzimuthLimitDegrees);
	m_timeOfDayFlipEastWest = AppJsonBool(time, "flipEastWest", m_timeOfDayFlipEastWest);
	m_timeOfDayFlipNorthSouth = AppJsonBool(time, "flipNorthSouth", m_timeOfDayFlipNorthSouth);
	m_timeOfDayInvertY = AppJsonBool(time, "invertY", m_timeOfDayInvertY);
	m_timeOfDaySkyBlend = std::clamp(AppJsonFloat(time, "skyBlend", m_timeOfDaySkyBlend), 0.0f, 1.0f);
	m_timeOfDayPreserveHdriImage = AppJsonBool(time, "preserveHdriImage", m_timeOfDayPreserveHdriImage);
	m_timeOfDayHdriOverlayBlend = std::clamp(AppJsonFloat(time, "hdriOverlayBlend", m_timeOfDayHdriOverlayBlend), 0.0f, 1.0f);
}

// 見た目のプリセットと、その上からの微調整。
void EnvironmentController::LoadSceneVisualStyle(const Json& visualStyle)
{
	const int preset = std::clamp(AppJsonInt(visualStyle, "preset", m_environmentLookPreset), 0, 5);
	ApplyEnvironmentLookPreset(preset);
	m_environmentNightVisibility = std::clamp(AppJsonFloat(visualStyle, "nightVisibility", m_environmentNightVisibility), 0.0f, 1.0f);
	m_environmentShadowContrast = std::clamp(AppJsonFloat(visualStyle, "shadowContrast", m_environmentShadowContrast), 0.55f, 1.75f);
	m_environmentTwilightContrast = std::clamp(AppJsonFloat(visualStyle, "twilightContrast", m_environmentTwilightContrast), 0.60f, 1.60f);
	m_environmentSaturationScale = std::clamp(AppJsonFloat(visualStyle, "saturationScale", m_environmentSaturationScale), 0.60f, 1.35f);
}

// 宇宙空 (星雲・星・天体)。
void EnvironmentController::LoadSceneSpaceSky(const Json& space)
{
	const auto readColor = [&space](const char* key, DirectX::XMFLOAT3& out)
		{
			const auto it = space.find(key);
			if (it == space.end() || !it->is_array() || it->size() < 3) return;
			out = DirectX::XMFLOAT3(
				std::clamp(it->at(0).get<float>(), 0.0f, 4.0f),
				std::clamp(it->at(1).get<float>(), 0.0f, 4.0f),
				std::clamp(it->at(2).get<float>(), 0.0f, 4.0f));
		};
	m_spaceSkyEnabled = AppJsonBool(space, "enabled", m_spaceSkyEnabled);
	m_spaceSkyAmount = std::clamp(AppJsonFloat(space, "amount", m_spaceSkyAmount), 0.0f, 1.0f);
	m_spaceSkyNebulaStrength = std::clamp(AppJsonFloat(space, "nebulaStrength", m_spaceSkyNebulaStrength), 0.0f, 3.0f);
	m_spaceSkyStarDensity = std::clamp(AppJsonFloat(space, "starDensity", m_spaceSkyStarDensity), 0.0f, 4.0f);
	m_spaceSkyHorizonGlow = std::clamp(AppJsonFloat(space, "horizonGlow", m_spaceSkyHorizonGlow), 0.0f, 1.0f);
	m_spaceSkyAmbientTint = std::clamp(AppJsonFloat(space, "ambientTint", m_spaceSkyAmbientTint), 0.0f, 1.0f);
	readColor("nebulaColorA", m_spaceSkyNebulaColorA);
	readColor("nebulaColorB", m_spaceSkyNebulaColorB);
	readColor("deepColor", m_spaceSkyDeepColor);
	m_spaceSkyBodiesAmount = std::clamp(AppJsonFloat(space, "bodies", m_spaceSkyBodiesAmount), 0.0f, 1.0f);
	m_spaceSkyBodiesVariant = std::clamp(AppJsonInt(space, "bodiesVariant", m_spaceSkyBodiesVariant), 0, 2);
}

// 天候と、空を Shader で描くか HDRI 画像で描くか。
void EnvironmentController::LoadSceneWeather(const Json& weather)
{
	m_weatherState = std::clamp(AppJsonInt(weather, "state", m_weatherState), RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherEnabled = AppJsonBool(weather, "enabled", m_weatherEnabled);
	m_weatherBlend = std::clamp(AppJsonFloat(weather, "blend", m_weatherBlend), 0.0f, 1.0f);
	const std::string skySource = AppJsonString(weather, "skySource", "");
	if (!skySource.empty())
	{
		m_weatherSkyUseShader = (skySource == "ShaderWeatherSky" || skySource == "Shader" || skySource == "Procedural");
	}
	else
	{
		m_weatherSkyUseShader = AppJsonBool(weather, "useShaderSky", m_weatherSkyUseShader);
	}
}

// 天候別 HDRI の切替設定とスロットのパス。
void EnvironmentController::LoadSceneWeatherHdri(const Json& hdri)
{
	m_weatherHdriEnabled = AppJsonBool(hdri, "enabled", m_weatherHdriEnabled);
	m_weatherHdriAutoApply = AppJsonBool(hdri, "autoApply", m_weatherHdriAutoApply);
	m_weatherHdriUseProceduralIfMissing = AppJsonBool(hdri, "useProceduralIfMissing", m_weatherHdriUseProceduralIfMissing);
	m_weatherHdriUseSunHeightSwitch = AppJsonBool(hdri, "useSunHeightSwitch", m_weatherHdriUseSunHeightSwitch);
	m_weatherHdriBrightStartHour = std::clamp(AppJsonFloat(hdri, "brightStartHour", m_weatherHdriBrightStartHour), 0.0f, RenderConfig::kHoursPerDay);
	m_weatherHdriDarkStartHour = std::clamp(AppJsonFloat(hdri, "darkStartHour", m_weatherHdriDarkStartHour), 0.0f, RenderConfig::kHoursPerDay);
	m_weatherHdriDaySwitchSunHeight = std::clamp(AppJsonFloat(hdri, "daySwitchSunHeight", m_weatherHdriDaySwitchSunHeight), RenderConfig::kMinWeatherHdriDaySwitchSunHeight, RenderConfig::kMaxWeatherHdriDaySwitchSunHeight);
	m_weatherHdriNightSwitchSunHeight = std::clamp(AppJsonFloat(hdri, "nightSwitchSunHeight", m_weatherHdriNightSwitchSunHeight), RenderConfig::kMinWeatherHdriNightSwitchSunHeight, RenderConfig::kMaxWeatherHdriNightSwitchSunHeight);
	if (m_weatherHdriDaySwitchSunHeight <= m_weatherHdriNightSwitchSunHeight + RenderConfig::kSunHeightSwitchMargin)
	{
		m_weatherHdriDaySwitchSunHeight = m_weatherHdriNightSwitchSunHeight + RenderConfig::kSunHeightSwitchMargin;
	}
	m_weatherHdriEditWeather = std::clamp(AppJsonInt(hdri, "editWeather", m_weatherHdriEditWeather), RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherHdriSmoothSwitch = AppJsonBool(hdri, "smoothSwitch", m_weatherHdriSmoothSwitch);
	m_weatherHdriTransitionSeconds = std::clamp(AppJsonFloat(hdri, "transitionSeconds", m_weatherHdriTransitionSeconds), RenderConfig::kMinSkyCoverTransitionSeconds, RenderConfig::kMaxWeatherHdriTransitionSeconds);

	auto it = hdri.find("slots");
	if (it != hdri.end() && it->is_array())
	{
		for (int w = 0; w < RenderConfig::kWeatherCount && w < static_cast<int>(it->size()); ++w)
		{
			const Json& row = (*it)[w];
			if (!row.is_array()) continue;
			for (int slot = 0; slot < RenderConfig::kWeatherLightSlotCount && slot < static_cast<int>(row.size()); ++slot)
			{
				if (row[slot].is_string())
				{
					AppCopyPortableHdriPath(m_weatherHdriPaths[w][slot], sizeof(m_weatherHdriPaths[w][slot]), row[slot].get<std::string>().c_str());
				}
			}
		}
	}
}

// 手動 HDRI と PBR 環境光。
void EnvironmentController::LoadScenePbr(const Json& pbr)
{
	const std::string currentHdri = AppJsonString(pbr, "currentHdriPath", m_pbrHdriPath);
	AppCopyPortableHdriPath(m_pbrHdriPath, sizeof(m_pbrHdriPath), currentHdri.c_str());
	m_pbrSkyboxEnabled = AppJsonBool(pbr, "skyboxEnabled", m_pbrSkyboxEnabled);
	m_pbrIblDiffuseStrength = std::clamp(AppJsonFloat(pbr, "iblDiffuseStrength", m_pbrIblDiffuseStrength), 0.0f, 8.0f);
	m_pbrIblSpecularStrength = std::clamp(AppJsonFloat(pbr, "iblSpecularStrength", m_pbrIblSpecularStrength), 0.0f, 8.0f);
	m_pbrEnvironmentExposure = std::clamp(AppJsonFloat(pbr, "environmentExposure", m_pbrEnvironmentExposure), 0.0f, 8.0f);
	m_pbrSkyboxIntensity = std::clamp(AppJsonFloat(pbr, "skyboxIntensity", m_pbrSkyboxIntensity), 0.0f, 8.0f);
	m_pbrIblRotationYDegrees = std::clamp(AppJsonFloat(pbr, "iblRotationYDegrees", m_pbrIblRotationYDegrees), -360.0f, 360.0f);
}

// 読み込み直後は切り替え演出の途中状態を捨て、次のフレームで選び直して即時に適用させる。
void EnvironmentController::ResetWeatherHdriRuntimeForSceneLoad()
{
	m_weatherHdriTransitionActive = false;
	m_weatherHdriTransitionTime = 0.0f;
	m_weatherHdriTransitionProgress = 1.0f;
	m_weatherHdriSkyCoverActive = false;
	m_weatherHdriSkyCoverTime = 0.0f;
	m_weatherHdriSkyCoverProgress = 0.0f;
	m_weatherHdriIblBlendActive = false;
	m_weatherHdriLastAppliedWeather = -1;
	m_weatherHdriLastAppliedLight = -1;
	m_weatherHdriLastAppliedPath[0] = '\0';
	m_weatherHdriPendingWeather = -1;
	m_weatherHdriPendingLight = -1;
	m_weatherHdriPendingPath[0] = '\0';
	m_weatherHdriLightingWeather = std::clamp(m_weatherEnabled ? m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherHdriLightingLight = GetWeatherHdriLightSlot();
	m_weatherHdriLightingPath[0] = '\0';
	m_weatherHdriClearAtTransitionEnd = false;
	m_weatherHdriForceInstantNextApply = true;
	m_weatherHdriDirty = true;
}

// 空を Shader で描く (Hybrid) 時の設定。見える空だけを Shader にし、HDRI は IBL/反射用に選び続ける。
void EnvironmentController::EnforceHybridShaderSkySettings()
{
	m_weatherHdriEnabled = true;
	m_weatherHdriAutoApply = true;
	m_weatherHdriUseProceduralIfMissing = true;
	m_timeOfDaySkyBlend = 1.0f;
	m_timeOfDayPreserveHdriImage = false;
}

void EnvironmentController::RegisterSceneEnvironmentJsonHooks()
{
	BaseScene::SetSceneJsonHooks(
		[](Json& root, void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			if (env) env->SaveSceneEnvironmentJson(root);
		},
		[](const Json& root, void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			if (env) env->LoadSceneEnvironmentJson(root);
		},
		this);
}

void EnvironmentController::SaveWeatherHdriSettings()
{
	const std::filesystem::path configPath(Win32PathUtils::GetProjectDataRenderFilePathWide(L"WeatherHdriSettings.ini"));
	std::ofstream out(configPath, std::ios::binary | std::ios::trunc);
	if (!out)
	{
		StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Weather HDRI の保存に失敗しました。Data/Render に書き込めません。");
		return;
	}

	out << "# エディタが生成した Weather / HDRI 設定。\n";
	out << "WeatherHdriEnabled=" << StringUtil::BoolToInt(m_weatherHdriEnabled) << "\n";
	out << "WeatherHdriAutoApply=" << StringUtil::BoolToInt(m_weatherHdriAutoApply) << "\n";
	out << "WeatherHdriUseProceduralIfMissing=" << StringUtil::BoolToInt(m_weatherHdriUseProceduralIfMissing) << "\n";
	out << "WeatherHdriUseSunHeightSwitch=" << StringUtil::BoolToInt(m_weatherHdriUseSunHeightSwitch) << "\n";
	out << "WeatherHdriBrightStartHour=" << m_weatherHdriBrightStartHour << "\n";
	out << "WeatherHdriDarkStartHour=" << m_weatherHdriDarkStartHour << "\n";
	out << "WeatherHdriDaySwitchSunHeight=" << m_weatherHdriDaySwitchSunHeight << "\n";
	out << "WeatherHdriNightSwitchSunHeight=" << m_weatherHdriNightSwitchSunHeight << "\n";
	out << "WeatherHdriSmoothSwitch=" << StringUtil::BoolToInt(m_weatherHdriSmoothSwitch) << "\n";
	out << "WeatherHdriTransitionSeconds=" << m_weatherHdriTransitionSeconds << "\n";
	out << "WeatherState=" << m_weatherState << "\n";
	out << "WeatherEnabled=" << StringUtil::BoolToInt(m_weatherEnabled) << "\n";
	out << "WeatherBlend=" << m_weatherBlend << "\n";
	out << "WeatherSkyUseShader=" << StringUtil::BoolToInt(m_weatherSkyUseShader) << "\n";
	out << "TimeOfDayEnabled=" << StringUtil::BoolToInt(m_timeOfDayEnabled) << "\n";
	out << "TimeOfDayAutoPlay=" << StringUtil::BoolToInt(m_timeOfDayAutoPlay) << "\n";
	out << "TimeOfDayAffectsFog=" << StringUtil::BoolToInt(m_timeOfDayAffectsFog) << "\n";
	out << "TimeOfDayAffectsColorGrading=" << StringUtil::BoolToInt(m_timeOfDayAffectsColorGrading) << "\n";
	out << "TimeOfDaySkyOnlyFixedLighting=" << StringUtil::BoolToInt(m_timeOfDaySkyOnlyFixedLighting) << "\n";
	out << "TimeOfDayFixedLightingHour=" << m_timeOfDayFixedLightingHour << "\n";
	out << "TimeOfDayHour=" << m_timeOfDayHour << "\n";
	out << "TimeOfDayAutoHoursPerSecond=" << m_timeOfDayAutoHoursPerSecond << "\n";
	out << "TimeOfDaySkyBlend=" << m_timeOfDaySkyBlend << "\n";
	out << "TimeOfDayLatitudeDegrees=" << m_timeOfDayLatitudeDegrees << "\n";
	out << "TimeOfDayDayOfYear=" << m_timeOfDayDayOfYear << "\n";
	out << "TimeOfDayMidnightSun=" << StringUtil::BoolToInt(m_timeOfDayMidnightSun) << "\n";
	out << "TimeOfDayMidnightSunElevationDegrees=" << m_timeOfDayMidnightSunElevationDegrees << "\n";
	out << "TimeOfDayEastAxisDegrees=" << m_timeOfDayAzimuthDegrees << "\n";
	out << "TimeOfDayFlipEastWest=" << StringUtil::BoolToInt(m_timeOfDayFlipEastWest) << "\n";
	out << "TimeOfDayFlipNorthSouth=" << StringUtil::BoolToInt(m_timeOfDayFlipNorthSouth) << "\n";
	out << "TimeOfDayInvertY=" << StringUtil::BoolToInt(m_timeOfDayInvertY) << "\n";
	out << "TimeOfDayPreserveHdriImage=" << StringUtil::BoolToInt(m_timeOfDayPreserveHdriImage) << "\n";
	out << "TimeOfDayHdriOverlayBlend=" << m_timeOfDayHdriOverlayBlend << "\n";
	out << "EnvironmentLookPreset=" << m_environmentLookPreset << "\n";
	out << "EnvironmentNightVisibility=" << m_environmentNightVisibility << "\n";
	out << "EnvironmentShadowContrast=" << m_environmentShadowContrast << "\n";
	out << "EnvironmentTwilightContrast=" << m_environmentTwilightContrast << "\n";
	out << "EnvironmentSaturationScale=" << m_environmentSaturationScale << "\n";
	out << "CurrentHdriPath=" << AppMakePortableHdriPath(m_pbrHdriPath) << "\n";

	for (int w = 0; w < RenderConfig::kWeatherCount; ++w)
	{
		for (int slot = 0; slot < RenderConfig::kWeatherLightSlotCount; ++slot)
		{
			out << "WeatherHdri." << AppGetWeatherName(w) << "." << AppGetLightSlotName(slot) << "=" << AppMakePortableHdriPath(m_weatherHdriPaths[w][slot]) << "\n";
		}
	}

	const std::string pathUtf8 = Win32PathUtils::GetProjectDataRenderFilePathUtf8(L"WeatherHdriSettings.ini");
	std::string status = "Weather HDRI 設定を保存しました: ";
	status += pathUtf8.empty() ? "Data/Render/WeatherHdriSettings.ini" : pathUtf8;
	StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), status);
}

void EnvironmentController::LoadWeatherHdriSettings()
{
	const std::filesystem::path configPath(Win32PathUtils::GetProjectDataRenderFilePathWide(L"WeatherHdriSettings.ini"));
	std::ifstream in(configPath, std::ios::binary);
	if (!in)
	{
		StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Weather HDRI settings file was not found. Defaults are active.");
		return;
	}

	std::string line;
	while (std::getline(in, line))
	{
		if (line.empty() || line[0] == '#') continue;
		const size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		const std::string key = StringUtil::TrimCopy(line.substr(0, eq));
		const std::string value = StringUtil::TrimCopy(line.substr(eq + 1));

		if (key == "WeatherHdriEnabled") { m_weatherHdriEnabled = StringUtil::ParseBool01(value, m_weatherHdriEnabled); continue; }
		if (key == "WeatherHdriAutoApply") { m_weatherHdriAutoApply = StringUtil::ParseBool01(value, m_weatherHdriAutoApply); continue; }
		if (key == "WeatherHdriUseProceduralIfMissing") { m_weatherHdriUseProceduralIfMissing = StringUtil::ParseBool01(value, m_weatherHdriUseProceduralIfMissing); continue; }
		if (key == "WeatherHdriUseSunHeightSwitch") { m_weatherHdriUseSunHeightSwitch = StringUtil::ParseBool01(value, m_weatherHdriUseSunHeightSwitch); continue; }
		if (key == "WeatherHdriBrightStartHour") { m_weatherHdriBrightStartHour = StringUtil::ParseFloatSafe(value, m_weatherHdriBrightStartHour); continue; }
		if (key == "WeatherHdriDarkStartHour") { m_weatherHdriDarkStartHour = StringUtil::ParseFloatSafe(value, m_weatherHdriDarkStartHour); continue; }
		if (key == "WeatherHdriDaySwitchSunHeight") { m_weatherHdriDaySwitchSunHeight = std::clamp(StringUtil::ParseFloatSafe(value, m_weatherHdriDaySwitchSunHeight), RenderConfig::kMinWeatherHdriDaySwitchSunHeight, RenderConfig::kMaxWeatherHdriDaySwitchSunHeight); continue; }
		if (key == "WeatherHdriNightSwitchSunHeight") { m_weatherHdriNightSwitchSunHeight = std::clamp(StringUtil::ParseFloatSafe(value, m_weatherHdriNightSwitchSunHeight), RenderConfig::kMinWeatherHdriNightSwitchSunHeight, RenderConfig::kMaxWeatherHdriNightSwitchSunHeight); continue; }
		if (key == "WeatherHdriSmoothSwitch") { m_weatherHdriSmoothSwitch = StringUtil::ParseBool01(value, m_weatherHdriSmoothSwitch); continue; }
		if (key == "WeatherHdriTransitionSeconds") { m_weatherHdriTransitionSeconds = StringUtil::ParseFloatSafe(value, m_weatherHdriTransitionSeconds); continue; }
		if (key == "WeatherState") { m_weatherState = std::clamp(StringUtil::ParseIntSafe(value, m_weatherState), RenderConfig::kWeatherMin, RenderConfig::kWeatherMax); continue; }
		if (key == "WeatherEnabled") { m_weatherEnabled = StringUtil::ParseBool01(value, m_weatherEnabled); continue; }
		if (key == "WeatherBlend") { m_weatherBlend = std::clamp(StringUtil::ParseFloatSafe(value, m_weatherBlend), 0.0f, 1.0f); continue; }
		if (key == "WeatherSkyUseShader") { m_weatherSkyUseShader = StringUtil::ParseBool01(value, m_weatherSkyUseShader); continue; }
		if (key == "TimeOfDayEnabled") { m_timeOfDayEnabled = StringUtil::ParseBool01(value, m_timeOfDayEnabled); continue; }
		if (key == "TimeOfDayAutoPlay") { m_timeOfDayAutoPlay = StringUtil::ParseBool01(value, m_timeOfDayAutoPlay); continue; }
		if (key == "TimeOfDayAffectsFog") { m_timeOfDayAffectsFog = StringUtil::ParseBool01(value, m_timeOfDayAffectsFog); continue; }
		if (key == "TimeOfDayAffectsColorGrading") { m_timeOfDayAffectsColorGrading = StringUtil::ParseBool01(value, m_timeOfDayAffectsColorGrading); continue; }
		if (key == "TimeOfDaySkyOnlyFixedLighting") { m_timeOfDaySkyOnlyFixedLighting = StringUtil::ParseBool01(value, m_timeOfDaySkyOnlyFixedLighting); continue; }
		if (key == "TimeOfDayFixedLightingHour") { m_timeOfDayFixedLightingHour = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayFixedLightingHour), 0.0f, RenderConfig::kHoursPerDay); continue; }
		if (key == "TimeOfDayHour") { m_timeOfDayHour = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayHour), 0.0f, RenderConfig::kHoursPerDay); continue; }
		if (key == "TimeOfDayAutoHoursPerSecond") { m_timeOfDayAutoHoursPerSecond = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayAutoHoursPerSecond), -RenderConfig::kHoursPerDay, RenderConfig::kHoursPerDay); continue; }
		if (key == "TimeOfDaySkyBlend") { m_timeOfDaySkyBlend = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDaySkyBlend), 0.0f, 1.0f); continue; }
		if (key == "TimeOfDayLatitudeDegrees") { m_timeOfDayLatitudeDegrees = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayLatitudeDegrees), -RenderConfig::kLatitudeLimitDegrees, RenderConfig::kLatitudeLimitDegrees); continue; }
		if (key == "TimeOfDayDayOfYear") { m_timeOfDayDayOfYear = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayDayOfYear), RenderConfig::kMinDayOfYear, RenderConfig::kMaxDayOfYear); continue; }
		if (key == "TimeOfDayMidnightSun") { m_timeOfDayMidnightSun = StringUtil::ParseBool01(value, m_timeOfDayMidnightSun); continue; }
		if (key == "TimeOfDayMidnightSunElevationDegrees") { m_timeOfDayMidnightSunElevationDegrees = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayMidnightSunElevationDegrees), AppSolarConfig::kMinMidnightSunElevationDegrees, AppSolarConfig::kMaxMidnightSunElevationDegrees); continue; }
		if (key == "TimeOfDayEastAxisDegrees") { m_timeOfDayAzimuthDegrees = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayAzimuthDegrees), -RenderConfig::kAzimuthLimitDegrees, RenderConfig::kAzimuthLimitDegrees); continue; }
		if (key == "TimeOfDayFlipEastWest") { m_timeOfDayFlipEastWest = StringUtil::ParseBool01(value, m_timeOfDayFlipEastWest); continue; }
		if (key == "TimeOfDayFlipNorthSouth") { m_timeOfDayFlipNorthSouth = StringUtil::ParseBool01(value, m_timeOfDayFlipNorthSouth); continue; }
		if (key == "TimeOfDayInvertY") { m_timeOfDayInvertY = StringUtil::ParseBool01(value, m_timeOfDayInvertY); continue; }
		// 古い実験的な太陽軌道で使っていたキーは意味が異なる。
		// 修正後のデフォルトが明確な東から西への軌道になるよう、それらは無視する。
		if (key == "TimeOfDayNorthOffsetDegrees" || key == "TimeOfDayAzimuthDegrees") { continue; }
		if (key == "TimeOfDayPreserveHdriImage") { m_timeOfDayPreserveHdriImage = StringUtil::ParseBool01(value, m_timeOfDayPreserveHdriImage); continue; }
		if (key == "TimeOfDayHdriOverlayBlend") { m_timeOfDayHdriOverlayBlend = std::clamp(StringUtil::ParseFloatSafe(value, m_timeOfDayHdriOverlayBlend), 0.0f, 1.0f); continue; }
		if (key == "EnvironmentLookPreset") { ApplyEnvironmentLookPreset(std::clamp(StringUtil::ParseIntSafe(value, m_environmentLookPreset), 0, 5)); continue; }
		if (key == "EnvironmentNightVisibility") { m_environmentNightVisibility = std::clamp(StringUtil::ParseFloatSafe(value, m_environmentNightVisibility), 0.0f, 1.0f); continue; }
		if (key == "EnvironmentShadowContrast") { m_environmentShadowContrast = std::clamp(StringUtil::ParseFloatSafe(value, m_environmentShadowContrast), 0.55f, 1.75f); continue; }
		if (key == "EnvironmentTwilightContrast") { m_environmentTwilightContrast = std::clamp(StringUtil::ParseFloatSafe(value, m_environmentTwilightContrast), 0.60f, 1.60f); continue; }
		if (key == "EnvironmentSaturationScale") { m_environmentSaturationScale = std::clamp(StringUtil::ParseFloatSafe(value, m_environmentSaturationScale), 0.60f, 1.35f); continue; }
		if (key == "CurrentHdriPath") { AppCopyPortableHdriPath(m_pbrHdriPath, sizeof(m_pbrHdriPath), value.c_str()); continue; }

		for (int w = 0; w < RenderConfig::kWeatherCount; ++w)
		{
			for (int slot = 0; slot < RenderConfig::kWeatherLightSlotCount; ++slot)
			{
				std::string expected = "WeatherHdri.";
				expected += AppGetWeatherName(w);
				expected += ".";
				expected += AppGetLightSlotName(slot);
				if (key == expected)
				{
					AppCopyPortableHdriPath(m_weatherHdriPaths[w][slot], sizeof(m_weatherHdriPaths[w][slot]), value.c_str());
				}
			}
		}
	}

	m_weatherHdriBrightStartHour = std::clamp(m_weatherHdriBrightStartHour, 0.0f, RenderConfig::kHoursPerDay);
	m_weatherHdriDarkStartHour = std::clamp(m_weatherHdriDarkStartHour, 0.0f, RenderConfig::kHoursPerDay);
	m_weatherHdriDaySwitchSunHeight = std::clamp(m_weatherHdriDaySwitchSunHeight, RenderConfig::kMinWeatherHdriDaySwitchSunHeight, RenderConfig::kMaxWeatherHdriDaySwitchSunHeight);
	m_weatherHdriNightSwitchSunHeight = std::clamp(m_weatherHdriNightSwitchSunHeight, RenderConfig::kMinWeatherHdriNightSwitchSunHeight, RenderConfig::kMaxWeatherHdriNightSwitchSunHeight);
	if (m_weatherHdriDaySwitchSunHeight <= m_weatherHdriNightSwitchSunHeight + RenderConfig::kSunHeightSwitchMargin)
	{
		m_weatherHdriDaySwitchSunHeight = m_weatherHdriNightSwitchSunHeight + RenderConfig::kSunHeightSwitchMargin;
	}

	// 古い保存データでは、Manual HDRIボタンが空だけを読み込み、
	// 天候のBrightスロットを埋めていなかったため、CurrentHdriPathだけが入っている場合がある。
	// 自動切り替えはm_weatherHdriPathsを読むため、空または未設定のBrightスロットを
	// 保存済みの現在パス、またはAsset/Environment内の最初の.hdrから補完する。
	const std::string validStartupHdr = Win32FileDialog::ResolveValidHdrFallback(AppResolveHdriRuntimePath(m_pbrHdriPath).c_str());
	bool repairedAnyBrightSlot = false;
	if (!validStartupHdr.empty())
	{
		if (!AppHdriFileExists(m_pbrHdriPath))
		{
			AppCopyPortableHdriPath(m_pbrHdriPath, sizeof(m_pbrHdriPath), validStartupHdr.c_str());
		}

		for (int w = 0; w < RenderConfig::kWeatherCount; ++w)
		{
			if (!AppHdriFileExists(m_weatherHdriPaths[w][0]))
			{
				AppCopyPortableHdriPath(m_weatherHdriPaths[w][0], sizeof(m_weatherHdriPaths[w][0]), validStartupHdr.c_str());
				repairedAnyBrightSlot = true;
			}
		}
	}
	if (repairedAnyBrightSlot && m_weatherHdriEnabled)
	{
		m_weatherHdriAutoApply = true;
	}

	if (m_weatherSkyUseShader)
	{
		EnforceHybridShaderSkySettings();
		m_weatherHdriDirty = true;
	}

	m_weatherHdriTransitionSeconds = std::clamp(m_weatherHdriTransitionSeconds, RenderConfig::kMinSkyCoverTransitionSeconds, RenderConfig::kMaxWeatherHdriTransitionSeconds);
	m_weatherHdriTransitionActive = false;
	m_weatherHdriTransitionProgress = 1.0f;
	m_weatherHdriSkyCoverActive = false;
	m_weatherHdriSkyCoverTime = 0.0f;
	m_weatherHdriSkyCoverProgress = 0.0f;
	m_weatherHdriIblBlendActive = false;
	m_weatherHdriLightingWeather = std::clamp(m_weatherEnabled ? m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherHdriLightingLight = GetWeatherHdriLightSlot();
	m_weatherHdriLightingPath[0] = '\0';
	m_weatherHdriTransitionFromPath[0] = '\0';
	m_weatherHdriTransitionToPath[0] = '\0';
	m_weatherHdriClearAtTransitionEnd = false;
	MarkWeatherHdriDirty();
	StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Weather HDRI 設定を読み込みました。");
}

void EnvironmentController::StartWeatherHdriVisualSwitch(int weather, int lightSlot, const char* pathUtf8, bool instant)
{
	weather = std::clamp(weather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	lightSlot = std::clamp(lightSlot, 0, 1);
	const char* safePath = pathUtf8 ? pathUtf8 : "";

	const bool sameTransition =
		m_weatherHdriTransitionActive &&
		m_weatherHdriTransitionToWeather == weather &&
		m_weatherHdriTransitionToLight == lightSlot &&
		std::strcmp(m_weatherHdriTransitionToPath, safePath) == 0;
	const bool sameLighting =
		!m_weatherHdriTransitionActive &&
		m_weatherHdriLightingWeather == weather &&
		m_weatherHdriLightingLight == lightSlot &&
		std::strcmp(m_weatherHdriLightingPath, safePath) == 0;
	if ((sameTransition || sameLighting) && !instant)
	{
		return;
	}

	const bool doInstant = instant || !m_weatherHdriSmoothSwitch || m_weatherHdriTransitionSeconds <= RenderConfig::kMinSkyCoverTransitionSeconds;
	if (doInstant)
	{
		m_weatherHdriTransitionActive = false;
		m_weatherHdriTransitionTime = 0.0f;
		m_weatherHdriTransitionProgress = 1.0f;
		m_weatherHdriSkyCoverActive = false;
		m_weatherHdriSkyCoverTime = 0.0f;
		m_weatherHdriSkyCoverProgress = 0.0f;
		m_weatherHdriIblBlendActive = false;
		m_weatherHdriTransitionFromWeather = weather;
		m_weatherHdriTransitionToWeather = weather;
		m_weatherHdriTransitionFromLight = lightSlot;
		m_weatherHdriTransitionToLight = lightSlot;
		m_weatherHdriLightingWeather = weather;
		m_weatherHdriLightingLight = lightSlot;
		StringUtil::CopyUtf8ToFixed(m_weatherHdriLightingPath, sizeof(m_weatherHdriLightingPath), safePath);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionFromPath, sizeof(m_weatherHdriTransitionFromPath), safePath);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionToPath, sizeof(m_weatherHdriTransitionToPath), safePath);
		m_weatherHdriClearAtTransitionEnd = false;
		m_weatherHdriForceInstantNextApply = false;
		m_renderer.InvalidateTemporalHistories();
		return;
	}

	const bool hdriPathChangedForLighting = (std::strcmp(m_weatherHdriLightingPath, safePath) != 0);
	m_weatherHdriIblBlendActive = hdriPathChangedForLighting || m_weatherHdriSkyCoverActive;

	m_weatherHdriTransitionFromWeather = std::clamp(m_weatherHdriLightingWeather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_weatherHdriTransitionFromLight = std::clamp(m_weatherHdriLightingLight, 0, 1);
	m_weatherHdriTransitionToWeather = weather;
	m_weatherHdriTransitionToLight = lightSlot;
	m_weatherHdriTransitionTime = 0.0f;
	m_weatherHdriTransitionProgress = 0.0f;
	m_weatherHdriTransitionActive = true;
	m_weatherHdriSkyCoverActive = false;
	m_weatherHdriSkyCoverTime = 0.0f;
	m_weatherHdriSkyCoverProgress = 0.0f;
	StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionFromPath, sizeof(m_weatherHdriTransitionFromPath), m_weatherHdriLightingPath);
	StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionToPath, sizeof(m_weatherHdriTransitionToPath), safePath);
	m_weatherHdriClearAtTransitionEnd = (safePath[0] == '\0');
	m_weatherHdriForceInstantNextApply = false;
	m_renderer.InvalidateTemporalHistories();
}

void EnvironmentController::UpdateWeatherHdriVisualTransition(float deltaSeconds)
{
	// HDRIリソース作成やGPU待ちは長いフレームを生むことがある。
	// その1フレームだけでビジュアル遷移全体が進み切らないようにする。
	const float dt = std::clamp(std::max(0.0f, deltaSeconds), 0.0f, 1.0f / 30.0f);

	if (m_weatherHdriSkyCoverActive)
	{
		// カバー開始は速すぎないようにする。短すぎると、日出/日没の手続き型の橙色が
		// 昼/夜キューブマップ差し替え直前に急に現れていた。
		// 通常のスムーズ遷移時間に結びつけ、
		// 1フレームだけ跳ねるのではなく天候切り替えのように空がフェードするようにする。
		const float coverDuration = std::clamp(m_weatherHdriTransitionSeconds * 0.70f, 0.35f, 1.80f);
		m_weatherHdriSkyCoverTime += dt;
		m_weatherHdriSkyCoverProgress = std::clamp(m_weatherHdriSkyCoverTime / coverDuration, 0.0f, 1.0f);
	}

	if (!m_weatherHdriTransitionActive)
	{
		m_weatherHdriTransitionProgress = 1.0f;
		return;
	}

	const float duration = std::max(RenderConfig::kMinSkyCoverTransitionSeconds, m_weatherHdriTransitionSeconds);
	m_weatherHdriTransitionTime += dt;
	m_weatherHdriTransitionProgress = std::clamp(m_weatherHdriTransitionTime / duration, 0.0f, 1.0f);
	if (m_weatherHdriTransitionProgress >= 1.0f)
	{
		m_weatherHdriTransitionActive = false;
		m_weatherHdriLightingWeather = std::clamp(m_weatherHdriTransitionToWeather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
		m_weatherHdriLightingLight = std::clamp(m_weatherHdriTransitionToLight, 0, 1);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriLightingPath, sizeof(m_weatherHdriLightingPath), m_weatherHdriTransitionToPath);
		m_weatherHdriTransitionFromWeather = m_weatherHdriLightingWeather;
		m_weatherHdriTransitionFromLight = m_weatherHdriLightingLight;
		StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionFromPath, sizeof(m_weatherHdriTransitionFromPath), m_weatherHdriLightingPath);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionToPath, sizeof(m_weatherHdriTransitionToPath), m_weatherHdriLightingPath);
		m_weatherHdriSkyCoverActive = false;
		m_weatherHdriSkyCoverTime = 0.0f;
		m_weatherHdriSkyCoverProgress = 0.0f;
		m_weatherHdriIblBlendActive = false;
		if (m_weatherHdriClearAtTransitionEnd)
		{
			m_renderer.m_pendingProceduralSkyRequest = true;
			m_weatherHdriClearAtTransitionEnd = false;
		}
	}
}

void EnvironmentController::SetWeatherHdriStatus(const char* prefix, int weather, int lightSlot, const char* suffix)
{
	std::string status = prefix;
	status += AppGetWeatherName(weather);
	status += " / ";
	status += AppGetLightSlotName(lightSlot);
	if (suffix) status += suffix;
	StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), status);
}

// 安定状態 (目標の天候/時間帯の HDRI が適用済みで、遷移も読み込みも無い) か。
// 安定状態ではPath解決 / filesystem exists確認まで毎frame進まない。
// AutoTime中でもtarget light slotが変われば条件から外れるため、朝夕の切り替えは従来通り即座に処理する。
bool EnvironmentController::IsWeatherHdriSettled(int targetWeather, int targetLightSlot) const
{
	auto& stdShader = ShaderManager::Instance().Standard();
	if (!m_weatherHdriEnabled || !m_weatherHdriAutoApply ||
		m_weatherHdriDirty || m_weatherHdriForceInstantNextApply ||
		m_weatherHdriTransitionActive || m_weatherHdriSkyCoverActive ||
		m_weatherHdriPendingWeather >= 0 || m_weatherHdriPendingLight >= 0 ||
		m_weatherHdriLastAppliedWeather != targetWeather || m_weatherHdriLastAppliedLight != targetLightSlot ||
		m_weatherHdriLightingWeather != targetWeather || m_weatherHdriLightingLight != targetLightSlot ||
		std::strcmp(m_weatherHdriLastAppliedPath, m_weatherHdriLightingPath) != 0 ||
		stdShader.IsHdriEnvironmentLoading())
		return false;

	const bool expectsExternalHdri = m_weatherHdriLightingPath[0] != '\0';
	if (!expectsExternalHdri) return !stdShader.HasExternalHdriEnvironment();
	return stdShader.HasExternalHdriEnvironment() &&
		std::strcmp(stdShader.GetExternalHdriPath().c_str(), m_weatherHdriLightingPath) == 0;
}

// 天候×時間帯スロットに割り当てた HDRI の実行時パス。昼スロットが空/欠損なら既定 HDRI を割り当てて使う。
// outHasTargetPath はスロットに何か指定がある (または補った) か。
std::string EnvironmentController::ResolveWeatherHdriTargetPath(int targetWeather, int targetLightSlot, bool& outHasTargetPath)
{
	auto& slotPath = m_weatherHdriPaths[targetWeather][targetLightSlot];
	const bool assignedPathExists = slotPath[0] && AppHdriFileExists(slotPath);
	const std::string assignedRuntimePath = AppResolveHdriRuntimePath(slotPath);
	if (!assignedPathExists && targetLightSlot == 0)
	{
		const std::string fallback = Win32FileDialog::ResolveValidHdrFallback(AppResolveHdriRuntimePath(m_pbrHdriPath).c_str());
		if (!fallback.empty())
		{
			AppCopyPortableHdriPath(slotPath, sizeof(slotPath), fallback.c_str());
			outHasTargetPath = true;
			return fallback;
		}
	}
	outHasTargetPath = slotPath[0] != '\0';
	return assignedRuntimePath;
}

void EnvironmentController::ApplyWeatherHdriSelection(bool forceApply)
{
	const int targetWeather = std::clamp(m_weatherEnabled ? m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	const int targetLightSlot = GetWeatherHdriLightSlot();
	const bool instant = m_weatherHdriForceInstantNextApply;

	if (m_weatherSkyUseShader) EnforceHybridShaderSkySettings();
	if (!forceApply && IsWeatherHdriSettled(targetWeather, targetLightSlot)) return;

	// HDRI自動選択が無効でも、天候ライティングは選択中の天候に追従させる。
	// これによりライトが前の状態で固定されるのを防ぐ。
	if (!m_weatherHdriEnabled || !m_weatherHdriAutoApply)
	{
		const std::string manualRuntimePath = AppHdriFileExists(m_pbrHdriPath) ? AppResolveHdriRuntimePath(m_pbrHdriPath) : std::string();
		StartWeatherHdriVisualSwitch(targetWeather, targetLightSlot, manualRuntimePath.c_str(), instant);
		m_weatherHdriDirty = false;
		return;
	}

	bool hasTargetPath = false;
	const std::string targetRuntimePath = ResolveWeatherHdriTargetPath(targetWeather, targetLightSlot, hasTargetPath);
	const char* targetPath = targetRuntimePath.c_str();
	const bool targetExists = hasTargetPath && Win32PathUtils::FileExistsUtf8NoThrow(targetPath);
	const char* comparePath = targetExists ? targetPath : "";

	const bool sameTarget =
		m_weatherHdriLastAppliedWeather == targetWeather &&
		m_weatherHdriLastAppliedLight == targetLightSlot &&
		std::strcmp(m_weatherHdriLastAppliedPath, comparePath) == 0;
	const bool lightingAtTarget =
		!m_weatherHdriTransitionActive &&
		m_weatherHdriLightingWeather == targetWeather &&
		m_weatherHdriLightingLight == targetLightSlot &&
		std::strcmp(m_weatherHdriLightingPath, comparePath) == 0;
	if (!forceApply && !m_weatherHdriDirty && sameTarget && lightingAtTarget) return;

	if (targetExists)
	{
		ApplyWeatherHdriFile(targetWeather, targetLightSlot, targetPath, instant, forceApply);
		return;
	}
	if (m_weatherHdriUseProceduralIfMissing)
	{
		ApplyWeatherProceduralSky(targetWeather, targetLightSlot, instant, hasTargetPath);
		return;
	}
	if (hasTargetPath)
	{
		std::string status = "Weather HDRI path does not exist: ";
		status += targetPath;
		StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), status);
	}
}

// 実在する HDRI へ切り替える。読み込み済みなら即座に適用、未読み込みなら非同期で読み始める。
void EnvironmentController::ApplyWeatherHdriFile(int targetWeather, int targetLightSlot, const char* targetPath, bool instant, bool forceApply)
{
	auto& stdShader = ShaderManager::Instance().Standard();
	const bool activeHdriReady =
		!stdShader.IsHdriEnvironmentLoading() &&
		stdShader.HasExternalHdriEnvironment() &&
		std::strcmp(stdShader.GetExternalHdriPath().c_str(), targetPath) == 0;
	const bool pathChangedForVisual = std::strcmp(m_weatherHdriLightingPath, targetPath) != 0;

	// 実行時HDRIキューブマップが1つだけだと、リソース差し替えが
	// 天候ライト遷移の開始前に1フレーム見えてしまうことがある。
	// スムーズに切り替えるため、まず古い空/IBLを手続き型スカイへフェードし、
	// 完全に隠れている間に新しいHDRIを読み込み/適用し、最後に
	// ライト/フォグ/天候遷移と合わせて新HDRIを表示する。
	if (!instant && m_weatherHdriSmoothSwitch && pathChangedForVisual && !activeHdriReady)
	{
		BeginWeatherHdriSkyCover();
		if (m_weatherHdriSkyCoverProgress < 0.999f)
		{
			SetWeatherHdriStatus("Weather HDRI is covering the old sky before loading the next HDRI: ", targetWeather, targetLightSlot);
			return;
		}
	}

	if (activeHdriReady)
	{
		AppCopyPortableHdriPath(m_pbrHdriPath, sizeof(m_pbrHdriPath), targetPath);
		m_weatherHdriLastAppliedWeather = targetWeather;
		m_weatherHdriLastAppliedLight = targetLightSlot;
		StringUtil::CopyUtf8ToFixed(m_weatherHdriLastAppliedPath, sizeof(m_weatherHdriLastAppliedPath), targetPath);
		m_weatherHdriPendingWeather = -1;
		m_weatherHdriPendingLight = -1;
		m_weatherHdriPendingPath[0] = '\0';
		m_weatherHdriDirty = false;
		StartWeatherHdriVisualSwitch(targetWeather, targetLightSlot, targetPath, instant);
		SetWeatherHdriStatus(m_weatherHdriTransitionActive ? "Weather/HDRI smooth transition started: " : "Weather/HDRI applied instantly: ",
			targetWeather, targetLightSlot);
		return;
	}

	if (stdShader.IsHdriEnvironmentLoading())
	{
		if (!instant) BeginWeatherHdriSkyCover();
		SetWeatherHdriStatus("Weather HDRI is loading. Lighting is held on the previous state until the new sky is ready: ", targetWeather, targetLightSlot);
		return;
	}

	const bool pendingSame =
		m_weatherHdriPendingWeather == targetWeather &&
		m_weatherHdriPendingLight == targetLightSlot &&
		std::strcmp(m_weatherHdriPendingPath, targetPath) == 0;
	if (!forceApply && !m_weatherHdriDirty && pendingSame) return;

	if (!instant) BeginWeatherHdriSkyCover();
	if (!stdShader.BeginLoadHdriEnvironmentAsync(targetPath)) return;
	AppCopyPortableHdriPath(m_pbrHdriPath, sizeof(m_pbrHdriPath), targetPath);
	m_weatherHdriPendingWeather = targetWeather;
	m_weatherHdriPendingLight = targetLightSlot;
	StringUtil::CopyUtf8ToFixed(m_weatherHdriPendingPath, sizeof(m_weatherHdriPendingPath), targetPath);
	SetWeatherHdriStatus(instant
		? "Weather HDRI instant apply queued. Lighting will switch after the sky is ready: "
		: "Weather HDRI smooth apply queued. Sky is covered until the new HDRI is ready: ",
		targetWeather, targetLightSlot);
}

// HDRI が無いスロットは手続き型スカイで代用する。
void EnvironmentController::ApplyWeatherProceduralSky(int targetWeather, int targetLightSlot, bool instant, bool hasTargetPath)
{
	auto& stdShader = ShaderManager::Instance().Standard();
	if (stdShader.IsHdriEnvironmentLoading())
	{
		StringUtil::CopyUtf8ToFixed(m_weatherHdriStatus, sizeof(m_weatherHdriStatus), "Waiting for the current HDRI load to finish before switching to procedural sky.");
		return;
	}

	const bool clearExternalInstantly = instant || !m_weatherHdriSmoothSwitch || m_weatherHdriTransitionSeconds <= RenderConfig::kMinSkyCoverTransitionSeconds;
	if (stdShader.HasExternalHdriEnvironment() && clearExternalInstantly) m_renderer.m_pendingProceduralSkyRequest = true;
	m_pbrHdriLoaded = false;
	m_weatherHdriLastAppliedWeather = targetWeather;
	m_weatherHdriLastAppliedLight = targetLightSlot;
	m_weatherHdriLastAppliedPath[0] = '\0';
	m_weatherHdriPendingWeather = -1;
	m_weatherHdriPendingLight = -1;
	m_weatherHdriPendingPath[0] = '\0';
	m_weatherHdriDirty = false;
	StartWeatherHdriVisualSwitch(targetWeather, targetLightSlot, "", instant);
	SetWeatherHdriStatus(m_weatherHdriTransitionActive ? "Weather/procedural sky smooth transition started: " : "Weather/procedural sky applied instantly: ",
		targetWeather, targetLightSlot, hasTargetPath ? " (assigned file is missing)" : " (slot is empty)");
}

void EnvironmentController::UpdateTimeOfDayAuto(float deltaSeconds)
{
	// ゲーム側へ通常時の基準速度を毎フレーム公開する。
	// 外部の時刻制御側はこの値へ設定倍率を一度だけ掛けるため、
	// EnvironmentのAutoTime設定と自動操作の見た目が食い違わない。
	GamePauseState::SetTimeOfDayBaseAutoRate(m_timeOfDayAutoHoursPerSecond);

	if (!m_timeOfDayEnabled)
	{
		return;
	}

	// 8キーのデバッグ停止中は、通常AutoTimeと外部の時刻制御のどちらから来た更新も
	// 同じ入口で遮断する。ゲームUpdate・物理・演出は継続する。
	if (GamePauseState::IsDebugSunTimePaused())
	{
		return;
	}

	const bool timeOfDayOverride = GamePauseState::IsTimeOfDayOverrideActive();
	// F4「時間だけ流れる」モード中は、AutoTimeのON/OFF設定に関わらず
	// 設定済みの自動速度でTime of Dayを進める。ゲーム更新・物理は別途停止したまま。
	const bool timeOnlyMode = GamePauseState::IsEditorTimeOnly();
	if (!m_timeOfDayAutoPlay && !timeOfDayOverride && !timeOnlyMode)
	{
		return;
	}

	if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
	{
		return;
	}

	// ウィンドウドラッグ、ブレークポイント停止、長いストール後の大きな時刻ジャンプを避ける。
	deltaSeconds = std::clamp(deltaSeconds, 0.0f, RenderConfig::kMaxTimeOfDayDeltaSeconds);

	const float requestedHoursPerSecond = timeOfDayOverride
		? GamePauseState::GetTimeOfDayManipulationRate()
		: m_timeOfDayAutoHoursPerSecond;
	const float hoursPerSecond = std::clamp(requestedHoursPerSecond, -RenderConfig::kHoursPerDay, RenderConfig::kHoursPerDay);
	if (std::abs(hoursPerSecond) <= RenderConfig::kMinAutoHoursPerSecond)
	{
		return;
	}

	const float oldHour = m_timeOfDayHour;
	// 時刻が実際に流れた量だけを累計へ足す。経過時間に依存する処理はこの累計の差分を使うので、
	// Sceneの読み込みで時刻が付け替わっても、その差を成長と取り違えない。
	GamePauseState::AddTimeOfDayElapsedHours(static_cast<double>(deltaSeconds) * static_cast<double>(hoursPerSecond));
	m_timeOfDayHour = std::fmod(m_timeOfDayHour + deltaSeconds * hoursPerSecond, RenderConfig::kHoursPerDay);
	if (m_timeOfDayHour < 0.0f)
	{
		m_timeOfDayHour += RenderConfig::kHoursPerDay;
	}

	// 自動時刻はWeather/HDRIエディタUIの外で進む。Bright/Dark境界をまたいだら
	// エディタウィンドウが閉じていても正しいHDRIがキューに入るよう、
	// セレクタをdirtyにする。
	const float newHour = m_timeOfDayHour;
	m_timeOfDayHour = oldHour;
	const int oldSlot = GetWeatherHdriLightSlot();
	m_timeOfDayHour = newHour;
	const int newSlot = GetWeatherHdriLightSlot();
	if (oldSlot != newSlot)
	{
		MarkWeatherHdriDirty();
	}
}

void EnvironmentController::ApplyEnvironmentLookPreset(int preset)
{
	m_environmentLookPreset = std::clamp(preset, 0, 5);
	switch (m_environmentLookPreset)
	{
	case 0: // Realistic
		m_environmentNightVisibility = 0.48f;
		m_environmentShadowContrast = 1.00f;
		m_environmentTwilightContrast = 1.00f;
		m_environmentSaturationScale = 1.00f;
		break;
	case 1: // Cartoon
		m_environmentNightVisibility = 0.62f;
		m_environmentShadowContrast = 1.28f;
		m_environmentTwilightContrast = 1.15f;
		m_environmentSaturationScale = 1.12f;
		break;
	case 2: // High Contrast Shadow
		// 朝焼け/夕焼けで画面全体を黒く潰さず、実際の影だけを強く読み取れるようにする。
		// 夜は月明かり側の露出を少し残し、変な疑似影が出にくい設定に寄せる。
		m_environmentNightVisibility = 0.82f;
		m_environmentShadowContrast = 1.58f;
		m_environmentTwilightContrast = 1.44f;
		m_environmentSaturationScale = 0.96f;
		break;
	case 3: // Bright Adventure
		m_environmentNightVisibility = 0.75f;
		m_environmentShadowContrast = 0.82f;
		m_environmentTwilightContrast = 0.90f;
		m_environmentSaturationScale = 1.08f;
		break;
	case 4: // Dark Fantasy
		m_environmentNightVisibility = 0.34f;
		m_environmentShadowContrast = 1.55f;
		m_environmentTwilightContrast = 1.20f;
		m_environmentSaturationScale = 0.88f;
		break;
	case 5: // Custom keeps the current slider values.
	default:
		break;
	}

	m_environmentNightVisibility = std::clamp(m_environmentNightVisibility, 0.0f, 1.0f);
	m_environmentShadowContrast = std::clamp(m_environmentShadowContrast, 0.55f, 1.75f);
	m_environmentTwilightContrast = std::clamp(m_environmentTwilightContrast, 0.60f, 1.60f);
	m_environmentSaturationScale = std::clamp(m_environmentSaturationScale, 0.60f, 1.35f);
}

// 1フレーム分の時刻ライティングで、各段階が共有する天候と Environment Look の値。
struct EnvironmentController::TimeOfDayFrame
{
	// 空の状態
	bool externalHdriActive = false;
	// 写真 HDRI を見えている空として残すか (手続き型の空はその上に重ねるだけにする)
	bool preserveExternalHdriSky = false;
	float shaderSkyHdriInfluence = 0.0f;

	// 天候
	WeatherProfile weather;
	float weatherBlend = 0.0f;
	float cloudiness = 0.0f;
	float rain = 0.0f;

	// Environment Look
	float nightVisibility = 0.0f;
	float saturationScale = 1.0f;
	float shadowProfileT = 0.0f;
	float twilightProfileT = 0.0f;
	bool highContrastShadowLook = false;

	// High Contrast Shadow の夜遷移。ゲーム側が夜の影フェードを公開している時だけ有効。
	bool syncedNightTransition = false;
	bool syncedNightPhaseActive = false;
	float syncedNightFadeStartSunHeight = 0.0f;
	float syncedNightShadowVisibility = 1.0f;

	// 天候の倍率を、天候の効き具合 (weatherBlend) に合わせて掛ける。
	float WeatherScale(float scale) const { return AppLerp(1.0f, scale, weatherBlend); }
};

// 現在時刻の太陽と、そこから決まる昼夜の係数。
struct EnvironmentController::SunState
{
	DirectX::XMFLOAT3 sceneToSun{};
	float sunHeight = 0.0f;
	float dayFactor = 0.0f;
	float nightFactor = 0.0f;
	// 日出/日没の強さ。曇るほど弱まる。
	float sunsetFactor = 0.0f;
	// High Contrast Shadow で正午の影を読みやすくする係数。それ以外の Look では 0。
	float noonShadowFactor = 0.0f;
	DirectX::XMFLOAT3 sunColor{};
	DirectX::XMFLOAT3 moonColorBase{};
};

struct EnvironmentController::DirectionalLightState
{
	DirectX::XMFLOAT3 dirToScene{};
	DirectX::XMFLOAT3 color{};
	float intensity = 0.0f;
};

void EnvironmentController::ApplyTimeOfDayToLighting()
{
	auto& stdShader = ShaderManager::Instance().Standard();
	const bool externalHdriActive = stdShader.HasExternalHdriEnvironment();
	stdShader.SetIblMapBlend(ComputeHdriIblMapBlend(externalHdriActive));

	const TimeOfDayFrame frame = BuildTimeOfDayFrame(externalHdriActive);
	ApplyEnvironmentShadowReadability(frame);

	const float hour = PublishTimeOfDayHour();
	if (!m_timeOfDayEnabled)
	{
		ApplyStaticLighting(frame);
		return;
	}
	m_timeOfDayHour = hour;

	// 明るさ・光色・IBL は常に現在時刻へ追従させる。固定影モードでも、夜になれば
	// キャラクター・木・地形を含む Lit オブジェクト全体が自然に暗くなる。
	SunState sun = ComputeSunState(frame, m_timeOfDayHour);
	GamePauseState::SetTimeOfDayNightFactor(sun.nightFactor);
	GamePauseState::SetTimeOfDaySunHeight(sun.sceneToSun.y);

	// 光と影の「濃さ」（光の強さ・色、環境光、IBL、露出、色調、霧）と太陽の高さは時刻で変えず、
	// 常に kLockedLightingLookHour の時の値を使う。現在時刻に追従するのは太陽の方位（影の向き）だけ。
	// 太陽の高さが変わると、光が面に当たる角度・影の長さ・霧の光の筋の見え方まで変わってしまうため。
	// 白夜でないシーンでは夜に月光へ切り替わるため、従来どおり時刻で変化させる。
	// ※ GamePauseState へは上で実際の高さを渡しているので、ゲーム側の「夜の危険」の時刻は変わらない。
	if (IsLightingLookLocked())
	{
		const DirectX::XMFLOAT3 liveSceneToSun = sun.sceneToSun;
		sun = ComputeSunState(frame, kLockedLightingLookHour);
		const float lockedY = sun.sceneToSun.y;
		const float horizLen = std::sqrt(liveSceneToSun.x * liveSceneToSun.x + liveSceneToSun.z * liveSceneToSun.z);
		if (horizLen > 1.0e-4f)
		{
			const float horizScale = std::sqrt((std::max)(1.0f - lockedY * lockedY, 0.0f)) / horizLen;
			sun.sceneToSun = DirectX::XMFLOAT3(liveSceneToSun.x * horizScale, lockedY, liveSceneToSun.z * horizScale);
		}
	}

	const DirectionalLightState light = ComputeDirectionalLight(frame, sun);
	stdShader.SetAmbient(ComputeAmbient(frame, sun));
	stdShader.SetDirectionalLight(light.dirToScene, light.color, light.intensity);
	ApplyPbrEnvironment(frame, sun);
	if (m_timeOfDayAffectsFog)
		ApplyTimeOfDayFog(frame, sun);
	if (m_timeOfDayAffectsColorGrading)
		ApplyTimeOfDayColorGrading(frame, sun);

	// 見えている太陽/月は現在時刻の軌道を進む。影方向だけは上の Directional Light で固定する。
	SubmitTimeOfDaySky(
		frame,
		sun.sceneToSun,
		sun.sunColor,
		AppLerp3(sun.moonColorBase, frame.weather.skyTint, frame.cloudiness * 0.35f),
		ComputeSkyOverlayBlend(frame, sun),
		sun.sunHeight,
		sun.sunsetFactor,
		sun.nightFactor);
}

float EnvironmentController::ComputeHdriIblMapBlend(bool externalHdriActive) const
{
	// 実HDRIキューブマップはGPUリソースセットとして丸ごと差し替わるため、
	// 追加ブレンドがないと、見えている空が手続き型オーバーレイで覆われていても
	// IBL/反射だけが急に切り替わることがある。
	// カバーフェーズ中は実キューブマップライティングを解析的な空へフェードし、
	// 通常の天候遷移中に新しいキューブマップライティングを戻していく。
	float hdriIblMapBlend = externalHdriActive ? 1.0f : 0.0f;
	if (externalHdriActive && m_weatherHdriSmoothSwitch)
	{
		if (m_weatherHdriTransitionActive && m_weatherHdriIblBlendActive)
		{
			const float t = AppSmoothStep(0.0f, 1.0f, m_weatherHdriTransitionProgress);
			const bool fromExternal = m_weatherHdriTransitionFromPath[0] != '\0';
			const bool toExternal = m_weatherHdriTransitionToPath[0] != '\0';
			// 外部HDRI -> 手続き型スカイは、古いキューブマップを保持したままフェードアウトする。
			// 手続き型 -> 外部HDRI と 外部HDRI -> 外部HDRI は、新しいキューブマップをライト遷移に合わせて表示する
			// (後者の古いキューブマップはカバーフェーズ中に隠されている)。
			hdriIblMapBlend = (fromExternal && !toExternal) ? (1.0f - t) : t;
		}
		else if (m_weatherHdriSkyCoverActive)
		{
			const float cover = AppSmoothStep(0.0f, 1.0f, m_weatherHdriSkyCoverProgress);
			hdriIblMapBlend = 1.0f - cover;
		}
	}
	// 宇宙背景のときは、実HDRI（晴天の風景写真）から来る環境光を弱める。
	// 空だけ宇宙にしても、地面が青空の照り返しのままだとシーンが背景から浮く。
	// 太陽本体は平行光なので、日向と影の見え方はここでは変わらない。
	if (m_spaceSkyEnabled)
	{
		const float spaceTint = std::clamp(m_spaceSkyAmount, 0.0f, 1.0f)
			* std::clamp(m_spaceSkyAmbientTint, 0.0f, 1.0f);
		hdriIblMapBlend *= AppLerp(1.0f, 0.15f, spaceTint);
	}
	return hdriIblMapBlend;
}

bool EnvironmentController::BlendHdriSwitchSkyCover(bool externalHdriActive, float& skyOverlayBlend) const
{
	// スムーズな天候/HDRI切り替え中は、新しく適用したキューブマップを
	// 最初のフレームでは手続き型Time of Dayスカイの後ろに隠し、徐々に表示する。
	// 太陽光/天候値が追いつく1フレーム前に、空だけが突然切り替わるのを防ぐ。
	if (!externalHdriActive || !m_weatherHdriSmoothSwitch)
		return false;

	if (m_weatherHdriTransitionActive && m_weatherHdriIblBlendActive)
	{
		const float t = AppSmoothStep(0.0f, 1.0f, m_weatherHdriTransitionProgress);
		const bool toExternal = m_weatherHdriTransitionToPath[0] != '\0';
		if (toExternal)
		{
			// 新HDRI表示。手続き型スカイで完全に覆った状態から開始し、
			// 天候/ライト値と同じ速度でHDRIを表示していく。
			skyOverlayBlend = AppLerp(1.0f, skyOverlayBlend, t);
		}
		else
		{
			// HDRI -> 手続き型。古いキューブマップを描き続けつつ、滑らかに覆う。
			skyOverlayBlend = AppLerp(skyOverlayBlend, 1.0f, t);
		}
		return true;
	}
	if (m_weatherHdriSkyCoverActive)
	{
		const float cover = AppSmoothStep(0.0f, 1.0f, m_weatherHdriSkyCoverProgress);
		skyOverlayBlend = AppLerp(skyOverlayBlend, 1.0f, cover);
		return true;
	}
	return false;
}

EnvironmentController::TimeOfDayFrame EnvironmentController::BuildTimeOfDayFrame(bool externalHdriActive)
{
	TimeOfDayFrame f;
	f.externalHdriActive = externalHdriActive;
	f.preserveExternalHdriSky = !m_weatherSkyUseShader && externalHdriActive && m_timeOfDayPreserveHdriImage;
	f.shaderSkyHdriInfluence = (m_weatherSkyUseShader && externalHdriActive)
		? std::clamp(m_timeOfDayHdriOverlayBlend, 0.0f, 1.0f)
		: 0.0f;

	// 天候遷移中は、遷移元と遷移先の天候を進み具合で混ぜる。
	const float weatherTransitionT = m_weatherHdriTransitionActive
		? AppSmoothStep(0.0f, 1.0f, m_weatherHdriTransitionProgress)
		: 1.0f;
	const int weatherFrom = m_weatherHdriTransitionActive
		? std::clamp(m_weatherHdriTransitionFromWeather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax)
		: std::clamp(m_weatherHdriLightingWeather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	const int weatherTo = m_weatherHdriTransitionActive
		? std::clamp(m_weatherHdriTransitionToWeather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax)
		: std::clamp(m_weatherHdriLightingWeather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	f.weather = AppBlendWeatherProfiles(
		AppGetWeatherProfile(weatherFrom),
		AppGetWeatherProfile(weatherTo),
		weatherTransitionT);
	f.weatherBlend = m_weatherEnabled ? std::clamp(m_weatherBlend, 0.0f, 1.0f) : 0.0f;
	f.cloudiness = AppLerp(0.0f, f.weather.cloudiness, f.weatherBlend);
	f.rain = AppLerp(0.0f, f.weather.rain, f.weatherBlend);
	m_weatherCloudinessCurrent = f.cloudiness;
	m_weatherRainCurrent = f.rain;

	f.nightVisibility = std::clamp(m_environmentNightVisibility, 0.0f, 1.0f);
	f.saturationScale = std::clamp(m_environmentSaturationScale, 0.60f, 1.35f);
	const float shadowContrast = std::clamp(m_environmentShadowContrast, 0.55f, 1.75f);
	const float twilightContrast = std::clamp(m_environmentTwilightContrast, 0.60f, 1.60f);
	f.shadowProfileT = AppSaturate((shadowContrast - 0.55f) / 1.20f);
	f.twilightProfileT = AppSaturate((twilightContrast - 0.60f) / 1.00f);

	// 黒い影の内部へ材質の明度差だけを残す補助と、朝夕・夜の強調調整は
	// Environment Look の High Contrast Shadow を選んだ時だけ有効にする。
	f.highContrastShadowLook = (m_environmentLookPreset == 2);
	f.syncedNightTransition = f.highContrastShadowLook && GamePauseState::HasNightShadowTransition();
	if (f.syncedNightTransition)
	{
		f.syncedNightFadeStartSunHeight = GamePauseState::GetNightShadowFadeStartSunHeight();
		f.syncedNightPhaseActive = GamePauseState::IsNightShadowPhaseActive();
		f.syncedNightShadowVisibility = GamePauseState::GetNightShadowVisibility();
	}
	return f;
}

void EnvironmentController::ApplyEnvironmentShadowReadability(const TimeOfDayFrame& f)
{
	// PointShadowParams.w を既存CBの予約領域として利用し、全描画経路へ同じ影視認性を渡す。
	// 夜の段階の開始と同じフレームから共通visibilityを掛けるため、見た目だけ先に消えない。
	const float readabilityBase = f.highContrastShadowLook
		? std::clamp(
			AppLerp(0.08f, 0.96f, f.shadowProfileT) * AppLerp(0.78f, 1.04f, f.twilightProfileT),
			0.0f, 1.10f)
		: 0.0f;
	const float readability = readabilityBase
		* (f.syncedNightPhaseActive ? f.syncedNightShadowVisibility : 1.0f);

	auto& stdShader = ShaderManager::Instance().Standard();
	stdShader.SetEnvironmentShadowReadability(readability);
	stdShader.SetEnvironmentShadowOutline(
		m_renderer.m_shadowOutlineEnabled ? m_renderer.m_shadowOutlineStrength : 0.0f,
		m_renderer.m_shadowOutlineWidth,
		m_renderer.m_shadowOutlineDarkness);
}

float EnvironmentController::PublishTimeOfDayHour()
{
	// 描画設定の内部値だった現在時刻を、時間依存ECSへ毎フレーム公開する。
	float hour = std::isfinite(m_timeOfDayHour) ? m_timeOfDayHour : 0.0f;
	hour = std::fmod(hour, RenderConfig::kHoursPerDay);
	if (hour < 0.0f) hour += RenderConfig::kHoursPerDay;
	GamePauseState::SetTimeOfDayHour(hour);

	// 宇宙の天体の時計。ゲーム内時刻の進みをそのまま積算するので、早送りで惑星が速く回り、巻き戻すと逆に回る。
	// 日付をまたぐ 24→0 は続けてつなぎ、シーンの読み直しのような大きな飛びは無視する。
	if (m_spaceSkyLastHour >= 0.0f)
	{
		float delta = hour - m_spaceSkyLastHour;
		if (delta > 0.5f * RenderConfig::kHoursPerDay) delta -= RenderConfig::kHoursPerDay;
		if (delta < -0.5f * RenderConfig::kHoursPerDay) delta += RenderConfig::kHoursPerDay;
		if (std::fabs(delta) < 1.5f) m_spaceSkyCelestialHours += static_cast<double>(delta);
	}
	m_spaceSkyLastHour = hour;
	const float bodies = m_spaceSkyEnabled ? std::clamp(m_spaceSkyBodiesAmount, 0.0f, 1.0f) : 0.0f;
	ShaderManager::Instance().Standard().SetSpaceSkyBodies(
		bodies, m_spaceSkyBodiesVariant, static_cast<float>(std::fmod(m_spaceSkyCelestialHours, 240.0)));
	return hour;
}

void EnvironmentController::ApplyStaticLighting(const TimeOfDayFrame& f)
{
	// Time of Day が無効な時は、晴れた昼の固定ライトに天候だけを重ねる。
	const WeatherProfile& weather = f.weather;
	GamePauseState::SetTimeOfDayNightFactor(0.0f);
	GamePauseState::SetTimeOfDaySunHeight(0.72f);

	const DirectX::XMFLOAT3 weatherSunColor = AppLerp3(
		DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f),
		weather.skyTint,
		f.weatherBlend);
	auto& stdShader = ShaderManager::Instance().Standard();
	stdShader.SetAmbient(0.18f * AppLerp(1.10f, 0.76f, f.shadowProfileT) * f.WeatherScale(weather.ambientScale));
	stdShader.SetDirectionalLight(
		DirectX::XMFLOAT3(-0.4f, -0.8f, 0.4f),
		weatherSunColor,
		1.52f * AppLerp(0.90f, 1.12f, f.shadowProfileT) * f.WeatherScale(weather.directScale));

	float skyOverlayBlend = f.preserveExternalHdriSky
		? std::clamp(m_timeOfDayHdriOverlayBlend * AppSaturate(f.cloudiness + f.rain * 0.35f), 0.0f, 1.0f)
		: 1.0f;
	// HDRI 切り替え中は、覆う量をそのまま使う。
	float switchCover = 0.0f;
	if (BlendHdriSwitchSkyCover(f.externalHdriActive, switchCover))
		skyOverlayBlend = switchCover;
	if (m_weatherSkyUseShader)
		skyOverlayBlend = 1.0f;

	SubmitTimeOfDaySky(
		f,
		DirectX::XMFLOAT3(0.35f, 0.72f, -0.45f),
		weatherSunColor,
		DirectX::XMFLOAT3(0.22f, 0.30f, 0.48f),
		skyOverlayBlend,
		0.72f,
		0.0f,
		0.0f);

	m_pbrIblDiffuseStrength = 0.64f * f.WeatherScale(weather.iblDiffuseScale);
	m_pbrIblSpecularStrength = 0.42f * f.WeatherScale(weather.iblSpecularScale);
	m_pbrEnvironmentExposure = AppLerp(0.82f, 0.96f, f.nightVisibility) * f.WeatherScale(weather.environmentExposureScale);
	m_pbrSkyboxIntensity = 0.84f * f.WeatherScale(weather.skyboxIntensityScale);
	m_pbrEnvGroundColor = AppLerp3(DirectX::XMFLOAT3(0.055f, 0.060f, 0.065f), DirectX::XMFLOAT3(0.050f, 0.055f, 0.062f), f.cloudiness);
	m_pbrEnvHorizonColor = AppLerp3(DirectX::XMFLOAT3(0.60f, 0.78f, 1.00f), weather.skyTint, f.cloudiness * 0.62f);
	m_pbrEnvZenithColor = AppLerp3(DirectX::XMFLOAT3(0.10f, 0.42f, 0.96f), AppLerp3(weather.skyTint, DirectX::XMFLOAT3(0.16f, 0.22f, 0.32f), 0.22f), f.cloudiness * 0.68f);

	if (m_timeOfDayAffectsFog)
	{
		auto& fog = m_renderer.m_volumetricFogSettings;
		fog.albedo = AppLerp3(DirectX::XMFLOAT3(0.76f, 0.84f, 0.94f), weather.fogTint, f.cloudiness);
		fog.lightIntensity = 1.12f * f.WeatherScale(weather.fogLightScale);
		fog.ambientIntensity = 0.085f * f.WeatherScale(weather.fogAmbientScale);
		fog.density = 0.0150f * f.WeatherScale(weather.fogDensityScale);
		fog.anisotropy = 0.70f;
		fog.lightShaftStrength = 1.72f * f.WeatherScale(weather.fogShaftScale);
		fog.lightShaftFocus = 26.0f;
		fog.skyFogAmount = f.externalHdriActive ? AppLerp(0.10f, 0.18f, f.cloudiness) : AppLerp(0.12f, 0.20f, f.cloudiness);
		fog.shadowStrength = 0.98f * AppLerp(0.88f, 1.18f, f.shadowProfileT);
		fog.shadowSoftness = 0.78f * AppLerp(1.12f, 0.76f, f.shadowProfileT);
	}
	if (m_timeOfDayAffectsColorGrading)
	{
		m_renderer.m_finalExposure = f.WeatherScale(weather.finalExposureScale);
		m_renderer.m_colorGradeTemperature = AppLerp(0.0f, weather.temperatureAdd, f.weatherBlend);
		m_renderer.m_colorGradeSaturation = f.WeatherScale(weather.saturationScale) * f.saturationScale;
		m_renderer.m_colorGradeContrast = AppLerp(0.94f, 1.10f, f.shadowProfileT);
		m_renderer.m_colorGradeContrast = AppLerp(m_renderer.m_colorGradeContrast, 0.94f, f.cloudiness * 0.45f);
	}
}

AppSolarPosition EnvironmentController::CalculateSunPositionAt(float hour) const
{
	return AppCalculatePhysicalSunPosition(
		hour,
		m_timeOfDayLatitudeDegrees,
		m_timeOfDayDayOfYear,
		m_timeOfDayAzimuthDegrees,
		m_timeOfDayFlipEastWest,
		m_timeOfDayFlipNorthSouth,
		m_timeOfDayInvertY,
		m_timeOfDayMidnightSun,
		m_timeOfDayMidnightSunElevationDegrees);
}

bool EnvironmentController::IsLightingLookLocked() const
{
	return kLockLightingLookToHour && m_timeOfDayEnabled && m_timeOfDayMidnightSun;
}

float EnvironmentController::GetLightingLookHour() const
{
	return IsLightingLookLocked() ? kLockedLightingLookHour : m_timeOfDayHour;
}

EnvironmentController::SunState EnvironmentController::ComputeSunState(const TimeOfDayFrame& f, float hour) const
{
	SunState sun;
	const AppSolarPosition solarPosition = CalculateSunPositionAt(hour);
	sun.sceneToSun = solarPosition.sceneToSun;
	sun.sunHeight = solarPosition.sunHeight;

	sun.dayFactor = AppSmoothStep(-0.06f, 0.28f, sun.sunHeight);
	sun.nightFactor = AppSmoothStep(-0.04f, -0.34f, sun.sunHeight);
	const float horizonFactor = 1.0f - AppSmoothStep(0.16f, 0.55f, std::fabs(sun.sunHeight));
	const float twilightFactor = horizonFactor * (1.0f - sun.nightFactor * 0.35f);
	const float sunsetFactorRaw = AppSaturate(twilightFactor * AppSmoothStep(-0.20f, 0.12f, sun.sunHeight));
	// 日出/日没はライブなTime of Day効果として維持する。恒久的なHDRI/IBLベイク側は
	// SampleExternalHdriCleaned()で保護済みなので、この値を
	// 外部HDRI時に0へ強制してはいけない。朝夕の橙色が消えてしまうため。
	sun.sunsetFactor = sunsetFactorRaw * AppLerp(1.0f, 0.45f, f.cloudiness);
	// High Contrast Shadow では太陽が高い時間も影を読みやすくする。
	// 夕方用の強調とは別係数にし、他のEnvironment Lookには一切影響させない。
	sun.noonShadowFactor = f.highContrastShadowLook
		? AppSmoothStep(0.28f, 0.72f, sun.sunHeight) * (1.0f - sun.sunsetFactor) * (1.0f - sun.nightFactor)
		: 0.0f;

	const DirectX::XMFLOAT3 sunDayColor = f.highContrastShadowLook ? DirectX::XMFLOAT3(1.02f, 0.95f, 0.84f) : DirectX::XMFLOAT3(1.00f, 0.94f, 0.82f);
	const DirectX::XMFLOAT3 sunSunsetColor = f.highContrastShadowLook ? DirectX::XMFLOAT3(1.10f, 0.64f, 0.34f) : DirectX::XMFLOAT3(0.98f, 0.72f, 0.56f);
	sun.sunColor = AppLerp3(sunDayColor, sunSunsetColor, sun.sunsetFactor);
	sun.sunColor = AppLerp3(sun.sunColor, f.weather.skyTint, f.cloudiness * 0.72f);
	sun.moonColorBase = f.highContrastShadowLook ? DirectX::XMFLOAT3(0.14f, 0.22f, 0.42f) : DirectX::XMFLOAT3(0.22f, 0.30f, 0.48f);
	return sun;
}

bool EnvironmentController::ShouldUseMoonLight(const TimeOfDayFrame& f, const SunState& sun) const
{
	// High Contrast Shadow 中は共通visibilityが0になるまで太陽側の影方向を保持する。
	// 影が完全に消えた後だけ月光へ切り替えるため、途中で逆向きの影が現れない。
	if (f.syncedNightTransition)
	{
		const bool moonSwitchAllowed = f.syncedNightPhaseActive
			&& f.syncedNightShadowVisibility <= 0.001f;
		const bool reachedConfiguredNightAngle =
			sun.sceneToSun.y <= f.syncedNightFadeStartSunHeight;
		return moonSwitchAllowed && reachedConfiguredNightAngle;
	}
	// 通常の Look と、夜の影フェードが公開されていない High Contrast Shadow (Editor Preview や
	// 公開する仕組みを置かない Scene) は、実際に夜へ入った時だけ月光を使う。
	// Editor ではゲーム側が夜の影フェードを公開しないため、ここへ来る。
	return sun.nightFactor > 0.50f;
}

EnvironmentController::DirectionalLightState EnvironmentController::ComputeDirectionalLight(const TimeOfDayFrame& f, const SunState& sun) const
{
	const WeatherProfile& weather = f.weather;

	// 太陽が地平線下へ入ると、実方向のままではシャドウマップとゲーム側の判定レイが
	// 地形の下側へ向き、影だけ先に消えたり地面自身を遮蔽物として拾う。
	// High Contrast Shadow では夜の段階の開始まで最低高度を保った描画/判定共通方向を使う。
	const DirectX::XMFLOAT3 heldSunDirection = AppNormalize3(
		DirectX::XMFLOAT3(sun.sceneToSun.x, (std::max)(sun.sceneToSun.y, 0.10f), sun.sceneToSun.z),
		DirectX::XMFLOAT3(0.35f, 0.10f, -0.45f));
	const float horizonHold = f.highContrastShadowLook
		? AppSmoothStep(0.10f, -0.025f, sun.sunHeight)
		: 0.0f;
	const bool keepHeldDirection = !f.syncedNightTransition
		? sun.nightFactor < 0.78f
		: (!f.syncedNightPhaseActive || f.syncedNightShadowVisibility > 0.001f);
	const float heldDirectionBlend = keepHeldDirection ? horizonHold : 0.0f;
	const DirectX::XMFLOAT3 shadowSunDirection = AppNormalize3(
		AppLerp3(sun.sceneToSun, heldSunDirection, heldDirectionBlend),
		heldSunDirection);

	DirectionalLightState light;
	light.dirToScene = AppNeg3(shadowSunDirection);
	light.color = sun.sunColor;
	float intensity = AppLerp(0.14f, 1.45f, sun.dayFactor);
	intensity = AppLerp(intensity,
		f.highContrastShadowLook ? (1.96f * AppLerp(0.90f, 1.18f, f.twilightProfileT))
						   : (1.88f * AppLerp(0.86f, 1.18f, f.twilightProfileT)),
		sun.sunsetFactor);
	intensity *= AppLerp(0.90f, 1.12f, f.shadowProfileT);
	intensity *= f.WeatherScale(weather.directScale);
	if (f.highContrastShadowLook)
	{
		// 正午の可読性は実シャドウ側で作る。直射は僅かな補助に留め、
		// 日向まで白く飛んで影だけが浮く状態を防ぐ。
		intensity *= AppLerp(1.0f, 1.03f, sun.noonShadowFactor);

		// 日没後も夜の段階の境界までは夕方の長い影を維持する。夜の段階では
		// 共通visibilityに合わせて光量も滑らかに落とし、影消失だけが先行しない。
		if (heldDirectionBlend > 0.0f)
		{
			const float heldSunIntensity = 1.34f * AppLerp(0.92f, 1.12f, f.twilightProfileT)
				* f.WeatherScale(weather.directScale);
			const float holdVisibility = f.syncedNightPhaseActive ? f.syncedNightShadowVisibility : 1.0f;
			const float moonFloor = AppLerp(0.22f, 0.42f, f.nightVisibility)
				* f.WeatherScale(weather.directScale);
			const float heldTarget = f.syncedNightPhaseActive
				? AppLerp(moonFloor, heldSunIntensity, holdVisibility)
				: heldSunIntensity;
			intensity = AppLerp(intensity, (std::max)(intensity, heldTarget), heldDirectionBlend);
		}
	}

	if (ShouldUseMoonLight(f, sun))
	{
		// 夜は反対方向から弱い月明かりを入れ、シルエットとフォグを読み取りやすくする。
		// 月は太陽の反対側にあるので、月からシーンへの向きは太陽方向と同じになる。
		light.dirToScene = sun.sceneToSun;
		light.color = AppLerp3(sun.moonColorBase, weather.skyTint, f.cloudiness * 0.45f);
		const float moonReadability = AppLerp(0.22f, 0.42f, f.nightVisibility);
		intensity = AppLerp(intensity, moonReadability * f.WeatherScale(weather.directScale), sun.nightFactor);
	}

	if (m_timeOfDaySkyOnlyFixedLighting)
	{
		// Fixed Shadow Direction: 影を作る方向だけを固定時刻の太陽にする。色と強さは
		// 現在時刻から計算した値をそのまま使うため、朝夕夜でモデルも空と一緒に暗くなる。
		const DirectX::XMFLOAT3 fixedSceneToSun = AppNormalize3(
			CalculateSunPositionAt(m_timeOfDayFixedLightingHour).sceneToSun,
			DirectX::XMFLOAT3(0.35f, 0.72f, -0.45f));
		light.dirToScene = AppNeg3(fixedSceneToSun);
	}
	light.intensity = intensity;
	return light;
}

float EnvironmentController::ComputeAmbient(const TimeOfDayFrame& f, const SunState& sun) const
{
	const float ambientDay = 0.18f;
	// 朝焼け/夕焼けは夜より暗くしない。地形を読めるだけの環境光を残しつつ、
	// 影そのものはシェーダー側とシャドウ強度側で分離して強調する。
	const float ambientSunset = f.highContrastShadowLook
		? AppLerp(0.100f, 0.086f, f.twilightProfileT)
		: AppLerp(0.078f, 0.060f, f.twilightProfileT);
	const float ambientNight = AppLerp(0.030f, 0.085f, f.nightVisibility);
	float ambient = AppLerp(ambientNight, ambientDay, sun.dayFactor);
	ambient = AppLerp(ambient, ambientSunset, sun.sunsetFactor * 0.85f);
	ambient *= AppLerp(1.10f, 0.74f, f.shadowProfileT * AppSaturate(sun.dayFactor + sun.sunsetFactor));
	ambient *= f.WeatherScale(f.weather.ambientScale);
	if (f.highContrastShadowLook)
	{
		// 画面全体の明るさは維持する。影内部の回り込み抑制は
		// シャドウ可視率を使うシェーダー側だけで行う。
		ambient *= AppLerp(1.0f, 0.98f, sun.noonShadowFactor);
	}
	return ambient;
}

void EnvironmentController::ApplyPbrEnvironment(const TimeOfDayFrame& f, const SunState& sun)
{
	const WeatherProfile& weather = f.weather;
	const DirectX::XMFLOAT3 groundBase = AppLerp3(
		AppLerp3(DirectX::XMFLOAT3(0.018f, 0.020f, 0.025f), DirectX::XMFLOAT3(0.055f, 0.060f, 0.065f), sun.dayFactor),
		f.highContrastShadowLook ? DirectX::XMFLOAT3(0.076f, 0.058f, 0.050f) : DirectX::XMFLOAT3(0.060f, 0.055f, 0.065f),
		sun.sunsetFactor);
	const DirectX::XMFLOAT3 horizonBase = AppLerp3(
		AppLerp3(DirectX::XMFLOAT3(0.060f, 0.070f, 0.105f), DirectX::XMFLOAT3(0.58f, 0.78f, 1.02f), sun.dayFactor),
		f.highContrastShadowLook ? DirectX::XMFLOAT3(1.02f, 0.62f, 0.32f) : DirectX::XMFLOAT3(0.88f, 0.72f, 0.62f),
		sun.sunsetFactor);
	const DirectX::XMFLOAT3 zenithBase = AppLerp3(
		AppLerp3(DirectX::XMFLOAT3(0.018f, 0.028f, 0.060f), DirectX::XMFLOAT3(0.10f, 0.44f, 0.98f), sun.dayFactor),
		f.highContrastShadowLook ? DirectX::XMFLOAT3(0.34f, 0.22f, 0.42f) : DirectX::XMFLOAT3(0.30f, 0.28f, 0.40f),
		sun.sunsetFactor);

	m_pbrEnvGroundColor = AppLerp3(groundBase, DirectX::XMFLOAT3(0.040f, 0.045f, 0.052f), f.cloudiness * 0.72f);
	m_pbrEnvHorizonColor = AppLerp3(horizonBase, weather.skyTint, f.cloudiness);
	m_pbrEnvZenithColor = AppLerp3(zenithBase, AppLerp3(weather.skyTint, DirectX::XMFLOAT3(0.13f, 0.16f, 0.22f), 0.40f), f.cloudiness);

	m_pbrIblDiffuseStrength = AppLerp(0.24f, 0.64f, sun.dayFactor);
	m_pbrIblSpecularStrength = AppLerp(0.18f, 0.42f, sun.dayFactor);
	if (f.highContrastShadowLook)
	{
		// IBLは日向の材質感にも使われるため、正午に全体を落としすぎない。
		// 影内部だけはComputeEnvironmentIndirectShadowVisibilityで個別に抑える。
		m_pbrIblDiffuseStrength *= AppLerp(1.0f, 0.97f, sun.noonShadowFactor);
		m_pbrIblSpecularStrength *= AppLerp(1.0f, 0.99f, sun.noonShadowFactor);

		m_pbrEnvironmentExposure = AppLerp(AppLerp(0.36f, 0.76f, f.nightVisibility), 0.94f, sun.dayFactor);
		// 朝夕は夜より暗く落ち込ませず、影視認性補助だけが浮かない露出にする。
		m_pbrEnvironmentExposure = AppLerp(m_pbrEnvironmentExposure, AppLerp(0.78f, 0.86f, f.twilightProfileT), sun.sunsetFactor);
	}
	else
	{
		m_pbrEnvironmentExposure = AppLerp(AppLerp(0.34f, 0.72f, f.nightVisibility), 0.92f, sun.dayFactor);
		m_pbrEnvironmentExposure = AppLerp(m_pbrEnvironmentExposure, AppLerp(0.68f, 0.76f, f.twilightProfileT), sun.sunsetFactor);
	}
	m_pbrIblDiffuseStrength *= f.WeatherScale(weather.iblDiffuseScale);
	m_pbrIblSpecularStrength *= f.WeatherScale(weather.iblSpecularScale);
	m_pbrEnvironmentExposure *= f.WeatherScale(weather.environmentExposureScale);
	if (f.highContrastShadowLook)
	{
		// 正午の露出は維持し、画面全体が沈む補正を避ける。
		m_pbrEnvironmentExposure *= AppLerp(1.0f, 0.995f, sun.noonShadowFactor);
	}

	m_pbrSkyboxIntensity = AppLerp(0.38f, 0.80f, sun.dayFactor);
	m_pbrSkyboxIntensity = AppLerp(m_pbrSkyboxIntensity, f.highContrastShadowLook ? 0.74f : 0.70f, sun.sunsetFactor);
	m_pbrSkyboxIntensity *= f.WeatherScale(weather.skyboxIntensityScale);
}

float EnvironmentController::ComputeSkyOverlayBlend(const TimeOfDayFrame& f, const SunState& sun) const
{
	// 空シェーダーで描く時は、手続き型の空が常に全面になる。
	if (m_weatherSkyUseShader)
		return 1.0f;

	// 割り当てられたHDRI画像をベースの空として維持し、ライブなTime of Day
	// オーバーレイだけを加える。HDRI Tint Limitは日出/日没時の最大強度で、正午には
	// 0になるため、地平線付近を離れた後に橙色が残らない。
	float skyOverlayBlend = std::clamp(m_timeOfDaySkyBlend, 0.0f, 1.0f);
	if (f.preserveExternalHdriSky)
	{
		const float hdriTintLimit = std::clamp(m_timeOfDayHdriOverlayBlend, 0.0f, 1.0f);
		const float dawnDuskWeight = AppSaturate(sun.sunsetFactor * 1.35f);
		const float nightWeight = AppSaturate(sun.nightFactor * 0.90f);
		const float weatherSkyWeight = AppSaturate(f.cloudiness + f.rain * 0.35f);
		const float liveTodWeight = (std::max)((std::max)(dawnDuskWeight, nightWeight), weatherSkyWeight);

		// 写真HDRIをベースとして残しつつ、ライブTime of Day / Weather Skyレイヤーを弱めすぎない。
		// 夜・夕方・曇り/雨が、外部HDRI有効時でもスライダー変更に追従して見えるようにする。
		skyOverlayBlend = (std::min)(skyOverlayBlend, hdriTintLimit * liveTodWeight);
	}
	skyOverlayBlend *= f.WeatherScale(f.weather.skyOverlayScale);
	BlendHdriSwitchSkyCover(f.externalHdriActive, skyOverlayBlend);
	return skyOverlayBlend;
}

void EnvironmentController::ApplyTimeOfDayFog(const TimeOfDayFrame& f, const SunState& sun)
{
	// 白夜のステージでは sun が固定時刻（kLockedLightingLookHour）の値なので、ここで決まる霧も常に同じになる。
	const WeatherProfile& weather = f.weather;
	const float twilightT = f.twilightProfileT;
	auto& fog = m_renderer.m_volumetricFogSettings;

	const DirectX::XMFLOAT3 baseFog = AppLerp3(
		AppLerp3(DirectX::XMFLOAT3(0.44f, 0.50f, 0.68f), DirectX::XMFLOAT3(0.76f, 0.84f, 0.94f), sun.dayFactor),
		f.highContrastShadowLook ? DirectX::XMFLOAT3(0.92f, 0.64f, 0.42f) : DirectX::XMFLOAT3(0.82f, 0.70f, 0.62f),
		sun.sunsetFactor);
	fog.albedo = AppLerp3(baseFog, weather.fogTint, f.cloudiness);

	// 朝夕はシルエットをくっきり見せたい。暖色の光芒は残しつつ、
	// 影面まで白く覆わないよう光量を抑えて輪郭を残す。
	// 霧が「見える」ように、以前（夜 0.20 / 密度 0.0054..0.0088 / 環境光 0.014..0.046）より全体に濃く明るくした。
	// 夜も月明かりと環境光で霧の層が読めるよう、夜側の値を特に引き上げている。
	fog.lightIntensity = AppLerp(0.38f, 1.12f, sun.dayFactor);
	fog.lightIntensity = AppLerp(fog.lightIntensity, AppLerp(0.86f, 0.78f, twilightT), sun.sunsetFactor);
	fog.lightIntensity *= f.WeatherScale(weather.fogLightScale);

	fog.ambientIntensity = AppLerp(0.070f, 0.085f, sun.dayFactor);
	fog.ambientIntensity = AppLerp(fog.ambientIntensity, AppLerp(0.070f, 0.060f, twilightT), sun.sunsetFactor);
	fog.ambientIntensity *= f.WeatherScale(weather.fogAmbientScale);

	fog.density = AppLerp(0.0130f, 0.0150f, sun.dayFactor);
	fog.density = AppLerp(fog.density, AppLerp(0.0160f, 0.0140f, twilightT), sun.sunsetFactor);
	fog.density *= f.WeatherScale(weather.fogDensityScale);

	fog.anisotropy = AppLerp(0.50f, 0.70f, sun.dayFactor);
	fog.anisotropy = AppLerp(fog.anisotropy, 0.68f, sun.sunsetFactor);
	fog.anisotropy = AppLerp(fog.anisotropy, 0.42f, f.rain * 0.75f);

	fog.lightShaftStrength = AppLerp(0.90f, 1.60f, sun.dayFactor);
	fog.lightShaftStrength = AppLerp(fog.lightShaftStrength, AppLerp(1.42f, 1.16f, twilightT), sun.sunsetFactor);
	fog.lightShaftStrength *= f.WeatherScale(weather.fogShaftScale);

	fog.lightShaftFocus = AppLerp(24.0f, 34.0f, sun.dayFactor);
	fog.lightShaftFocus = AppLerp(fog.lightShaftFocus, AppLerp(38.0f, 31.0f, twilightT), sun.sunsetFactor);
	fog.lightShaftFocus = AppLerp(fog.lightShaftFocus, 28.0f, f.rain * 0.60f);

	// 空にも霧をかける（遠景と空の境目が霞み、空気の層が見える）。以前は 0.02..0.09 でほぼ素通しだった。
	fog.skyFogAmount = f.externalHdriActive ? AppLerp(0.10f, 0.18f, f.cloudiness) : AppLerp(0.12f, 0.20f, f.cloudiness);

	fog.shadowStrength = AppLerp(0.94f, 1.05f, sun.dayFactor);
	fog.shadowStrength = AppLerp(fog.shadowStrength, 1.26f * AppLerp(0.90f, 1.18f, twilightT), sun.sunsetFactor);
	fog.shadowStrength *= AppLerp(0.88f, 1.18f, f.shadowProfileT);
	if (f.highContrastShadowLook && f.syncedNightPhaseActive)
		fog.shadowStrength *= f.syncedNightShadowVisibility;

	fog.shadowSoftness = AppLerp(0.88f, 0.68f, sun.dayFactor);
	fog.shadowSoftness = AppLerp(fog.shadowSoftness, 0.44f, sun.sunsetFactor);
	fog.shadowSoftness *= AppLerp(1.12f, 0.76f, f.shadowProfileT);
	if (f.highContrastShadowLook)
	{
		// フォグ内の影は黒く残すが、硬すぎる筋や段差を作らない。
		fog.shadowStrength = AppLerp(fog.shadowStrength, (std::max)(1.08f, fog.shadowStrength * 1.05f), sun.noonShadowFactor);
		fog.shadowSoftness = AppLerp(fog.shadowSoftness, (std::max)(0.70f, fog.shadowSoftness), sun.noonShadowFactor);
	}
}

void EnvironmentController::ApplyTimeOfDayColorGrading(const TimeOfDayFrame& f, const SunState& sun)
{
	const WeatherProfile& weather = f.weather;
	const float twilightT = f.twilightProfileT;
	float& exposure = m_renderer.m_finalExposure;
	float& temperature = m_renderer.m_colorGradeTemperature;
	float& saturation = m_renderer.m_colorGradeSaturation;
	float& contrast = m_renderer.m_colorGradeContrast;

	if (f.highContrastShadowLook)
	{
		exposure = AppLerp(AppLerp(0.85f, 0.99f, f.nightVisibility), 1.01f, sun.dayFactor);
		exposure = AppLerp(exposure, AppLerp(0.97f, 1.01f, twilightT), sun.sunsetFactor);
		temperature = AppLerp(-0.24f, 0.0f, sun.dayFactor);
		temperature = AppLerp(temperature, AppLerp(0.13f, 0.08f, twilightT), sun.sunsetFactor);
		saturation = AppLerp(0.82f, 1.05f, sun.dayFactor);
		saturation = AppLerp(saturation, AppLerp(1.04f, 1.00f, twilightT), sun.sunsetFactor);
		contrast = AppLerp(0.94f, 1.0f, sun.dayFactor);
		contrast = AppLerp(contrast, AppLerp(1.01f, 1.06f, twilightT), sun.sunsetFactor);
		// 全画面コントラストではなく実シャドウ側で分離するため、正午の追加量は最小限にする。
		contrast = AppLerp(contrast, 1.025f, sun.noonShadowFactor);
	}
	else
	{
		exposure = AppLerp(AppLerp(0.82f, 0.98f, f.nightVisibility), 1.00f, sun.dayFactor);
		exposure = AppLerp(exposure, AppLerp(0.94f, 0.98f, twilightT), sun.sunsetFactor);
		temperature = AppLerp(-0.18f, 0.0f, sun.dayFactor);
		temperature = AppLerp(temperature, AppLerp(0.08f, 0.04f, twilightT), sun.sunsetFactor);
		saturation = AppLerp(0.84f, 1.06f, sun.dayFactor);
		saturation = AppLerp(saturation, AppLerp(0.98f, 0.94f, twilightT), sun.sunsetFactor);
		contrast = AppLerp(0.92f, 1.0f, sun.dayFactor);
		contrast = AppLerp(contrast, 1.10f * AppLerp(0.96f, 1.12f, twilightT), sun.sunsetFactor);
	}

	exposure *= f.WeatherScale(weather.finalExposureScale);
	temperature += AppLerp(0.0f, weather.temperatureAdd, f.weatherBlend);
	saturation *= f.WeatherScale(weather.saturationScale);
	saturation *= f.saturationScale;
	contrast *= AppLerp(0.94f, 1.10f, f.shadowProfileT);
	contrast = AppLerp(contrast, 0.94f, f.cloudiness * 0.45f);
}

void EnvironmentController::SubmitTimeOfDaySky(
	const TimeOfDayFrame& f,
	const DirectX::XMFLOAT3& sceneToSun,
	const DirectX::XMFLOAT3& sunColor,
	const DirectX::XMFLOAT3& moonColor,
	float skyOverlayBlend,
	float sunHeight,
	float sunsetFactor,
	float nightFactor)
{
	// 雲は天候が荒れるほど速く流す。
	const float dtSec = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds());
	g_proceduralSkyCloudTimeSec += std::clamp(dtSec, 0.0f, 0.10f);
	const DirectX::XMFLOAT2 cloudWindDir(0.88f, 0.26f);
	const float cloudWindSpeed = AppLerp(0.0180f, 0.0400f, f.cloudiness) + AppLerp(0.0f, 0.0180f, f.rain);

	ShaderManager::Instance().Standard().SetTimeOfDaySky(
		sceneToSun,
		sunColor,
		moonColor,
		skyOverlayBlend,
		sunHeight,
		sunsetFactor,
		nightFactor,
		m_weatherSkyUseShader ? f.shaderSkyHdriInfluence : (f.preserveExternalHdriSky ? 1.0f : 0.0f),
		f.cloudiness,
		f.rain,
		g_proceduralSkyCloudTimeSec,
		cloudWindDir,
		cloudWindSpeed);
}

void EnvironmentController::LoadStartupSky(HWND ownerWindow)
{
	m_renderer.ApplyColorGradingSettingsToPostProcess();
	ResetWeatherHdriDefaults();
	LoadWeatherHdriSettings();

	// 最初のHDRIまたは手続き型IBLリソースを作る前に、Time of Dayと天候値を反映する。
	// これがないと起動時にデフォルトの正午スカイを焼き込み、保存済みの時刻が
	// 後からエディタで操作するまで反映されないように見える。
	m_renderer.ApplyShadowSettingsToStandardShader();

	const int startupWeather = std::clamp(m_weatherEnabled ? m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	const int startupLightSlot = GetWeatherHdriLightSlot();
	const char* startupSlotPath = m_weatherHdriPaths[startupWeather][startupLightSlot];
	const std::string startupSlotRuntimePath = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(startupSlotPath);
	const bool startupSlotHasHdri =
		m_weatherHdriEnabled &&
		m_weatherHdriAutoApply &&
		startupSlotPath &&
		startupSlotPath[0] &&
		Win32PathUtils::FileExistsUtf8NoThrow(startupSlotRuntimePath.c_str());
	const std::string startupFallbackHdr = Win32FileDialog::ResolveValidHdrFallback(Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(m_pbrHdriPath).c_str());
	const bool startupCanUseFallbackBrightHdr =
		m_weatherHdriEnabled &&
		m_weatherHdriAutoApply &&
		startupLightSlot == 0 &&
		!startupSlotHasHdri &&
		!startupFallbackHdr.empty();
	const bool startupShouldUseProcedural =
		m_weatherHdriEnabled &&
		m_weatherHdriAutoApply &&
		m_weatherHdriUseProceduralIfMissing &&
		!startupSlotHasHdri &&
		!startupCanUseFallbackBrightHdr;

	if (startupSlotHasHdri)
	{
		strncpy_s(m_pbrHdriPath, Win32PathUtils::MakePortableProjectPathUtf8NoThrow(startupSlotRuntimePath.c_str()).c_str(), _TRUNCATE);
	}
	else if (startupCanUseFallbackBrightHdr)
	{
		const std::string portableFallback = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(startupFallbackHdr.c_str());
		strncpy_s(m_pbrHdriPath, portableFallback.empty() ? startupFallbackHdr.c_str() : portableFallback.c_str(), _TRUNCATE);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriPaths[startupWeather][startupLightSlot], sizeof(m_weatherHdriPaths[startupWeather][startupLightSlot]), portableFallback.empty() ? startupFallbackHdr : portableFallback);
	}
	else if (!startupShouldUseProcedural && !Win32PathUtils::ProjectFileExistsUtf8NoThrow(m_pbrHdriPath))
	{
		const std::string defaultHdr = Win32FileDialog::ResolveValidHdrFallback(nullptr);
		if (!defaultHdr.empty())
		{
			strncpy_s(m_pbrHdriPath, Win32PathUtils::MakePortableProjectPathUtf8NoThrow(defaultHdr.c_str()).c_str(), _TRUNCATE);
		}
	}

	if (!startupShouldUseProcedural && Win32PathUtils::ProjectFileExistsUtf8NoThrow(m_pbrHdriPath))
	{
		LoadHdriFromPathForUi(ownerWindow, m_pbrHdriPath, IM_ARRAYSIZE(m_pbrHdriPath), false, false, m_pbrHdriLoaded);
		// StandardShader no longer bakes throw-away procedural IBL before this decision. If the
		// requested HDRI failed, create the procedural maps once as the fallback.
		if (!m_pbrHdriLoaded)
		{
			ShaderManager::Instance().Standard().RebuildRealIblResources();
		}
		const std::string startupRuntimeAppliedPath = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(m_pbrHdriPath);
		m_weatherHdriLightingWeather = startupWeather;
		m_weatherHdriLightingLight = startupLightSlot;
		StringUtil::CopyUtf8ToFixed(m_weatherHdriLightingPath, sizeof(m_weatherHdriLightingPath), startupRuntimeAppliedPath);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionFromPath, sizeof(m_weatherHdriTransitionFromPath), startupRuntimeAppliedPath);
		StringUtil::CopyUtf8ToFixed(m_weatherHdriTransitionToPath, sizeof(m_weatherHdriTransitionToPath), startupRuntimeAppliedPath);
		m_weatherHdriLastAppliedWeather = m_weatherHdriLightingWeather;
		m_weatherHdriLastAppliedLight = m_weatherHdriLightingLight;
		StringUtil::CopyUtf8ToFixed(m_weatherHdriLastAppliedPath, sizeof(m_weatherHdriLastAppliedPath), startupRuntimeAppliedPath);
	}
	else
	{
		// 起動時は空または未設定のBright/Darkスロットを尊重する。以前はデフォルトHDRIが
		// 空の夜スロットが選ばれている場合でも読み込まれていたため、
		// 次の切り替えまで時刻ベースの手続き型スカイが無視されたように見えていた。
		m_pbrHdriLoaded = false;
		// Procedural startup: build real IBL exactly once now that the startup sky is known.
		ShaderManager::Instance().Standard().RebuildRealIblResources();
		m_weatherHdriLightingWeather = startupWeather;
		m_weatherHdriLightingLight = startupLightSlot;
		m_weatherHdriLightingPath[0] = '\0';
		m_weatherHdriTransitionFromPath[0] = '\0';
		m_weatherHdriTransitionToPath[0] = '\0';
		m_weatherHdriLastAppliedWeather = startupWeather;
		m_weatherHdriLastAppliedLight = startupLightSlot;
		m_weatherHdriLastAppliedPath[0] = '\0';
	}
}

void EnvironmentController::RequestRealIblRebuild()
{
	// 実 IBL の再構築は重いので、FrameRenderer がフレーム境界でまとめて行う。
	m_renderer.m_pendingRealIblRebuildRequest = true;
}
