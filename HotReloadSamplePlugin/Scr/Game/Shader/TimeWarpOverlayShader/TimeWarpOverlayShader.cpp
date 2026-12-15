#include "Pch.h"
#include "Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlayShader.h"

namespace HRShader
{
	bool TimeWarpOverlayShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadTimeWarpOverlay";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlay_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		return m_shader.Init(desc);
	}

	void TimeWarpOverlayShader::Draw(const Params& params)
	{
		if (!EnsureReady()) return;

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
		const float aspect = w / h;

		auto finite = [](float value, float fallback)
			{
				return std::isfinite(value) ? value : fallback;
			};

		FullscreenShader2D::DrawConstants cb{};
		cb.data0 = {
			std::clamp(finite(params.intensity, 0.0f), 0.0f, 1.0f),
			std::clamp(finite(params.flow, 0.0f), -1.0f, 1.0f),
			finite(params.time, 0.0f),
			std::clamp(finite(params.gauge, 1.0f), 0.0f, 1.0f)
		};
		cb.data1 = {
			std::clamp(finite(params.speed01, 0.0f), 0.0f, 1.0f),
			std::clamp(finite(params.flash, 0.0f), 0.0f, 1.0f),
			std::clamp(finite(params.vignetteStart, 0.52f), 0.02f, 0.95f),
			std::clamp(finite(params.vignetteWidth, 0.60f), 0.05f, 1.50f)
		};
		cb.data2 = {
			std::clamp(finite(params.ringDensity, 7.0f), 0.5f, 48.0f),
			std::clamp(finite(params.ringSpeed, 0.55f), 0.0f, 6.0f),
			std::clamp(finite(params.streakStrength, 0.85f), 0.0f, 3.0f),
			aspect
		};
		cb.data3 = {
			std::clamp(finite(params.clockOpacity, 0.55f), 0.0f, 1.0f),
			std::clamp(finite(params.clockScale, 1.0f), 0.30f, 2.50f),
			std::clamp(finite(params.grainStrength, 0.30f), 0.0f, 2.0f),
			std::clamp(finite(params.alphaScale, 1.0f), 0.0f, 2.0f)
		};
		cb.data4 = {
			std::clamp(finite(params.centerX, 0.5f), 0.0f, 1.0f),
			std::clamp(finite(params.centerY, 0.5f), 0.0f, 1.0f),
			std::clamp(finite(params.scanlineStrength, 0.65f), 0.0f, 2.0f),
			std::clamp(finite(params.swirlStrength, 0.70f), 0.0f, 3.0f)
		};
		cb.color0 = params.rewindEdgeColor;
		cb.color1 = params.rewindCoreColor;
		cb.color2 = params.forwardEdgeColor;
		cb.color3 = params.forwardCoreColor;
		cb.color4 = params.pauseColor;
		cb.color5 = params.flashColor;
		// 衝撃波の色のアルファは使っていないので、残りわずかの強さを載せる。
		cb.color5.w = std::clamp(finite(params.lowGauge, 0.0f), 0.0f, 1.0f);

		m_shader.Draw(cb);
		FullscreenShader2D::RestoreSpriteCompatibleState();
	}

	void TimeWarpOverlayShader::Term()
	{
		m_shader.Term();
	}
}
