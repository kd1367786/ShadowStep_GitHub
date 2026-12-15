#include "Pch.h"
#include "Framework/Core/FrameLimiter.h"

#pragma comment(lib, "winmm.lib")

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace
{
	constexpr double kDefaultTargetFps = 60.0;
	constexpr double kMinimumTargetFps = 1.0;
	constexpr double kMillisecondsPerSecond = 1000.0;
	constexpr double kHundredNanosecondsPerMillisecond = 10000.0;
	constexpr double kTimerWakeReserveMs = 0.35;
	constexpr double kWaitableTimerThresholdMs = 0.70;
	constexpr double kYieldThresholdMs = 0.10;
	constexpr LONGLONG kHitchResetFrameCount = 4;
	constexpr LONGLONG kLateResyncDivisor = 4;
	constexpr double kTargetFpsEpsilon = 0.001;
}

FrameLimiter::FrameLimiter(double targetFps)
	: m_targetFps(targetFps)
{
	// Sleep系へフォールバックした場合も粗い15.6msタイマーへ戻らないようにする。
	static bool s_timerResSet = []() { timeBeginPeriod(1); return true; }();
	(void)s_timerResSet;

	// Windows 10 1803+ では高精度waitable timerを優先する。
	// Sleep(1)中心の待機は、ブラウザ・ダウンロード・Visual StudioなどでCPUが競合した時に
	// 1ms以上余計に寝過ごしやすく、16.6ms付近のフレーム時間を大きく揺らしていた。
	m_waitableTimer = ::CreateWaitableTimerExW(
		nullptr,
		nullptr,
		CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
		TIMER_MODIFY_STATE | SYNCHRONIZE);
	if (!m_waitableTimer)
	{
		m_waitableTimer = ::CreateWaitableTimerW(nullptr, FALSE, nullptr);
	}

	QueryPerformanceFrequency(&m_freq);
	LARGE_INTEGER now{};
	QueryPerformanceCounter(&now);
	m_next = now.QuadPart;
	m_targetFps = -1.0;
	SetTargetFps(targetFps);
}

FrameLimiter::~FrameLimiter()
{
	if (m_waitableTimer)
	{
		::CancelWaitableTimer(m_waitableTimer);
		::CloseHandle(m_waitableTimer);
		m_waitableTimer = nullptr;
	}
}

void FrameLimiter::SetTargetFps(double targetFps)
{
	// 0以下は無制限。固定60に丸めると「Off」にしたつもりでも待ちが残るため、明示的に無効化する。
	if (targetFps <= 0.0)
	{
		if (m_targetFps != 0.0)
		{
			m_targetFps = 0.0;
			m_targetTicks = 0;
			Reset();
		}
		return;
	}

	if (targetFps < kMinimumTargetFps)
		targetFps = kDefaultTargetFps;

	const bool changed = (std::fabs(m_targetFps - targetFps) > kTargetFpsEpsilon);
	m_targetFps = targetFps;
	m_targetTicks = static_cast<LONGLONG>(static_cast<double>(m_freq.QuadPart) / m_targetFps);
	if (m_targetTicks <= 0)
	{
		m_targetTicks = 1;
	}

	if (changed)
	{
		Reset();
	}
}

void FrameLimiter::Reset()
{
	LARGE_INTEGER now{};
	QueryPerformanceCounter(&now);
	m_next = (m_targetTicks > 0) ? (now.QuadPart + m_targetTicks) : now.QuadPart;
	m_lastWaitMs = 0.0;
}

double FrameLimiter::Wait()
{
	m_lastWaitMs = 0.0;
	if (m_targetFps <= 0.0 || m_targetTicks <= 0)
	{
		Reset();
		return 0.0;
	}

	LARGE_INTEGER waitStart{};
	LARGE_INTEGER now{};
	QueryPerformanceCounter(&waitStart);
	QueryPerformanceCounter(&now);

	// 大きなカクつきの直後は、古い予定時刻を捨てて現在時刻へ合わせ直す。
	if (now.QuadPart > m_next + m_targetTicks * kHitchResetFrameCount)
	{
		m_next = now.QuadPart;
	}
	else if (now.QuadPart > m_next)
	{
		// 数ms寝過ごした時に「遅れを取り戻すための短いフレーム」を連発すると、
		// 平均FPSは60でも体感はガタつく。1/4フレーム以上の遅れはその場で位相を張り直す。
		const LONGLONG lateTicks = now.QuadPart - m_next;
		if (lateTicks > (m_targetTicks / kLateResyncDivisor))
		{
			m_next = now.QuadPart;
		}
	}

	while (now.QuadPart < m_next)
	{
		const LONGLONG remaining = m_next - now.QuadPart;
		const double ms = (static_cast<double>(remaining) * kMillisecondsPerSecond) / static_cast<double>(m_freq.QuadPart);

		// 長い残り時間は高精度waitable timerで待ち、最後の0.35msだけ短く詰める。
		// OSスケジューラが混雑している時のSleep(1)オーバーシュートを大幅に減らす。
		if (m_waitableTimer && ms > kWaitableTimerThresholdMs)
		{
			const double timerWaitMs = (std::max)(0.05, ms - kTimerWakeReserveMs);
			LARGE_INTEGER dueTime{};
			const LONGLONG relative100ns = (std::max<LONGLONG>)(
				1,
				static_cast<LONGLONG>(std::ceil(timerWaitMs * kHundredNanosecondsPerMillisecond)));
			dueTime.QuadPart = -relative100ns;

			if (::SetWaitableTimer(m_waitableTimer, &dueTime, 0, nullptr, nullptr, FALSE))
			{
				::WaitForSingleObject(m_waitableTimer, INFINITE);
			}
			else
			{
				::SwitchToThread();
			}
		}
		else if (ms > kYieldThresholdMs)
		{
			::SwitchToThread();
		}
		else
		{
			YieldProcessor();
		}

		QueryPerformanceCounter(&now);
	}

	m_next += m_targetTicks;

	LARGE_INTEGER waitEnd{};
	QueryPerformanceCounter(&waitEnd);
	m_lastWaitMs = (static_cast<double>(waitEnd.QuadPart - waitStart.QuadPart) * kMillisecondsPerSecond) / static_cast<double>(m_freq.QuadPart);
	return m_lastWaitMs;
}
