#include "Pch.h"
#include "Framework/Graphics/Device/Sprite2DPassTarget.h"

namespace
{
	D3D12_CPU_DESCRIPTOR_HANDLE g_rtv{};
	uint32_t g_width = 0;
	uint32_t g_height = 0;
	bool g_valid = false;
}

namespace Sprite2DPassTarget
{
	void Set(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t width, uint32_t height)
	{
		g_rtv = rtv;
		g_width = width;
		g_height = height;
		g_valid = (rtv.ptr != 0) && (width > 0) && (height > 0);
	}

	void Clear()
	{
		g_rtv = {};
		g_width = 0;
		g_height = 0;
		g_valid = false;
	}

	bool Get(D3D12_CPU_DESCRIPTOR_HANDLE& outRtv, uint32_t& outWidth, uint32_t& outHeight)
	{
		if (!g_valid) return false;
		outRtv = g_rtv;
		outWidth = g_width;
		outHeight = g_height;
		return true;
	}

	bool Restore(ID3D12GraphicsCommandList* cmd)
	{
		if (!cmd || !g_valid) return false;

		D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtv;
		// 2Dパスは深度を使わないので、DSVはnullのまま戻す。
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

		D3D12_VIEWPORT vp{};
		vp.TopLeftX = 0.0f;
		vp.TopLeftY = 0.0f;
		vp.Width = static_cast<float>(g_width);
		vp.Height = static_cast<float>(g_height);
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;
		cmd->RSSetViewports(1, &vp);

		D3D12_RECT sc{ 0, 0, static_cast<LONG>(g_width), static_cast<LONG>(g_height) };
		cmd->RSSetScissorRects(1, &sc);
		return true;
	}
}
