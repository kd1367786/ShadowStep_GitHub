#include "Pch.h"
#include "Framework/Runtime/GamePauseState.h"

namespace
{
	std::atomic_bool g_stopPaused{ false };
	std::atomic_bool g_editorPlayPaused{ false };
	std::atomic_bool g_editorTimeOnly{ false };
	std::atomic_int g_timeFlowMode{ static_cast<int>(GamePauseState::TimeFlowMode::Normal) };
	std::atomic<float> g_fastForwardScale{ 2.0f };
	std::atomic_bool g_timeOfDayOverrideActive{ false };
	std::atomic_bool g_gameplayInputCaptured{ false };
	std::atomic_bool g_debugSunTimePaused{ false };
	std::atomic_bool g_timeControlInputAllowed{ true };
	std::atomic<float> g_timeOfDayManipulationRate{ 0.0f };
	// 通常時のTime of Day速度。Applicationが毎フレーム実際の設定値を publish するので、
	// ここは publish 前の1フレームだけ使われる初期値。既定の時間経過（現実と同じ 1/3600）に合わせる。
	std::atomic<float> g_timeOfDayBaseAutoRate{ 0.32f };
	std::atomic<float> g_timeOfDayHour{ 12.0f };
	// 時刻が流れた量の累計。付け替えでは変わらない（GetTimeOfDayElapsedHours を参照）。
	std::atomic<double> g_timeOfDayElapsedHours{ 0.0 };
	// シーンの時計の起点（SetSceneClockOrigin）。
	std::atomic<double> g_sceneClockOriginElapsed{ 0.0 };
	std::atomic<float> g_sceneClockOriginHour{ 0.0f };
	std::atomic_bool g_sceneClockOriginValid{ false };

	std::atomic<float> g_timeOfDayNightFactor{ 0.0f };
	std::atomic<float> g_timeOfDaySunHeight{ 1.0f };
	std::atomic_bool g_nightShadowTransitionValid{ false };
	std::atomic<float> g_nightShadowFadeStartSunHeight{ 0.0f };
	std::atomic_bool g_nightShadowPhaseActive{ false };
	std::atomic<float> g_nightShadowVisibility{ 1.0f };
}

void GamePauseState::SetStopPaused(bool paused) noexcept
{
	g_stopPaused.store(paused, std::memory_order_relaxed);
}

bool GamePauseState::IsStopPaused() noexcept
{
	return g_stopPaused.load(std::memory_order_relaxed);
}

void GamePauseState::SetEditorPlayPaused(bool paused) noexcept
{
	g_editorPlayPaused.store(paused, std::memory_order_relaxed);
}

bool GamePauseState::IsEditorPlayPaused() noexcept
{
	return g_editorPlayPaused.load(std::memory_order_relaxed);
}

void GamePauseState::SetEditorTimeOnly(bool enabled) noexcept
{
	g_editorTimeOnly.store(enabled, std::memory_order_relaxed);
}

bool GamePauseState::IsEditorTimeOnly() noexcept
{
	return g_editorTimeOnly.load(std::memory_order_relaxed);
}

void GamePauseState::SetTimeFlowMode(TimeFlowMode mode) noexcept
{
	const int value = std::clamp(static_cast<int>(mode),
		static_cast<int>(TimeFlowMode::Normal),
		static_cast<int>(TimeFlowMode::Rewind));
	g_timeFlowMode.store(value, std::memory_order_relaxed);
}

GamePauseState::TimeFlowMode GamePauseState::GetTimeFlowMode() noexcept
{
	const int value = std::clamp(g_timeFlowMode.load(std::memory_order_relaxed),
		static_cast<int>(TimeFlowMode::Normal),
		static_cast<int>(TimeFlowMode::Rewind));
	return static_cast<TimeFlowMode>(value);
}

void GamePauseState::SetFastForwardScale(float scale) noexcept
{
	if (!std::isfinite(scale)) scale = 2.0f;
	g_fastForwardScale.store(std::clamp(scale, 1.0f, 8.0f), std::memory_order_relaxed);
}

float GamePauseState::GetFastForwardScale() noexcept
{
	const float value = g_fastForwardScale.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, 1.0f, 8.0f) : 2.0f;
}

void GamePauseState::SetTimeOfDayOverrideActive(bool active) noexcept
{
	g_timeOfDayOverrideActive.store(active, std::memory_order_relaxed);
	if (!active)
	{
		g_timeOfDayManipulationRate.store(0.0f, std::memory_order_relaxed);
	}
}

bool GamePauseState::IsTimeOfDayOverrideActive() noexcept
{
	return g_timeOfDayOverrideActive.load(std::memory_order_relaxed);
}

void GamePauseState::SetGameplayInputCaptured(bool captured) noexcept
{
	g_gameplayInputCaptured.store(captured, std::memory_order_relaxed);
}

bool GamePauseState::IsGameplayInputCaptured() noexcept
{
	return g_gameplayInputCaptured.load(std::memory_order_relaxed);
}

bool GamePauseState::IsAnyGameplayInputCaptured() noexcept
{
	return IsGameplayInputCaptured();
}

void GamePauseState::SetDebugSunTimePaused(bool paused) noexcept
{
	g_debugSunTimePaused.store(paused, std::memory_order_relaxed);
}

bool GamePauseState::IsDebugSunTimePaused() noexcept
{
	return g_debugSunTimePaused.load(std::memory_order_relaxed);
}

void GamePauseState::SetTimeControlInputAllowed(bool allowed) noexcept
{
	g_timeControlInputAllowed.store(allowed, std::memory_order_relaxed);
	if (!allowed)
	{
		g_timeOfDayOverrideActive.store(false, std::memory_order_relaxed);
		g_timeOfDayManipulationRate.store(0.0f, std::memory_order_relaxed);
		g_timeFlowMode.store(static_cast<int>(TimeFlowMode::Normal), std::memory_order_relaxed);
	}
}

bool GamePauseState::IsTimeControlInputAllowed() noexcept
{
	return g_timeControlInputAllowed.load(std::memory_order_relaxed);
}

void GamePauseState::SetTimeOfDayManipulationRate(float hoursPerSecond) noexcept
{
	if (!std::isfinite(hoursPerSecond)) hoursPerSecond = 0.0f;
	g_timeOfDayManipulationRate.store(std::clamp(hoursPerSecond, -24.0f, 24.0f), std::memory_order_relaxed);
}

float GamePauseState::GetTimeOfDayManipulationRate() noexcept
{
	const float value = g_timeOfDayManipulationRate.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, -24.0f, 24.0f) : 0.0f;
}

void GamePauseState::SetTimeOfDayBaseAutoRate(float hoursPerSecond) noexcept
{
	if (!std::isfinite(hoursPerSecond)) hoursPerSecond = 0.50f;
	g_timeOfDayBaseAutoRate.store(std::clamp(hoursPerSecond, -24.0f, 24.0f), std::memory_order_relaxed);
}

float GamePauseState::GetTimeOfDayBaseAutoRate() noexcept
{
	const float value = g_timeOfDayBaseAutoRate.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, -24.0f, 24.0f) : 0.32f;
}

void GamePauseState::SetTimeOfDayHour(float hour) noexcept
{
	if (!std::isfinite(hour)) hour = 0.0f;
	hour = std::fmod(hour, 24.0f);
	if (hour < 0.0f) hour += 24.0f;
	const float previous = g_timeOfDayHour.exchange(hour, std::memory_order_relaxed);
	float jump = std::fabs(hour - previous);
	jump = (std::min)(jump, 24.0f - jump);
	if (jump > 0.1f)
	{
		char line[96];
		std::snprintf(line, sizeof(line), "clock set: %.3f -> %.3f", previous, hour);
		AppendTimeLog(line);
	}
}

void GamePauseState::AddTimeOfDayElapsedHours(double hours) noexcept
{
	if (!std::isfinite(hours)) return;
	double current = g_timeOfDayElapsedHours.load(std::memory_order_relaxed);
	while (!g_timeOfDayElapsedHours.compare_exchange_weak(current, current + hours, std::memory_order_relaxed))
	{
	}
}

double GamePauseState::GetTimeOfDayElapsedHours() noexcept
{
	return g_timeOfDayElapsedHours.load(std::memory_order_relaxed);
}

void GamePauseState::AppendTimeLog(const char* line) noexcept
{
	if (!line) return;
	try
	{
		static std::mutex s_mutex;
		static bool s_started = false;
		static const auto s_start = std::chrono::steady_clock::now();
		std::lock_guard<std::mutex> lock(s_mutex);
		std::error_code ec;
		std::filesystem::create_directories("AssetCache", ec);
		std::ofstream out("AssetCache/TimeOfDayLog.txt", s_started ? (std::ios::binary | std::ios::app) : (std::ios::binary | std::ios::trunc));
		if (!out) return;
		s_started = true;
		const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count();
		char head[32];
		std::snprintf(head, sizeof(head), "%9.3f  ", t);
		out << head << line << std::endl;
	}
	catch (...)
	{
		// 意図的に回復: タイムログ自身の書き出し失敗でLoggerを再帰的に呼ばない。
	}
}

void GamePauseState::SetSceneClockOrigin(float startHour) noexcept
{
	if (!std::isfinite(startHour)) startHour = 0.0f;
	startHour = std::fmod(startHour, 24.0f);
	if (startHour < 0.0f) startHour += 24.0f;
	g_sceneClockOriginHour.store(startHour, std::memory_order_relaxed);
	g_sceneClockOriginElapsed.store(g_timeOfDayElapsedHours.load(std::memory_order_relaxed), std::memory_order_relaxed);
	g_sceneClockOriginValid.store(true, std::memory_order_relaxed);
	char line[160];
	std::snprintf(line, sizeof(line), "scene clock origin: hour=%.3f elapsed=%.3f rate(base)=%.3f",
		startHour, g_timeOfDayElapsedHours.load(std::memory_order_relaxed), g_timeOfDayBaseAutoRate.load(std::memory_order_relaxed));
	AppendTimeLog(line);
}

double GamePauseState::GetHoursSinceSceneClockOrigin(bool* outValid) noexcept
{
	const bool valid = g_sceneClockOriginValid.load(std::memory_order_relaxed);
	if (outValid) *outValid = valid;
	if (!valid) return 0.0;

	const double flowed = g_timeOfDayElapsedHours.load(std::memory_order_relaxed)
		- g_sceneClockOriginElapsed.load(std::memory_order_relaxed);
	// 流れた量だけで求めた時刻と、今の時刻の差（エディタでの直接変更など）を ±12時間で足す。
	const double expectedHour = static_cast<double>(g_sceneClockOriginHour.load(std::memory_order_relaxed)) + flowed;
	double correction = std::fmod(static_cast<double>(GetTimeOfDayHour()) - expectedHour, 24.0);
	if (correction > 12.0) correction -= 24.0;
	else if (correction <= -12.0) correction += 24.0;
	return flowed + correction;
}

float GamePauseState::GetTimeOfDayHour() noexcept
{
	float hour = g_timeOfDayHour.load(std::memory_order_relaxed);
	if (!std::isfinite(hour)) hour = 0.0f;
	hour = std::fmod(hour, 24.0f);
	if (hour < 0.0f) hour += 24.0f;
	return hour;
}

void GamePauseState::SetTimeOfDayNightFactor(float factor) noexcept
{
	if (!std::isfinite(factor)) factor = 0.0f;
	g_timeOfDayNightFactor.store(std::clamp(factor, 0.0f, 1.0f), std::memory_order_relaxed);
}

float GamePauseState::GetTimeOfDayNightFactor() noexcept
{
	const float value = g_timeOfDayNightFactor.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
}

void GamePauseState::SetTimeOfDaySunHeight(float sunHeight) noexcept
{
	if (!std::isfinite(sunHeight)) sunHeight = 1.0f;
	g_timeOfDaySunHeight.store(std::clamp(sunHeight, -1.0f, 1.0f), std::memory_order_relaxed);
}

float GamePauseState::GetTimeOfDaySunHeight() noexcept
{
	const float value = g_timeOfDaySunHeight.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 1.0f;
}

void GamePauseState::SetNightShadowTransition(
	bool valid, float fadeStartSunHeight, bool nightPhaseActive, float shadowVisibility) noexcept
{
	if (!std::isfinite(fadeStartSunHeight)) fadeStartSunHeight = 0.0f;
	if (!std::isfinite(shadowVisibility)) shadowVisibility = 1.0f;

	// 値を先に公開し、validを最後に立てる。読み手がvalid=trueを見た時は
	// そのフレームの開始高度・可視率が揃っている。
	g_nightShadowFadeStartSunHeight.store(
		std::clamp(fadeStartSunHeight, -1.0f, 1.0f), std::memory_order_relaxed);
	g_nightShadowPhaseActive.store(valid && nightPhaseActive, std::memory_order_relaxed);
	g_nightShadowVisibility.store(
		valid ? std::clamp(shadowVisibility, 0.0f, 1.0f) : 1.0f, std::memory_order_relaxed);
	g_nightShadowTransitionValid.store(valid, std::memory_order_release);
}

void GamePauseState::ClearNightShadowTransition() noexcept
{
	g_nightShadowTransitionValid.store(false, std::memory_order_release);
	g_nightShadowFadeStartSunHeight.store(0.0f, std::memory_order_relaxed);
	g_nightShadowPhaseActive.store(false, std::memory_order_relaxed);
	g_nightShadowVisibility.store(1.0f, std::memory_order_relaxed);
}

bool GamePauseState::HasNightShadowTransition() noexcept
{
	return g_nightShadowTransitionValid.load(std::memory_order_acquire);
}

float GamePauseState::GetNightShadowFadeStartSunHeight() noexcept
{
	const float value = g_nightShadowFadeStartSunHeight.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
}

bool GamePauseState::IsNightShadowPhaseActive() noexcept
{
	return HasNightShadowTransition()
		&& g_nightShadowPhaseActive.load(std::memory_order_relaxed);
}

float GamePauseState::GetNightShadowVisibility() noexcept
{
	if (!HasNightShadowTransition()) return 1.0f;
	const float value = g_nightShadowVisibility.load(std::memory_order_relaxed);
	return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 1.0f;
}

float GamePauseState::ScaleGameplayDelta(float unscaledDeltaSeconds) noexcept
{
	if (!std::isfinite(unscaledDeltaSeconds) || unscaledDeltaSeconds <= 0.0f)
		return 0.0f;
	if (IsStopPaused() || IsEditorPlayPaused() || IsEditorTimeOnly()) return 0.0f;

	switch (GetTimeFlowMode())
	{
	case TimeFlowMode::Paused:
	case TimeFlowMode::Rewind:
		return 0.0f;
	case TimeFlowMode::FastForward:
		return unscaledDeltaSeconds * GetFastForwardScale();
	case TimeFlowMode::Normal:
	default:
		return unscaledDeltaSeconds;
	}
}

bool GamePauseState::IsTimePaused() noexcept
{
	return GetTimeFlowMode() == TimeFlowMode::Paused;
}

bool GamePauseState::IsTimeFastForwarding() noexcept
{
	return GetTimeFlowMode() == TimeFlowMode::FastForward;
}

bool GamePauseState::IsTimeRewinding() noexcept
{
	return GetTimeFlowMode() == TimeFlowMode::Rewind;
}

bool GamePauseState::IsGameplayStopped() noexcept
{
	return IsEditorPlayPaused() || IsEditorTimeOnly() || IsStopPaused() || IsTimePaused() || IsTimeRewinding();
}

void GamePauseState::ClearAllStops() noexcept
{
	g_stopPaused.store(false, std::memory_order_relaxed);
	g_editorPlayPaused.store(false, std::memory_order_relaxed);
	g_editorTimeOnly.store(false, std::memory_order_relaxed);
	g_timeFlowMode.store(static_cast<int>(TimeFlowMode::Normal), std::memory_order_relaxed);
	g_fastForwardScale.store(2.0f, std::memory_order_relaxed);
	g_timeOfDayOverrideActive.store(false, std::memory_order_relaxed);
	g_gameplayInputCaptured.store(false, std::memory_order_relaxed);
	g_timeControlInputAllowed.store(true, std::memory_order_relaxed);
	g_timeOfDayManipulationRate.store(0.0f, std::memory_order_relaxed);
	// 時計の時刻と通常の速度は「止める状態」ではなく、Application が毎フレーム公開している今の値。
	// ここで 12:00 / 0.32 に戻すと、F5 の開始から次に公開されるまでの間に初期化された物
	// （経過時間に依存する処理）が 12:00 を今の時刻として読み、シーンの開始時刻（例 9:00）との差の分だけ
	// 育った姿で始まっていた（リトライではここを通らないので食い違う）。
	ClearNightShadowTransition();
}
