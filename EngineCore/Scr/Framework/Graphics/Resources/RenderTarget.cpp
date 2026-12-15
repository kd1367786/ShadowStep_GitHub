#include "RenderTarget.h"
#include "Framework/Graphics/Pipeline/ResourceStateUtil.h"

using Microsoft::WRL::ComPtr;

bool RenderTarget::Init(
	UINT width,
	UINT height,
	DXGI_FORMAT format,
	bool allowUav,
	UINT sampleCount,
	UINT sampleQuality,
	const FLOAT optimizedClearColor[4])
{
	Term();

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	m_format = format;

	// テクスチャリソース作成
	D3D12_HEAP_PROPERTIES heapProp{};
	heapProp.Type = D3D12_HEAP_TYPE_DEFAULT;
	heapProp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	heapProp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	heapProp.CreationNodeMask = 1;
	heapProp.VisibleNodeMask = 1;

	D3D12_RESOURCE_DESC texDesc{};
	texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	texDesc.Alignment = 0;
	texDesc.Width = width;
	texDesc.Height = height;
	texDesc.DepthOrArraySize = 1;
	texDesc.MipLevels = 1;
	texDesc.Format = format;
	texDesc.SampleDesc.Count = sampleCount;
	texDesc.SampleDesc.Quality = sampleQuality;
	texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	texDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
	if (allowUav)
	{
		texDesc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	}

	D3D12_CLEAR_VALUE clearValue{};
	clearValue.Format = format;
	clearValue.Color[0] = optimizedClearColor ? optimizedClearColor[0] : 0.0f;
	clearValue.Color[1] = optimizedClearColor ? optimizedClearColor[1] : 0.0f;
	clearValue.Color[2] = optimizedClearColor ? optimizedClearColor[2] : 0.0f;
	clearValue.Color[3] = optimizedClearColor ? optimizedClearColor[3] : 1.0f;

	// 初期状態は RTV として使える状態にしておく
	HRESULT hr = dev->CreateCommittedResource(
		&heapProp,
		D3D12_HEAP_FLAG_NONE,
		&texDesc,
		D3D12_RESOURCE_STATE_RENDER_TARGET,
		&clearValue,
		IID_PPV_ARGS(&m_texture));

	if (FAILED(hr))
	{
		m_texture.Reset();
		return false;
	}
	m_state = D3D12_RESOURCE_STATE_RENDER_TARGET;

	// この RenderTarget 専用の RTV ヒープを 1 個だけ作る
	D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
	heapDesc.NumDescriptors = 1;
	heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

	hr = dev->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_rtvHeap));
	if (FAILED(hr))
	{
		m_texture.Reset();
		m_rtvHeap.Reset();
		return false;
	}

	// RTV 作成
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();

	D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
	rtvDesc.Format = format;
	rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
	rtvDesc.Texture2D.MipSlice = 0;
	rtvDesc.Texture2D.PlaneSlice = 0;

	dev->CreateRenderTargetView(m_texture.Get(), &rtvDesc, rtvHandle);

	return true;
}

void RenderTarget::Term()
{
	m_texture.Reset();
	m_rtvHeap.Reset();
	m_format = DXGI_FORMAT_UNKNOWN;
	m_state = D3D12_RESOURCE_STATE_COMMON;
}

void RenderTarget::TermDeferred()
{
	struct GpuObjects
	{
		ComPtr<ID3D12Resource> texture;
		ComPtr<ID3D12DescriptorHeap> rtvHeap;
	};
	auto objects = std::make_shared<GpuObjects>();
	objects->texture = std::move(m_texture);
	objects->rtvHeap = std::move(m_rtvHeap);
	m_format = DXGI_FORMAT_UNKNOWN;
	m_state = D3D12_RESOURCE_STATE_COMMON;
	if (!objects->texture && !objects->rtvHeap) return;

	auto& device = Dx12Device::Instance();
	if (device.GetDevice())
	{
		device.DeferSharedRelease(std::move(objects), Dx12Device::GetFrameCount() + 1);
	}
}

void RenderTarget::Clear(const FLOAT clearColor[4], ID3D12GraphicsCommandList* cmdList)
{
	if (!cmdList || !m_texture || !m_rtvHeap) return;

	Transition(cmdList, D3D12_RESOURCE_STATE_RENDER_TARGET);

	D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	cmdList->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
}

D3D12_CPU_DESCRIPTOR_HANDLE RenderTarget::GetRtv() const
{
	D3D12_CPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;

	if (!m_rtvHeap) return handle;

	handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	return handle;
}

void RenderTarget::Transition(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState)
{
	if (!cmdList || !m_texture) return;
	TransitionResource(cmdList, m_texture.Get(), m_state, newState);
}
