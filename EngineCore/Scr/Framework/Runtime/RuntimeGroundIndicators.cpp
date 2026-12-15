#include "Pch.h"
#include "Framework/Runtime/RuntimeGroundIndicators.h"

namespace
{
	std::mutex g_mutex;
	std::array<RuntimeGroundIndicators::Indicator, RuntimeGroundIndicators::kMaxIndicators> g_indicators{};
	uint32_t g_count = 0;

	float ClampFinite(float value, float fallback, float lo, float hi) noexcept
	{
		if (!std::isfinite(value)) value = fallback;
		return std::clamp(value, lo, hi);
	}

	void SanitizeColor(DirectX::XMFLOAT4& color, const DirectX::XMFLOAT4& fallback) noexcept
	{
		color.x = ClampFinite(color.x, fallback.x, 0.0f, 8.0f);
		color.y = ClampFinite(color.y, fallback.y, 0.0f, 8.0f);
		color.z = ClampFinite(color.z, fallback.z, 0.0f, 8.0f);
		color.w = ClampFinite(color.w, fallback.w, 0.0f, 1.0f);
	}
}

RuntimeGroundIndicators::Indicator RuntimeGroundIndicators::Sanitize(Indicator indicator) noexcept
{
	indicator.origin.x = ClampFinite(indicator.origin.x, 0.0f, -100000.0f, 100000.0f);
	indicator.origin.y = ClampFinite(indicator.origin.y, 0.0f, -100000.0f, 100000.0f);
	indicator.origin.z = ClampFinite(indicator.origin.z, 0.0f, -100000.0f, 100000.0f);

	if (!std::isfinite(indicator.forwardYawRadians)) indicator.forwardYawRadians = 0.0f;

	indicator.range = ClampFinite(indicator.range, 8.0f, 0.05f, 500.0f);
	indicator.innerRadius = ClampFinite(indicator.innerRadius, 0.0f, 0.0f, indicator.range);
	indicator.arcDegrees = ClampFinite(indicator.arcDegrees, 75.0f, 1.0f, 360.0f);

	SanitizeColor(indicator.baseColor, DirectX::XMFLOAT4{ 0.95f, 0.06f, 0.03f, 0.20f });
	SanitizeColor(indicator.accentColor, DirectX::XMFLOAT4{ 1.0f, 0.42f, 0.18f, 0.60f });
	SanitizeColor(indicator.edgeColor, DirectX::XMFLOAT4{ 1.0f, 0.42f, 0.18f, 0.60f });

	indicator.verticalFalloff = ClampFinite(indicator.verticalFalloff, 2.0f, 0.05f, 50.0f);

	indicator.progress01 = ClampFinite(indicator.progress01, 0.0f, 0.0f, 1.0f);
	// time はアニメーション用なので巻き戻るだけで害はない。桁が飛ぶのだけ防ぐ。
	if (!std::isfinite(indicator.time) || std::fabs(indicator.time) > 100000.0f) indicator.time = 0.0f;
	indicator.alert = ClampFinite(indicator.alert, 0.0f, 0.0f, 1.0f);

	indicator.farAlphaRatio = ClampFinite(indicator.farAlphaRatio, 0.06f, 0.0f, 1.0f);
	// SafeShadow ではこの値が「帯の外に残す塗りの割合」になり、0 を許す必要がある。
	// 視界コーンの距離フェードとしては pow(t, 0) = 1、つまりフェードなしになるだけ。
	indicator.fadeCurve = ClampFinite(indicator.fadeCurve, 1.6f, 0.0f, 8.0f);
	indicator.scanStrength = ClampFinite(indicator.scanStrength, 0.22f, 0.0f, 4.0f);
	indicator.rimStrength = ClampFinite(indicator.rimStrength, 0.45f, 0.0f, 4.0f);

	indicator.ringThickness = ClampFinite(indicator.ringThickness, 0.18f, 0.01f, 20.0f);
	indicator.edgeThickness = ClampFinite(indicator.edgeThickness, 0.10f, 0.01f, 20.0f);

	for (float& distance : indicator.occlusionDistances)
		distance = ClampFinite(distance, indicator.range, 0.0f, indicator.range);

	return indicator;
}

void RuntimeGroundIndicators::BeginFrame() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_count = 0;
}

void RuntimeGroundIndicators::Push(const Indicator& indicator) noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (g_count >= kMaxIndicators) return;
	g_indicators[g_count] = Sanitize(indicator);
	++g_count;
}

uint32_t RuntimeGroundIndicators::GetCount() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_count;
}

const RuntimeGroundIndicators::Indicator* RuntimeGroundIndicators::GetData() noexcept
{
	// 収集(ECS Update)と描画(Application)は同じフレームスレッドから順に呼ばれるため、
	// ここでポインタを返しても収集中の配列を跨いで読むことはない。
	return g_indicators.data();
}
