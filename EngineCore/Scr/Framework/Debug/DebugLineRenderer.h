#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include <vector>
#include <cstddef>
#include <cstdint>
#include <wrl.h>
#include <d3d12.h>
#include <DirectXMath.h>

struct DebugLineVertex
{
	DirectX::XMFLOAT3 pos;
	DirectX::XMFLOAT4 color;
};

class DebugLineRenderer
{
public:
	DebugLineRenderer() = default;
	~DebugLineRenderer() { Term(); }

	bool Init(ID3D12Device* device, uint32_t maxLines = 65536);
	void Term();

	void BeginFrame();
	void AddLine(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, const DirectX::XMFLOAT4& color);

	// 既に生成済みの線頂点を現在frame sliceへまとめて追加する。
	// Static collider wire cacheから使い、AddLineを数万回呼ぶCPU overheadを避ける。
	void AppendVertices(const DebugLineVertex* vertices, size_t vertexCount);

	// AddLineの出力先を一時CPU cacheへ切り替える。
	// Physics debug形状の初回生成時だけ使用し、通常frameではcached verticesをAppendする。
	void BeginCapture(std::vector<DebugLineVertex>& outVertices);
	void EndCapture();

	// 現在バインドされている RT へ描画する。rtv/dsv は安全確認用。
	void Draw(ID3D12GraphicsCommandList* cmd,
		D3D12_CPU_DESCRIPTOR_HANDLE rtv,
		D3D12_CPU_DESCRIPTOR_HANDLE dsv);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct LineCB
	{
		DirectX::XMFLOAT4X4 viewProj;
	};

private:
	bool CreatePipeline(ID3D12Device* device);
	DebugLineVertex* CurrentFrameVertexBase();
	const DebugLineVertex* CurrentFrameVertexBase() const;

	uint32_t m_maxLines = 0;
	uint32_t m_vertexCount = 0;
	uint32_t m_frameCount = 1;
	uint32_t m_currentFrame = 0;
	uint64_t m_vbFrameStrideBytes = 0;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ShaderReloadHandle m_shaderReload;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_vb;
	D3D12_VERTEX_BUFFER_VIEW m_vbView{};
	DebugLineVertex* m_mappedVB = nullptr;

	// 非nullptr中はGPU upload bufferへ書かず、CPU cacheを生成する。
	std::vector<DebugLineVertex>* m_captureTarget = nullptr;

	// フレームごとの定数バッファ。エンジンのフレームリングを使用する。
	Microsoft::WRL::ComPtr<ID3D12Resource> m_cb;
	uint8_t* m_mappedCB = nullptr;
	uint32_t m_cbStride = 0;

	bool m_inited = false;
};
