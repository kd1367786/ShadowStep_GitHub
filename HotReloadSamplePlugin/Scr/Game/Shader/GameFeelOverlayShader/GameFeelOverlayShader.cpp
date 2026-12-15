#include "Pch.h"
#include "Scr/Game/Shader/GameFeelOverlayShader/GameFeelOverlayShader.h"

namespace HRShader
{
	bool GameFeelOverlayShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadGameFeelOverlay";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/GameFeelOverlayShader/GameFeelOverlay_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		return m_shader.Init(desc);
	}

	void GameFeelOverlayShader::Draw(const Params& params)
	{
		auto finite01 = [](float value)
			{
				return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
			};

		const float flash = finite01(params.flash);
		const float edge = finite01(params.edge);
		const float danger = finite01(params.danger);
		const float letterbox = finite01(params.letterbox);
		if (flash + edge + danger + letterbox <= 0.002f) return;

		if (!EnsureReady()) return;

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));

		FullscreenShader2D::DrawConstants cb{};
		cb.data0 = { flash, edge, danger, letterbox };
		cb.data1 = {
			std::isfinite(params.letterboxHeight) ? std::clamp(params.letterboxHeight, 0.0f, 0.35f) : 0.11f,
			std::isfinite(params.time) ? params.time : 0.0f,
			w / h,
			0.0f
		};
		cb.color0 = params.flashColor;
		cb.color1 = params.edgeColor;
		cb.color2 = params.dangerColor;

		m_shader.Draw(cb);
		FullscreenShader2D::RestoreSpriteCompatibleState();
	}

	void GameFeelOverlayShader::Term()
	{
		m_shader.Term();
	}
}
