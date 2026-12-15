#pragma once

#include <algorithm>
#include <cmath>

// 補間カーブの共通実装。
// 通常版は元の std::clamp と同じ NaN 挙動を維持し、Finite版は非有限値を 0 にします。
// 意味が異なる2種類を一緒にしないことで、演出や入力の境界条件を変更しません。
namespace EngineMath
{
	inline float Clamp01(float value)
	{
		return std::clamp(value, 0.0f, 1.0f);
	}

	inline float Clamp01Finite(float value)
	{
		return std::isfinite(value) ? Clamp01(value) : 0.0f;
	}

	inline float SmoothStep01(float t)
	{
		t = Clamp01(t);
		return t * t * (3.0f - 2.0f * t);
	}

	inline float SmoothStep01Finite(float t)
	{
		t = Clamp01Finite(t);
		return t * t * (3.0f - 2.0f * t);
	}

	inline float SmootherStep01Finite(float t)
	{
		t = Clamp01Finite(t);
		return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
	}

	inline float EaseOutCubic01(float t)
	{
		t = Clamp01(t);
		const float u = 1.0f - t;
		return 1.0f - u * u * u;
	}

	inline float EaseOutCubic01Finite(float t)
	{
		t = Clamp01Finite(t);
		const float u = 1.0f - t;
		return 1.0f - u * u * u;
	}

	inline float EaseOutBack01Finite(float t)
	{
		t = Clamp01Finite(t);
		const float c1 = 1.70158f;
		const float c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}
}
