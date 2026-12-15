#include "DescriptorAllocator.h"
#include <cassert>

DescriptorAllocator gSrvAllocator;

DescriptorAllocator::DescriptorAllocator() {}
DescriptorAllocator::~DescriptorAllocator()
{
	Term();
}

bool DescriptorAllocator::Init(ID3D12Device* device, UINT capacity)
{
	Term();

	if (!device || capacity == 0) return false;

	m_device = device;
	m_type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	m_flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

	D3D12_DESCRIPTOR_HEAP_DESC desc = {};
	desc.NumDescriptors = capacity;
	desc.Type = m_type;
	desc.Flags = m_flags;

	if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_heap))))
	{
		return false;
	}

	m_descriptorSize = device->GetDescriptorHandleIncrementSize(desc.Type);
	m_capacity = capacity;
	m_allocated = 0;
	m_freeList.clear();
	m_freeList.reserve(capacity);
	m_pendingFrees.clear();
	m_retiredHeaps.clear();

	return true;
}

void DescriptorAllocator::Term()
{
	m_heap.Reset();
	m_device.Reset();
	m_descriptorSize = 0;
	m_capacity = 0;
	m_allocated = 0;
	m_freeList.clear();
	m_pendingFrees.clear();
	m_retiredHeaps.clear();
}

void DescriptorAllocator::CollectPendingFrees()
{
	if (m_pendingFrees.empty() && m_retiredHeaps.empty()) return;
	const UINT64 completed = Dx12Device::Instance().GetCompletedFenceValue();

	size_t w = 0;
	for (size_t i = 0; i < m_pendingFrees.size(); ++i)
	{
		const auto& p = m_pendingFrees[i];
		if (p.fenceValue <= completed)
		{
			m_freeList.push_back(p.index);
		}
		else
		{
			m_pendingFrees[w++] = p;
		}
	}
	m_pendingFrees.resize(w);

	// GPU が古いディスクリプタヒープを参照し終えるまで解放を遅らせる。
	if (!m_retiredHeaps.empty())
	{
		size_t ww = 0;
		for (size_t ii = 0; ii < m_retiredHeaps.size(); ++ii)
		{
			const auto& rh = m_retiredHeaps[ii];
			if (rh.retireFence <= completed)
			{
			}
			else
			{
				m_retiredHeaps[ww++] = rh;
			}
		}
		m_retiredHeaps.resize(ww);
	}
}

UINT DescriptorAllocator::Allocate()
{
	if (!m_heap || m_capacity == 0)
	{
		return UINT32_MAX;
	}


	CollectPendingFrees();
	if (!m_freeList.empty())
	{
		UINT idx = m_freeList.back();
		m_freeList.pop_back();
		return idx;
	}

	if (m_allocated >= m_capacity)
	{
		const UINT newCap = (m_capacity == 0) ? 64 : (m_capacity * 2);
		if (!Grow(newCap))
		{
			assert(false && "DescriptorAllocator::Allocate: heap full and grow failed");
			return UINT32_MAX;
		}
	}

	return m_allocated++;
}

void DescriptorAllocator::Free(UINT index)
{
	if (!m_heap || index == UINT32_MAX || index >= m_capacity)
	{
		return;
	}

	// Releaseでも重複Freeを防ぐ。
	// 同じdescriptor indexが複数回再利用されると、GPU descriptor heap破損やRelease専用クラッシュにつながる。
	for (UINT v : m_freeList)
	{
		if (v == index)
		{
			return;
		}
	}

	for (const auto& pendingFree : m_pendingFrees)
	{
		if (pendingFree.index == index)
		{
			return;
		}
	}

	const UINT64 fence = Dx12Device::Instance().GetLastSignaledFenceValue();
	m_pendingFrees.push_back({ index, static_cast<uint64_t>(fence) });
}


D3D12_CPU_DESCRIPTOR_HANDLE DescriptorAllocator::GetCpuHandle(UINT index) const
{
	D3D12_CPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;
	if (!m_heap || index >= m_capacity)
	{
		return handle;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE base = m_heap->GetCPUDescriptorHandleForHeapStart();
	handle.ptr = base.ptr + static_cast<SIZE_T>(index) * m_descriptorSize;
	return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorAllocator::GetGpuHandle(UINT index) const
{
	D3D12_GPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;
	if (!m_heap || index >= m_capacity)
	{
		return handle;
	}

	D3D12_GPU_DESCRIPTOR_HANDLE base = m_heap->GetGPUDescriptorHandleForHeapStart();
	handle.ptr = base.ptr + static_cast<UINT64>(index) * m_descriptorSize;
	return handle;
}

bool DescriptorAllocator::EnsureCapacity(UINT minCapacity)
{
	if (minCapacity <= m_capacity) return true;
	UINT newCap = (std::max)(m_capacity ? (m_capacity * 2) : 64, minCapacity);
	return Grow(newCap);
}

bool DescriptorAllocator::Grow(UINT newCapacity)
{

	if (newCapacity <= m_capacity) return true;
	if (!m_device) return false;

	D3D12_DESCRIPTOR_HEAP_DESC desc{};
	desc.NumDescriptors = newCapacity;
	desc.Type = m_type;
	desc.Flags = m_flags;

	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> newHeap;
	if (FAILED(m_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&newHeap))))
	{
		return false;
	}

	std::vector<char> isFreed;
	isFreed.resize(m_allocated, 0);
	for (UINT v : m_freeList)
	{
		if (v < m_allocated) isFreed[v] = 1;
	}

	for (UINT i = 0; i < m_allocated; ++i)
	{
		if (isFreed[i]) continue;

		auto dst = newHeap->GetCPUDescriptorHandleForHeapStart();
		dst.ptr += static_cast<SIZE_T>(i) * m_descriptorSize;

		auto src = m_heap->GetCPUDescriptorHandleForHeapStart();
		src.ptr += static_cast<SIZE_T>(i) * m_descriptorSize;

		m_device->CopyDescriptorsSimple(1, dst, src, m_type);
	}

	if (m_heap)
	{
		RetiredHeap rh;
		rh.heap = m_heap;
		rh.retireFence = Dx12Device::Instance().GetNextFenceValue();
		m_retiredHeaps.push_back(std::move(rh));
	}

	m_heap = newHeap;
	m_capacity = newCapacity;

	return true;
}
