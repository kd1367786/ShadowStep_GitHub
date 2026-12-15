#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include <Windows.h>

class ENGINECORE_API FrameLimiter
{
public:
	explicit FrameLimiter(double targetFps = 60.0);
	~FrameLimiter();

	FrameLimiter(const FrameLimiter&) = delete;
	FrameLimiter& operator=(const FrameLimiter&) = delete;

	// targetFps <= 0.0 の場合はフレーム制限なしとして扱う。
	void SetTargetFps(double targetFps);
	double GetTargetFps() const { return m_targetFps; }
	double GetLastWaitMs() const { return m_lastWaitMs; }
	void Reset();
	double Wait();

private:
	LARGE_INTEGER m_freq{};
	double m_targetFps = 60.0;
	LONGLONG m_targetTicks = 0;
	LONGLONG m_next = 0;
	double m_lastWaitMs = 0.0;
	HANDLE m_waitableTimer = nullptr;
};
