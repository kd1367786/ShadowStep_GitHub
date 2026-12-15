#include "FPSCounter.h"

namespace
{
	constexpr int kWarmupFrameCount = 2;
	constexpr double kMinimumDeltaSeconds = 1e-8;
	constexpr double kMaximumRawDeltaSeconds = 5.0;
	constexpr double kMaximumSimulationDeltaSeconds = 2.0 / 60.0;
	constexpr double kFixedFallbackDeltaSeconds = 1.0 / 60.0;
	constexpr double kLargePauseThresholdSeconds = 0.20;
	constexpr double kSnapTo60MinSeconds = 1.0 / 75.0;
	constexpr double kSnapTo60MaxSeconds = 1.0 / 45.0;
	constexpr double kMillisecondsPerSecond = 1000.0;
}

FpsCounter::FpsCounter()
	: m_accumTime(0.0)
	, m_frameCount(0)
	, m_averageFps(0.0)
	, m_smoothFps(0.0)
	, m_instantFps(0.0)
	, m_lastFrameMs(0.0)
	, m_deltaSeconds(0.0)
	, m_rawDeltaSeconds(0.0)
	, m_warmupFramesLeft(0)
	, m_initialized(false)
{
	if (QueryPerformanceFrequency(&m_freq) && QueryPerformanceCounter(&m_prevCounter))
		m_initialized = true;
}

void FpsCounter::Reset()
{
	m_accumTime = 0.0;
	m_frameCount = 0;
	m_averageFps = 0.0;
	m_smoothFps = 0.0;
	m_instantFps = 0.0;
	m_lastFrameMs = 0.0;
	m_deltaSeconds = 0.0;
	m_rawDeltaSeconds = 0.0;
	m_warmupFramesLeft = kWarmupFrameCount; // Reset直後の数フレームを安定させる。
	if (QueryPerformanceCounter(&m_prevCounter))
		m_initialized = true;
}

void FpsCounter::ResetTiming()
{
	m_deltaSeconds = 0.0;
	m_rawDeltaSeconds = 0.0;
	m_lastFrameMs = 0.0;
	m_warmupFramesLeft = kWarmupFrameCount; // 重い初期化直後の最初のフレームで巨大なdtが出るのを防ぐ。
	if (QueryPerformanceCounter(&m_prevCounter))
		m_initialized = true;
}

bool FpsCounter::Tick()
{
	if (!m_initialized)
	{
		if (!(QueryPerformanceFrequency(&m_freq) && QueryPerformanceCounter(&m_prevCounter)))
			return false;
		m_initialized = true;
	}
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	double dtRaw = double(now.QuadPart - m_prevCounter.QuadPart) / double(m_freq.QuadPart);
	m_prevCounter = now;

	if (dtRaw < kMinimumDeltaSeconds) dtRaw = kMinimumDeltaSeconds;
	if (dtRaw > kMaximumRawDeltaSeconds)  dtRaw = kMaximumRawDeltaSeconds; // 生dtが極端に大きくなりすぎないようにする。

	m_rawDeltaSeconds = dtRaw;

	// シミュレーション用 dt の安定化。
	// - 通常物理が1フレームで安全に消化できる2固定tick分までに制限する。
	// - 起動直後の数フレームと長い停止後の値を安定させる。
	double dtSim = dtRaw;
	if (dtSim < kMinimumDeltaSeconds) dtSim = kMinimumDeltaSeconds;
	if (dtSim > kMaximumSimulationDeltaSeconds)  dtSim = kMaximumSimulationDeltaSeconds;

	// ウォームアップとして、ResetTiming/Reset 直後の数フレームは安定した dt を使う。
	if (m_warmupFramesLeft > 0)
	{
		dtSim = kFixedFallbackDeltaSeconds;
		--m_warmupFramesLeft;
	}
	// 大きな停止後に巨大なシミュレーションステップが入らないようにし、アニメーションや物理のジャンプを防ぐ。
	else if (dtRaw > kLargePauseThresholdSeconds)
	{
		dtSim = kFixedFallbackDeltaSeconds;
	}
	else if (dtRaw >= kSnapTo60MinSeconds && dtRaw <= kSnapTo60MaxSeconds)
	{
		// 60fps固定運用では、OSスケジューラやPresent待ちの微小な揺れで
		// 16.6ms前後のdtが毎フレーム変わる。移動・当たり判定にそのまま渡すと、
		// 壁際や坂道で速度/接地判定が揺れるため、通常範囲は1/60へ固定する。
		dtSim = kFixedFallbackDeltaSeconds;
	}

	m_deltaSeconds = dtSim;

	// FPS表示とフレーム時間表示は実際の描画間隔を使う。
	// DELTA_TIMEだけを固定化し、fps低下そのものを隠さない。
	return Update(dtRaw);
}

bool FpsCounter::Update(double dtSeconds)
{
	if (dtSeconds <= 0.0) dtSeconds = kMinimumDeltaSeconds;

	m_instantFps = 1.0 / dtSeconds;
	m_lastFrameMs = dtSeconds * kMillisecondsPerSecond;

	if (m_smoothFps == 0.0)
		m_smoothFps = m_instantFps;
	else
		m_smoothFps = m_smoothFps * SmoothBlend() + m_instantFps * (1.0 - SmoothBlend());

	m_accumTime += dtSeconds;
	++m_frameCount;

	bool updated = false;
	if (m_accumTime >= m_averageInterval)
	{
		m_averageFps = m_frameCount / m_accumTime;
		m_accumTime = 0.0;
		m_frameCount = 0;
		updated = true;
	}
	return updated;
}

FpsCounter& FpsCounter::Instance()
{
	static FpsCounter instance;
	return instance;
}
