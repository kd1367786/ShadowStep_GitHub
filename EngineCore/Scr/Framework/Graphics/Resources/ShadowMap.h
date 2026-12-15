#pragma once
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>

class ShadowMap
{
public:
	bool Init(ID3D12Device* dev, uint32_t size);
	void Term();

	ID3D12Resource* GetResource() const { return m_tex.Get(); }

	D3D12_CPU_DESCRIPTOR_HANDLE GetDSV() const { return m_dsv; }
	D3D12_GPU_DESCRIPTOR_HANDLE GetSRVGpu() const { return m_srvGpu; }

	D3D12_VIEWPORT GetViewport() const { return m_vp; }
	D3D12_RECT GetScissor() const { return m_sc; }

	uint32_t GetSize() const { return m_size; }

private:
	uint32_t m_size = 0;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_tex;

	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
	D3D12_CPU_DESCRIPTOR_HANDLE m_dsv{};

	uint32_t m_srvIndex = UINT32_MAX;
	D3D12_GPU_DESCRIPTOR_HANDLE m_srvGpu{};

	D3D12_VIEWPORT m_vp{};
	D3D12_RECT     m_sc{};
};
