#include "Pch.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"

namespace
{
	std::mutex g_runtimePlainFogMutex;
	RuntimePlainFogSettings::Settings g_settings{};
	bool g_dirty = false;

	enum class BaseFogOwner : uint32_t
	{
		None = 0,
		Manual = 1,
		PlainFogController = 2,
	};

	BaseFogOwner g_baseFogOwner = BaseFogOwner::None;

	static float ClampFinite(float value, float fallback, float lo, float hi) noexcept
	{
		if (!std::isfinite(value)) value = fallback;
		return std::clamp(value, lo, hi);
	}

	static void SanitizeColor(DirectX::XMFLOAT3& color) noexcept
	{
		color.x = ClampFinite(color.x, 0.66f, 0.0f, 1.0f);
		color.y = ClampFinite(color.y, 0.74f, 0.0f, 1.0f);
		color.z = ClampFinite(color.z, 0.82f, 0.0f, 1.0f);
	}

}

RuntimePlainFogSettings::Settings RuntimePlainFogSettings::GetDefaultSettings() noexcept
{
	return Settings{};
}

RuntimePlainFogSettings::PointFog RuntimePlainFogSettings::SanitizePointFog(PointFog fog) noexcept
{
	fog.position.x = ClampFinite(fog.position.x, 0.0f, -100000.0f, 100000.0f);
	fog.position.y = ClampFinite(fog.position.y, 0.0f, -100000.0f, 100000.0f);
	fog.position.z = ClampFinite(fog.position.z, 0.0f, -100000.0f, 100000.0f);
	fog.shape = std::min<uint32_t>(fog.shape, static_cast<uint32_t>(PointFogShape::Donut));
	SanitizeColor(fog.color);
	fog.horizontalRadius = ClampFinite(fog.horizontalRadius, 18.0f, 0.01f, 100000.0f);
	fog.verticalRadius = ClampFinite(fog.verticalRadius, 10.0f, 0.01f, 100000.0f);
	fog.innerRadius = ClampFinite(fog.innerRadius, 0.0f, 0.0f, 100000.0f);
	fog.innerRadius = std::min(fog.innerRadius, fog.horizontalRadius - 0.001f);
	fog.density = ClampFinite(fog.density, 0.85f, 0.0f, 10.0f);
	fog.maxOpacity = ClampFinite(fog.maxOpacity, 0.75f, 0.0f, 1.0f);
	return fog;
}

RuntimePlainFogSettings::Settings RuntimePlainFogSettings::Sanitize(Settings settings) noexcept
{
	settings.density = ClampFinite(settings.density, 0.018f, 0.0f, 1.0f);
	settings.startDistance = ClampFinite(settings.startDistance, 8.0f, 0.0f, 100000.0f);
	settings.endDistance = ClampFinite(settings.endDistance, 180.0f, 1.0f, 100000.0f);
	if (settings.endDistance <= settings.startDistance + 0.01f)
	{
		settings.endDistance = settings.startDistance + 0.01f;
	}
	settings.maxOpacity = ClampFinite(settings.maxOpacity, 0.82f, 0.0f, 1.0f);
	settings.skyFogAmount = ClampFinite(settings.skyFogAmount, 0.08f, 0.0f, 1.0f);
	settings.baseHeight = ClampFinite(settings.baseHeight, 0.0f, -100000.0f, 100000.0f);
	settings.heightFalloff = ClampFinite(settings.heightFalloff, 0.035f, 0.0f, 10.0f);
	settings.heightStrength = ClampFinite(settings.heightStrength, 0.35f, 0.0f, 1.0f);
	SanitizeColor(settings.color);

	settings.pointFogCount = std::min<uint32_t>(settings.pointFogCount, kMaxPointFogs);
	for (uint32_t i = 0; i < settings.pointFogCount; ++i)
	{
		settings.pointFogs[i] = SanitizePointFog(settings.pointFogs[i]);
	}
	for (uint32_t i = settings.pointFogCount; i < kMaxPointFogs; ++i)
	{
		settings.pointFogs[i] = PointFog{};
	}
	return settings;
}

void RuntimePlainFogSettings::RequestSettings(const Settings& settings) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);

	const uint32_t pointFogCount = g_settings.pointFogCount;
	const auto pointFogs = g_settings.pointFogs;

	Settings sanitized = Sanitize(settings);
	sanitized.pointFogCount = pointFogCount;
	sanitized.pointFogs = pointFogs;

	g_settings = Sanitize(sanitized);
	g_baseFogOwner = BaseFogOwner::Manual;
	g_dirty = true;
}

void RuntimePlainFogSettings::RequestPlainFogControllerSettings(const Settings& settings) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);

	const uint32_t pointFogCount = g_settings.pointFogCount;
	const auto pointFogs = g_settings.pointFogs;

	Settings sanitized = Sanitize(settings);
	sanitized.pointFogCount = pointFogCount;
	sanitized.pointFogs = pointFogs;

	g_settings = Sanitize(sanitized);
	g_baseFogOwner = BaseFogOwner::PlainFogController;
	g_dirty = true;
}

void RuntimePlainFogSettings::ClearPlainFogControllerSettings() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	if (g_baseFogOwner != BaseFogOwner::PlainFogController)
	{
		return;
	}

	const uint32_t pointFogCount = g_settings.pointFogCount;
	const auto pointFogs = g_settings.pointFogs;

	Settings cleared{};
	cleared.pointFogCount = pointFogCount;
	cleared.pointFogs = pointFogs;

	g_settings = Sanitize(cleared);
	g_baseFogOwner = BaseFogOwner::None;
	g_dirty = true;
}

void RuntimePlainFogSettings::RequestFullSettings(const Settings& settings) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	g_settings = Sanitize(settings);
	g_baseFogOwner = BaseFogOwner::Manual;
	g_dirty = true;
}

void RuntimePlainFogSettings::RequestEnabled(bool enabled) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	g_settings.enable = enabled;
	g_baseFogOwner = BaseFogOwner::Manual;
	g_dirty = true;
}

void RuntimePlainFogSettings::RequestDensity(float density) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	g_settings.density = ClampFinite(density, g_settings.density, 0.0f, 1.0f);
	g_baseFogOwner = BaseFogOwner::Manual;
	g_dirty = true;
}

void RuntimePlainFogSettings::BeginPointFogFrame() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	if (g_settings.pointFogCount != 0)
	{
		g_settings.pointFogCount = 0;
		g_dirty = true;
	}
}

bool RuntimePlainFogSettings::SubmitPointFog(const PointFog& fog) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	if (g_settings.pointFogCount >= kMaxPointFogs)
	{
		return false;
	}

	g_settings.pointFogs[g_settings.pointFogCount] = SanitizePointFog(fog);
	++g_settings.pointFogCount;
	g_dirty = true;
	return true;
}

void RuntimePlainFogSettings::ClearPointFogs() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	if (g_settings.pointFogCount != 0)
	{
		g_settings.pointFogCount = 0;
		g_dirty = true;
	}
}

RuntimePlainFogSettings::Settings RuntimePlainFogSettings::GetSettings() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	return g_settings;
}

bool RuntimePlainFogSettings::ConsumeDirty(Settings& outSettings) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	if (!g_dirty) return false;
	outSettings = g_settings;
	g_dirty = false;
	return true;
}

void RuntimePlainFogSettings::Reset() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimePlainFogMutex);
	g_settings = Settings{};
	g_baseFogOwner = BaseFogOwner::None;
	g_dirty = true;
}
