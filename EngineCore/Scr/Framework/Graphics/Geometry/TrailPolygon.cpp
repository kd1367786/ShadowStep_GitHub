#include "Pch.h"
#include "TrailPolygon.h"
#include "Framework/Core/Easing.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

float TrailPolygon::Lerp(float a, float b, float t)
{
	return a + (b - a) * t;
}

XMFLOAT4 TrailPolygon::Lerp4(const XMFLOAT4& a, const XMFLOAT4& b, float t)
{
	XMFLOAT4 r;
	r.x = a.x + (b.x - a.x) * t;
	r.y = a.y + (b.y - a.y) * t;
	r.z = a.z + (b.z - a.z) * t;
	r.w = a.w + (b.w - a.w) * t;
	return r;
}

void TrailPolygon::ApplyDescToRuntime()
{
	m_maxPoints = (std::max)(size_t(2), m_desc.maxPoints);
	m_lifeSec = (std::max)(0.01f, m_desc.lifeSec);
	m_minDistance = (std::max)(0.0f, m_desc.minDistance);
}

bool TrailPolygon::Init(size_t maxPoints, float lifeSec, float width)
{
	// 旧APIをDescに反映（旧挙動：最後に 0.25倍くらいまで細くなる）
	Desc d;
	d.maxPoints = maxPoints;
	d.lifeSec = lifeSec;
	d.startWidth = (std::max)(0.001f, width);
	d.endWidth = d.startWidth * 0.25f;
	d.minDistance = m_desc.minDistance; // 既存値があれば維持
	d.startColor = { 1,1,1,1 };
	d.endColor = { 1,1,1,0 };
	d.uTiling = 1.0f;
	d.uvScroll = { 0,0 };
	d.blend = Blend::Alpha;
	d.depth = Depth::ZTest;

	return Init(d);
}

bool TrailPolygon::Init(const Desc& desc)
{
	m_desc = desc;
	ApplyDescToRuntime();

	m_points.clear();
	m_vertices.clear();
	m_indices.clear();
	m_uvOffset = { 0,0 };

	const size_t maxV = m_maxPoints * 2;
	const size_t maxI = (m_maxPoints - 1) * 6;

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	if (!m_mesh.CreateDynamic(dev, maxV, maxI))
		return false;

	m_prevSide = Vector3::Right;
	return true;
}

void TrailPolygon::Reset()
{
	m_points.clear();
	m_vertices.clear();
	m_indices.clear();
	m_prevSide = Vector3::Right;
	m_uvOffset = { 0,0 };

	if (m_mesh.IsDynamic())
		m_mesh.UpdateDynamic(m_vertices, m_indices);
}

void TrailPolygon::AddPoint(const XMFLOAT3& worldPos)
{
	Vector3 p(worldPos.x, worldPos.y, worldPos.z);

	if (!m_points.empty())
	{
		float d = (p - m_points.back().pos).Length();
		if (d < m_minDistance) return;
	}

	Point pt{};
	pt.pos = p;
	pt.age = 0.0f;
	pt.dist = 0.0f;

	m_points.push_back(pt);

	while (m_points.size() > m_maxPoints)
		m_points.pop_front();

	RecalcDistances();
}

void TrailPolygon::AddPoint(const XMMATRIX& world)
{
	// XMMATRIX の 4行目が平行移動
	XMFLOAT3 pos;
	pos.x = XMVectorGetX(world.r[3]);
	pos.y = XMVectorGetY(world.r[3]);
	pos.z = XMVectorGetZ(world.r[3]);
	AddPoint(pos);
}

void TrailPolygon::Tick(const XMMATRIX& world, float dt, bool buildMesh)
{
	AddPoint(world);
	Update(dt);
	if (buildMesh) BuildMesh();
}

void TrailPolygon::Update(float dt)
{
	// UVスクロール
	m_uvOffset.x += m_desc.uvScroll.x * dt;
	m_uvOffset.y += m_desc.uvScroll.y * dt;

	for (auto& p : m_points) p.age += dt;

	while (!m_points.empty() && m_points.front().age >= m_lifeSec)
		m_points.pop_front();

	if (m_points.size() < 2)
	{
		m_vertices.clear();
		m_indices.clear();
		if (m_mesh.IsDynamic()) m_mesh.UpdateDynamic(m_vertices, m_indices);
		return;
	}

	RecalcDistances();
}

void TrailPolygon::BuildMesh()
{
	const Camera* cam = Camera::GetActiveCamera();
	if (!cam) return;
	BuildMesh(*cam);
}

void TrailPolygon::RecalcDistances()
{
	if (m_points.empty()) return;

	float accum = 0.0f;
	m_points.front().dist = 0.0f;

	for (size_t i = 1; i < m_points.size(); ++i)
	{
		accum += (m_points[i].pos - m_points[i - 1].pos).Length();
		m_points[i].dist = accum;
	}
}

void TrailPolygon::BuildMesh(const Camera& cam)
{
	if (m_points.size() < 2) return;

	Vector3 camPos = cam.GetCameraMatrix().Translation();
	float totalDist = (std::max)(0.0001f, m_points.back().dist);

	size_t n = m_points.size();
	m_vertices.resize(n * 2);
	m_indices.resize((n - 1) * 6);

	for (size_t i = 0; i < n; ++i)
	{
		Vector3 pos = m_points[i].pos;

		Vector3 dir;
		if (i == 0) dir = m_points[i + 1].pos - m_points[i].pos;
		else if (i == n - 1) dir = m_points[i].pos - m_points[i - 1].pos;
		else dir = m_points[i + 1].pos - m_points[i - 1].pos;

		if (dir.LengthSquared() < 1e-6f) dir = Vector3::Forward;
		else dir.Normalize();

		Vector3 viewDir = camPos - pos;
		if (viewDir.LengthSquared() < 1e-6f) viewDir = Vector3::Backward;
		else viewDir.Normalize();

		Vector3 side = dir.Cross(viewDir);
		if (side.LengthSquared() < 1e-6f)
		{
			side = m_prevSide;
		}
		else
		{
			side.Normalize();
			if (side.Dot(m_prevSide) < 0.0f)
				side = -side;
			m_prevSide = side;
		}

		// 時間 t（0=新しい, 1=寿命終わり）
		float t = EngineMath::Clamp01(m_points[i].age / m_lifeSec);

		// 幅と色を lerp（DX11っぽくパラメータで制御）
		float w = Lerp(m_desc.startWidth, m_desc.endWidth, t);
		XMFLOAT4 col = Lerp4(m_desc.startColor, m_desc.endColor, t);

		Vector3 left = pos - side * (w * 0.5f);
		Vector3 right = pos + side * (w * 0.5f);

		// UV（長さ方向 + tiling + scroll）
		float u = (m_points[i].dist / totalDist) * m_desc.uTiling + m_uvOffset.x;
		float v0 = 0.0f + m_uvOffset.y;
		float v1 = 1.0f + m_uvOffset.y;

		SimpleVertex vl{};
		vl.position = XMFLOAT3(left.x, left.y, left.z);
		vl.normal = XMFLOAT3(viewDir.x, viewDir.y, viewDir.z);
		vl.color = col;
		vl.texcoord = XMFLOAT2(u, v0);

		SimpleVertex vr = vl;
		vr.position = XMFLOAT3(right.x, right.y, right.z);
		vr.texcoord = XMFLOAT2(u, v1);

		m_vertices[i * 2 + 0] = vl;
		m_vertices[i * 2 + 1] = vr;
	}

	for (size_t i = 0; i < n - 1; ++i)
	{
		uint32_t i0 = (uint32_t)(i * 2);
		uint32_t i1 = (uint32_t)(i * 2 + 1);
		uint32_t i2 = (uint32_t)((i + 1) * 2);
		uint32_t i3 = (uint32_t)((i + 1) * 2 + 1);

		size_t base = i * 6;
		m_indices[base + 0] = i0;
		m_indices[base + 1] = i1;
		m_indices[base + 2] = i2;
		m_indices[base + 3] = i2;
		m_indices[base + 4] = i1;
		m_indices[base + 5] = i3;
	}

	m_mesh.UpdateDynamic(m_vertices, m_indices);
}

bool TrailPolygon::LoadTexture(const std::wstring& path)
{
	// AssetsDX12 が shared_ptr<Texture> を返す想定（君の環境はその流れっぽい）
	auto tex = AssetsDX12::Instance().LoadTexture(path.c_str());
	if (!tex)
	{
		m_texture.reset();
		return false;
	}

	m_texture = tex;
	return true;
}

bool TrailPolygon::LoadTexture(const std::string& pathUtf8)
{
	// UTF-8 -> wchar はエンジン側のユーティリティがあるならそれを使って
  // 無い場合は一旦 wchar_t 版だけ使うのが安全
	std::wstring w;
	w.assign(pathUtf8.begin(), pathUtf8.end()); // 簡易変換（日本語パスだと死ぬ）
	return LoadTexture(w);
}
