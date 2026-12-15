#include "Pch.h"
#include "Scr/Game/Shader/PersonaGhostFxShader/PersonaGhostFxShader.h"

namespace
{
	float Safe(float v, float lo, float hi, float fallback)
	{
		return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
	}

	DirectX::XMFLOAT4 Rgb(const DirectX::XMFLOAT4& c)
	{
		return DirectX::XMFLOAT4{ c.x, c.y, c.z, 0.0f };
	}

	// DrawConstantsEx は data0..4, color0..5, extra[0..11] の順に float4 が23個並ぶ（シェーダーの g_C[0..22]）。
	DirectX::XMFLOAT4& Slot(HRShader::FullscreenShader2D::DrawConstantsEx& ex, int index)
	{
		auto& b = ex.base;
		switch (index)
		{
		case 0: return b.data0;
		case 1: return b.data1;
		case 2: return b.data2;
		case 3: return b.data3;
		case 4: return b.data4;
		case 5: return b.color0;
		case 6: return b.color1;
		case 7: return b.color2;
		case 8: return b.color3;
		case 9: return b.color4;
		case 10: return b.color5;
		default: break;
		}
		return ex.extra[std::clamp(index - 11, 0, 11)];
	}
}

namespace HRShader
{
	bool PersonaGhostFxShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadPersonaGhostFx";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/PersonaGhostFxShader/PersonaGhostFx_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.useTexture = true;
		desc.extendedConstants = true;
		// 粒と軌跡で、1フレームに2回描く。
		desc.maxDrawsPerFrame = 2;
		return m_shader.Init(desc);
	}

	void PersonaGhostFxShader::Draw(const Params& params, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE dummySrv)
	{
		if (!srvHeap || dummySrv.ptr == 0) return;
		if (params.count <= 0) return;
		if (!EnsureReady()) return;

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));

		FullscreenShader2D::DrawConstantsEx ex{};
		Slot(ex, 0) = { std::isfinite(params.time) ? params.time : 0.0f, Safe(params.opacity, 0.0f, 1.0f, 1.0f), w / h, 0.0f };
		Slot(ex, 1) = { Safe(params.center.x, -4.0f, 4.0f, 0.0f), Safe(params.center.y, -4.0f, 4.0f, 0.0f), Safe(params.height, 0.01f, 8.0f, 0.46f), 0.0f };
		Slot(ex, 2) = Rgb(params.wispColor);
		Slot(ex, 3) = Rgb(params.sparkleColor);
		Slot(ex, 4) = Rgb(params.inkColor);

		const int count = (std::min)(params.count, kMaxParticles);
		for (int i = 0; i < kMaxParticles; ++i)
		{
			DirectX::XMFLOAT4& s = Slot(ex, 5 + i);
			if (i >= count)
			{
				s = { 0.0f, 0.0f, 0.0f, 0.0f };
				continue;
			}
			const Particle& p = params.particles[static_cast<size_t>(i)];
			const float alpha = Safe(p.alpha, 0.0f, 1.0f, 0.0f);
			const float type = static_cast<float>(std::clamp(static_cast<int>(p.type), 0, 8));
			// 色違いは 10 の位に入れる（シェーダーが type と分ける）。
			const float variant = static_cast<float>(std::clamp(static_cast<int>(Safe(p.seed, 0.0f, 1.0f, 0.0f) * 8.0f), 0, 7));
			s = { Safe(p.position.x, -4.0f, 4.0f, 0.0f), Safe(p.position.y, -4.0f, 4.0f, 0.0f),
				alpha > 0.001f ? Safe(p.size, 0.0f, 1.0f, 0.0f) : 0.0f, type + variant * 10.0f + alpha * 0.99f };
		}

		m_shader.DrawWithTexture(ex, srvHeap, dummySrv);
		ShaderManager::Instance().Sprite2D().Rebind();
	}

	void PersonaGhostFxShader::DrawTrail(const TrailParams& params, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE dummySrv)
	{
		if (!srvHeap || dummySrv.ptr == 0) return;
		if (params.trailCount <= 0) return;
		if (!EnsureReady()) return;

		const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));

		FullscreenShader2D::DrawConstantsEx ex{};
		Slot(ex, 0) = { std::isfinite(params.time) ? params.time : 0.0f, Safe(params.opacity, 0.0f, 1.0f, 1.0f), w / h, 1.0f };
		Slot(ex, 1) = Rgb(params.trailColor);

		const int count = (std::min)(params.trailCount, kMaxTrail);
		for (int i = 0; i < kMaxTrail; ++i)
		{
			DirectX::XMFLOAT4& s = Slot(ex, 5 + i);
			if (i >= count)
			{
				s = { 0.0f, 0.0f, 0.0f, 0.0f };
				continue;
			}
			const TrailPoint& p = params.trail[static_cast<size_t>(i)];
			s = { Safe(p.position.x, -4.0f, 4.0f, 0.0f), Safe(p.position.y, -4.0f, 4.0f, 0.0f),
				Safe(p.age, 0.0f, 1.0f, 1.0f), (p.connect && i > 0) ? 2.0f : 1.0f };
		}

		m_shader.DrawWithTexture(ex, srvHeap, dummySrv);
		ShaderManager::Instance().Sprite2D().Rebind();
	}

	void PersonaGhostFxShader::Term()
	{
		m_shader.Term();
	}
}
