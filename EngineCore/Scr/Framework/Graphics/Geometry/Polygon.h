#pragma once
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Graphics/Geometry/Mesh.h"
#include "Framework/Core/EngineCoreAPI.h"

#include <d3d12.h>
#include <string>
#include <vector>


// DX11 時代の SquarePolygon と同じ用途の、DX12 用 3D ポリゴンクラス。
// メッシュは全インスタンスで共有する 1x1 ユニットクアッドを使う。
// サイズはメッシュを作り直さず、呼び出し元の Transform.scale で調整する。
// 例: transform.scale = { width, height, 1 }
class ENGINECORE_API Polygon3D
{
public:
	Polygon3D() = default;
	~Polygon3D() = default;

	// ECSなどから任意の3Dポリゴン形状を渡すためのメッシュ作成API。
	// vertices/indicesはSimpleVertex形式。画像を3D空間の任意ポリゴンへ貼る用途で使う。
	bool CreateCustomMesh(ID3D12Device* device,
		const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices);
	bool CreateCustomMesh(const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices);
	void ClearCustomMesh();
	bool HasCustomMesh() const { return m_hasCustomMesh; }

	// 毎フレーム形が変わるポリゴン用。CreateCustomMeshはMeshletまで作り直すため、
	// 視界コーンのように頂点だけ動かす用途では重い。
	// 容量を確保しておき、以降はUpload Bufferの書き換えだけで更新する。
	bool CreateDynamicCustomMesh(size_t maxVertexCount, size_t maxIndexCount);
	bool UpdateDynamicCustomMesh(const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices);
	bool HasDynamicCustomMesh() const { return m_hasCustomMesh && m_customMesh.IsDynamic(); }

	// Meshlet を作らない静的メッシュ（小さな区画を普通のインデックス描画で描く用途）。
	bool CreateCustomMeshNoMeshlets(const std::vector<SimpleVertex>& vertices,
		const std::vector<uint32_t>& indices);
	// base の頂点/インデックスバッファを共有し、firstIndex から indexCount 個だけを描くビュー。
	// GPU バッファは新しく確保しない（LOD の段を大量に作っても軽い）。
	bool CreateCustomMeshIndexRangeView(const Polygon3D& base, uint32_t firstIndex, uint32_t indexCount);

	// 旧 API 互換。以前は width/height からメッシュサイズを作っていた。
	// 現在は共有ユニットクアッドを必要時に遅延生成するだけ。
	// width/height は互換のため受け取るが、表示サイズは Transform.scale で表現する。
	bool CreateMesh(ID3D12Device* device, float width, float height);
	bool CreateMesh();

	// 旧 API 互換。メッシュとテクスチャをまとめて作成する。
	bool Create(ID3D12Device* device,
		ID3D12CommandQueue* cmdQueue,
		float width, float height,
		const std::wstring& texPath);

	// 新 API。device/cmdQueue を渡さず Dx12Device::Instance() を使う。
	bool Create(float width, float height, const std::wstring& texPath);

	// テクスチャを後から差し替える場合。
	bool LoadTexture(ID3D12Device* device,
		ID3D12CommandQueue* cmdQueue,
		const std::wstring& texPath);

	// 新 API。device/cmdQueue を渡さなくてよい。
	bool LoadTexture(const std::wstring& texPath);

	// 外部テクスチャへの参照。所有しない。
	void SetExternalTexture(Texture* tex) { m_externalTexture = tex; }

	// StandardShader から参照するための取得関数。
	const Mesh* GetMesh() const;
	const Texture* GetTexture() const;

private:
	// ECS等が生成する個別メッシュ。これが有効な場合は共有ユニットクアッドではなくこちらを描く。
	Mesh     m_customMesh;
	bool     m_hasCustomMesh = false;

	// 内部でロードした所有テクスチャ。
	Texture  m_ownTexture;
	bool     m_hasOwnTexture = false;

	// 外部から渡された非所有テクスチャ。
	Texture* m_externalTexture = nullptr;
};
