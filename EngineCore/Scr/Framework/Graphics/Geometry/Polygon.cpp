#include "Polygon.h"

using namespace DirectX;

namespace
{
	// 全 Polygon3D で共有する 1x1 ユニットクアッド。
	Mesh g_unitQuad;
	bool g_unitQuadReady = false;

	bool EnsureUnitQuadMesh(ID3D12Device* preferredDevice)
	{
		if (g_unitQuadReady) return true;

		ID3D12Device* dev = preferredDevice;
		if (!dev) dev = Dx12Device::Instance().GetDevice();
		if (!dev) return false;

		std::vector<SimpleVertex> vertices;
		vertices.reserve(4);

		std::vector<uint32_t> indices;
		indices.reserve(6);

		// 1x1 のユニットサイズ。中心基準なので半分は 0.5。
		const float hw = 0.5f;
		const float hh = 0.5f;

		const XMFLOAT4 white(1.0f, 1.0f, 1.0f, 1.0f);
		const XMFLOAT3 normal(0.0f, 0.0f, 1.0f);   // Z+ 方向の法線。
		const XMFLOAT4 tangent(1.0f, 0.0f, 0.0f, 1.0f);
		const XMUINT4  boneIndex(0, 0, 0, 0);
		const XMFLOAT4 boneWeight(0, 0, 0, 0);

		// XY 平面・中心原点。
		// UV は左上(0,0)、右下(1,1)。
		vertices.push_back({ XMFLOAT3(-hw, -hh, 0.0f), normal, white, XMFLOAT2(0.0f, 1.0f), tangent, boneIndex, boneWeight }); // 左下
		vertices.push_back({ XMFLOAT3(-hw,  hh, 0.0f), normal, white, XMFLOAT2(0.0f, 0.0f), tangent, boneIndex, boneWeight }); // 左下
		vertices.push_back({ XMFLOAT3(hw,  hh, 0.0f), normal, white, XMFLOAT2(1.0f, 0.0f), tangent, boneIndex, boneWeight }); // 右上
		vertices.push_back({ XMFLOAT3(hw, -hh, 0.0f), normal, white, XMFLOAT2(1.0f, 1.0f), tangent, boneIndex, boneWeight }); // 右下

		indices = { 0, 1, 2, 0, 2, 3 };

		g_unitQuadReady = g_unitQuad.CreateFromData(dev, vertices, indices);
		return g_unitQuadReady;
	}
}


bool Polygon3D::CreateCustomMesh(
	ID3D12Device* device,
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices)
{
	ID3D12Device* dev = device;
	if (!dev) dev = Dx12Device::Instance().GetDevice();
	if (!dev || vertices.empty() || indices.empty())
	{
		m_hasCustomMesh = false;
		return false;
	}

	m_hasCustomMesh = m_customMesh.CreateFromData(dev, vertices, indices);
	return m_hasCustomMesh;
}

bool Polygon3D::CreateCustomMesh(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices)
{
	return CreateCustomMesh(Dx12Device::Instance().GetDevice(), vertices, indices);
}

bool Polygon3D::CreateDynamicCustomMesh(size_t maxVertexCount, size_t maxIndexCount)
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev || maxVertexCount == 0 || maxIndexCount == 0)
	{
		m_hasCustomMesh = false;
		return false;
	}

	m_hasCustomMesh = m_customMesh.CreateDynamic(dev, maxVertexCount, maxIndexCount);
	return m_hasCustomMesh;
}

bool Polygon3D::UpdateDynamicCustomMesh(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices)
{
	if (!m_hasCustomMesh || !m_customMesh.IsDynamic()) return false;
	if (vertices.empty() || indices.empty()) return false;
	return m_customMesh.UpdateDynamic(vertices, indices);
}

bool Polygon3D::CreateCustomMeshNoMeshlets(
	const std::vector<SimpleVertex>& vertices,
	const std::vector<uint32_t>& indices)
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev || vertices.empty() || indices.empty())
	{
		m_hasCustomMesh = false;
		return false;
	}
	m_hasCustomMesh = m_customMesh.CreateFromDataNoMeshlets(dev, vertices, indices);
	return m_hasCustomMesh;
}

bool Polygon3D::CreateCustomMeshIndexRangeView(const Polygon3D& base, uint32_t firstIndex, uint32_t indexCount)
{
	const Mesh* src = base.GetMesh();
	if (!src || &base == this || indexCount == 0)
	{
		m_hasCustomMesh = false;
		return false;
	}
	m_hasCustomMesh = m_customMesh.CreateIndexRangeView(*src, firstIndex, indexCount);
	return m_hasCustomMesh;
}

void Polygon3D::ClearCustomMesh()
{
	m_customMesh.Term();
	m_hasCustomMesh = false;
}

bool Polygon3D::CreateMesh(ID3D12Device* device, float /*width*/, float /*height*/)
{
	// 互換用。現在は共有ユニットクアッドを使う。
	return EnsureUnitQuadMesh(device);
}

bool Polygon3D::CreateMesh()
{
	return EnsureUnitQuadMesh(Dx12Device::Instance().GetDevice());
}

bool Polygon3D::LoadTexture(
	ID3D12Device* device,
	ID3D12CommandQueue* cmdQueue,
	const std::wstring& texPath)
{
	if (!device || !cmdQueue) return false;

	if (!m_ownTexture.LoadFromWIC(device, cmdQueue, texPath.c_str(), Texture::ColorSpace::SRGB))
	{
		m_hasOwnTexture = false;
		return false;
	}

	m_hasOwnTexture = true;
	return true;
}

bool Polygon3D::LoadTexture(const std::wstring& texPath)
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	ID3D12CommandQueue* q = Dx12Device::Instance().GetCommandQueue();
	return LoadTexture(dev, q, texPath);
}

bool Polygon3D::Create(
	ID3D12Device* device,
	ID3D12CommandQueue* cmdQueue,
	float /*width*/, float /*height*/,
	const std::wstring& texPath)
{
	if (!EnsureUnitQuadMesh(device)) return false;

	if (!LoadTexture(device, cmdQueue, texPath)) return false;

	return true;
}

bool Polygon3D::Create(float width, float height, const std::wstring& texPath)
{
	(void)width;
	(void)height;

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	ID3D12CommandQueue* q = Dx12Device::Instance().GetCommandQueue();
	return Create(dev, q, width, height, texPath);
}

const Mesh* Polygon3D::GetMesh() const
{
	if (m_hasCustomMesh) return &m_customMesh;
	if (!EnsureUnitQuadMesh(nullptr)) return nullptr;
	return &g_unitQuad;
}

const Texture* Polygon3D::GetTexture() const
{
	if (m_externalTexture) return m_externalTexture;
	if (m_hasOwnTexture) return &m_ownTexture;
	return nullptr;
}
