#include "Framework/Core/FiniteMath.h"

#include "Framework/Graphics/RayTracing/DxrSceneRegistration.h"
#include "Framework/Graphics/Lighting/IblBaker.h"
#include "Framework/Graphics/Lighting/HdriLoader.h"

namespace FiniteMath
{
	namespace
	{
	bool IsFiniteFloat(float v)
	{
		return std::isfinite(v);
	}
	}

	bool IsFiniteFloat3(const DirectX::XMFLOAT3& v)
	{
		return IsFiniteFloat(v.x) && IsFiniteFloat(v.y) && IsFiniteFloat(v.z);
	}
	bool IsFiniteFloat4(const DirectX::XMFLOAT4& v)
	{
		return IsFiniteFloat(v.x) && IsFiniteFloat(v.y) && IsFiniteFloat(v.z) && IsFiniteFloat(v.w);
	}
	bool IsFiniteFloat4x4(const DirectX::XMFLOAT4X4& m)
	{
		const float* values = &m._11;
		for (int i = 0; i < 16; ++i)
		{
			if (!IsFiniteFloat(values[i])) return false;
		}
		return true;
	}
	bool IsFiniteMatrix(const DirectX::XMMATRIX& m)
	{
		DirectX::XMFLOAT4X4 stored{};
		DirectX::XMStoreFloat4x4(&stored, m);
		return IsFiniteFloat4x4(stored);
	}
	float SafeMaxScaleFromWorld(const DirectX::XMMATRIX& world)
	{
		using namespace DirectX;
		const XMVECTOR r0 = XMVectorSetW(world.r[0], 0.0f);
		const XMVECTOR r1 = XMVectorSetW(world.r[1], 0.0f);
		const XMVECTOR r2 = XMVectorSetW(world.r[2], 0.0f);
		const float sx = XMVectorGetX(XMVector3Length(r0));
		const float sy = XMVectorGetX(XMVector3Length(r1));
		const float sz = XMVectorGetX(XMVector3Length(r2));
		if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) return -1.0f;
		const float maxScale = (std::max)((std::max)(sx, sy), (std::max)(sz, 1.0e-4f));
		return std::clamp(maxScale, 1.0e-4f, 1000.0f);
	}
}
