#include "Mesh.h"
#include "Framework/Graphics/Device/D3D12MeshShaderSupport.h"
#include "Framework/Asset/AssetMeta.h"

#ifdef _WIN32
#include <windows.h>
#endif

using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace
{
	MeshShaderSelectionSettings SanitizeMeshShaderSelectionSettings(MeshShaderSelectionSettings settings)
	{
		settings.minMeshletGroups = std::clamp<uint32_t>(settings.minMeshletGroups, 1u, 4096u);
		settings.minSubmittedTriangles = std::clamp<uint32_t>(settings.minSubmittedTriangles, 0u, 2u * 1024u * 1024u);
		settings.minInstancesForMediumMesh = std::clamp<uint32_t>(settings.minInstancesForMediumMesh, 1u, 256u);
		settings.mediumMeshTriangleThreshold = std::clamp<uint32_t>(settings.mediumMeshTriangleThreshold, 0u, 2u * 1024u * 1024u);
		return settings;
	}

	MeshShaderSelectionSettings& MutableMeshShaderSelectionSettings()
	{
		static MeshShaderSelectionSettings settings{};
		return settings;
	}

	bool ShouldBuildMeshletsForData(size_t vertexCount, size_t indexCount)
	{
		if (vertexCount == 0 || indexCount < 3) return false;

		const size_t triangleCount = indexCount / 3;

		// キューブやUI用の小物まで meshlet SRV を作ると、ロード時間・GPUメモリ・SRV設定の
		// 固定コストだけが増えやすい。Mesh Shader の対象は静的である程度大きい Lit メッシュに限定する。
		if (triangleCount < 128) return false;
		if (vertexCount < 64) return false;

		return true;
	}
}

// -------------------------------------------------------------
// -------------------------------------------------------------
bool Mesh::CreateCube(ID3D12Device* device)
{
	if (!device) return false;

	std::vector<SimpleVertex> vertices;
	vertices.reserve(24);

	std::vector<uint32_t> indices;
	indices.reserve(36);

	const XMFLOAT4 white(1.0f, 1.0f, 1.0f, 1.0f);

	// 中心を 0.5 ずらす。
	const float h = 0.5f;

	vertices.push_back({ XMFLOAT3(-h, -h,  h), XMFLOAT3(0, 0,  1), white, XMFLOAT2(0, 1) });
	vertices.push_back({ XMFLOAT3(-h,  h,  h), XMFLOAT3(0, 0,  1), white, XMFLOAT2(0, 0) });
	vertices.push_back({ XMFLOAT3(h,  h,  h), XMFLOAT3(0, 0,  1), white, XMFLOAT2(1, 0) });
	vertices.push_back({ XMFLOAT3(h, -h,  h), XMFLOAT3(0, 0,  1), white, XMFLOAT2(1, 1) });

	vertices.push_back({ XMFLOAT3(h, -h, -h), XMFLOAT3(0, 0, -1), white, XMFLOAT2(0, 1) });
	vertices.push_back({ XMFLOAT3(h,  h, -h), XMFLOAT3(0, 0, -1), white, XMFLOAT2(0, 0) });
	vertices.push_back({ XMFLOAT3(-h,  h, -h), XMFLOAT3(0, 0, -1), white, XMFLOAT2(1, 0) });
	vertices.push_back({ XMFLOAT3(-h, -h, -h), XMFLOAT3(0, 0, -1), white, XMFLOAT2(1, 1) });

	vertices.push_back({ XMFLOAT3(-h, -h, -h), XMFLOAT3(-1, 0, 0), white, XMFLOAT2(0, 1) });
	vertices.push_back({ XMFLOAT3(-h,  h, -h), XMFLOAT3(-1, 0, 0), white, XMFLOAT2(0, 0) });
	vertices.push_back({ XMFLOAT3(-h,  h,  h), XMFLOAT3(-1, 0, 0), white, XMFLOAT2(1, 0) });
	vertices.push_back({ XMFLOAT3(-h, -h,  h), XMFLOAT3(-1, 0, 0), white, XMFLOAT2(1, 1) });

	vertices.push_back({ XMFLOAT3(h, -h,  h), XMFLOAT3(1, 0, 0), white, XMFLOAT2(0, 1) });
	vertices.push_back({ XMFLOAT3(h,  h,  h), XMFLOAT3(1, 0, 0), white, XMFLOAT2(0, 0) });
	vertices.push_back({ XMFLOAT3(h,  h, -h), XMFLOAT3(1, 0, 0), white, XMFLOAT2(1, 0) });
	vertices.push_back({ XMFLOAT3(h, -h, -h), XMFLOAT3(1, 0, 0), white, XMFLOAT2(1, 1) });

	vertices.push_back({ XMFLOAT3(-h,  h,  h), XMFLOAT3(0, 1, 0), white, XMFLOAT2(0, 1) });
	vertices.push_back({ XMFLOAT3(-h,  h, -h), XMFLOAT3(0, 1, 0), white, XMFLOAT2(0, 0) });
	vertices.push_back({ XMFLOAT3(h,  h, -h), XMFLOAT3(0, 1, 0), white, XMFLOAT2(1, 0) });
	vertices.push_back({ XMFLOAT3(h,  h,  h), XMFLOAT3(0, 1, 0), white, XMFLOAT2(1, 1) });

	vertices.push_back({ XMFLOAT3(-h, -h, -h), XMFLOAT3(0, -1, 0), white, XMFLOAT2(0, 1) });
	vertices.push_back({ XMFLOAT3(-h, -h,  h), XMFLOAT3(0, -1, 0), white, XMFLOAT2(0, 0) });
	vertices.push_back({ XMFLOAT3(h, -h,  h), XMFLOAT3(0, -1, 0), white, XMFLOAT2(1, 0) });
	vertices.push_back({ XMFLOAT3(h, -h, -h), XMFLOAT3(0, -1, 0), white, XMFLOAT2(1, 1) });

	auto addFace = [&indices](uint32_t base)
		{
			indices.push_back(base + 0);
			indices.push_back(base + 1);
			indices.push_back(base + 2);

			indices.push_back(base + 0);
			indices.push_back(base + 2);
			indices.push_back(base + 3);
		};

	addFace(0);
	addFace(4);
	addFace(8);
	addFace(12);
	addFace(16);
	addFace(20);

	return CreateFromData(device, vertices, indices);
}

// -------------------------------------------------------------
// 頂点 / インデックスバッファ作成。
// -------------------------------------------------------------
bool Mesh::CreateFromData(
	ID3D12Device* device,
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices)
{
	return CreateFromDataInternal(device, vertices, indices, std::string(), true);
}

bool Mesh::CreateFromData(
	ID3D12Device* device,
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	const std::string& meshletCacheSourceKey)
{
	return CreateFromDataInternal(device, vertices, indices, meshletCacheSourceKey, true);
}

bool Mesh::CreateFromSharedCpuData(
	ID3D12Device* device,
	const std::shared_ptr<std::vector<SimpleVertex>>& vertices,
	const std::shared_ptr<std::vector<uint32_t>>& indices,
	const std::string& meshletCacheSourceKey)
{
	if (!vertices || !indices) return false;
	return CreateFromDataInternal(device, *vertices, *indices, meshletCacheSourceKey, true, vertices, indices);
}

bool Mesh::CreateFromDataNoMeshlets(
	ID3D12Device* device,
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices)
{
	return CreateFromDataInternal(device, vertices, indices, std::string(), false);
}

namespace
{
	// DEFAULT ヒープへ置く静的バッファ1本分のアップロード指定。
	struct StaticBufferUpload
	{
		const void* data = nullptr;
		UINT64 byteSize = 0;
		D3D12_RESOURCE_STATES finalState = D3D12_RESOURCE_STATE_COMMON;
		Microsoft::WRL::ComPtr<ID3D12Resource>* out = nullptr;
	};

	// 複数の静的バッファを作り、1本のコマンドリストでまとめて転送する。
	// Upload batch 中ならその CommandList に積み、そうでなければ単発で閉じる (待ちは1回だけ)。
	bool UploadStaticBuffers(ID3D12Device* device, StaticBufferUpload* uploads, size_t count)
	{
		D3D12_HEAP_PROPERTIES defaultHeap{};
		defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_HEAP_PROPERTIES uploadHeap{};
		uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

		constexpr size_t kMaxBuffers = 4;
		if (!device || count == 0 || count > kMaxBuffers) return false;
		Microsoft::WRL::ComPtr<ID3D12Resource> buffers[kMaxBuffers];
		Microsoft::WRL::ComPtr<ID3D12Resource> stagings[kMaxBuffers];
		for (size_t i = 0; i < count; ++i)
		{
			D3D12_RESOURCE_DESC desc{};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = uploads[i].byteSize;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc.Count = 1;
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			if (FAILED(device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(buffers[i].ReleaseAndGetAddressOf()))))
				return false;
			if (FAILED(device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(stagings[i].ReleaseAndGetAddressOf()))))
				return false;
			void* mapped = nullptr;
			D3D12_RANGE readRange{ 0, 0 };
			if (FAILED(stagings[i]->Map(0, &readRange, &mapped))) return false;
			std::memcpy(mapped, uploads[i].data, static_cast<size_t>(uploads[i].byteSize));
			stagings[i]->Unmap(0, nullptr);
		}

		Dx12Device& devMgr = Dx12Device::Instance();
		const bool autoClose = !devMgr.IsUploadBatchActive();
		ID3D12GraphicsCommandList* list = autoClose ? nullptr : devMgr.GetUploadCmdListIfOpen();
		if (!list) list = devMgr.BeginUploadCommands();
		if (!list) return false;

		D3D12_RESOURCE_BARRIER barriers[kMaxBuffers]{};
		for (size_t i = 0; i < count; ++i)
		{
			devMgr.TrackUploadResource(stagings[i]);
			list->CopyBufferRegion(buffers[i].Get(), 0, stagings[i].Get(), 0, uploads[i].byteSize);
			barriers[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barriers[i].Transition.pResource = buffers[i].Get();
			barriers[i].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
			barriers[i].Transition.StateAfter = uploads[i].finalState;
			barriers[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		}
		list->ResourceBarrier(static_cast<UINT>(count), barriers);
		if (autoClose) devMgr.EndUploadCommands();

		for (size_t i = 0; i < count; ++i) *uploads[i].out = std::move(buffers[i]);
		return true;
	}
}

bool Mesh::CreateFromDataInternal(
	ID3D12Device* device,
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	const std::string& meshletCacheSourceKey,
	bool buildMeshlets,
	const std::shared_ptr<std::vector<SimpleVertex>>& sharedVertices,
	const std::shared_ptr<std::vector<uint32_t>>& sharedIndices)
{
	if (!device || vertices.empty() || indices.empty()) return false;

	Term();
	m_isDynamic = false;
	m_maxVertexCount = 0;
	m_maxIndexCount = 0;
	m_indexCount = static_cast<UINT>(indices.size());
	m_vertexStride = sizeof(SimpleVertex);
	m_cpuVertices = sharedVertices ? sharedVertices : std::make_shared<std::vector<SimpleVertex>>(vertices);
	m_cpuIndices = sharedIndices ? sharedIndices : std::make_shared<std::vector<uint32_t>>(indices);
	UpdateLocalBounds(vertices);
	ClearMeshletBuffers();

	// Meshlet は cache があれば読み、無ければ作って保存する。
	std::vector<MeshletGPU> meshlets;
	std::vector<uint32_t> meshletVertexIndices;
	std::vector<MeshletTriangleGPU> meshletTriangles;
	std::array<MeshletLodRange, kMeshletLodLevelMax> meshletLodRanges{};
	uint32_t meshletLodLevelCount = 0;
	bool meshletsBuilt = false;
	if (buildMeshlets && ShouldBuildMeshletsForData(vertices.size(), indices.size()))
	{
		if (!meshletCacheSourceKey.empty())
			meshletsBuilt = TryLoadMeshletCache(vertices, indices, meshletCacheSourceKey, meshlets, meshletVertexIndices, meshletTriangles, meshletLodRanges, meshletLodLevelCount);
		if (!meshletsBuilt)
		{
			meshletsBuilt = BuildMeshletHierarchy(vertices, indices, meshlets, meshletVertexIndices, meshletTriangles, meshletLodRanges, meshletLodLevelCount);
			if (meshletsBuilt && !meshletCacheSourceKey.empty())
				SaveMeshletCache(vertices, indices, meshletCacheSourceKey, meshlets, meshletVertexIndices, meshletTriangles, meshletLodRanges, meshletLodLevelCount);
		}
	}

	const UINT vbSize = static_cast<UINT>(vertices.size() * sizeof(SimpleVertex));
	const UINT ibSize = static_cast<UINT>(indices.size() * sizeof(uint32_t));
	// Mesh Shader からも読むので、頂点/インデックスは非ピクセルシェーダーリソースとしても使える状態にする。
	StaticBufferUpload uploads[] = {
		{ vertices.data(), vbSize, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, &m_vertexBuffer },
		{ indices.data(), ibSize, D3D12_RESOURCE_STATE_INDEX_BUFFER | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, &m_indexBuffer },
	};
	if (!UploadStaticBuffers(device, uploads, std::size(uploads))) return false;

	m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
	m_vbView.StrideInBytes = m_vertexStride;
	m_vbView.SizeInBytes = vbSize;
	m_ibView.BufferLocation = m_indexBuffer->GetGPUVirtualAddress();
	m_ibView.Format = DXGI_FORMAT_R32_UINT;
	m_ibView.SizeInBytes = ibSize;

	if (meshletsBuilt)
	{
		CreateMeshletBuffers(device, vertices, meshlets, meshletVertexIndices, meshletTriangles, meshletLodRanges, meshletLodLevelCount);
	}

	return true;
}

bool Mesh::CreateDynamic(ID3D12Device* device, size_t maxVertexCount, size_t maxIndexCount)
{
	if (!device) return false;
	if (maxVertexCount == 0 || maxIndexCount == 0) return false;

	m_vertexBuffer.Reset();
	m_indexBuffer.Reset();
	ClearMeshletBuffers();
	m_indexCount = 0;

	m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>();
	m_cpuIndices = std::make_shared<std::vector<uint32_t>>();
	m_boundsCenter = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	m_boundsRadius = 0.0f;
	m_hasBounds = false;
	m_hasLocalAabb = false;

	m_isDynamic = true;
	m_maxVertexCount = maxVertexCount;
	m_maxIndexCount = maxIndexCount;

	const UINT vbSize = static_cast<UINT>(maxVertexCount * sizeof(SimpleVertex));
	const UINT ibSize = static_cast<UINT>(maxIndexCount * sizeof(uint32_t));

	D3D12_HEAP_PROPERTIES heapProps{};
	heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

	D3D12_RESOURCE_DESC vbDesc{};
	vbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	vbDesc.Width = vbSize;
	vbDesc.Height = 1;
	vbDesc.DepthOrArraySize = 1;
	vbDesc.MipLevels = 1;
	vbDesc.SampleDesc.Count = 1;
	vbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	if (FAILED(device->CreateCommittedResource(
		&heapProps, D3D12_HEAP_FLAG_NONE, &vbDesc,
		D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
		IID_PPV_ARGS(m_vertexBuffer.ReleaseAndGetAddressOf()))))
	{
		return false;
	}

	D3D12_RESOURCE_DESC ibDesc = vbDesc;
	ibDesc.Width = ibSize;

	if (FAILED(device->CreateCommittedResource(
		&heapProps, D3D12_HEAP_FLAG_NONE, &ibDesc,
		D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
		IID_PPV_ARGS(m_indexBuffer.ReleaseAndGetAddressOf()))))
	{
		return false;
	}

	m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
	m_vbView.StrideInBytes = m_vertexStride;
	m_vbView.SizeInBytes = 0;

	m_ibView.BufferLocation = m_indexBuffer->GetGPUVirtualAddress();
	m_ibView.Format = DXGI_FORMAT_R32_UINT;
	m_ibView.SizeInBytes = 0;

	return true;
}

bool Mesh::UpdateDynamic(const std::vector<SimpleVertex>& vertices, const std::vector<uint32_t>& indices)
{
	if (!m_isDynamic) return false;
	if (!m_vertexBuffer || !m_indexBuffer) return false;
	if (vertices.size() > m_maxVertexCount) return false;
	if (indices.size() > m_maxIndexCount) return false;

	constexpr size_t kUintMax = static_cast<size_t>((std::numeric_limits<UINT>::max)());
	if (vertices.size() > kUintMax / sizeof(SimpleVertex)) return false;
	if (indices.size() > kUintMax / sizeof(uint32_t)) return false;

	const UINT vbSize = static_cast<UINT>(vertices.size() * sizeof(SimpleVertex));
	const UINT ibSize = static_cast<UINT>(indices.size() * sizeof(uint32_t));

	void* mappedVertex = nullptr;
	void* mappedIndex = nullptr;
	D3D12_RANGE noRead{ 0, 0 };

	if (vbSize > 0)
	{
		const HRESULT hr = m_vertexBuffer->Map(0, &noRead, &mappedVertex);
		if (FAILED(hr) || mappedVertex == nullptr)
			return false;
	}

	if (ibSize > 0)
	{
		const HRESULT hr = m_indexBuffer->Map(0, &noRead, &mappedIndex);
		if (FAILED(hr) || mappedIndex == nullptr)
		{
			if (mappedVertex)
				m_vertexBuffer->Unmap(0, nullptr);
			return false;
		}
	}

	if (vbSize > 0)
		std::memcpy(mappedVertex, vertices.data(), vbSize);
	if (ibSize > 0)
		std::memcpy(mappedIndex, indices.data(), ibSize);

	if (mappedVertex)
	{
		const D3D12_RANGE writtenRange{ 0, static_cast<SIZE_T>(vbSize) };
		m_vertexBuffer->Unmap(0, &writtenRange);
	}
	if (mappedIndex)
	{
		const D3D12_RANGE writtenRange{ 0, static_cast<SIZE_T>(ibSize) };
		m_indexBuffer->Unmap(0, &writtenRange);
	}

	m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>(vertices);
	m_cpuIndices = std::make_shared<std::vector<uint32_t>>(indices);
	UpdateLocalBounds(vertices);
	ClearMeshletBuffers();

	m_indexCount = static_cast<UINT>(indices.size());

	m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
	m_vbView.StrideInBytes = m_vertexStride;
	m_vbView.SizeInBytes = vbSize;

	m_ibView.BufferLocation = m_indexBuffer->GetGPUVirtualAddress();
	m_ibView.Format = DXGI_FORMAT_R32_UINT;
	m_ibView.SizeInBytes = ibSize;

	return true;
}

bool Mesh::UpdateDynamicVertices(const std::vector<SimpleVertex>& vertices)
{
	if (!m_isDynamic) return false;
	if (!m_vertexBuffer) return false;
	if (vertices.size() > m_maxVertexCount) return false;

	constexpr size_t kUintMax = static_cast<size_t>((std::numeric_limits<UINT>::max)());
	if (vertices.size() > kUintMax / sizeof(SimpleVertex)) return false;

	const UINT vbSize = static_cast<UINT>(vertices.size() * sizeof(SimpleVertex));
	void* mappedVertex = nullptr;
	D3D12_RANGE noRead{ 0, 0 };
	if (vbSize > 0)
	{
		const HRESULT hr = m_vertexBuffer->Map(0, &noRead, &mappedVertex);
		if (FAILED(hr) || mappedVertex == nullptr)
			return false;
		std::memcpy(mappedVertex, vertices.data(), vbSize);
		const D3D12_RANGE writtenRange{ 0, static_cast<SIZE_T>(vbSize) };
		m_vertexBuffer->Unmap(0, &writtenRange);
	}

	m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>(vertices);
	UpdateLocalBounds(vertices);
	ClearMeshletBuffers();

	m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
	m_vbView.StrideInBytes = m_vertexStride;
	m_vbView.SizeInBytes = vbSize;
	return true;
}

bool Mesh::UpdateDynamicVertexRange(
	const std::vector<SimpleVertex>& vertices,
	size_t firstVertex,
	size_t vertexCount,
	bool recalculateBounds)
{
	if (!m_isDynamic || !m_vertexBuffer) return false;
	if (vertices.size() > m_maxVertexCount) return false;
	if (firstVertex > vertices.size()) return false;
	if (vertexCount > vertices.size() - firstVertex) return false;
	if (vertexCount == 0) return true;

	constexpr size_t kUintMax = static_cast<size_t>((std::numeric_limits<UINT>::max)());
	if (vertices.size() > kUintMax / sizeof(SimpleVertex)) return false;
	if (firstVertex > (std::numeric_limits<SIZE_T>::max)() / sizeof(SimpleVertex)) return false;
	if (vertexCount > (std::numeric_limits<SIZE_T>::max)() / sizeof(SimpleVertex)) return false;

	const SIZE_T byteOffset = static_cast<SIZE_T>(firstVertex * sizeof(SimpleVertex));
	const SIZE_T byteCount = static_cast<SIZE_T>(vertexCount * sizeof(SimpleVertex));
	void* mappedVertex = nullptr;
	D3D12_RANGE noRead{ 0, 0 };
	const HRESULT hr = m_vertexBuffer->Map(0, &noRead, &mappedVertex);
	if (FAILED(hr) || mappedVertex == nullptr) return false;

	std::memcpy(
		static_cast<std::uint8_t*>(mappedVertex) + byteOffset,
		vertices.data() + firstVertex,
		byteCount);
	const D3D12_RANGE writtenRange{ byteOffset, byteOffset + byteCount };
	m_vertexBuffer->Unmap(0, &writtenRange);

	if (!m_cpuVertices || m_cpuVertices.use_count() > 1 || m_cpuVertices->size() != vertices.size())
	{
		m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>(vertices);
	}
	else
	{
		std::copy(
			vertices.begin() + static_cast<std::ptrdiff_t>(firstVertex),
			vertices.begin() + static_cast<std::ptrdiff_t>(firstVertex + vertexCount),
			m_cpuVertices->begin() + static_cast<std::ptrdiff_t>(firstVertex));
	}
	if (recalculateBounds)
		UpdateLocalBounds(*m_cpuVertices);
	else
		ExpandLocalBounds(*m_cpuVertices, firstVertex, vertexCount);
	ClearMeshletBuffers();

	const UINT vbSize = static_cast<UINT>(vertices.size() * sizeof(SimpleVertex));
	m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
	m_vbView.StrideInBytes = m_vertexStride;
	m_vbView.SizeInBytes = vbSize;
	return true;
}


namespace
{
	constexpr uint32_t kMeshletMaxVertices = 64;
	constexpr uint32_t kMeshletMaxTriangles = 124;

	constexpr uint32_t kMeshletCacheVersion = 7;
	constexpr uint64_t kFnvOffsetBasis64 = 14695981039346656037ull;
	constexpr uint64_t kFnvPrime64 = 1099511628211ull;

	void HashBytes64(uint64_t& hash, const void* data, size_t size)
	{
		if (!data || size == 0) return;
		const uint8_t* bytes = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= static_cast<uint64_t>(bytes[i]);
			hash *= kFnvPrime64;
		}
	}

	template <class T>
	void HashValue64(uint64_t& hash, const T& value)
	{
		HashBytes64(hash, &value, sizeof(T));
	}

	void HashString64(uint64_t& hash, const std::string& value)
	{
		HashBytes64(hash, value.data(), value.size());
		const uint8_t zero = 0;
		HashBytes64(hash, &zero, sizeof(zero));
	}

	std::string ToHex64(uint64_t value)
	{
		std::ostringstream oss;
		oss << std::hex << std::setw(16) << std::setfill('0') << value;
		return oss.str();
	}

	std::string ExtractSourcePathFromMeshletCacheKey(const std::string& key)
	{
		const size_t tag = key.find('#');
		return (tag == std::string::npos) ? key : key.substr(0, tag);
	}

	std::filesystem::path MakeFilesystemPathFromUtf8(const std::string& pathUtf8)
	{
#ifdef _WIN32
		if (pathUtf8.empty()) return {};
		const int wideLength = MultiByteToWideChar(CP_UTF8, 0, pathUtf8.c_str(), static_cast<int>(pathUtf8.size()), nullptr, 0);
		if (wideLength <= 0) return std::filesystem::path(pathUtf8);
		std::wstring widePath(static_cast<size_t>(wideLength), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, pathUtf8.c_str(), static_cast<int>(pathUtf8.size()), widePath.data(), wideLength);
		return std::filesystem::path(widePath);
#else
		return std::filesystem::path(pathUtf8);
#endif
	}

	uint64_t GetFileWriteStampForCache(const std::string& pathUtf8)
	{
		if (pathUtf8.empty()) return 0;

		std::error_code ec;
		const std::filesystem::path path = MakeFilesystemPathFromUtf8(pathUtf8);
		const auto writeTime = std::filesystem::last_write_time(path, ec);
		if (ec) return 0;

		return static_cast<uint64_t>(writeTime.time_since_epoch().count());
	}

	uint64_t GetFileSizeForCache(const std::string& pathUtf8)
	{
		if (pathUtf8.empty()) return 0;

		std::error_code ec;
		const std::filesystem::path path = MakeFilesystemPathFromUtf8(pathUtf8);
		const auto size = std::filesystem::file_size(path, ec);
		if (ec) return 0;

		return static_cast<uint64_t>(size);
	}

	std::vector<std::filesystem::path> GetMeshletValidationDependencies(const std::filesystem::path& sourcePath)
	{
		std::vector<std::filesystem::path> deps = AssetMeta::GetRecordedDependencies(sourcePath);
		deps.erase(
			std::remove_if(deps.begin(), deps.end(), [](const std::filesystem::path& dep)
			{
				std::wstring ext = dep.extension().wstring();
				std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
				return ext != L".bin";
			}),
			deps.end());
		return deps;
	}

	uint64_t BuildMeshletIdentityHash(
		const std::string& meshletCacheSourceKey,
		uint64_t vertexCount,
		uint64_t indexCount,
		uint64_t meshletGpuStride,
		uint64_t triangleGpuStride)
	{
		// v8: source/dependency freshness is validated by AssetMeta.  Do not hash all
		// vertex/index bytes on every process start just to locate an existing cache.
		uint64_t hash = kFnvOffsetBasis64;
		HashValue64(hash, kMeshletCacheVersion);
		HashValue64(hash, kMeshletMaxVertices);
		HashValue64(hash, kMeshletMaxTriangles);
		HashValue64(hash, sizeof(SimpleVertex));
		HashValue64(hash, meshletGpuStride);
		HashValue64(hash, triangleGpuStride);
		HashString64(hash, meshletCacheSourceKey);
		HashValue64(hash, vertexCount);
		HashValue64(hash, indexCount);
		return hash;
	}

	uint64_t BuildLegacyMeshletHash(
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		const std::string& meshletCacheSourceKey,
		uint64_t meshletGpuStride,
		uint64_t triangleGpuStride)
	{
		uint64_t hash = kFnvOffsetBasis64;
		const std::string sourcePathUtf8 = ExtractSourcePathFromMeshletCacheKey(meshletCacheSourceKey);
		const uint64_t sourceWriteStamp = GetFileWriteStampForCache(sourcePathUtf8);
		const uint64_t sourceFileSize = GetFileSizeForCache(sourcePathUtf8);

		HashValue64(hash, kMeshletCacheVersion);
		HashValue64(hash, kMeshletMaxVertices);
		HashValue64(hash, kMeshletMaxTriangles);
		HashValue64(hash, sizeof(SimpleVertex));
		HashValue64(hash, meshletGpuStride);
		HashValue64(hash, triangleGpuStride);
		HashString64(hash, meshletCacheSourceKey);
		HashValue64(hash, sourceWriteStamp);
		HashValue64(hash, sourceFileSize);
		const uint64_t vertexCount = static_cast<uint64_t>(vertices.size());
		const uint64_t indexCount = static_cast<uint64_t>(indices.size());
		HashValue64(hash, vertexCount);
		HashValue64(hash, indexCount);
		HashBytes64(hash, vertices.data(), vertices.size() * sizeof(SimpleVertex));
		HashBytes64(hash, indices.data(), indices.size() * sizeof(uint32_t));
		return hash;
	}

	AssetMeta::CacheLookup ResolveMeshletMetaCache(
		const std::string& meshletCacheSourceKey,
		uint64_t vertexCount,
		uint64_t indexCount,
		uint64_t meshletGpuStride,
		uint64_t triangleGpuStride)
	{
		const std::string sourcePathUtf8 = ExtractSourcePathFromMeshletCacheKey(meshletCacheSourceKey);
		const std::filesystem::path sourcePath = MakeFilesystemPathFromUtf8(sourcePathUtf8);
		if (sourcePath.empty()) return {};

		const uint64_t identity = BuildMeshletIdentityHash(meshletCacheSourceKey, vertexCount, indexCount, meshletGpuStride, triangleGpuStride);
		const std::string variant = ToHex64(identity);
		const auto deps = GetMeshletValidationDependencies(sourcePath);
		return AssetMeta::ResolveCache(
			sourcePath,
			AssetMeta::AssetType::Model,
			"meshlet-family",
			kMeshletCacheVersion,
			std::filesystem::path("AssetCache") / "MeshletCache",
			".mlc",
			variant,
			deps,
			{});
	}

	template <class T>
	bool ReadBinaryValue(std::ifstream& in, T& out)
	{
		in.read(reinterpret_cast<char*>(&out), sizeof(T));
		return static_cast<bool>(in);
	}

	template <class T>
	bool WriteBinaryValue(std::ofstream& out, const T& value)
	{
		out.write(reinterpret_cast<const char*>(&value), sizeof(T));
		return static_cast<bool>(out);
	}

	template <class T>
	bool ReadBinaryVector(std::ifstream& in, std::vector<T>& out, uint64_t count, uint64_t maxCount)
	{
		if (count == 0 || count > maxCount) return false;
		if (count > static_cast<uint64_t>((std::numeric_limits<size_t>::max)() / sizeof(T))) return false;

		out.resize(static_cast<size_t>(count));
		in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size() * sizeof(T)));
		return static_cast<bool>(in);
	}

	template <class T>
	bool WriteBinaryVector(std::ofstream& out, const std::vector<T>& data)
	{
		if (data.empty()) return true;
		out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size() * sizeof(T)));
		return static_cast<bool>(out);
	}


	template <class T>
	bool CreateStaticStructuredBuffer(
		ID3D12Device* device,
		const std::vector<T>& data,
		D3D12_RESOURCE_STATES finalState,
		Microsoft::WRL::ComPtr<ID3D12Resource>& out)
	{
		if (!device || data.empty()) return false;
		StaticBufferUpload upload{ data.data(), static_cast<UINT64>(data.size() * sizeof(T)), finalState, &out };
		return UploadStaticBuffers(device, &upload, 1);
	}
}

namespace
{
	struct MeshletCacheHeader
	{
		char magic[8] = { 'M', 'S', 'H', 'L', 'E', 'T', 'C', '1' };
		uint32_t version = kMeshletCacheVersion;
		uint32_t meshletMaxVertices = kMeshletMaxVertices;
		uint32_t meshletMaxTriangles = kMeshletMaxTriangles;
		uint32_t vertexStride = sizeof(SimpleVertex);
		uint32_t meshletGpuStride = 0;
		uint32_t triangleGpuStride = 0;
		uint64_t cacheHash = 0;
		uint64_t vertexCount = 0;
		uint64_t indexCount = 0;
		uint64_t meshletCount = 0;
		uint64_t meshletVertexIndexCount = 0;
		uint64_t meshletTriangleCount = 0;
		uint32_t lodLevelCount = 0;
		uint32_t lodFirstMeshlet[3] = {};
		uint32_t lodMeshletCount[3] = {};
		uint32_t lodTriangleCount[3] = {};
		float lodTriangleRatio[3] = {};
	};
}

bool Mesh::TryLoadMeshletCache(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	const std::string& meshletCacheSourceKey,
	std::vector<MeshletGPU>& meshlets,
	std::vector<uint32_t>& meshletVertexIndices,
	std::vector<MeshletTriangleGPU>& meshletTriangles,
	std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
	uint32_t& lodLevelCount) const
{
	meshlets.clear();
	meshletVertexIndices.clear();
	meshletTriangles.clear();
	lodRanges = {};
	lodLevelCount = 0;

	if (meshletCacheSourceKey.empty() || vertices.empty() || indices.empty())
		return false;

	const uint64_t vertexCount = static_cast<uint64_t>(vertices.size());
	const uint64_t indexCount = static_cast<uint64_t>(indices.size());
	const uint64_t meshletGpuStride = static_cast<uint64_t>(sizeof(MeshletGPU));
	const uint64_t triangleGpuStride = static_cast<uint64_t>(sizeof(MeshletTriangleGPU));
	const uint64_t identityHash = BuildMeshletIdentityHash(
		meshletCacheSourceKey, vertexCount, indexCount, meshletGpuStride, triangleGpuStride);
	AssetMeta::CacheLookup lookup = ResolveMeshletMetaCache(
		meshletCacheSourceKey, vertexCount, indexCount, meshletGpuStride, triangleGpuStride);
	uint64_t currentHash = identityHash;
	HashValue64(currentHash, lookup.validationToken);

	auto loadFile = [&](const std::filesystem::path& cachePath, uint64_t expectedHash) -> bool
	{
		std::ifstream in(cachePath, std::ios::binary);
		if (!in) return false;

		MeshletCacheHeader header{};
		if (!ReadBinaryValue(in, header)) return false;

		const char expectedMagic[8] = { 'M', 'S', 'H', 'L', 'E', 'T', 'C', '1' };
		if (std::memcmp(header.magic, expectedMagic, sizeof(expectedMagic)) != 0) return false;

		if (header.version != kMeshletCacheVersion ||
			header.meshletMaxVertices != kMeshletMaxVertices ||
			header.meshletMaxTriangles != kMeshletMaxTriangles ||
			header.vertexStride != sizeof(SimpleVertex) ||
			header.meshletGpuStride != sizeof(MeshletGPU) ||
			header.triangleGpuStride != sizeof(MeshletTriangleGPU) ||
			header.cacheHash != expectedHash ||
			header.vertexCount != vertexCount ||
			header.indexCount != indexCount ||
			header.lodLevelCount == 0 ||
			header.lodLevelCount > kMeshletLodLevelMax)
		{
			return false;
		}

		constexpr uint64_t kMaxCachedMeshlets = 16ull * 1024ull * 1024ull;
		constexpr uint64_t kMaxCachedVertexIndices = 256ull * 1024ull * 1024ull;
		constexpr uint64_t kMaxCachedTriangles = 256ull * 1024ull * 1024ull;

		if (!ReadBinaryVector(in, meshlets, header.meshletCount, kMaxCachedMeshlets)) return false;
		if (!ReadBinaryVector(in, meshletVertexIndices, header.meshletVertexIndexCount, kMaxCachedVertexIndices)) return false;
		if (!ReadBinaryVector(in, meshletTriangles, header.meshletTriangleCount, kMaxCachedTriangles)) return false;

		if (meshlets.empty() || meshletVertexIndices.empty() || meshletTriangles.empty())
		{
			meshlets.clear();
			meshletVertexIndices.clear();
			meshletTriangles.clear();
			return false;
		}

		for (uint32_t lod = 0; lod < header.lodLevelCount; ++lod)
		{
			MeshletLodRange range{};
			range.firstMeshlet = header.lodFirstMeshlet[lod];
			range.meshletCount = header.lodMeshletCount[lod];
			range.triangleCount = header.lodTriangleCount[lod];
			range.triangleRatio = header.lodTriangleRatio[lod];
			if (range.meshletCount == 0 ||
				range.firstMeshlet >= meshlets.size() ||
				range.firstMeshlet + range.meshletCount > meshlets.size())
			{
				meshlets.clear();
				meshletVertexIndices.clear();
				meshletTriangles.clear();
				lodRanges = {};
				lodLevelCount = 0;
				return false;
			}
			lodRanges[lod] = range;
		}
		lodLevelCount = header.lodLevelCount;
		return true;
	};

	// Fast path: source + external .bin stamps are already validated by AssetMeta.
	// No O(vertex+index) geometry hash is needed on subsequent process starts.
	if (!lookup.cachePath.empty() && loadFile(lookup.cachePath, currentHash))
	{
		return true;
	}

	// One-time migration from the old content-hash file.  The expensive full geometry
	// hash is only paid when the GUID/meta cache is absent or stale.
	const uint64_t legacyHash = BuildLegacyMeshletHash(
		vertices, indices, meshletCacheSourceKey, meshletGpuStride, triangleGpuStride);
	const std::filesystem::path legacyPath = std::filesystem::path("AssetCache") / "MeshletCache" / (ToHex64(legacyHash) + ".mlc");
	if (loadFile(legacyPath, legacyHash))
	{
		SaveMeshletCache(vertices, indices, meshletCacheSourceKey, meshlets, meshletVertexIndices, meshletTriangles, lodRanges, lodLevelCount);
		return true;
	}

	meshlets.clear();
	meshletVertexIndices.clear();
	meshletTriangles.clear();
	lodRanges = {};
	lodLevelCount = 0;
	return false;
}

void Mesh::SaveMeshletCache(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	const std::string& meshletCacheSourceKey,
	const std::vector<MeshletGPU>& meshlets,
	const std::vector<uint32_t>& meshletVertexIndices,
	const std::vector<MeshletTriangleGPU>& meshletTriangles,
	const std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
	uint32_t lodLevelCount) const
{
	if (meshletCacheSourceKey.empty() || vertices.empty() || indices.empty() ||
		meshlets.empty() || meshletVertexIndices.empty() || meshletTriangles.empty() ||
		lodLevelCount == 0 || lodLevelCount > kMeshletLodLevelMax)
	{
		return;
	}

	const uint64_t vertexCount = static_cast<uint64_t>(vertices.size());
	const uint64_t indexCount = static_cast<uint64_t>(indices.size());
	const uint64_t meshletGpuStride = static_cast<uint64_t>(sizeof(MeshletGPU));
	const uint64_t triangleGpuStride = static_cast<uint64_t>(sizeof(MeshletTriangleGPU));
	const uint64_t identityHash = BuildMeshletIdentityHash(
		meshletCacheSourceKey, vertexCount, indexCount, meshletGpuStride, triangleGpuStride);
	AssetMeta::CacheLookup lookup = ResolveMeshletMetaCache(
		meshletCacheSourceKey, vertexCount, indexCount, meshletGpuStride, triangleGpuStride);
	if (lookup.cachePath.empty()) return;
	uint64_t currentHash = identityHash;
	HashValue64(currentHash, lookup.validationToken);

	std::error_code ec;
	std::filesystem::create_directories(lookup.cachePath.parent_path(), ec);
	if (ec) return;

	std::filesystem::path tempPath = lookup.cachePath;
	tempPath += ".tmp";

	MeshletCacheHeader header{};
	header.meshletGpuStride = static_cast<uint32_t>(meshletGpuStride);
	header.triangleGpuStride = static_cast<uint32_t>(triangleGpuStride);
	header.cacheHash = currentHash;
	header.vertexCount = vertexCount;
	header.indexCount = indexCount;
	header.meshletCount = static_cast<uint64_t>(meshlets.size());
	header.meshletVertexIndexCount = static_cast<uint64_t>(meshletVertexIndices.size());
	header.meshletTriangleCount = static_cast<uint64_t>(meshletTriangles.size());
	header.lodLevelCount = lodLevelCount;
	for (uint32_t lod = 0; lod < lodLevelCount; ++lod)
	{
		header.lodFirstMeshlet[lod] = lodRanges[lod].firstMeshlet;
		header.lodMeshletCount[lod] = lodRanges[lod].meshletCount;
		header.lodTriangleCount[lod] = lodRanges[lod].triangleCount;
		header.lodTriangleRatio[lod] = lodRanges[lod].triangleRatio;
	}

	{
		std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
		if (!out) return;
		if (!WriteBinaryValue(out, header)) return;
		if (!WriteBinaryVector(out, meshlets)) return;
		if (!WriteBinaryVector(out, meshletVertexIndices)) return;
		if (!WriteBinaryVector(out, meshletTriangles)) return;
	}

	std::filesystem::rename(tempPath, lookup.cachePath, ec);
	if (ec)
	{
		ec.clear();
		std::filesystem::remove(lookup.cachePath, ec);
		ec.clear();
		std::filesystem::rename(tempPath, lookup.cachePath, ec);
	}

	if (!ec)
	{
		// Do not append one metadata cache record per primitive. The stable GUID path plus
		// validationToken embedded in the header invalidates this cache when source/.bin changes.
	}
}

namespace
{
	XMFLOAT3 Add3(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x + b.x, a.y + b.y, a.z + b.z); }
	XMFLOAT3 Sub3(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x - b.x, a.y - b.y, a.z - b.z); }
	XMFLOAT3 Mul3(const XMFLOAT3& a, float s) { return XMFLOAT3(a.x * s, a.y * s, a.z * s); }
	float Dot3(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	float LengthSq3(const XMFLOAT3& a) { return Dot3(a, a); }
	XMFLOAT3 Cross3(const XMFLOAT3& a, const XMFLOAT3& b)
	{
		return XMFLOAT3(
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x);
	}
	XMFLOAT3 Normalize3(const XMFLOAT3& a, const XMFLOAT3& fallback)
	{
		const float lenSq = LengthSq3(a);
		if (lenSq <= 1.0e-12f || !std::isfinite(lenSq))
			return fallback;
		return Mul3(a, 1.0f / std::sqrt(lenSq));
	}

	// Meshlet 分割の作業用三角形。
	struct MeshletTriangleWork
	{
		uint32_t v[3]{};
		XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
		XMFLOAT3 normal{ 0.0f, 0.0f, 1.0f };
		// 辺を共有する三角形 (最大8つ)。
		std::array<uint32_t, 8> neighbors{};
		uint32_t neighborCount = 0;
		// 重心の Morton 符号。空間的に近い三角形が近い値になる。
		uint32_t morton = 0;
	};

	// 範囲外の頂点番号・縮退三角形を除いた作業用三角形を作る。
	std::vector<MeshletTriangleWork> CollectMeshletTriangles(const std::vector<SimpleVertex>& vertices, const std::vector<uint32_t>& indices)
	{
		std::vector<MeshletTriangleWork> triangles;
		const size_t srcTriangleCount = indices.size() / 3;
		triangles.reserve(srcTriangleCount);
		for (size_t triIndex = 0; triIndex < srcTriangleCount; ++triIndex)
		{
			const uint32_t i0 = indices[triIndex * 3 + 0];
			const uint32_t i1 = indices[triIndex * 3 + 1];
			const uint32_t i2 = indices[triIndex * 3 + 2];
			if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
				continue;
			if (i0 == i1 || i1 == i2 || i2 == i0)
				continue;

			const XMFLOAT3& p0 = vertices[i0].position;
			const XMFLOAT3& p1 = vertices[i1].position;
			const XMFLOAT3& p2 = vertices[i2].position;
			const XMFLOAT3 n = Cross3(Sub3(p1, p0), Sub3(p2, p0));
			if (LengthSq3(n) <= 1.0e-16f)
				continue;

			MeshletTriangleWork tri{};
			tri.v[0] = i0;
			tri.v[1] = i1;
			tri.v[2] = i2;
			tri.center = XMFLOAT3(
				(p0.x + p1.x + p2.x) / 3.0f,
				(p0.y + p1.y + p2.y) / 3.0f,
				(p0.z + p1.z + p2.z) / 3.0f);
			tri.normal = Normalize3(n, XMFLOAT3(0.0f, 0.0f, 1.0f));
			triangles.push_back(tri);
		}
		return triangles;
	}

	// 重心 (center) の Morton 符号を morton へ入れる。Meshlet 構築と LOD 間引きで共用する。
	template <class Triangle>
	void AssignMortonCodes(std::vector<Triangle>& triangles)
	{
		XMFLOAT3 centerMin(FLT_MAX, FLT_MAX, FLT_MAX);
		XMFLOAT3 centerMax(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (const Triangle& tri : triangles)
		{
			centerMin.x = (std::min)(centerMin.x, tri.center.x);
			centerMin.y = (std::min)(centerMin.y, tri.center.y);
			centerMin.z = (std::min)(centerMin.z, tri.center.z);
			centerMax.x = (std::max)(centerMax.x, tri.center.x);
			centerMax.y = (std::max)(centerMax.y, tri.center.y);
			centerMax.z = (std::max)(centerMax.z, tri.center.z);
		}

		// 10bit の値を、3bit おきに広げる (x,y,z を交互に並べるため)。
		auto expandBits10 = [](uint32_t v) -> uint32_t
			{
				v &= 0x000003ffu;
				v = (v | (v << 16)) & 0x030000ffu;
				v = (v | (v << 8)) & 0x0300f00fu;
				v = (v | (v << 4)) & 0x030c30c3u;
				v = (v | (v << 2)) & 0x09249249u;
				return v;
			};
		auto quantize10 = [](float value, float minValue, float maxValue) -> uint32_t
			{
				const float range = maxValue - minValue;
				if (range <= 1.0e-8f || !std::isfinite(range))
					return 0u;
				const float t = std::clamp((value - minValue) / range, 0.0f, 1.0f);
				return static_cast<uint32_t>(t * 1023.0f + 0.5f);
			};

		for (Triangle& tri : triangles)
		{
			const uint32_t x = quantize10(tri.center.x, centerMin.x, centerMax.x);
			const uint32_t y = quantize10(tri.center.y, centerMin.y, centerMax.y);
			const uint32_t z = quantize10(tri.center.z, centerMin.z, centerMax.z);
			tri.morton = expandBits10(x) | (expandBits10(y) << 1) | (expandBits10(z) << 2);
		}
	}

	void BuildTriangleAdjacency(std::vector<MeshletTriangleWork>& triangles)
	{
		auto edgeKey = [](uint32_t a, uint32_t b) -> uint64_t
			{
				const uint32_t lo = (std::min)(a, b);
				const uint32_t hi = (std::max)(a, b);
				return (static_cast<uint64_t>(lo) << 32) | static_cast<uint64_t>(hi);
			};
		auto appendNeighbor = [](MeshletTriangleWork& tri, uint32_t neighbor)
			{
				for (uint32_t i = 0; i < tri.neighborCount; ++i)
				{
					if (tri.neighbors[i] == neighbor)
						return;
				}
				if (tri.neighborCount < static_cast<uint32_t>(tri.neighbors.size()))
					tri.neighbors[tri.neighborCount++] = neighbor;
			};

		std::unordered_map<uint64_t, std::vector<uint32_t>> edgeToTriangles;
		edgeToTriangles.reserve(triangles.size() * 3u);
		for (uint32_t triIndex = 0; triIndex < static_cast<uint32_t>(triangles.size()); ++triIndex)
		{
			const MeshletTriangleWork& tri = triangles[triIndex];
			const uint32_t edgeVerts[3][2] =
			{
				{ tri.v[0], tri.v[1] },
				{ tri.v[1], tri.v[2] },
				{ tri.v[2], tri.v[0] }
			};
			for (const auto& e : edgeVerts)
			{
				std::vector<uint32_t>& attached = edgeToTriangles[edgeKey(e[0], e[1])];
				for (uint32_t other : attached)
				{
					appendNeighbor(triangles[triIndex], other);
					appendNeighbor(triangles[other], triIndex);
				}
				attached.push_back(triIndex);
			}
		}
	}

	// 三角形番号を Morton 順に並べる。Meshlet の種 (起点) はこの順に選ぶ。
	std::vector<uint32_t> MakeMortonOrder(const std::vector<MeshletTriangleWork>& triangles)
	{
		std::vector<uint32_t> order(triangles.size());
		for (uint32_t i = 0; i < static_cast<uint32_t>(order.size()); ++i)
			order[i] = i;
		std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b)
			{
				if (triangles[a].morton != triangles[b].morton)
					return triangles[a].morton < triangles[b].morton;
				return a < b;
			});
		return order;
	}

	// 種の三角形から隣接三角形を貪欲に足して Meshlet を育てる。
	// MeshletT / TriangleT は Mesh の非公開型なので、テンプレート引数で受け取る。
	template <class MeshletT, class TriangleT>
	class MeshletGrower
	{
	public:
		MeshletGrower(
			const std::vector<SimpleVertex>& vertices,
			const std::vector<MeshletTriangleWork>& triangles,
			float boundsRadiusSq,
			std::vector<MeshletT>& meshlets,
			std::vector<uint32_t>& meshletVertexIndices,
			std::vector<TriangleT>& meshletTriangles)
			: m_vertices(vertices)
			, m_triangles(triangles)
			, m_boundsRadiusSq(boundsRadiusSq)
			, m_meshlets(meshlets)
			, m_vertexIndices(meshletVertexIndices)
			, m_meshletTriangles(meshletTriangles)
			, m_seedOrder(MakeMortonOrder(triangles))
			, m_emitted(triangles.size(), 0)
			, m_queued(triangles.size(), 0)
		{
			m_localMap.reserve(kMeshletMaxVertices);
			m_candidates.reserve(kMeshletMaxTriangles * 2u);
		}

		void Run()
		{
			while (m_emittedCount < m_triangles.size())
			{
				const uint32_t seed = FindNextSeed();
				if (seed == UINT32_MAX)
					break;

				MeshletT current{};
				current.vertexOffset = static_cast<uint32_t>(m_vertexIndices.size());
				current.triangleOffset = static_cast<uint32_t>(m_meshletTriangles.size());
				m_localMap.clear();

				GrowFromSeed(current, seed);
				FillWithLooseTriangles(current);

				if (current.triangleCount > 0)
				{
					FinalizeBounds(current);
					m_meshlets.push_back(current);
				}
			}
		}

	private:
		uint32_t FindNextSeed()
		{
			while (m_nextSeedCursor < m_seedOrder.size())
			{
				const uint32_t tri = m_seedOrder[m_nextSeedCursor++];
				if (!m_emitted[tri])
					return tri;
			}
			return UINT32_MAX;
		}

		// この三角形を足すと、Meshlet の頂点がいくつ増えるか。
		uint32_t CountAdditionalVertices(const MeshletTriangleWork& tri) const
		{
			uint32_t additional = 0;
			for (uint32_t idx : tri.v)
			{
				if (m_localMap.find(idx) == m_localMap.end())
					++additional;
			}
			return additional;
		}

		void AddCandidate(uint32_t triIndex)
		{
			if (triIndex >= m_triangles.size()) return;
			if (m_emitted[triIndex] || m_queued[triIndex]) return;
			m_queued[triIndex] = 1;
			m_candidates.push_back(triIndex);
		}

		void AddTriangle(MeshletT& meshlet, uint32_t triIndex)
		{
			const MeshletTriangleWork& tri = m_triangles[triIndex];
			TriangleT localTri{};
			uint32_t* dst[3] = { &localTri.i0, &localTri.i1, &localTri.i2 };
			for (int i = 0; i < 3; ++i)
			{
				const uint32_t globalIndex = tri.v[i];
				auto it = m_localMap.find(globalIndex);
				if (it == m_localMap.end())
				{
					const uint32_t localIndex = meshlet.vertexCount++;
					m_localMap.emplace(globalIndex, localIndex);
					m_vertexIndices.push_back(globalIndex);
					*dst[i] = localIndex;
				}
				else
				{
					*dst[i] = it->second;
				}
			}
			m_meshletTriangles.push_back(localTri);
			++meshlet.triangleCount;
			m_emitted[triIndex] = 1;
			++m_emittedCount;
		}

		void GrowFromSeed(MeshletT& current, uint32_t seed)
		{
			m_candidates.clear();
			std::fill(m_queued.begin(), m_queued.end(), 0);
			AddCandidate(seed);

			XMFLOAT3 centerAccum(0.0f, 0.0f, 0.0f);
			XMFLOAT3 normalAccum(0.0f, 0.0f, 0.0f);
			for (;;)
			{
				const XMFLOAT3 currentCenter = (current.triangleCount > 0)
					? Mul3(centerAccum, 1.0f / static_cast<float>(current.triangleCount))
					: m_triangles[seed].center;
				const XMFLOAT3 currentNormal = Normalize3(normalAccum, m_triangles[seed].normal);

				int bestCandidateIndex = -1;
				float bestScore = std::numeric_limits<float>::max();
				for (uint32_t i = 0; i < static_cast<uint32_t>(m_candidates.size()); ++i)
				{
					const uint32_t triIndex = m_candidates[i];
					if (triIndex >= m_triangles.size() || m_emitted[triIndex])
						continue;

					const MeshletTriangleWork& tri = m_triangles[triIndex];
					const uint32_t additionalVertices = CountAdditionalVertices(tri);
					if (current.triangleCount + 1u > kMeshletMaxTriangles)
						continue;
					if (current.vertexCount + additionalVertices > kMeshletMaxVertices)
						continue;

					const float spatial = LengthSq3(Sub3(tri.center, currentCenter)) / m_boundsRadiusSq;
					const float normalMismatch = 1.0f - std::clamp(Dot3(currentNormal, tri.normal), -1.0f, 1.0f);

					// まず頂点再利用率を最優先し、次に空間的なまとまり、最後に面の向きを見る。
					// これにより「入力順に124三角形ずつ詰める」方式より半径が小さい meshlet になりやすく、
					// Mesh Shader 側の sphere frustum culling が効きやすくなる。
					const float score =
						static_cast<float>(additionalVertices) * 32.0f +
						spatial * 8.0f +
						normalMismatch * 2.0f +
						static_cast<float>(i) * 0.001f;
					if (score < bestScore)
					{
						bestScore = score;
						bestCandidateIndex = static_cast<int>(i);
					}
				}
				if (bestCandidateIndex < 0)
					break;

				const uint32_t triIndex = m_candidates[static_cast<size_t>(bestCandidateIndex)];
				m_candidates[static_cast<size_t>(bestCandidateIndex)] = m_candidates.back();
				m_candidates.pop_back();
				if (m_emitted[triIndex])
					continue;

				const MeshletTriangleWork& tri = m_triangles[triIndex];
				AddTriangle(current, triIndex);
				centerAccum = Add3(centerAccum, tri.center);
				normalAccum = Add3(normalAccum, tri.normal);
				for (uint32_t n = 0; n < tri.neighborCount; ++n)
					AddCandidate(tri.neighbors[n]);
			}
		}

		// 非連結の小さな三角形群では、隣接候補だけだと meshlet が細かくなりすぎることがある。
		// 空きが大きい場合だけ、Morton 順の近い未処理三角形も詰めて dispatch 数を抑える。
		void FillWithLooseTriangles(MeshletT& current)
		{
			while (current.triangleCount < kMeshletMaxTriangles && current.vertexCount + 3u <= kMeshletMaxVertices)
			{
				uint32_t nextLoose = UINT32_MAX;
				for (uint32_t triIndex : m_seedOrder)
				{
					if (m_emitted[triIndex])
						continue;
					if (current.vertexCount + CountAdditionalVertices(m_triangles[triIndex]) <= kMeshletMaxVertices)
					{
						nextLoose = triIndex;
						break;
					}
				}
				if (nextLoose == UINT32_MAX)
					break;
				AddTriangle(current, nextLoose);
			}
		}

		// Meshlet 内の三角形の外積 (面積付き法線)。頂点番号が壊れていれば false。
		bool TriangleCross(const MeshletT& meshlet, const TriangleT& tri, XMFLOAT3& outCross) const
		{
			const uint32_t gi0 = m_vertexIndices[meshlet.vertexOffset + tri.i0];
			const uint32_t gi1 = m_vertexIndices[meshlet.vertexOffset + tri.i1];
			const uint32_t gi2 = m_vertexIndices[meshlet.vertexOffset + tri.i2];
			if (gi0 >= m_vertices.size() || gi1 >= m_vertices.size() || gi2 >= m_vertices.size()) return false;
			const XMFLOAT3& p0 = m_vertices[gi0].position;
			const XMFLOAT3& p1 = m_vertices[gi1].position;
			const XMFLOAT3& p2 = m_vertices[gi2].position;
			outCross = Cross3(Sub3(p1, p0), Sub3(p2, p0));
			return true;
		}

		// 境界球 (frustum culling 用) と法線コーン (将来の cone culling 用) を求める。
		void FinalizeBounds(MeshletT& meshlet) const
		{
			if (meshlet.vertexCount == 0) return;

			XMFLOAT3 minP(FLT_MAX, FLT_MAX, FLT_MAX);
			XMFLOAT3 maxP(-FLT_MAX, -FLT_MAX, -FLT_MAX);
			for (uint32_t i = 0; i < meshlet.vertexCount; ++i)
			{
				const uint32_t globalIndex = m_vertexIndices[meshlet.vertexOffset + i];
				if (globalIndex >= m_vertices.size()) continue;
				const XMFLOAT3& p = m_vertices[globalIndex].position;
				minP.x = (std::min)(minP.x, p.x);
				minP.y = (std::min)(minP.y, p.y);
				minP.z = (std::min)(minP.z, p.z);
				maxP.x = (std::max)(maxP.x, p.x);
				maxP.y = (std::max)(maxP.y, p.y);
				maxP.z = (std::max)(maxP.z, p.z);
			}
			const XMFLOAT3 center(
				(minP.x + maxP.x) * 0.5f,
				(minP.y + maxP.y) * 0.5f,
				(minP.z + maxP.z) * 0.5f);

			float radiusSq = 0.0f;
			for (uint32_t i = 0; i < meshlet.vertexCount; ++i)
			{
				const uint32_t globalIndex = m_vertexIndices[meshlet.vertexOffset + i];
				if (globalIndex >= m_vertices.size()) continue;
				radiusSq = (std::max)(radiusSq, LengthSq3(Sub3(m_vertices[globalIndex].position, center)));
			}

			XMFLOAT3 normalSum(0.0f, 0.0f, 0.0f);
			for (uint32_t i = 0; i < meshlet.triangleCount; ++i)
			{
				XMFLOAT3 cross{};
				if (TriangleCross(meshlet, m_meshletTriangles[meshlet.triangleOffset + i], cross))
					normalSum = Add3(normalSum, Normalize3(cross, XMFLOAT3(0.0f, 0.0f, 1.0f)));
			}
			const XMFLOAT3 coneAxis = Normalize3(normalSum, XMFLOAT3(0.0f, 0.0f, 1.0f));
			float coneCutoff = 1.0f;
			for (uint32_t i = 0; i < meshlet.triangleCount; ++i)
			{
				XMFLOAT3 cross{};
				if (TriangleCross(meshlet, m_meshletTriangles[meshlet.triangleOffset + i], cross))
					coneCutoff = (std::min)(coneCutoff, Dot3(coneAxis, Normalize3(cross, coneAxis)));
			}

			meshlet.centerX = center.x;
			meshlet.centerY = center.y;
			meshlet.centerZ = center.z;
			meshlet.radius = std::sqrt(radiusSq);

			// 現在の HLSL は安全優先で cone culling を無効にしているが、将来の LOD / cone culling 用に
			// 正規化済みの cone 情報だけは作っておく。coneCutoff が低すぎる meshlet は実行時で使わない想定。
			meshlet.coneAxisX = coneAxis.x;
			meshlet.coneAxisY = coneAxis.y;
			meshlet.coneAxisZ = coneAxis.z;
			meshlet.coneCutoff = std::isfinite(coneCutoff) ? coneCutoff : -1.0f;
		}

		const std::vector<SimpleVertex>& m_vertices;
		const std::vector<MeshletTriangleWork>& m_triangles;
		const float m_boundsRadiusSq;
		std::vector<MeshletT>& m_meshlets;
		std::vector<uint32_t>& m_vertexIndices;
		std::vector<TriangleT>& m_meshletTriangles;

		const std::vector<uint32_t> m_seedOrder;
		size_t m_nextSeedCursor = 0;
		std::vector<uint8_t> m_emitted;
		std::vector<uint8_t> m_queued;
		size_t m_emittedCount = 0;
		// 元メッシュの頂点番号 → 作成中 Meshlet 内の頂点番号。
		std::unordered_map<uint32_t, uint32_t> m_localMap;
		std::vector<uint32_t> m_candidates;
	};
}

// 三角形を最大 kMeshletMaxTriangles 個 / 頂点 kMeshletMaxVertices 個の Meshlet へ分ける。
// 空間的にまとまった Meshlet ほど境界球が小さくなり、Mesh Shader のカリングが効く。
bool Mesh::BuildMeshlets(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	std::vector<MeshletGPU>& meshlets,
	std::vector<uint32_t>& meshletVertexIndices,
	std::vector<MeshletTriangleGPU>& meshletTriangles) const
{
	meshlets.clear();
	meshletVertexIndices.clear();
	meshletTriangles.clear();
	if (vertices.empty() || indices.size() < 3) return false;

	std::vector<MeshletTriangleWork> triangles = CollectMeshletTriangles(vertices, indices);
	if (triangles.empty())
		return false;
	AssignMortonCodes(triangles);
	BuildTriangleAdjacency(triangles);

	// 空間的なまとまりの評価は、メッシュの大きさで正規化する。
	const float boundsRadiusSq = (m_hasBounds && m_boundsRadius > 1.0e-4f)
		? (m_boundsRadius * m_boundsRadius)
		: 1.0f;
	MeshletGrower<MeshletGPU, MeshletTriangleGPU> grower(vertices, triangles, boundsRadiusSq, meshlets, meshletVertexIndices, meshletTriangles);
	grower.Run();

	return !meshlets.empty() && !meshletVertexIndices.empty() && !meshletTriangles.empty();
}


namespace
{
	// LOD 用に残す候補の三角形。
	struct DecimationTriangle
	{
		uint32_t triIndex = 0;
		uint32_t morton = 0;
		float areaSq = 0.0f;
		DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
	};

	// 範囲外・縮退・面積0の三角形を除き、重心と面積 (の2乗) を求める。
	std::vector<DecimationTriangle> CollectDecimationTriangles(const std::vector<SimpleVertex>& vertices, const std::vector<uint32_t>& indices)
	{
		const size_t triangleCount = indices.size() / 3;
		std::vector<DecimationTriangle> picks;
		picks.reserve(triangleCount);
		for (size_t tri = 0; tri < triangleCount; ++tri)
		{
			const uint32_t i0 = indices[tri * 3 + 0];
			const uint32_t i1 = indices[tri * 3 + 1];
			const uint32_t i2 = indices[tri * 3 + 2];
			if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) continue;
			if (i0 == i1 || i1 == i2 || i2 == i0) continue;

			const DirectX::XMFLOAT3& p0 = vertices[i0].position;
			const DirectX::XMFLOAT3& p1 = vertices[i1].position;
			const DirectX::XMFLOAT3& p2 = vertices[i2].position;
			const float areaSq = LengthSq3(Cross3(Sub3(p1, p0), Sub3(p2, p0)));
			if (areaSq <= 1.0e-16f || !std::isfinite(areaSq)) continue;

			DecimationTriangle pick{};
			pick.triIndex = static_cast<uint32_t>(tri);
			pick.areaSq = areaSq;
			pick.center = DirectX::XMFLOAT3((p0.x + p1.x + p2.x) / 3.0f, (p0.y + p1.y + p2.y) / 3.0f, (p0.z + p1.z + p2.z) / 3.0f);
			picks.push_back(pick);
		}
		return picks;
	}
}

bool Mesh::BuildDecimatedIndexList(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	float targetTriangleRatio,
	std::vector<uint32_t>& outIndices) const
{
	outIndices.clear();
	if (vertices.empty() || indices.size() < 3) return false;

	const float ratio = std::clamp(targetTriangleRatio, 0.05f, 1.0f);
	if (ratio >= 0.98f)
	{
		outIndices = indices;
		return true;
	}

	std::vector<DecimationTriangle> picks = CollectDecimationTriangles(vertices, indices);
	if (picks.empty()) return false;
	AssignMortonCodes(picks);
	std::sort(picks.begin(), picks.end(), [](const DecimationTriangle& a, const DecimationTriangle& b)
	{
		if (a.morton != b.morton) return a.morton < b.morton;
		return a.triIndex < b.triIndex;
	});

	const size_t targetTriangleCount = (std::max<size_t>)(1, static_cast<size_t>(std::round(static_cast<double>(picks.size()) * ratio)));
	if (targetTriangleCount >= picks.size())
	{
		outIndices = indices;
		return true;
	}

	// Morton空間を均等に分割し、各セルから面積の大きい代表三角形を残す。
	// 入力順の単純間引きより、遠距離LODでモデル全体の分布が崩れにくい。
	std::vector<uint32_t> keptTriangles;
	keptTriangles.reserve(targetTriangleCount);
	for (size_t bucket = 0; bucket < targetTriangleCount; ++bucket)
	{
		const size_t begin = (bucket * picks.size()) / targetTriangleCount;
		const size_t end = ((bucket + 1) * picks.size()) / targetTriangleCount;
		if (begin >= end) continue;
		size_t best = begin;
		for (size_t i = begin + 1; i < end; ++i)
		{
			if (picks[i].areaSq > picks[best].areaSq) best = i;
		}
		keptTriangles.push_back(picks[best].triIndex);
	}
	std::sort(keptTriangles.begin(), keptTriangles.end());
	keptTriangles.erase(std::unique(keptTriangles.begin(), keptTriangles.end()), keptTriangles.end());

	outIndices.reserve(keptTriangles.size() * 3);
	for (uint32_t tri : keptTriangles)
	{
		const size_t base = static_cast<size_t>(tri) * 3u;
		if (base + 2 >= indices.size()) continue;
		outIndices.push_back(indices[base + 0]);
		outIndices.push_back(indices[base + 1]);
		outIndices.push_back(indices[base + 2]);
	}
	return outIndices.size() >= 3;
}

bool Mesh::BuildMeshletHierarchy(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices,
	std::vector<MeshletGPU>& meshlets,
	std::vector<uint32_t>& meshletVertexIndices,
	std::vector<MeshletTriangleGPU>& meshletTriangles,
	std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
	uint32_t& lodLevelCount) const
{
	meshlets.clear();
	meshletVertexIndices.clear();
	meshletTriangles.clear();
	lodRanges = {};
	lodLevelCount = 0;

	// 重要:
	// 以前の実装では LOD1/LOD2 を作るために、元の index list から三角形を間引いていた。
	// これは「簡易LOD」ではあるが、隣接面を再構成しないため、地形や大きなステージメッシュでは
	// カメラ距離によって選ばれた LOD1/LOD2 が穴あきメッシュになってしまう。
	//
	// Meshlet 階層LODで三角形数を本当に減らすには、quadric error / edge collapse などで
	// 位相を保った簡略化メッシュを作る必要がある。任意の三角形だけを削除する実装は、今回のような
	// 「特定位置でステージが剥がれる」表示バグの原因になる。
	//
	// そのため、ここでは安全性を優先し、Meshlet LOD は LOD0 の完全な meshlet range だけを登録する。
	// 画面サイズLOD / forced LOD / shadow bias 側から LOD1/LOD2 が要求されても、Mesh::DrawMeshShader 側で
	// LOD0 へクランプされるため、低LOD選択時も必ず完全な形状を描画する。
	// 実際に形状を軽くしたい場合は、cmp_ModelRenderer の model LOD に別モデルを指定する方式を使う。
	if (!BuildMeshlets(vertices, indices, meshlets, meshletVertexIndices, meshletTriangles))
		return false;

	MeshletLodRange fullRange{};
	fullRange.firstMeshlet = 0;
	fullRange.meshletCount = static_cast<uint32_t>(meshlets.size());
	fullRange.triangleCount = static_cast<uint32_t>(meshletTriangles.size());
	fullRange.triangleRatio = 1.0f;

	lodRanges[0] = fullRange;
	lodLevelCount = 1;
	return !meshlets.empty() && !meshletVertexIndices.empty() && !meshletTriangles.empty();
}

bool Mesh::CreateMeshletBuffers(
	ID3D12Device* device,
	const std::vector<SimpleVertex>& vertices,
	const std::vector<MeshletGPU>& meshlets,
	const std::vector<uint32_t>& meshletVertexIndices,
	const std::vector<MeshletTriangleGPU>& meshletTriangles,
	const std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
	uint32_t lodLevelCount)
{
	ClearMeshletBuffers();
	if (!device || vertices.empty() || meshlets.empty() || meshletVertexIndices.empty() || meshletTriangles.empty())
		return false;
	if (lodLevelCount == 0 || lodLevelCount > kMeshletLodLevelMax)
		return false;

	std::vector<StaticMeshVertexGPU> staticVertices;
	staticVertices.reserve(vertices.size());

	std::vector<MeshSkinVertexGPU> skinVertices;
	skinVertices.reserve(vertices.size());

	for (const SimpleVertex& v : vertices)
	{
		StaticMeshVertexGPU sv{};
		sv.position = v.position;
		sv.normal = v.normal;
		sv.color = v.color;
		sv.texcoord = v.texcoord;
		sv.tangent = v.tangent;
		staticVertices.push_back(sv);

		MeshSkinVertexGPU skin{};
		skin.boneIndex = v.boneIndex;
		skin.boneWeight = v.boneWeight;
		skinVertices.push_back(skin);
	}

	const D3D12_RESOURCE_STATES srvState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	if (!CreateStaticStructuredBuffer(device, staticVertices, srvState, m_meshShaderStaticVertexBuffer)) return false;
	if (!CreateStaticStructuredBuffer(device, skinVertices, srvState, m_meshShaderSkinVertexBuffer)) return false;
	if (!CreateStaticStructuredBuffer(device, meshlets, srvState, m_meshletBuffer)) return false;
	if (!CreateStaticStructuredBuffer(device, meshletVertexIndices, srvState, m_meshletVertexIndexBuffer)) return false;
	if (!CreateStaticStructuredBuffer(device, meshletTriangles, srvState, m_meshletTriangleBuffer)) return false;

	m_meshletCount = static_cast<UINT>(meshlets.size());
	m_meshletLodRanges = lodRanges;
	m_meshletLodLevelCount = lodLevelCount;
	m_meshletReady = true;
	return true;
}

void Mesh::ClearMeshletBuffers()
{
	m_meshShaderStaticVertexBuffer.Reset();
	m_meshShaderSkinVertexBuffer.Reset();
	m_meshletBuffer.Reset();
	m_meshletVertexIndexBuffer.Reset();
	m_meshletTriangleBuffer.Reset();
	m_meshletCount = 0;
	m_meshletLodRanges = {};
	m_meshletLodLevelCount = 0;
	m_meshletReady = false;
}

// -------------------------------------------------------------
// 初期化。
// -------------------------------------------------------------
bool Mesh::ShouldUseMeshShader(UINT instanceCount) const
{
	return ShouldUseMeshShader(instanceCount, 0);
}

bool Mesh::ShouldUseMeshShader(UINT instanceCount, uint32_t meshletLodLevel) const
{
	if (!CanUseMeshShader() || instanceCount == 0)
		return false;

	const MeshShaderSelectionSettings settings = GetMeshShaderSelectionSettings();
	const uint32_t resolvedMeshletLod = (m_meshletReady && m_meshletLodLevelCount > 0)
		? (std::min)(meshletLodLevel, m_meshletLodLevelCount - 1u)
		: 0u;
	const UINT meshletCount = GetMeshletCount(resolvedMeshletLod);
	const UINT triangleCount = GetMeshletTriangleCount(resolvedMeshletLod);
	const uint64_t totalMeshletGroups = static_cast<uint64_t>(meshletCount) * static_cast<uint64_t>(instanceCount);
	const uint64_t totalSubmittedTriangles = static_cast<uint64_t>(triangleCount) * static_cast<uint64_t>(instanceCount);

	// 本当に別LOD rangeがある場合だけ、LOD成立を優先してMesh Shaderを使う。
	// 安全化後の meshlet LOD は LOD0 のみなので、LOD1/LOD2要求だけで小物まで強制Dispatchしない。
	if (resolvedMeshletLod > 0 && meshletCount > 0)
		return true;

	// Mesh Shader は小さい batch では DispatchMesh / SRV 設定 / PSO 切り替えの固定コストが勝ちやすい。
	// 設定値は ImGui から調整できるようにし、環境やモデル量に合わせて安全に逃がす。
	if (totalMeshletGroups < static_cast<uint64_t>(settings.minMeshletGroups))
		return false;
	if (totalSubmittedTriangles < static_cast<uint64_t>(settings.minSubmittedTriangles))
		return false;

	// 単体の中規模モデルは従来 indexed draw のほうが安定することが多い。
	// 大きなモデルか、多数インスタンス化されたモデルだけを対象にする。
	if (instanceCount < settings.minInstancesForMediumMesh && triangleCount < settings.mediumMeshTriangleThreshold)
		return false;

	return true;
}

UINT Mesh::GetMeshletCount(uint32_t meshletLodLevel) const
{
	if (!m_meshletReady || m_meshletLodLevelCount == 0)
		return m_meshletCount;
	const uint32_t lod = (std::min)(meshletLodLevel, m_meshletLodLevelCount - 1u);
	const MeshletLodRange& range = m_meshletLodRanges[lod];
	return range.meshletCount > 0 ? range.meshletCount : m_meshletCount;
}

UINT Mesh::GetMeshletTriangleCount(uint32_t meshletLodLevel) const
{
	if (!m_meshletReady || m_meshletLodLevelCount == 0)
		return m_indexCount / 3u;
	const uint32_t lod = (std::min)(meshletLodLevel, m_meshletLodLevelCount - 1u);
	const MeshletLodRange& range = m_meshletLodRanges[lod];
	return range.triangleCount > 0 ? range.triangleCount : (m_indexCount / 3u);
}

MeshShaderSelectionSettings Mesh::GetMeshShaderSelectionSettings()
{
	return MutableMeshShaderSelectionSettings();
}

void Mesh::SetMeshShaderSelectionSettings(const MeshShaderSelectionSettings& settings)
{
	MutableMeshShaderSelectionSettings() = SanitizeMeshShaderSelectionSettings(settings);
}


void Mesh::Draw(ID3D12GraphicsCommandList* cmd, UINT instanceCount) const
{
	if (!cmd || m_indexCount == 0) return;

	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->IASetVertexBuffers(0, 1, &m_vbView);
	cmd->IASetIndexBuffer(&m_ibView);

	cmd->DrawIndexedInstanced(
		m_indexCount,
		instanceCount,
		0,
		0,
		0
	);
}

bool Mesh::DrawMeshShader(ID3D12GraphicsCommandList* cmd, UINT instanceCount) const
{
	return DrawMeshShader(cmd, instanceCount, 0);
}

bool Mesh::DrawMeshShader(ID3D12GraphicsCommandList* cmd, UINT instanceCount, uint32_t meshletLodLevel) const
{
	if (!cmd) return false;

#if ENGINECORE_HAS_MESH_SHADER_API
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList6> meshCmd;
	if (FAILED(cmd->QueryInterface(IID_PPV_ARGS(meshCmd.ReleaseAndGetAddressOf()))))
		return false;
	return DrawMeshShader(meshCmd.Get(), instanceCount, meshletLodLevel);
#else
	(void)instanceCount;
	(void)meshletLodLevel;
	return false;
#endif
}

#if ENGINECORE_HAS_MESH_SHADER_API
bool Mesh::DrawMeshShader(ID3D12GraphicsCommandList6* cmd, UINT instanceCount) const
{
	return DrawMeshShader(cmd, instanceCount, 0);
}

bool Mesh::DrawMeshShader(ID3D12GraphicsCommandList6* cmd, UINT instanceCount, uint32_t meshletLodLevel) const
{
	if (!cmd || instanceCount == 0 || !CanUseMeshShader()) return false;
	if (!m_meshShaderStaticVertexBuffer || !m_meshShaderSkinVertexBuffer || !m_meshletVertexIndexBuffer || !m_meshletTriangleBuffer || !m_meshletBuffer) return false;

	MeshletLodRange range{};
	if (m_meshletLodLevelCount > 0)
	{
		const uint32_t lod = (std::min)(meshletLodLevel, m_meshletLodLevelCount - 1u);
		range = m_meshletLodRanges[lod];
	}
	else
	{
		range.firstMeshlet = 0;
		range.meshletCount = m_meshletCount;
		range.triangleCount = m_indexCount / 3u;
		range.triangleRatio = 1.0f;
	}
	if (range.meshletCount == 0 || range.firstMeshlet + range.meshletCount > m_meshletCount)
		return false;

	// Mesh PSO は増幅シェーダー (MeshletCulling_AS.hlsl) 付き。
	// DispatchMesh の X は「増幅シェーダーのグループ数」で、1 グループが kMeshletsPerAmplificationGroup 個の
	// meshlet を判定し、見えるものだけ Mesh Shader を起動する。Y は instance。
	// HLSL 側 MESHLET_AS_GROUP_SIZE と必ず一致させること。
	constexpr UINT kMeshletsPerAmplificationGroup = 32u;

	// D3D12 仕様の DispatchMesh 上限:
	//   - 各次元 65535 group 以下
	//   - X*Y*Z の合計 2^22 group 以下
	// 各次元が 65535 以内でも合計が超えると仕様違反になるため、
	// meshlet 側の最大チャンク（=X のグループ数）から instance 側のチャンク上限を逆算して合計を抑える。
	constexpr UINT kMaxDispatchGroupsPerDimension = 65535u;
	constexpr UINT kMaxDispatchGroupsTotal = 1u << 22;
	constexpr UINT kMaxMeshletsPerDispatch = kMaxDispatchGroupsPerDimension * kMeshletsPerAmplificationGroup;
	auto amplificationGroupCount = [](UINT meshlets)
	{
		return (meshlets + kMeshletsPerAmplificationGroup - 1u) / kMeshletsPerAmplificationGroup;
	};
	const UINT maxMeshletChunk = (std::min)(kMaxMeshletsPerDispatch, range.meshletCount);
	const UINT maxGroupX = amplificationGroupCount(maxMeshletChunk);
	const UINT maxInstanceChunk = (std::min)(kMaxDispatchGroupsPerDimension, kMaxDispatchGroupsTotal / maxGroupX);

	// Standard RootSignature の後方パラメータ。
	// 6=t33 static vertices, 7=t34 meshlet vertex indices, 8=t35 local triangles,
	// 9=t36 meshlets, 10=t37 skin vertices。
	// 静的メッシュは t33 の軽量頂点だけを読み、t37 は obj.isSkinned != 0 の場合だけ読む。
	cmd->SetGraphicsRootShaderResourceView(6, m_meshShaderStaticVertexBuffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootShaderResourceView(7, m_meshletVertexIndexBuffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootShaderResourceView(8, m_meshletTriangleBuffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootShaderResourceView(9, m_meshletBuffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootShaderResourceView(10, m_meshShaderSkinVertexBuffer->GetGPUVirtualAddress());

	for (UINT instanceBase = 0; instanceBase < instanceCount;)
	{
		const UINT instanceChunk = (std::min)(maxInstanceChunk, instanceCount - instanceBase);

		for (UINT meshletBase = 0; meshletBase < range.meshletCount;)
		{
			const UINT meshletChunk = (std::min)(maxMeshletChunk, range.meshletCount - meshletBase);

			// DrawCB(b1) の 3〜5 番目 (g_MeshletDispatchBase / g_InstanceDispatchBase / g_MeshletDispatchCount) だけを更新する。
			// 前半の g_ObjectBaseIndex / g_SkinJointOffset は呼び出し側が設定済みなので触らない。
			const UINT dispatchCB[3] = { range.firstMeshlet + meshletBase, instanceBase, meshletChunk };
			cmd->SetGraphicsRoot32BitConstants(1, 3, dispatchCB, 2);

			cmd->DispatchMesh(amplificationGroupCount(meshletChunk), instanceChunk, 1);

			meshletBase += meshletChunk;
		}

		instanceBase += instanceChunk;
	}

	// 次の通常Drawや別バッチへ分割オフセットが残っても壊れにくいよう、念のため0へ戻す。
	const UINT resetDispatchCB[3] = { 0u, 0u, 0u };
	cmd->SetGraphicsRoot32BitConstants(1, 3, resetDispatchCB, 2);

	return true;
}
#endif

// -------------------------------------------------------------
//
// -------------------------------------------------------------

void Mesh::UpdateLocalBounds(const std::vector<SimpleVertex>& vertices)
{
	m_hasLocalAabb = false;
	if (vertices.empty())
	{
		m_boundsCenter = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
		m_boundsRadius = 0.0f;
		m_hasBounds = false;
		return;
	}

	auto isFinitePosition = [](const DirectX::XMFLOAT3& p) noexcept
	{
		return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
	};

	DirectX::XMFLOAT3 minP(FLT_MAX, FLT_MAX, FLT_MAX);
	DirectX::XMFLOAT3 maxP(-FLT_MAX, -FLT_MAX, -FLT_MAX);
	bool anyFinite = false;

	for (const auto& v : vertices)
	{
		if (!isFinitePosition(v.position)) continue;
		anyFinite = true;
		minP.x = (std::min)(minP.x, v.position.x);
		minP.y = (std::min)(minP.y, v.position.y);
		minP.z = (std::min)(minP.z, v.position.z);
		maxP.x = (std::max)(maxP.x, v.position.x);
		maxP.y = (std::max)(maxP.y, v.position.y);
		maxP.z = (std::max)(maxP.z, v.position.z);
	}

	if (!anyFinite)
	{
		m_boundsCenter = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
		m_boundsRadius = 0.0f;
		m_hasBounds = false;
		return;
	}

	m_localAabbMin = minP;
	m_localAabbMax = maxP;
	m_hasLocalAabb = true;

	m_boundsCenter = DirectX::XMFLOAT3(
		(minP.x + maxP.x) * 0.5f,
		(minP.y + maxP.y) * 0.5f,
		(minP.z + maxP.z) * 0.5f);

	if (!isFinitePosition(m_boundsCenter))
	{
		m_boundsCenter = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
		m_boundsRadius = 0.0f;
		m_hasBounds = false;
		return;
	}

	float radiusSq = 0.0f;
	for (const auto& v : vertices)
	{
		if (!isFinitePosition(v.position)) continue;
		const float dx = v.position.x - m_boundsCenter.x;
		const float dy = v.position.y - m_boundsCenter.y;
		const float dz = v.position.z - m_boundsCenter.z;
		const float rSq = dx * dx + dy * dy + dz * dz;
		if (std::isfinite(rSq))
		{
			radiusSq = (std::max)(radiusSq, rSq);
		}
	}

	m_boundsRadius = std::isfinite(radiusSq) ? std::sqrt(radiusSq) : 0.0f;
	m_hasBounds = std::isfinite(m_boundsRadius) && m_boundsRadius > 0.0f;
}


void Mesh::ExpandLocalBounds(
	const std::vector<SimpleVertex>& vertices,
	size_t firstVertex,
	size_t vertexCount)
{
	if (firstVertex > vertices.size() || vertexCount > vertices.size() - firstVertex) return;
	if (vertexCount == 0) return;

	if (!m_hasBounds || !std::isfinite(m_boundsRadius) || m_boundsRadius < 0.0f)
	{
		UpdateLocalBounds(vertices);
		return;
	}

	for (size_t i = firstVertex; i < firstVertex + vertexCount; ++i)
	{
		const auto& p = vertices[i].position;
		if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;

		if (m_hasLocalAabb)
		{
			m_localAabbMin.x = (std::min)(m_localAabbMin.x, p.x);
			m_localAabbMin.y = (std::min)(m_localAabbMin.y, p.y);
			m_localAabbMin.z = (std::min)(m_localAabbMin.z, p.z);
			m_localAabbMax.x = (std::max)(m_localAabbMax.x, p.x);
			m_localAabbMax.y = (std::max)(m_localAabbMax.y, p.y);
			m_localAabbMax.z = (std::max)(m_localAabbMax.z, p.z);
		}

		const float dx = p.x - m_boundsCenter.x;
		const float dy = p.y - m_boundsCenter.y;
		const float dz = p.z - m_boundsCenter.z;
		const float distanceSq = dx * dx + dy * dy + dz * dz;
		if (!std::isfinite(distanceSq)) continue;

		const float radiusSq = m_boundsRadius * m_boundsRadius;
		if (distanceSq <= radiusSq) continue;

		const float distance = std::sqrt(distanceSq);
		if (!std::isfinite(distance) || distance <= 1.0e-8f) continue;
		const float newRadius = (m_boundsRadius + distance) * 0.5f;
		const float shift = (newRadius - m_boundsRadius) / distance;
		m_boundsCenter.x += dx * shift;
		m_boundsCenter.y += dy * shift;
		m_boundsCenter.z += dz * shift;
		m_boundsRadius = newRadius;
	}
	m_hasBounds = std::isfinite(m_boundsRadius) && m_boundsRadius > 0.0f;
}

bool Mesh::CreateIndexRangeView(const Mesh& source, uint32_t indexCount)
{
	return CreateIndexRangeView(source, 0u, indexCount);
}

bool Mesh::CreateIndexRangeView(const Mesh& source, uint32_t firstIndex, uint32_t indexCount)
{
	if (&source == this) return false;
	if (!source.m_vertexBuffer || !source.m_indexBuffer || source.m_indexCount == 0) return false;

	Term();
	m_vertexBuffer = source.m_vertexBuffer;
	m_indexBuffer = source.m_indexBuffer;
	m_vbView = source.m_vbView;
	m_ibView = source.m_ibView;
	m_vertexStride = source.m_vertexStride;
	if (firstIndex % 3u != 0u || firstIndex >= source.m_indexCount) { Term(); return false; }
	m_indexCount = (std::min)(static_cast<UINT>(indexCount), source.m_indexCount - firstIndex);
	m_indexCount -= m_indexCount % 3u;
	// インデックスバッファのビューを firstIndex 個ぶん後ろへずらす（描画は常にビューの先頭から）。
	m_ibView.BufferLocation += static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(firstIndex) * sizeof(uint32_t);
	m_ibView.SizeInBytes = m_indexCount * static_cast<UINT>(sizeof(uint32_t));
	m_isDynamic = false;
	m_maxVertexCount = 0;
	m_maxIndexCount = 0;
	// CPU の写しは共有する（コピーしない）。境界は元メッシュと同じ値を使う。
	m_cpuVertices = source.m_cpuVertices;
	m_cpuIndices = source.m_cpuIndices;
	m_boundsCenter = source.m_boundsCenter;
	m_boundsRadius = source.m_boundsRadius;
	m_hasBounds = source.m_hasBounds;
	m_localAabbMin = source.m_localAabbMin;
	m_localAabbMax = source.m_localAabbMax;
	m_hasLocalAabb = source.m_hasLocalAabb;
	return m_indexCount > 0;
}

void Mesh::ReleaseCpuGeometry()
{
	m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>();
	m_cpuIndices = std::make_shared<std::vector<uint32_t>>();
}

void Mesh::Term()
{
	m_vertexBuffer.Reset();
	m_indexBuffer.Reset();
	ClearMeshletBuffers();
	m_indexCount = 0;
	m_vertexStride = sizeof(SimpleVertex);

	std::memset(&m_vbView, 0, sizeof(m_vbView));
	std::memset(&m_ibView, 0, sizeof(m_ibView));

	m_isDynamic = false;
	m_maxVertexCount = 0;
	m_maxIndexCount = 0;

	m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>();
	m_cpuIndices = std::make_shared<std::vector<uint32_t>>();
	m_boundsCenter = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	m_boundsRadius = 0.0f;
	m_hasBounds = false;
	m_hasLocalAabb = false;

}
