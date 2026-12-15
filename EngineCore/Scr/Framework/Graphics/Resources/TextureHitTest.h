#pragma once

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Framework/Graphics/Resources/Texture.h"

// テクスチャのアルファで当たり判定する（2D 描画のクリック判定など）。エディタ専用ではないため Framework に置く。
namespace TextureHitTest
{
	inline bool HitTest(
		const Texture& texture,
		DirectX::FXMMATRIX world,
		const DirectX::XMFLOAT4* rect,
		const DirectX::XMFLOAT2& gamePoint,
		uint8_t alphaThreshold = 8)
	{
		uint32_t textureWidth = 0;
		uint32_t textureHeight = 0;
		texture.GetSize(textureWidth, textureHeight);
		if (textureWidth == 0 || textureHeight == 0) return false;

		DirectX::XMFLOAT4X4 m{};
		DirectX::XMStoreFloat4x4(&m, world);

		// SpriteShader is a 2D row-vector affine transform. Do a 2x2 inverse so
		// z-scale == 0 (used by several existing GameObjects) remains pickable.
		const float determinant = m._11 * m._22 - m._12 * m._21;
		if (!std::isfinite(determinant) || std::fabs(determinant) < 1.0e-10f) return false;

		const float dx = gamePoint.x - m._41;
		const float dy = gamePoint.y - m._42;
		const float localX = (dx * m._22 - dy * m._21) / determinant;
		const float localY = (-dx * m._12 + dy * m._11) / determinant;
		if (!std::isfinite(localX) || !std::isfinite(localY)) return false;

		float centerX = 0.0f;
		float centerY = 0.0f;
		float width = static_cast<float>(textureWidth);
		float height = static_cast<float>(textureHeight);
		if (rect)
		{
			centerX = rect->x;
			centerY = rect->y;
			if (rect->z > 0.0f) width = rect->z;
			if (rect->w > 0.0f) height = rect->w;
		}
		if (width <= 0.0f || height <= 0.0f) return false;

		const float left = centerX - width * 0.5f;
		const float right = centerX + width * 0.5f;
		const float top = centerY + height * 0.5f;
		const float bottom = centerY - height * 0.5f;
		if (localX < left || localX > right || localY < bottom || localY > top) return false;

		const float u = std::clamp((localX - left) / width, 0.0f, 1.0f);
		const float v = std::clamp((top - localY) / height, 0.0f, 1.0f);
		return texture.IsAlphaVisible(u, v, alphaThreshold);
	}
}
