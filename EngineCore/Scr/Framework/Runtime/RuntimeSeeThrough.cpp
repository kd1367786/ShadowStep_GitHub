#include "Pch.h"
#include "Framework/Runtime/RuntimeSeeThrough.h"

namespace
{
	std::mutex g_seeThroughMutex;
	RuntimeSeeThrough::Settings g_settings{};
	ULONGLONG g_lastSetTick = 0;
	bool g_renderOccluded = false;

	// この時間 Set されなければ無効にする。シーン切り替えやエディタ停止で値が残り続けないようにする。
	constexpr ULONGLONG kStaleMs = 250;

	float ClampFinite(float value, float fallback, float lo, float hi) noexcept
	{
		if (!std::isfinite(value)) value = fallback;
		return std::clamp(value, lo, hi);
	}
}

void RuntimeSeeThrough::Set(const Settings& settings) noexcept
{
	Settings s = settings;
	if (!std::isfinite(s.target.x) || !std::isfinite(s.target.y) || !std::isfinite(s.target.z))
	{
		s.strength = 0.0f;
	}
	s.strength = ClampFinite(s.strength, 0.0f, 0.0f, 1.0f);
	s.radius = ClampFinite(s.radius, 1.6f, 0.1f, 20.0f);
	s.softness = ClampFinite(s.softness, 0.45f, 0.0f, 1.0f);
	s.minAlpha = ClampFinite(s.minAlpha, 0.12f, 0.0f, 1.0f);
	if (!std::isfinite(s.floorHeight)) s.floorHeight = -1.0e9f;

	std::lock_guard<std::mutex> lock(g_seeThroughMutex);
	g_settings = s;
	g_lastSetTick = ::GetTickCount64();
}

void RuntimeSeeThrough::Clear() noexcept
{
	std::lock_guard<std::mutex> lock(g_seeThroughMutex);
	g_settings.strength = 0.0f;
	g_lastSetTick = 0;
	g_renderOccluded = false;
}

bool RuntimeSeeThrough::GetActive(Settings& out) noexcept
{
	std::lock_guard<std::mutex> lock(g_seeThroughMutex);
	if (g_lastSetTick == 0 || ::GetTickCount64() - g_lastSetTick > kStaleMs) return false;
	if (g_settings.strength <= 0.001f) return false;
	out = g_settings;
	return true;
}

bool RuntimeSeeThrough::GetRequest(Settings& out) noexcept
{
	std::lock_guard<std::mutex> lock(g_seeThroughMutex);
	if (g_lastSetTick == 0 || ::GetTickCount64() - g_lastSetTick > kStaleMs) return false;
	out = g_settings;
	return true;
}

void RuntimeSeeThrough::PublishRenderOccluded(bool occluded) noexcept
{
	std::lock_guard<std::mutex> lock(g_seeThroughMutex);
	g_renderOccluded = occluded;
}

bool RuntimeSeeThrough::WasRenderOccluded() noexcept
{
	std::lock_guard<std::mutex> lock(g_seeThroughMutex);
	return g_renderOccluded;
}
