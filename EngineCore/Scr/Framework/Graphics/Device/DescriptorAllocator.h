#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <wrl.h>
#include <d3d12.h>
#include <vector>
#include <cstdint>

class ENGINECORE_API DescriptorAllocator
{
public:
	DescriptorAllocator();
	~DescriptorAllocator();

	bool Init(ID3D12Device* device, UINT capacity);
	void Term();

	UINT Allocate();

	void Free(UINT index);

	D3D12_CPU_DESCRIPTOR_HANDLE GetCpuHandle(UINT index) const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetGpuHandle(UINT index) const;

	ID3D12DescriptorHeap* GetHeap() const { return m_heap.Get(); }

	UINT GetCapacity() const { return m_capacity; }
	UINT GetAllocatedCount() const { return m_allocated; }

	bool EnsureCapacity(UINT minCapacity);

private:
	void CollectPendingFrees();

	struct PendingFree
	{
		UINT index;
		uint64_t fenceValue;
	};

	struct RetiredHeap
	{
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
		uint64_t retireFence = 0;
	};

	bool Grow(UINT newCapacity); // ディスクリプタ確保の補助。

	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_heap;
	Microsoft::WRL::ComPtr<ID3D12Device>        m_device;
	D3D12_DESCRIPTOR_HEAP_TYPE                   m_type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	D3D12_DESCRIPTOR_HEAP_FLAGS                  m_flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

	UINT m_descriptorSize = 0;
	UINT m_capacity = 0;
	UINT m_allocated = 0;

	std::vector<UINT> m_freeList;

	std::vector<PendingFree> m_pendingFrees;

	// Grow() 後も、GPU が使い終えるまで古いヒープを保持する。
	std::vector<RetiredHeap> m_retiredHeaps;
};

extern ENGINECORE_API DescriptorAllocator gSrvAllocator;
