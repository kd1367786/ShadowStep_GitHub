#include "Pch.h"
#include "Scr/Common/Shader/CurvedUiSurface/CurvedUiSurface.h"

#include "Framework/Graphics/Device/Sprite2DPassTarget.h"

using Microsoft::WRL::ComPtr;

namespace HRShader
{
	CurvedUiSurface::~CurvedUiSurface()
	{
		Term();
	}

	void CurvedUiSurface::Term()
	{
		// 描画中のフレームがまだ参照しているので、GPU が使い終わってから解放する。
		// シーン切り替えでSystemごと破棄された直後にその場で解放すると、GPU がハングする。
		m_warp.Term();
		if (m_srvHeap)
		{
			auto heap = std::make_shared<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>>(std::move(m_srvHeap));
			auto& device = Dx12Device::Instance();
			if (device.GetDevice()) device.DeferSharedRelease(std::move(heap), Dx12Device::GetFrameCount() + 1);
		}
		m_srvHeap.Reset();
		m_srvGpu = {};
		m_rt.TermDeferred();
		m_ready = false;
		m_active = false;
		m_width = 0;
		m_height = 0;
	}

	bool CurvedUiSurface::CreateSrv()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev)
		{
			m_lastError = "Dx12Device is not ready";
			return false;
		}

		D3D12_DESCRIPTOR_HEAP_DESC desc{};
		desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		desc.NumDescriptors = 1;
		desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		if (FAILED(dev->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_srvHeap))))
		{
			m_lastError = "Create SRV heap failed";
			return false;
		}

		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.Format = m_rt.GetFormat();
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Texture2D.MipLevels = 1;
		dev->CreateShaderResourceView(m_rt.GetResource(), &srv,
			m_srvHeap->GetCPUDescriptorHandleForHeapStart());

		m_srvGpu = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
		return true;
	}

	bool CurvedUiSurface::EnsureReady(uint32_t width, uint32_t height)
	{
		if (width == 0 || height == 0) return false;
		if (m_ready && width == m_width && height == m_height) return true;

		Term();

		// 透明でクリアする。ここをアルファ1にすると、合成時に画面全体が
		// 不透明な黒で塗りつぶされてしまう。最適化クリア値も揃えて警告を避ける。
		static const FLOAT kTransparent[4]{ 0.0f, 0.0f, 0.0f, 0.0f };

		// Sprite2DのPSOと、合成先のPostRTに合わせる。ここがずれるとPSO不一致になる。
		if (!m_rt.Init(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, false, 1, 0, kTransparent))
		{
			m_lastError = "Create curved UI render target failed";
			return false;
		}
		if (!CreateSrv())
		{
			m_rt.Term();
			return false;
		}

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "CurvedUiWarp";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Common/Shader/CurvedUiSurface/CurvedUiWarp_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.useTexture = true;
		if (!m_warp.Init(desc))
		{
			m_lastError = "Create curved UI warp shader failed: " + m_warp.GetLastError();
			m_srvHeap.Reset();
			m_rt.Term();
			return false;
		}

		m_width = width;
		m_height = height;
		m_ready = true;
		return true;
	}

	bool CurvedUiSurface::Begin()
	{
		if (!m_ready || m_active) return false;

		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return false;

		// Sprite2Dパスが動いていない場所から呼ばれたら何もしない。戻り先が分からないため。
		D3D12_CPU_DESCRIPTOR_HANDLE dummyRtv{};
		uint32_t dummyW = 0;
		uint32_t dummyH = 0;
		if (!Sprite2DPassTarget::Get(dummyRtv, dummyW, dummyH)) return false;

		m_rt.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

		D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rt.GetRtv();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

		D3D12_VIEWPORT vp{};
		vp.TopLeftX = 0.0f;
		vp.TopLeftY = 0.0f;
		vp.Width = static_cast<float>(m_width);
		vp.Height = static_cast<float>(m_height);
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;
		cmd->RSSetViewports(1, &vp);

		D3D12_RECT sc{ 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
		cmd->RSSetScissorRects(1, &sc);

		const FLOAT clear[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		m_rt.Clear(clear, cmd);

		m_active = true;
		return true;
	}

	void CurvedUiSurface::Composite(const WarpParams& params)
	{
		if (!m_ready || !m_active) return;
		m_active = false;

		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return;

		m_rt.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

		// 元の描画先へ戻してから合成する。
		if (!Sprite2DPassTarget::Restore(cmd)) return;

		FullscreenShader2D::DrawConstants c{};
		c.data0 = { params.centerX, params.curveDepth, params.halfWidth, params.curveSkew };
		c.data1 = { params.anchorY, params.thicknessLeft, params.thicknessRight, params.thicknessPower };
		c.data2 = { params.waistPosition, params.waistDepth, params.waistWidth, params.thicknessAnchor };
		c.data3 = { static_cast<float>(m_width), static_cast<float>(m_height),
			params.linearRise, params.waveAmplitude };
		c.data4 = { params.waveFrequency, params.wavePhase,
			params.thicknessWave, params.thicknessWaveFrequency };
		c.color0 = { params.thicknessWavePhase, 0.0f, 0.0f, 0.0f };

		m_warp.DrawWithTexture(c, m_srvHeap.Get(), m_srvGpu);

		// ここから後にも通常のスプライトが描かれる。
		// RootSignature/PSO/トポロジだけでなく、頂点バッファとSRVヒープまで
		// 戻さないと以降の描画がこちらのヒープを参照して崩れる。
		ShaderManager::Instance().Sprite2D().Rebind();
	}
}
