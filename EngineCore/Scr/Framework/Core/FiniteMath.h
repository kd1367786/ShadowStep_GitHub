#pragma once

// NaN/Infを含む値の検出と、ワールド行列からの安全なスケール取得。

#include <DirectXMath.h>

namespace FiniteMath
{

	bool IsFiniteFloat3(const DirectX::XMFLOAT3& v);


	bool IsFiniteFloat4(const DirectX::XMFLOAT4& v);


	bool IsFiniteFloat4x4(const DirectX::XMFLOAT4X4& m);


	bool IsFiniteMatrix(const DirectX::XMMATRIX& m);


	float SafeMaxScaleFromWorld(const DirectX::XMMATRIX& world);

}
