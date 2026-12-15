#include "Pch.h"
#include "Framework/Graphics/Upscaling/TemporalJitter.h"

#include <FidelityFX/host/ffx_fsr3upscaler.h>

namespace
{
	float Halton(uint32_t index, uint32_t base)
	{
		float result = 0.0f;
		float fraction = 1.0f;
		while (index > 0u)
		{
			fraction /= static_cast<float>(base);
			result += fraction * static_cast<float>(index % base);
			index /= base;
		}
		return result;
	}
}

namespace TemporalJitter
{
	DirectX::XMFLOAT2 CalcFsr3JitterPixels(uint32_t jitterIndex, uint32_t renderWidth, uint32_t displayWidth)
	{
		if (renderWidth > 0 && displayWidth > 0)
		{
			const int32_t phaseCount = ffxFsr3UpscalerGetJitterPhaseCount(
				static_cast<int32_t>(renderWidth),
				static_cast<int32_t>(displayWidth));

			float x = 0.0f;
			float y = 0.0f;
			ffxFsr3UpscalerGetJitterOffset(&x, &y, static_cast<int32_t>(jitterIndex), phaseCount);
			return DirectX::XMFLOAT2(x, y);
		}

		return DirectX::XMFLOAT2(0.0f, 0.0f);
	}

	uint32_t GetTaaJitterPhaseCount()
	{
		return 8u;
	}

	DirectX::XMFLOAT2 CalcTaaJitterPixels(uint32_t jitterIndex)
	{
		const uint32_t sampleIndex = (jitterIndex % GetTaaJitterPhaseCount()) + 1u;
		return DirectX::XMFLOAT2(
			Halton(sampleIndex, 2u) - 0.5f,
			Halton(sampleIndex, 3u) - 0.5f);
	}

	DirectX::SimpleMath::Matrix ApplyToProjection(
		const DirectX::SimpleMath::Matrix& projection,
		const DirectX::XMFLOAT2& jitterPixels,
		uint32_t renderWidth,
		uint32_t renderHeight)
	{
		if (renderWidth == 0 || renderHeight == 0) return projection;

		DirectX::SimpleMath::Matrix result = projection;
		const float ndcX = (2.0f * jitterPixels.x) / static_cast<float>(renderWidth);
		const float ndcY = (-2.0f * jitterPixels.y) / static_cast<float>(renderHeight);
		result._31 += ndcX;
		result._32 += ndcY;
		return result;
	}
}
