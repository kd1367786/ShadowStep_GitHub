#pragma once
#include <windows.h>

// 高分解能タイマー。フレーム内の CPU 区間計測に使う。
namespace CpuTimer
{
	// 現在時刻 (ms)。
	inline double NowMs()
	{
		static LARGE_INTEGER freq = []()
			{
				LARGE_INTEGER f{};
				QueryPerformanceFrequency(&f);
				return f;
			}();

		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);
		return (static_cast<double>(now.QuadPart) * 1000.0) / static_cast<double>(freq.QuadPart);
	}
}
