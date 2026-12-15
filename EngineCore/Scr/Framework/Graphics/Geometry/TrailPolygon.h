#pragma once

#include <deque>
#include <vector>
#include <cstdint>
#include <DirectXMath.h>
#include <SimpleMath.h>
#include "Mesh.h"

class Camera;
class Texture;

class TrailPolygon
{
public:
	enum class Blend : uint8_t { Alpha, Additive };
	enum class Depth : uint8_t { ZTest, NoZTest };

	struct Desc
	{
		size_t maxPoints = 64;
		float  lifeSec = 0.6f;

		// 幅（時間で lerp）
		float  startWidth = 0.5f;
		float  endWidth = 0.125f;   // 旧挙動(最後に 0.25倍)に寄せる

		// 色（時間で lerp）
		DirectX::XMFLOAT4 startColor = { 1,1,1,1 };
		DirectX::XMFLOAT4 endColor = { 1,1,1,0 };

		// 点の間引き
		float  minDistance = 0.05f;

		// UV
		float  uTiling = 1.0f;                 // 長さ方向の繰り返し
		DirectX::XMFLOAT2 uvScroll = { 0,0 };      // UV スクロール速度

		// 描画ヒント（StandardShader側が読む用）
		Blend blend = Blend::Alpha;
		Depth depth = Depth::ZTest;
	};

public:
	// 旧API互換（今のコードはこれで動く）
	bool Init(size_t maxPoints = 64, float lifeSec = 0.6f, float width = 0.5f);

	// 新API（DX11っぽく “設定まとめて渡す”）
	bool Init(const Desc& desc);

	void Reset();

	const Texture* GetTexture() const { return m_texture.get(); }

	// TrailPolygon がテクスチャを所有する（ロード or 共有_ptr受け取り）
	bool LoadTexture(const std::wstring& path);
	bool LoadTexture(const std::string& pathUtf8);

	void SetTexture(const std::shared_ptr<Texture>& tex)
	{
		m_texture = tex;
	}

	void ClearTexture()
	{
		m_texture.reset();
	}

	// Desc 系
	void SetDesc(const Desc& d) { m_desc = d; ApplyDescToRuntime(); }
	const Desc& GetDesc() const { return m_desc; }

	Blend GetBlend() const { return m_desc.blend; }
	Depth GetDepth() const { return m_desc.depth; }

	// 旧API互換（内部では Desc に反映）
	void SetMinDistance(float d) { m_desc.minDistance = d; m_minDistance = d; }

	// 点追加（座標直 / 行列）
	void AddPoint(const DirectX::XMFLOAT3& worldPos);
	void AddPoint(const DirectX::XMMATRIX& world);

	// 点追加・更新・メッシュ再構築をまとめて行う簡易ヘルパ。
	void Tick(const DirectX::XMMATRIX& world, float dt, bool buildMesh = true);

	void Update(float dt);
	void BuildMesh();
	void BuildMesh(const Camera& cam);

	const Mesh& GetMesh() const { return m_mesh; }

private:
	struct Point
	{
		DirectX::SimpleMath::Vector3 pos;
		float age = 0.0f;
		float dist = 0.0f;
	};

	void ApplyDescToRuntime();
	void RecalcDistances();

	static DirectX::XMFLOAT4 Lerp4(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t);
	static float Lerp(float a, float b, float t);

private:
	Desc m_desc{};

	std::deque<Point> m_points;

	size_t m_maxPoints = 64;     // runtime用（CreateDynamicに必要）
	float  m_lifeSec = 0.6f;   // runtime用（高速参照）
	float  m_minDistance = 0.05f;

	DirectX::SimpleMath::Vector3 m_prevSide = DirectX::SimpleMath::Vector3::Right;

	// UV スクロール用
	DirectX::XMFLOAT2 m_uvOffset = { 0,0 };

	std::vector<SimpleVertex> m_vertices;
	std::vector<uint32_t>     m_indices;

	Mesh m_mesh;
	std::shared_ptr<Texture> m_texture; // 自前ロード時にテクスチャの寿命を保持する。

};
