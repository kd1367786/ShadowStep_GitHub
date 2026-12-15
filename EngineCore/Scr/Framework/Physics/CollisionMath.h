#pragma once

#include <DirectXMath.h>
#include <algorithm>
#include <cmath>

namespace Physics
{

	struct Aabb
	{
		DirectX::XMFLOAT3 min{ 0, 0, 0 };
		DirectX::XMFLOAT3 max{ 0, 0, 0 };
	};

	inline float Dot(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	inline DirectX::XMFLOAT3 Sub(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		return DirectX::XMFLOAT3(a.x - b.x, a.y - b.y, a.z - b.z);
	}

	inline float LengthSq(const DirectX::XMFLOAT3& v)
	{
		return Dot(v, v);
	}

	inline float Clamp(float v, float lo, float hi)
	{
		return (v < lo) ? lo : ((v > hi) ? hi : v);
	}

	inline DirectX::XMFLOAT3 ClampPointToAabb(const DirectX::XMFLOAT3& p, const Aabb& aabb)
	{
		return DirectX::XMFLOAT3(
			Clamp(p.x, aabb.min.x, aabb.max.x),
			Clamp(p.y, aabb.min.y, aabb.max.y),
			Clamp(p.z, aabb.min.z, aabb.max.z)
		);
	}

	inline bool TestAabbAabb(const Aabb& a, const Aabb& b)
	{
		return (a.min.x <= b.max.x && a.max.x >= b.min.x) &&
			(a.min.y <= b.max.y && a.max.y >= b.min.y) &&
			(a.min.z <= b.max.z && a.max.z >= b.min.z);
	}

	inline bool TestSphereAabb(const DirectX::XMFLOAT3& center, float radius, const Aabb& aabb)
	{
		const DirectX::XMFLOAT3 c = ClampPointToAabb(center, aabb);
		const DirectX::XMFLOAT3 d = Sub(center, c);
		return LengthSq(d) <= radius * radius;
	}

	inline bool RaySphere(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& dirNorm, float maxDist,
		const DirectX::XMFLOAT3& center, float radius, float* outT = nullptr)
	{
		const DirectX::XMFLOAT3 m = Sub(origin, center);
		const float b = Dot(m, dirNorm);
		const float c = Dot(m, m) - radius * radius;

		if (c > 0.0f && b > 0.0f) return false;

		const float discr = b * b - c;
		if (discr < 0.0f) return false;

		float t = -b - std::sqrt(discr);
		if (t < 0.0f) t = 0.0f;

		if (t > maxDist) return false;
		if (outT) *outT = t;
		return true;
	}

	inline bool RayAabb(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& dir, float maxDist,
		const Aabb& aabb, float* outT = nullptr)
	{
		float tmin = 0.0f;
		float tmax = maxDist;

		const float o[3] = { origin.x, origin.y, origin.z };
		const float d[3] = { dir.x,    dir.y,    dir.z };
		const float mn[3] = { aabb.min.x, aabb.min.y, aabb.min.z };
		const float mx[3] = { aabb.max.x, aabb.max.y, aabb.max.z };

		for (int i = 0; i < 3; ++i)
		{
			if (std::abs(d[i]) < 1e-8f)
			{
				if (o[i] < mn[i] || o[i] > mx[i]) return false;
			}
			else
			{
				const float inv = 1.0f / d[i];
				float t1 = (mn[i] - o[i]) * inv;
				float t2 = (mx[i] - o[i]) * inv;
				if (t1 > t2) std::swap(t1, t2);
				tmin = (t1 > tmin) ? t1 : tmin;
				tmax = (t2 < tmax) ? t2 : tmax;
				if (tmin > tmax) return false;
			}
		}

		if (outT) *outT = tmin;
		return true;
	}
}
