#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include <windows.h>

class ENGINECORE_API FpsCounter
{
public:
	FpsCounter();

	bool Update(double dtSeconds);
	bool Tick();

	// シミュレーション・更新処理で使用するデルタ秒。
	// 起動直後や一時停止後の大きなジャンプを避けるため、クランプやウォームアップで安定化する。
	double GetDeltaSeconds() const { return m_deltaSeconds; }

	// QPC で計測した安定化前の生のデルタ秒。
	// Alt+Tab や長い停止などの不連続検出、テンポラル履歴のリセット判定に使う。
	double GetRawDeltaSeconds() const { return m_rawDeltaSeconds; }
	double GetInstantFps() const { return m_instantFps; }
	double GetAverageFps() const { return m_averageFps; }
	double GetSmoothFps()  const { return m_smoothFps; }
	double GetFrameTimeMs() const { return m_lastFrameMs; }

	void Reset();

	// タイミング基準だけをリセットし、重い初期化後の初回フレーム dt が大きくなりすぎるのを防ぐ。
	void ResetTiming();

	void SetSmoothBlend(double b) { m_smoothBlend = (b < 0.0 ? 0.0 : (b > 1.0 ? 1.0 : b)); }
	void SetAverageInterval(double seconds) { m_averageInterval = (seconds <= 0.01 ? 0.01 : seconds); }

private:
	double m_accumTime;
	int    m_frameCount;

	double m_averageFps;
	double m_smoothFps;
	double m_instantFps;
	double m_lastFrameMs;

	double m_deltaSeconds;
	double m_rawDeltaSeconds;
	int    m_warmupFramesLeft;

	LARGE_INTEGER m_prevCounter;
	LARGE_INTEGER m_freq;
	bool m_initialized;

	double m_smoothBlend = 0.9;
	double m_averageInterval = 1.0;

	double SmoothBlend() const { return m_smoothBlend; }

public:
	static FpsCounter& Instance();

};

#define DELTA_TIME (static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()))
