#pragma once

#include "Pch.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

#include "Framework/Graphics/Resources/RenderTarget.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

namespace Puppet2D
{
	class Rig;
	class Pose;

	// Puppet2D のポーズを、正方形の別レンダーターゲットへ描く。
	//
	// 出力は乗算済みアルファ（rgb は a を掛けた色）。重なったパーツが透けて見えないよう、
	// 一度ここへまとめて描いてから、読む側が1枚の絵として画面へ重ねる（フェードしても中身が透けない）。
	// Sprite2D パスの途中で呼ぶ前提。描いた後は元の描画先へ戻す（Sprite2DPassTarget）。
	class Renderer final
	{
	public:
		Renderer() = default;
		~Renderer();
		Renderer(const Renderer&) = delete;
		Renderer& operator=(const Renderer&) = delete;

		bool EnsureReady(uint32_t size);
		void Term();

		// キャンバスの (centerX, centerY) を中心に、一辺 viewSize の範囲を描く。
		bool Render(const Rig& rig, const Pose& pose, float centerX, float centerY, float viewSize);

		bool IsReady() const { return m_ready; }
		bool HasImage() const { return m_hasImage; }
		ID3D12DescriptorHeap* GetSrvHeap() const { return m_srvHeap.Get(); }
		D3D12_GPU_DESCRIPTOR_HANDLE GetSrv() const { return m_srvGpu; }
		const std::string& GetLastError() const { return m_lastError; }

	private:
		struct GpuVertex
		{
			float x, y;
			float u, v;
			float alpha;
		};

		bool CreatePipeline();
		bool CreatePso();
		bool ReloadPipelines();
		bool CreateTarget(uint32_t size);
		bool EnsureGeometryCapacity(size_t vertexCount, size_t indexCount);

		bool m_ready = false;
		bool m_hasImage = false;
		uint32_t m_size = 0;
		std::string m_lastError;

		RenderTarget m_color;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
		D3D12_GPU_DESCRIPTOR_HANDLE m_srvGpu{};
		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
		ShaderReloadHandle m_shaderReload;

		// フレームごとに書き換える頂点・インデックス（アップロードヒープ。フレーム数ぶん並べて持つ）。
		Microsoft::WRL::ComPtr<ID3D12Resource> m_vb;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_ib;
		uint8_t* m_vbMapped = nullptr;
		uint8_t* m_ibMapped = nullptr;
		size_t m_vertexCapacity = 0; // 1フレームぶん
		size_t m_indexCapacity = 0;
	};
}
