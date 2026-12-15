#include "Pch.h"
#include "Scr/Game/Shader/PersonaBackdropShader/PersonaBackdropShader.h"

namespace HRShader
{
	bool PersonaBackdropShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadPersonaBackdrop";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/PersonaBackdropShader/PersonaBackdrop_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		return m_shader.Init(desc);
	}

	void PersonaBackdropShader::Draw(const Params& params)
	{
		if (!EnsureReady()) return;

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
		const float aspect = w / h;

		const float stripeAngleRad =
			DirectX::XMConvertToRadians(std::clamp(params.stripeAngleDegrees, -180.0f, 180.0f));

		FullscreenShader2D::DrawConstants cb{};
		cb.data0 = {
			std::isfinite(params.time) ? params.time : 0.0f,
			std::clamp(params.opacity, 0.0f, 1.0f),
			stripeAngleRad,
			std::clamp(params.stripeWidth, 0.01f, 2.0f)
		};
		cb.data1 = {
			std::clamp(params.stripeScrollSpeed, -4.0f, 4.0f),
			std::clamp(params.stripeSoftness, 0.001f, 0.49f),
			std::clamp(params.halftoneScale, 1.0f, 200.0f),
			std::clamp(params.halftoneStrength, 0.0f, 1.0f)
		};
		cb.data2 = {
			std::clamp(params.halftoneScrollSpeed, -4.0f, 4.0f),
			std::clamp(params.burstStrength, 0.0f, 1.0f),
			std::clamp(params.burstSpinSpeed, -4.0f, 4.0f),
			aspect
		};
		cb.data3 = {
			std::clamp(params.burstCenterX, -2.0f, 2.0f),
			std::clamp(params.burstCenterY, -2.0f, 2.0f),
			std::clamp(params.vignetteStrength, 0.0f, 1.0f),
			std::clamp(params.flashPulse, 0.0f, 1.0f)
		};
		cb.data4 = {
			std::clamp(params.selectionKick, 0.0f, 1.0f),
			std::clamp(params.rayCount, 1.0f, 64.0f),
			std::clamp(params.grainStrength, 0.0f, 0.5f),
			std::clamp(params.stripeStrength, 0.0f, 1.0f)
		};
		// 色の w はシェーダーで使わないため、窓の設定を詰める。DrawConstants の枠を増やさずに済む。
		cb.color0 = params.backColor;
		cb.color0.w = DirectX::XMConvertToRadians(std::clamp(params.windowAngleDegrees, -89.0f, 89.0f));
		cb.color1 = params.stripeColor;
		cb.color1.w = std::clamp(params.windowSoftness, 0.0005f, 0.2f);
		cb.color2 = params.halftoneColor;
		cb.color2.w = std::clamp(params.windowEdgeWidth, 0.0f, 0.2f);
		cb.color3 = params.accentColor;
		cb.color3.w = std::clamp(params.windowJag, 0.0f, 0.2f);
		cb.color4 = params.flashColor;
		cb.color4.w = std::clamp(params.windowTintStrength, 0.0f, 1.0f);
		// color5 は抜き穴と窓の位置。
		cb.color5 = {
			std::clamp(params.holeRadius, 0.0f, 2.0f),
			std::clamp(params.holeSoftness, 0.001f, 1.0f),
			std::clamp(params.windowHalfHeight, 0.0f, 2.0f),
			std::clamp(params.windowCenterY, -1.0f, 1.0f)
		};

		m_shader.Draw(cb);
		FullscreenShader2D::RestoreSpriteCompatibleState();
	}

	void PersonaBackdropShader::Term()
	{
		m_shader.Term();
	}
}
