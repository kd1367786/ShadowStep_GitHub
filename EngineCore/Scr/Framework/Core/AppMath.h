#pragma once

#include <DirectXMath.h>
#include <algorithm>
#include <cmath>

// アプリ側でも使う小さな数値補助。ヘッダー内 inline にして、描画・天候計算から共通利用する。
inline float AppSaturate(float v)
{
	return std::clamp(v, 0.0f, 1.0f);
}

inline float AppSmoothStep(float edge0, float edge1, float x)
{
	if (edge0 == edge1)
	{
		return x >= edge1 ? 1.0f : 0.0f;
	}

	const float t = AppSaturate((x - edge0) / (edge1 - edge0));
	return t * t * (3.0f - 2.0f * t);
}

inline float AppLerp(float a, float b, float t)
{
	return a + (b - a) * t;
}

inline DirectX::XMFLOAT3 AppLerp3(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float t)
{
	return DirectX::XMFLOAT3(
		AppLerp(a.x, b.x, t),
		AppLerp(a.y, b.y, t),
		AppLerp(a.z, b.z, t));
}

inline DirectX::XMFLOAT3 AppNeg3(const DirectX::XMFLOAT3& a)
{
	return DirectX::XMFLOAT3(-a.x, -a.y, -a.z);
}

inline DirectX::XMFLOAT3 AppNormalize3(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& fallback)
{
	const float lenSq = a.x * a.x + a.y * a.y + a.z * a.z;
	if (lenSq <= 1.0e-8f)
	{
		return fallback;
	}

	const float inv = 1.0f / std::sqrt(lenSq);
	return DirectX::XMFLOAT3(a.x * inv, a.y * inv, a.z * inv);
}

inline constexpr float kAppPi = 3.14159265358979323846f;
