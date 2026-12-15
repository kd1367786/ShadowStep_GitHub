#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <wrl.h>
#include <d3d12.h>


class ENGINECORE_API RenderTarget
{
public:
	RenderTarget() = default;
	~RenderTarget() { Term(); }

	// レンダーターゲットを初期化する。
	bool Init(
		UINT width,
		UINT height,
		DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM,
		bool allowUav = false,
		UINT sampleCount = 1,
		UINT sampleQuality = 0,
		// 最適化クリア値。実際にClearする色と揃えないと、
		// D3D12デバッグレイヤーがクリアのたびに不一致の警告を出す。
		const FLOAT optimizedClearColor[4] = nullptr);
	void Term();
	// Term と同じだが、テクスチャとRTVヒープは GPU が使い終わってから解放する（Dx12Device の遅延解放）。
	// 実行中のフレームが参照しているかもしれない時（シーン切り替えでの破棄など）に使う。
	void TermDeferred();

	// レンダーターゲットをクリアする。
	void Clear(const FLOAT clearColor[4], ID3D12GraphicsCommandList* cmdList);

	// RTV ハンドルを取得する。
	D3D12_CPU_DESCRIPTOR_HANDLE GetRtv() const;

	// シェーダーリソースとして参照するリソースを取得する。
	ID3D12Resource* GetResource() const { return m_texture.Get(); }
	DXGI_FORMAT      GetFormat()  const { return m_format; }
	void Transition(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState);

private:
	Microsoft::WRL::ComPtr<ID3D12Resource>      m_texture;  // テクスチャ本体。
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap; // RTV 用ヒープ。
	DXGI_FORMAT                                 m_format = DXGI_FORMAT_UNKNOWN;
	D3D12_RESOURCE_STATES m_state = D3D12_RESOURCE_STATE_COMMON;

};
