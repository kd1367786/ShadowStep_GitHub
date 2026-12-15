#include "ShadowMap.h"
#include <cassert>

using Microsoft::WRL::ComPtr;

bool ShadowMap::Init(ID3D12Device* dev, uint32_t size)
{
	if (!dev || size == 0) return false;
	m_size = size;

	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Alignment = 0;
	desc.Width = size;
	desc.Height = size;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_R32_TYPELESS;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

	D3D12_CLEAR_VALUE clear{};
	clear.Format = DXGI_FORMAT_D32_FLOAT;
	clear.DepthStencil.Depth = 1.0f;
	clear.DepthStencil.Stencil = 0;

	D3D12_HEAP_PROPERTIES heapProps{};
	heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
	heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	heapProps.CreationNodeMask = 1;
	heapProps.VisibleNodeMask = 1;

	HRESULT hr = dev->CreateCommittedResource(
		&heapProps,
		D3D12_HEAP_FLAG_NONE,
		&desc,
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, // 初期状態
		&clear,
		IID_PPV_ARGS(m_tex.GetAddressOf())
	);

	D3D12_DESCRIPTOR_HEAP_DESC dsvDesc{};
	dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	dsvDesc.NumDescriptors = 1;
	dsvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	hr = dev->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(m_dsvHeap.GetAddressOf()));
	if (FAILED(hr)) return false;

	m_dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

	D3D12_DEPTH_STENCIL_VIEW_DESC dsvView{};
	dsvView.Format = DXGI_FORMAT_D32_FLOAT;
	dsvView.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
	dsvView.Flags = D3D12_DSV_FLAG_NONE;
	dev->CreateDepthStencilView(m_tex.Get(), &dsvView, m_dsv);

	// 3) SRV (R32_FLOAT) を gSrvAllocator に作る
	m_srvIndex = gSrvAllocator.Allocate();
	if (m_srvIndex == UINT32_MAX) return false;

	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = DXGI_FORMAT_R32_FLOAT;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Texture2D.MipLevels = 1;
	srv.Texture2D.MostDetailedMip = 0;
	srv.Texture2D.ResourceMinLODClamp = 0.0f;

	dev->CreateShaderResourceView(m_tex.Get(), &srv, gSrvAllocator.GetCpuHandle(m_srvIndex));
	m_srvGpu = gSrvAllocator.GetGpuHandle(m_srvIndex);

	m_vp = { 0.0f, 0.0f, (float)size, (float)size, 0.0f, 1.0f };
	m_sc = { 0, 0, (LONG)size, (LONG)size };

	return true;
}

void ShadowMap::Term()
{
	if (m_srvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_srvIndex);
		m_srvIndex = UINT32_MAX;
	}
	m_tex.Reset();
	m_dsvHeap.Reset();
}
