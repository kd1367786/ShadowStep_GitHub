#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include <DirectXMath.h>

struct WeatherProfile
{
	const char* name = "Clear";
	float cloudiness = 0.0f;
	float rain = 0.0f;
	float directScale = 1.0f;
	float ambientScale = 1.0f;
	float iblDiffuseScale = 1.0f;
	float iblSpecularScale = 1.0f;
	float environmentExposureScale = 1.0f;
	float skyboxIntensityScale = 1.0f;
	float skyOverlayScale = 1.0f;
	float fogDensityScale = 1.0f;
	float fogLightScale = 1.0f;
	float fogAmbientScale = 1.0f;
	float fogShaftScale = 1.0f;
	float saturationScale = 1.0f;
	float finalExposureScale = 1.0f;
	float temperatureAdd = 0.0f;
	DirectX::XMFLOAT3 skyTint{ 1.0f, 1.0f, 1.0f };
	DirectX::XMFLOAT3 fogTint{ 1.0f, 1.0f, 1.0f };
};

ENGINECORE_API const WeatherProfile& AppGetWeatherProfile(int state);
ENGINECORE_API WeatherProfile AppBlendWeatherProfiles(const WeatherProfile& a, const WeatherProfile& b, float t);
ENGINECORE_API const char* AppGetWeatherName(int state);
ENGINECORE_API const wchar_t* AppGetWeatherNameW(int state);
