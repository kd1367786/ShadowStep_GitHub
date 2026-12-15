#include "Pch.h"
#include "Framework/Environment/WeatherProfile.h"

#include "Framework/Core/AppMath.h"

const WeatherProfile& AppGetWeatherProfile(int state)
{
	static const WeatherProfile profiles[] =
	{
		{ "Clear",     0.00f, 0.00f, 1.00f, 1.06f, 1.04f, 1.03f, 1.03f, 1.08f, 1.03f, 0.88f, 1.02f, 1.02f, 1.10f, 1.03f, 1.03f,  0.00f, DirectX::XMFLOAT3(0.84f, 0.92f, 1.00f), DirectX::XMFLOAT3(0.88f, 0.94f, 1.00f) },
		// 曇り系は太陽直射を落としつつ、シーン全体が急に暗く見えないよう環境光は残す。
		{ "Cloudy",    0.30f, 0.00f, 0.66f, 1.12f, 1.02f, 0.82f, 0.98f, 0.96f, 0.84f, 1.18f, 0.76f, 1.16f, 0.76f, 0.96f, 0.98f, -0.03f, DirectX::XMFLOAT3(0.80f, 0.84f, 0.90f), DirectX::XMFLOAT3(0.80f, 0.85f, 0.92f) },
		{ "Overcast",  0.72f, 0.00f, 0.38f, 1.08f, 0.94f, 0.58f, 0.86f, 0.80f, 0.62f, 1.48f, 0.52f, 1.30f, 0.54f, 0.88f, 0.88f, -0.08f, DirectX::XMFLOAT3(0.62f, 0.66f, 0.72f), DirectX::XMFLOAT3(0.66f, 0.70f, 0.78f) },
		{ "Rain",      0.88f, 1.00f, 0.24f, 0.94f, 0.78f, 0.42f, 0.70f, 0.64f, 0.46f, 1.88f, 0.38f, 1.42f, 0.36f, 0.78f, 0.76f, -0.16f, DirectX::XMFLOAT3(0.46f, 0.52f, 0.60f), DirectX::XMFLOAT3(0.48f, 0.56f, 0.66f) },
		{ "Storm",     1.00f, 1.25f, 0.12f, 0.82f, 0.64f, 0.32f, 0.56f, 0.50f, 0.36f, 2.25f, 0.28f, 1.58f, 0.25f, 0.66f, 0.62f, -0.24f, DirectX::XMFLOAT3(0.30f, 0.35f, 0.44f), DirectX::XMFLOAT3(0.36f, 0.44f, 0.56f) }
	};

	const int count = static_cast<int>(sizeof(profiles) / sizeof(profiles[0]));
	return profiles[std::clamp(state, 0, count - 1)];
}

WeatherProfile AppBlendWeatherProfiles(const WeatherProfile& a, const WeatherProfile& b, float t)
{
	t = AppSaturate(t);
	WeatherProfile out = a;
	out.name = t < 0.5f ? a.name : b.name;
	out.cloudiness = AppLerp(a.cloudiness, b.cloudiness, t);
	out.rain = AppLerp(a.rain, b.rain, t);
	out.directScale = AppLerp(a.directScale, b.directScale, t);
	out.ambientScale = AppLerp(a.ambientScale, b.ambientScale, t);
	out.iblDiffuseScale = AppLerp(a.iblDiffuseScale, b.iblDiffuseScale, t);
	out.iblSpecularScale = AppLerp(a.iblSpecularScale, b.iblSpecularScale, t);
	out.environmentExposureScale = AppLerp(a.environmentExposureScale, b.environmentExposureScale, t);
	out.skyboxIntensityScale = AppLerp(a.skyboxIntensityScale, b.skyboxIntensityScale, t);
	out.skyOverlayScale = AppLerp(a.skyOverlayScale, b.skyOverlayScale, t);
	out.fogDensityScale = AppLerp(a.fogDensityScale, b.fogDensityScale, t);
	out.fogLightScale = AppLerp(a.fogLightScale, b.fogLightScale, t);
	out.fogAmbientScale = AppLerp(a.fogAmbientScale, b.fogAmbientScale, t);
	out.fogShaftScale = AppLerp(a.fogShaftScale, b.fogShaftScale, t);
	out.saturationScale = AppLerp(a.saturationScale, b.saturationScale, t);
	out.finalExposureScale = AppLerp(a.finalExposureScale, b.finalExposureScale, t);
	out.temperatureAdd = AppLerp(a.temperatureAdd, b.temperatureAdd, t);
	out.skyTint = AppLerp3(a.skyTint, b.skyTint, t);
	out.fogTint = AppLerp3(a.fogTint, b.fogTint, t);
	return out;
}

const char* AppGetWeatherName(int state)
{
	return AppGetWeatherProfile(state).name;
}

const wchar_t* AppGetWeatherNameW(int state)
{
	switch (std::clamp(state, 0, 4))
	{
	case 1: return L"Cloudy";
	case 2: return L"Overcast";
	case 3: return L"Rain";
	case 4: return L"Storm";
	default: return L"Clear";
	}
}
