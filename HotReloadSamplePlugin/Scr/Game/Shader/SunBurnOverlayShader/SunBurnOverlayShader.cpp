#include "Pch.h"
#include "Scr/Game/Shader/SunBurnOverlayShader/SunBurnOverlayShader.h"

namespace HRShader
{
	bool SunBurnOverlayShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadSunBurnOverlay";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/SunBurnOverlayShader/SunBurnOverlay_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		return m_shader.Init(desc);
	}

	void SunBurnOverlayShader::Draw(const Params& params)
	{
		if (!EnsureReady()) return;

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
		const float aspect = w / h;
		const float hazardBlend = std::clamp(params.hazardBlend, 0.0f, 1.0f);

		FullscreenShader2D::DrawConstants cb{};
		cb.data0 = {
			std::clamp(params.intensity, 0.0f, 1.0f),
			std::clamp(params.gauge, 0.0f, 1.0f),
			std::isfinite(params.time) ? params.time : 0.0f,
			std::clamp(params.edgeWidth, 0.02f, 0.95f)
		};
		cb.data1 = {
			std::clamp(params.centerClear, 0.0f, 0.95f),
			std::clamp(params.noiseScale, 1.0f, 160.0f),
			std::clamp(params.flickerSpeed, 0.0f, 80.0f),
			std::clamp(params.crackStrength, 0.0f, 3.0f)
		};
		cb.data2 = {
			std::clamp(params.heatStrength, 0.0f, 3.0f),
			std::clamp(params.pulseStrength, 0.0f, 3.0f),
			std::clamp(params.alphaScale, 0.0f, 3.0f),
			aspect
		};
		cb.data3 = {
			std::clamp(params.nightWarningProgress, 0.0f, 1.0f),
			std::clamp(params.nightDangerProgress, 0.0f, 1.0f),
			std::clamp(params.nightState, 0.0f, 2.0f),
			std::clamp(params.nightIndicatorOpacity, 0.0f, 1.0f)
		};
		cb.data4 = {
			std::clamp(params.nightIndicatorScale, 0.50f, 2.0f),
			std::clamp(params.nightIndicatorY, 0.04f, 0.35f),
			std::clamp(params.combinedHazard, 0.0f, 1.0f),
			hazardBlend
		};
		cb.color0 = params.burnColor;
		cb.color1 = params.coreColor;
		cb.color2 = params.darkColor;
		cb.color3 = params.nightEdgeColor;
		cb.color4 = params.nightCoreColor;
		cb.color5 = params.nightDarkColor;

		m_shader.Draw(cb);
		FullscreenShader2D::RestoreSpriteCompatibleState();
	}

	void SunBurnOverlayShader::Term()
	{
		m_shader.Term();
	}
}
