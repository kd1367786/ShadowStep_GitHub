#pragma once

#include "Pch.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Framework/Graphics/Resources/RenderTarget.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

namespace HRLive2D
{
	class Model;

	// Live2D モデルを D3D12 で、正方形の別レンダーターゲットへ描く（公式の D3D12 描画は無いので自作）。
	//
	// 公式の D3D11 描画（CubismRenderer_D3D11 / CubismEffect.fx）と同じ色の計算をする:
	//   テクスチャ × 乗算色 → スクリーン色 → × 不透明度、乗算済みアルファで重ねる。
	//   合成モードは 通常 / 加算 / 乗算。Cubism 5.3 の新しい合成モードとオフスクリーンは通常として描く。
	// クリッピングマスクは、マスクの組み合わせごとに描画先と同じ大きさのマスク画像へ先に描き、
	// 本番でそのピクセルを読んで切り抜く（反転マスクにも対応）。
	// 色は sRGB の値のまま合成する（Cubism Editor と同じ見た目）。読む側で線形へ直すこと。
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

		// モデル行列（高さ 2 に正規化した座標）で (centerX, centerY) を中心に、一辺 viewSize の範囲を描く。
		bool Render(Model& model, float centerX, float centerY, float viewSize);

		bool IsReady() const { return m_ready; }
		bool HasImage() const { return m_hasImage; }
		// 描いた絵（乗算済みアルファ・sRGB の値）。ヒープは gSrvAllocator。
		ID3D12DescriptorHeap* GetSrvHeap() const;
		D3D12_GPU_DESCRIPTOR_HANDLE GetSrv() const { return m_colorSrv.GetSrvGpuHandle(); }
		const std::string& GetLastError() const { return m_lastError; }

	private:
		struct GpuVertex { float x, y, u, v; };
		struct MaskTarget
		{
			RenderTarget rt;
			Texture srv;
		};
		enum BlendKind { Blend_Normal = 0, Blend_Add, Blend_Mult, Blend_Count };

		bool CreatePipeline();
		bool CreatePsos();
		bool ReloadPipelines();
		bool CreateTargets(uint32_t size);
		bool EnsureGeometryCapacity(size_t vertexCount, size_t indexCount);
		MaskTarget* AcquireMask(size_t slot);

		bool m_ready = false;
		bool m_hasImage = false;
		bool m_warnedBlend = false;
		uint32_t m_size = 0;
		std::string m_lastError;

		RenderTarget m_color;
		Texture m_colorSrv;
		std::vector<std::unique_ptr<MaskTarget>> m_masks;

		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso[Blend_Count][2]; // [合成][裏面を消すか]
		Microsoft::WRL::ComPtr<ID3D12PipelineState> m_maskPso;
		ShaderReloadHandle m_shaderReload;

		Microsoft::WRL::ComPtr<ID3D12Resource> m_vb;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_ib;
		uint8_t* m_vbMapped = nullptr;
		uint8_t* m_ibMapped = nullptr;
		size_t m_vertexCapacity = 0; // 1フレームぶん
		size_t m_indexCapacity = 0;

		// 毎フレーム作り直す作業用の並び（確保し直さないように持っておく）
		std::vector<int> m_sorted;
		std::vector<uint32_t> m_baseVertex;
		std::vector<uint32_t> m_firstIndex;
		std::vector<int> m_maskSlotOf;
		std::map<std::vector<int>, int> m_maskKeys;
	};
}
