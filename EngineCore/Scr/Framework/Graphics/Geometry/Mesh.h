#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Device/D3D12MeshShaderSupport.h"
#include <wrl.h>
#include <DirectXMath.h>
#include <vector>
#include <array>
#include <cstdint>
#include <cstddef>
#include <string>
#include <memory>

struct SimpleVertex
{
	DirectX::XMFLOAT3 position;
	DirectX::XMFLOAT3 normal;
	DirectX::XMFLOAT4 color;
	DirectX::XMFLOAT2 texcoord;
	DirectX::XMFLOAT4 tangent{ 1.0f, 0.0f, 0.0f, 1.0f };

	DirectX::XMUINT4  boneIndex;
	DirectX::XMFLOAT4 boneWeight;
};

// Mesh Shader の SRV 読み取り用。
// 通常描画の VB は SimpleVertex のまま残し、Mesh Shader では静的属性とスキン属性を分離して読む。
// 静的メッシュでは t33 の StaticMeshVertexGPU だけを読むため、boneIndex / boneWeight の無駄なSRV帯域を避けられる。
struct StaticMeshVertexGPU
{
	DirectX::XMFLOAT3 position;
	DirectX::XMFLOAT3 normal;
	DirectX::XMFLOAT4 color;
	DirectX::XMFLOAT2 texcoord;
	DirectX::XMFLOAT4 tangent{ 1.0f, 0.0f, 0.0f, 1.0f };
};

struct MeshSkinVertexGPU
{
	DirectX::XMUINT4 boneIndex;
	DirectX::XMFLOAT4 boneWeight;
};

struct MeshShaderSelectionSettings
{
	// Mesh Shader は小さい描画では従来 DrawIndexedInstanced より遅くなりやすい。
	// ここは「Mesh Shader に回す最低ライン」だけを調整する設定。
	uint32_t minMeshletGroups = 128;
	uint32_t minSubmittedTriangles = 12288;
	uint32_t minInstancesForMediumMesh = 3;
	uint32_t mediumMeshTriangleThreshold = 4096;
};

class ENGINECORE_API Mesh
{
public:
	bool CreateCube(ID3D12Device* device);

	bool CreateFromData(
		ID3D12Device* device,
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices);

	// glTFなどファイル由来の静的メッシュでは、meshlet生成結果をAssetCache/MeshletCacheへ保存する。
	// cacheSourceKeyには「モデルパス + primitive識別子」を渡すと、次回起動時に重いmeshlet再生成を避けられる。
	bool CreateFromData(
		ID3D12Device* device,
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		const std::string& meshletCacheSourceKey);

	// Persistent .modelcpu restore path. The cache-owned CPU geometry is adopted
	// directly instead of copying the entire vertex/index arrays a second time.
	// Dynamic mutation paths detach before modification (copy-on-write).
	bool CreateFromSharedCpuData(
		ID3D12Device* device,
		const std::shared_ptr<std::vector<SimpleVertex>>& vertices,
		const std::shared_ptr<std::vector<uint32_t>>& indices,
		const std::string& meshletCacheSourceKey);

	// CPUで生成した静的メッシュをDEFAULTヒープへ作るが、meshlet生成は行わない。
	// Deformableの分割メッシュなど、動的に作るが毎フレーム更新しないメッシュ用。
	bool CreateFromDataNoMeshlets(
		ID3D12Device* device,
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices);

	// メッシュデータ。
	bool CreateDynamic(ID3D12Device* device, size_t maxVertexCount, size_t maxIndexCount);
	bool UpdateDynamic(const std::vector<SimpleVertex>& vertices, const std::vector<uint32_t>& indices);
	// Index topologyが変わらない動的メッシュ用。頂点だけを更新してIndexの再コピーを避ける。
	bool UpdateDynamicVertices(const std::vector<SimpleVertex>& vertices);
	// 動的頂点バッファの一部分だけを更新する。
	// Terrainのブラシ編集など、全頂点を書き直す必要がない用途向け。
	bool UpdateDynamicVertexRange(
		const std::vector<SimpleVertex>& vertices,
		size_t firstVertex,
		size_t vertexCount,
		bool recalculateBounds = true);
	// 別メッシュの頂点/インデックスバッファを共有し、インデックスの先頭 indexCount 個だけを描くメッシュにする。
	// GPU バッファはコピーせず参照を持つだけなので、元メッシュを先に捨てても安全。
	// 草の LOD（草むらをランク順に並べ、先頭から必要な数だけ描く）用。
	bool CreateIndexRangeView(const Mesh& source, uint32_t indexCount);
	// 同上。インデックスの firstIndex 番目から indexCount 個を描く（草の区画を大きなメッシュにまとめた時の、区画ごとの範囲用）。
	bool CreateIndexRangeView(const Mesh& source, uint32_t firstIndex, uint32_t indexCount);
	// CPU 側の頂点/インデックスの写しを捨てる（境界球と AABB は残す）。
	// 生成後に CPU から形を参照しない大量のメッシュ（草など）のメモリ節約用。
	void ReleaseCpuGeometry();

	bool IsDynamic() const { return m_isDynamic; }
	size_t GetDynamicVertexCapacity() const { return m_maxVertexCount; }
	size_t GetDynamicIndexCapacity() const { return m_maxIndexCount; }

	void Draw(ID3D12GraphicsCommandList* cmd, UINT instanceCount = 1) const;

	// Mesh Shader 用の描画。対応GPU/SDKがない環境では false を返し、従来描画へ戻す。
	// ID3D12GraphicsCommandList6 版は呼び出し側で QueryInterface を1回だけ行うための高速経路。
	bool DrawMeshShader(ID3D12GraphicsCommandList* cmd, UINT instanceCount = 1) const;
	bool DrawMeshShader(ID3D12GraphicsCommandList* cmd, UINT instanceCount, uint32_t meshletLodLevel) const;
#if ENGINECORE_HAS_MESH_SHADER_API
	bool DrawMeshShader(ID3D12GraphicsCommandList6* cmd, UINT instanceCount = 1) const;
	bool DrawMeshShader(ID3D12GraphicsCommandList6* cmd, UINT instanceCount, uint32_t meshletLodLevel) const;
#endif
	bool CanUseMeshShader() const { return m_meshletReady && m_meshletCount > 0 && m_meshShaderStaticVertexBuffer && !m_isDynamic; }
	bool ShouldUseMeshShader(UINT instanceCount) const;
	bool ShouldUseMeshShader(UINT instanceCount, uint32_t meshletLodLevel) const;
	UINT GetMeshletCount() const { return m_meshletCount; }
	UINT GetMeshletCount(uint32_t meshletLodLevel) const;
	UINT GetMeshletTriangleCount(uint32_t meshletLodLevel) const;
	uint32_t GetMeshletLodLevelCount() const { return m_meshletLodLevelCount; }
	bool HasMeshletHierarchicalLod() const { return m_meshletLodLevelCount > 1; }

	static MeshShaderSelectionSettings GetMeshShaderSelectionSettings();
	static void SetMeshShaderSelectionSettings(const MeshShaderSelectionSettings& settings);

	void Term();

	UINT GetIndexCount() const { return m_indexCount; }
	UINT GetVertexStride() const { return m_vertexStride; }

	bool HasBounds() const { return m_hasBounds; }
	const DirectX::XMFLOAT3& GetBoundsCenter() const { return m_boundsCenter; }
	float GetBoundsRadius() const { return m_boundsRadius; }
	// ローカル AABB（頂点を更新した時に一緒に計算しておく）。描画のたびに全頂点を走査しないで済む。
	bool HasLocalAabb() const { return m_hasLocalAabb; }
	const DirectX::XMFLOAT3& GetLocalAabbMin() const { return m_localAabbMin; }
	const DirectX::XMFLOAT3& GetLocalAabbMax() const { return m_localAabbMax; }

	ID3D12Resource* GetVertexResource() const { return m_vertexBuffer.Get(); }
	ID3D12Resource* GetIndexResource() const { return m_indexBuffer.Get(); }

	const std::vector<SimpleVertex>& GetCpuVertices() const
	{
		static const std::vector<SimpleVertex> kEmpty;
		return m_cpuVertices ? *m_cpuVertices : kEmpty;
	}
	const std::vector<uint32_t>& GetCpuIndices() const
	{
		static const std::vector<uint32_t> kEmpty;
		return m_cpuIndices ? *m_cpuIndices : kEmpty;
	}
	bool HasCpuData() const { return m_cpuVertices && m_cpuIndices && !m_cpuVertices->empty() && !m_cpuIndices->empty(); }

private:
	Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_indexBuffer;

	D3D12_VERTEX_BUFFER_VIEW m_vbView{};
	D3D12_INDEX_BUFFER_VIEW  m_ibView{};

	UINT m_indexCount = 0;
	UINT m_vertexStride = sizeof(SimpleVertex);

	bool   m_isDynamic = false;
	size_t m_maxVertexCount = 0;
	size_t m_maxIndexCount = 0;

	struct MeshletGPU
	{
		uint32_t vertexOffset = 0;
		uint32_t vertexCount = 0;
		uint32_t triangleOffset = 0;
		uint32_t triangleCount = 0;
		float centerX = 0.0f;
		float centerY = 0.0f;
		float centerZ = 0.0f;
		float radius = 0.0f;
		float coneAxisX = 0.0f;
		float coneAxisY = 0.0f;
		float coneAxisZ = 1.0f;
		float coneCutoff = -1.0f;
	};

	struct MeshletTriangleGPU
	{
		uint32_t i0 = 0;
		uint32_t i1 = 0;
		uint32_t i2 = 0;
	};

	struct MeshletLodRange
	{
		uint32_t firstMeshlet = 0;
		uint32_t meshletCount = 0;
		uint32_t triangleCount = 0;
		float triangleRatio = 1.0f;
	};

	static constexpr uint32_t kMeshletLodLevelMax = 3;

	bool CreateFromDataInternal(
		ID3D12Device* device,
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		const std::string& meshletCacheSourceKey,
		bool buildMeshlets,
		const std::shared_ptr<std::vector<SimpleVertex>>& sharedVertices = {},
		const std::shared_ptr<std::vector<uint32_t>>& sharedIndices = {});

	bool BuildMeshlets(
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		std::vector<MeshletGPU>& meshlets,
		std::vector<uint32_t>& meshletVertexIndices,
		std::vector<MeshletTriangleGPU>& meshletTriangles) const;

	bool BuildMeshletHierarchy(
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		std::vector<MeshletGPU>& meshlets,
		std::vector<uint32_t>& meshletVertexIndices,
		std::vector<MeshletTriangleGPU>& meshletTriangles,
		std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
		uint32_t& lodLevelCount) const;

	bool BuildDecimatedIndexList(
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		float targetTriangleRatio,
		std::vector<uint32_t>& outIndices) const;

	bool CreateMeshletBuffers(
		ID3D12Device* device,
		const std::vector<SimpleVertex>& vertices,
		const std::vector<MeshletGPU>& meshlets,
		const std::vector<uint32_t>& meshletVertexIndices,
		const std::vector<MeshletTriangleGPU>& meshletTriangles,
		const std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
		uint32_t lodLevelCount);

	bool TryLoadMeshletCache(
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		const std::string& meshletCacheSourceKey,
		std::vector<MeshletGPU>& meshlets,
		std::vector<uint32_t>& meshletVertexIndices,
		std::vector<MeshletTriangleGPU>& meshletTriangles,
		std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
		uint32_t& lodLevelCount) const;

	void SaveMeshletCache(
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices,
		const std::string& meshletCacheSourceKey,
		const std::vector<MeshletGPU>& meshlets,
		const std::vector<uint32_t>& meshletVertexIndices,
		const std::vector<MeshletTriangleGPU>& meshletTriangles,
		const std::array<MeshletLodRange, kMeshletLodLevelMax>& lodRanges,
		uint32_t lodLevelCount) const;

	void ClearMeshletBuffers();
	void UpdateLocalBounds(const std::vector<SimpleVertex>& vertices);
	void ExpandLocalBounds(const std::vector<SimpleVertex>& vertices, size_t firstVertex, size_t vertexCount);

	Microsoft::WRL::ComPtr<ID3D12Resource> m_meshShaderStaticVertexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_meshShaderSkinVertexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_meshletBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_meshletVertexIndexBuffer;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_meshletTriangleBuffer;
	UINT m_meshletCount = 0;
	std::array<MeshletLodRange, kMeshletLodLevelMax> m_meshletLodRanges{};
	uint32_t m_meshletLodLevelCount = 0;
	bool m_meshletReady = false;

	DirectX::XMFLOAT3 m_boundsCenter{ 0.0f, 0.0f, 0.0f };
	float m_boundsRadius = 0.0f;
	bool m_hasBounds = false;
	DirectX::XMFLOAT3 m_localAabbMin{ 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT3 m_localAabbMax{ 0.0f, 0.0f, 0.0f };
	bool m_hasLocalAabb = false;

	// Static ModelData is frequently cloned only to override materials/animations.
	// Keep immutable CPU geometry shared across those clones; dynamic edit paths replace
	// or detach their storage before modification (copy-on-write).
	std::shared_ptr<std::vector<SimpleVertex>> m_cpuVertices = std::make_shared<std::vector<SimpleVertex>>();
	std::shared_ptr<std::vector<uint32_t>>      m_cpuIndices = std::make_shared<std::vector<uint32_t>>();
};
