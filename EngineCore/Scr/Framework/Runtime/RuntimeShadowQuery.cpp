#include "Pch.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"

namespace
{
	std::mutex g_mutex;

	std::array<RuntimeShadowQuery::Point, RuntimeShadowQuery::kMaxPoints> g_points{};
	uint32_t g_pointCount = 0;
	float g_sunAboveHorizon = 1.0f;

	std::array<RuntimeShadowQuery::Result, RuntimeShadowQuery::kMaxPoints> g_results{};
	uint32_t g_resultCount = 0;
	uint64_t g_resultFrameIndex = 0;
	bool g_hasResults = false;
	// これ以降のフレームで投げた問い合わせの結果だけを受け取る。
	// InvalidateResults() が Scene 切替時に現在フレームまで進める。
	uint64_t g_minAcceptFrameIndex = 0;

	uint64_t g_frameIndex = 0;

	float SafeFloat(float value, float fallback) noexcept
	{
		return std::isfinite(value) ? value : fallback;
	}
}

void RuntimeShadowQuery::BeginFrame() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_pointCount = 0;
}

uint32_t RuntimeShadowQuery::Push(const Point& point) noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (g_pointCount >= kMaxPoints) return UINT32_MAX;

	Point sanitized{};
	sanitized.worldPos.x = SafeFloat(point.worldPos.x, 0.0f);
	sanitized.worldPos.y = SafeFloat(point.worldPos.y, 0.0f);
	sanitized.worldPos.z = SafeFloat(point.worldPos.z, 0.0f);
	sanitized.normal.x = SafeFloat(point.normal.x, 0.0f);
	sanitized.normal.y = SafeFloat(point.normal.y, 1.0f);
	sanitized.normal.z = SafeFloat(point.normal.z, 0.0f);

	const uint32_t index = g_pointCount;
	g_points[index] = sanitized;
	++g_pointCount;
	return index;
}

uint32_t RuntimeShadowQuery::GetPendingCount() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_pointCount;
}

const RuntimeShadowQuery::Point* RuntimeShadowQuery::GetPendingData() noexcept
{
	// 収集(ECS Update)と送信(Application)は同じフレームスレッドから順に呼ばれる。
	return g_points.data();
}

void RuntimeShadowQuery::SetSunAboveHorizon(float value) noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_sunAboveHorizon = std::clamp(SafeFloat(value, 1.0f), 0.0f, 1.0f);
}

float RuntimeShadowQuery::GetSunAboveHorizon() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_sunAboveHorizon;
}

void RuntimeShadowQuery::PublishResults(const Result* results, uint32_t count, uint64_t frameIndex) noexcept
{
	if (!results) return;

	std::lock_guard<std::mutex> lock(g_mutex);
	// 破棄済みフレームの結果。前 Scene の座標とシャドウマップで計算されたものなので捨てる。
	if (frameIndex < g_minAcceptFrameIndex) return;

	g_resultCount = (std::min)(count, kMaxPoints);
	for (uint32_t i = 0; i < g_resultCount; ++i)
	{
		g_results[i].sunVisibility = std::clamp(SafeFloat(results[i].sunVisibility, 1.0f), 0.0f, 1.0f);
		g_results[i].otherLightVisibility = std::clamp(SafeFloat(results[i].otherLightVisibility, 0.0f), 0.0f, 1.0f);
		// 値が壊れていた時は「情報が無い」側へ倒す。日向へは倒さない。
		g_results[i].sunShadowDataValid = std::clamp(SafeFloat(results[i].sunShadowDataValid, 0.0f), 0.0f, 1.0f);
		g_results[i].pad0 = 0.0f;
	}
	g_resultFrameIndex = frameIndex;
	g_hasResults = g_resultCount > 0;
}

bool RuntimeShadowQuery::TryGetResult(uint32_t index, Result& outResult) noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (!g_hasResults || index >= g_resultCount) return false;
	outResult = g_results[index];
	return true;
}

void RuntimeShadowQuery::InvalidateResults() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	g_hasResults = false;
	g_resultCount = 0;
	g_resultFrameIndex = 0;
	// 呼び出し元が AdvanceFrame の前後どちらでも安全側になるよう、
	// 現在フレームより後に投げた問い合わせだけを受け付ける。
	// 受け取れない間は TryGetResult が false を返し、呼び出し側の
	// 「結果が来ていない間は影として扱う」フォールバックへ倒れる。
	g_minAcceptFrameIndex = g_frameIndex + 1;
}

uint32_t RuntimeShadowQuery::GetResultLatencyFrames() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (!g_hasResults || g_frameIndex < g_resultFrameIndex) return 0;
	return static_cast<uint32_t>((std::min)(g_frameIndex - g_resultFrameIndex, static_cast<uint64_t>(1000)));
}

bool RuntimeShadowQuery::HasResults() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_hasResults;
}

void RuntimeShadowQuery::AdvanceFrame() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	++g_frameIndex;
}

uint64_t RuntimeShadowQuery::GetFrameIndex() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_frameIndex;
}
