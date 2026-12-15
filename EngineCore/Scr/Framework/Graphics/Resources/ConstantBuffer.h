#pragma once
#include <d3d12.h>
#include <wrl.h>
#include <cstdint>
#include <cstring>
#include <cassert>
#include <utility>

// D3D12 用 汎用定数バッファ
//  - T: 定数バッファ構造体
//  - 要素数は可変。必要になったときだけ拡張する。
template <class T>
class ConstantBuffer
{
public:
	ConstantBuffer() = default;

	// 初期化 - elementCount は最初に確保する要素数（デフォルト 1）
	bool Init(ID3D12Device* dev, size_t elementCount = 1)
	{
		assert(dev);
		m_device = dev;

		if (elementCount == 0)
		{
			elementCount = 1;
		}

		return CreateBuffer(elementCount);
	}

	// 必要な要素数を満たすように、足りなければ再確保する
	void EnsureSize(size_t requiredCount)
	{
		if (!m_device) return;

		if (requiredCount == 0)
		{
			requiredCount = 1;
		}

		if (requiredCount <= m_elementCount) return;

		// 拡張は指数的に（再確保回数を減らして stutter を避ける）
		size_t newCount = (m_elementCount > 0) ? m_elementCount : 1;
		while (newCount < requiredCount)
		{
			newCount *= 2;
		}

		CreateBuffer(newCount);
	}

	// 現在確保されている要素数
	size_t GetElementCount() const { return m_elementCount; }

	// data を index 番目のスロットに書き込む
	void Update(const T& data, size_t index)
	{
		if (!m_mappedPtr) return;
		assert(index < m_elementCount);
		std::memcpy(m_mappedPtr + index * m_elementStride, &data, sizeof(T));
	}

	// 要素 0 に書き込むショートカット
	void Update(const T& data)
	{
		Update(data, 0);
	}

	// ---- フレームリング用補助関数 ----

	// 更新処理。 the slot corresponding to the given frameIndex.
	void UpdateFrame(const T& data, uint32_t frameIndex)
	{
		Update(data, static_cast<size_t>(frameIndex));
	}

	D3D12_GPU_VIRTUAL_ADDRESS GetGpuAddressFrame(uint32_t frameIndex) const
	{
		return GetGpuAddress(static_cast<size_t>(frameIndex));
	}

	static constexpr size_t CalcFrameElementIndex(uint32_t frameIndex, uint32_t elementsPerFrame, uint32_t elementWithinFrame)
	{
		return static_cast<size_t>(frameIndex) * static_cast<size_t>(elementsPerFrame)
			+ static_cast<size_t>(elementWithinFrame);
	}

	// GPU アドレスを取得（index 番目のスロット）
	D3D12_GPU_VIRTUAL_ADDRESS GetGpuAddress(size_t index = 0) const
	{
		if (!m_resource) return 0;
		assert(index < m_elementCount);
		return m_resource->GetGPUVirtualAddress() + static_cast<UINT64>(index * m_elementStride);
	}

	// 実体の所有権を外へ渡して空にする。GPU が使い終わるまで実体を残したい時
	// （Dx12Device::DeferSharedRelease へ渡す時）に使う。Unmap は先に済ませる。
	Microsoft::WRL::ComPtr<ID3D12Resource> DetachResource()
	{
		if (m_resource && m_mappedPtr)
		{
			m_resource->Unmap(0, nullptr);
			m_mappedPtr = nullptr;
		}
		Microsoft::WRL::ComPtr<ID3D12Resource> resource = std::move(m_resource);
		m_bufferSize = 0;
		m_elementCount = 0;
		m_elementStride = 0;
		return resource;
	}

	void Term()
	{
		if (m_resource && m_mappedPtr)
		{
			m_resource->Unmap(0, nullptr);
			m_mappedPtr = nullptr;
		}
		m_resource.Reset();
		m_bufferSize = 0;
		m_elementCount = 0;
		m_elementStride = 0;
	}

private:
	// 256 バイト境界にアライン
	static std::uint32_t Align256(size_t size)
	{
		return static_cast<std::uint32_t>((size + 255u) & ~255u);
	}

	bool CreateBuffer(size_t elementCount)
	{
		// 既存バッファがあれば破棄
		Term();

		m_elementCount = static_cast<std::uint32_t>(elementCount);
		m_elementStride = Align256(sizeof(T));
		m_bufferSize = m_elementStride * m_elementCount;

		// リソース作成
		D3D12_HEAP_PROPERTIES heapProps = {};
		heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
		heapProps.CreationNodeMask = 1;
		heapProps.VisibleNodeMask = 1;

		D3D12_RESOURCE_DESC resDesc = {};
		resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		resDesc.Width = m_bufferSize;
		resDesc.Height = 1;
		resDesc.DepthOrArraySize = 1;
		resDesc.MipLevels = 1;
		resDesc.Format = DXGI_FORMAT_UNKNOWN;
		resDesc.SampleDesc.Count = 1;
		resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		HRESULT hr = m_device->CreateCommittedResource(
			&heapProps,
			D3D12_HEAP_FLAG_NONE,
			&resDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_resource));
		if (FAILED(hr)) return false;

		// マップ
		D3D12_RANGE readRange{ 0, 0 };
		void* mapped = nullptr;
		hr = m_resource->Map(0, &readRange, &mapped);
		if (FAILED(hr)) return false;

		m_mappedPtr = static_cast<std::uint8_t*>(mapped);
		return true;
	}

private:
	ID3D12Device* m_device = nullptr;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_resource;
	std::uint8_t* m_mappedPtr = nullptr;
	std::uint32_t  m_bufferSize = 0;
	std::uint32_t  m_elementCount = 0;
	std::uint32_t  m_elementStride = 0; // 1 要素ぶんの 256 アライン済みサイズ
};
