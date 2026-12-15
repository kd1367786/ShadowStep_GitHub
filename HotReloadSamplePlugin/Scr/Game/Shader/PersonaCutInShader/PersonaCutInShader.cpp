#include "Pch.h"
#include "Scr/Game/Shader/PersonaCutInShader/PersonaCutInShader.h"

namespace HRShader
{
	bool PersonaCutInShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadPersonaCutIn";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/PersonaCutInShader/PersonaCutIn_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.useTexture = true;
		desc.extendedConstants = true;
		return m_shader.Init(desc);
	}

	void PersonaCutInShader::Draw(const Params& params, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE capture)
	{
		if (!srvHeap || capture.ptr == 0) return;
		if (!EnsureReady()) return;

		auto f = [](float v, float lo, float hi, float fallback)
		{
			return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
		};
		auto rad = [&](float deg, float fallback)
		{
			return DirectX::XMConvertToRadians(f(deg, -180.0f, 180.0f, fallback));
		};
		auto rgbw = [](const DirectX::XMFLOAT4& c, float w)
		{
			return DirectX::XMFLOAT4{ c.x, c.y, c.z, w };
		};

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));

		FullscreenShader2D::DrawConstantsEx ex{};
		FullscreenShader2D::DrawConstants& cb = ex.base;
		cb.data0 = { std::isfinite(params.time) ? params.time : 0.0f, f(params.opacity, 0.0f, 1.0f, 1.0f), w / h, params.hasGhost ? 1.0f : 0.0f };
		cb.data1 = { f(params.ghostCenter.x, -4.0f, 4.0f, 0.0f), f(params.ghostCenter.y, -4.0f, 4.0f, 0.0f), f(params.ghostHeight, 0.01f, 8.0f, 0.78f), rad(params.ghostRotationDegrees, 0.0f) };
		cb.data2 = { f(params.echoCenter.x, -6.0f, 6.0f, 0.0f), f(params.echoCenter.y, -6.0f, 6.0f, 0.0f), f(params.echoHeight, 0.01f, 12.0f, 2.0f), rad(params.echoRotationDegrees, 0.0f) };
		cb.data3 = { f(params.windowEdgeWidth, 0.0f, 0.2f, 0.012f), f(params.windowJag, 0.0f, 0.2f, 0.0f), f(params.calmStart, -1.0f, 1.0f, 0.10f), f(params.plateStrength, 0.0f, 1.0f, 1.0f) };
		cb.data4 = { f(params.sunPosition.x, -6.0f, 6.0f, -1.25f), f(params.sunPosition.y, -6.0f, 6.0f, 0.28f), rad(params.beamHalfAngleDegrees, 10.0f), f(params.beamStrength, 0.0f, 1.0f, 0.24f) };

		cb.color0 = rgbw(params.plateColor, 0.0f);
		cb.color1 = rgbw(params.inkColor, f(params.inkThreshold, 0.0f, 1.0f, 0.16f));
		cb.color2 = rgbw(params.darkColor, f(params.darkThreshold, 0.0f, 1.0f, 0.48f));
		cb.color3 = rgbw(params.midColor, f(params.lightThreshold, 0.0f, 1.0f, 0.74f));
		cb.color4 = rgbw(params.lightColor, f(params.outlineWidth, 0.0f, 0.1f, 0.009f));
		cb.color5 = rgbw(params.outlineColor, f(params.rimWidth, 0.0f, 0.1f, 0.010f));

		ex.extra[0] = rgbw(params.accentColor, f(params.dropStrength, 0.0f, 1.0f, 1.0f));
		ex.extra[1] = { f(params.dropOffset.x, -0.5f, 0.5f, 0.02f), f(params.dropOffset.y, -0.5f, 0.5f, -0.01f), f(params.kick, 0.0f, 1.0f, 0.0f), params.kickDirection < 0.0f ? -1.0f : 1.0f };
		ex.extra[2] = rgbw(params.beamColor, f(params.flash, 0.0f, 1.0f, 0.0f));
		ex.extra[3] = rgbw(params.echoColor, f(params.echoStrength, 0.0f, 1.0f, 0.8f));
		ex.extra[4] = { f(params.windowHalfHeight, 0.0f, 2.0f, 0.0f), f(params.windowCenterY, -1.0f, 1.0f, 0.0f), DirectX::XMConvertToRadians(f(params.windowAngleDegrees, -89.0f, 89.0f, -6.0f)), f(params.windowBeamKeep, 0.0f, 1.0f, 0.35f) };
		ex.extra[5] = rgbw(params.rimColor, f(params.halftoneScale, 4.0f, 600.0f, 150.0f));
		ex.extra[6] = { f(params.beamSlats, 0.0f, 2.0f, 1.0f), f(params.echoWindowKeep, 0.0f, 1.0f, 0.22f), f(params.trailStrength, 0.0f, 1.0f, 0.65f), f(params.fresnelRim, 0.0f, 1.0f, 0.6f) };
		ex.extra[7] = { f(params.calmEnd, -1.0f, 1.0f, 0.22f), f(params.plateTop, -1.0f, 2.0f, 0.392f), f(params.plateLineWidth, 0.0f, 0.05f, 0.0035f), 0.0f };

		ex.extra[8] = { f(params.floodOrigin.x, -4.0f, 4.0f, 0.0f), f(params.floodOrigin.y, -4.0f, 4.0f, 0.0f), f(params.floodRadius, 0.0f, 8.0f, 0.0f), 0.0f };
		ex.extra[9] = rgbw(params.floodColor, std::isfinite(params.ripple) ? (std::min)(params.ripple, 1.0f) : -1.0f);
		ex.extra[10] = { f(params.poolRadiusX, 0.0f, 4.0f, 0.0f), f(params.poolRadiusY, 0.0f, 4.0f, 0.0f), params.clipAtPool ? 1.0f : 0.0f, 0.0f };
		ex.extra[11] = { f(params.squashX, 0.3f, 3.0f, 1.0f), f(params.squashY, 0.3f, 3.0f, 1.0f), f(params.hover, 0.0f, 1.0f, 0.0f), 0.0f };

		m_shader.DrawWithTexture(ex, srvHeap, capture);
		// 後に続く水晶・スプライトのため、エンジン本来のスプライト用PSOへ戻す。
		ShaderManager::Instance().Sprite2D().Rebind();
	}

	void PersonaCutInShader::Term()
	{
		m_shader.Term();
	}
}
