#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <DirectXMath.h>
#include <SimpleMath.h>
#include <cstdint>

namespace TemporalJitter
{
	ENGINECORE_API DirectX::XMFLOAT2 CalcFsr3JitterPixels(uint32_t jitterIndex, uint32_t renderWidth, uint32_t displayWidth);
	// Native-resolution TAA also needs sub-pixel projection jitter. Without it, temporal accumulation
	// only denoises the same sample positions and cannot stabilize thin silhouettes or distant detail.
	ENGINECORE_API uint32_t GetTaaJitterPhaseCount();
	ENGINECORE_API DirectX::XMFLOAT2 CalcTaaJitterPixels(uint32_t jitterIndex);
	ENGINECORE_API DirectX::SimpleMath::Matrix ApplyToProjection(
		const DirectX::SimpleMath::Matrix& projection,
		const DirectX::XMFLOAT2& jitterPixels,
		uint32_t renderWidth,
		uint32_t renderHeight);
}
