#pragma once

#include "Pch.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>

#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include "Framework/Graphics/Resources/RenderTarget.h"

class ModelData;
class ModelWork;
class Texture;

namespace HRShader
{
	// 3Dモデルを、その場で別のレンダーターゲットへ描く。
	//
	// ステージセレクトの切り抜きで、プレイヤーを本物のモデル・本物のアニメーションのまま
	// 2Dの版面へ載せるために使う。シーンの3D描画とは独立していて、ライト・影・ポストエフェクトの
	// 影響を受けない。出力は色ではなく「陰影の素材」:
	//   R: 光の当たり具合（0..1。ハーフランバート）
	//   G: テクスチャの明るさ（知覚明るさ 0..1）。目や口など、塗りの暗い所を拾う
	//   B: 輪郭の近さ（視線と法線の角度）
	//   A: 被覆
	// View::colorPart のパーツで色の付いた所（明るく、彩度のある所）だけは、R に色相（+0.25 ずらし）、B に -(1 + 彩度) を入れる。
	// 色はこれを読む側（PersonaCutInShader）が階調へ置き換える。
	//
	// Sprite2D パスの途中で呼ぶ前提。描いた後は元の描画先へ戻す（Sprite2DPassTarget）。
	class ModelCaptureRenderer final
	{
	public:
		struct View
		{
			// モデルの周りを回るカメラ。0で -Z 側（モデルの正面）から見る。
			float yawDegrees = -25.0f;
			float pitchDegrees = 8.0f;
			// 画面上での光の向き（カメラ基準）。x:右 y:上 z:奥。光が来る側を指す。
			DirectX::XMFLOAT3 lightFrom{ -0.85f, -0.25f, -0.45f };
			// このパーツだけ、塗りの色（色相・彩度）も渡す（-1 で無し）。ゴーストの顔の瞳・ほっぺの色を版面に残すため。
			int colorPart = -1;
		};

		ModelCaptureRenderer() = default;
		~ModelCaptureRenderer();

		ModelCaptureRenderer(const ModelCaptureRenderer&) = delete;
		ModelCaptureRenderer& operator=(const ModelCaptureRenderer&) = delete;

		// 描画先の大きさ。正方形で持つ。
		bool EnsureReady(uint32_t size);
		void Term();

		// 今のポーズのモデルを描く。fitDirty なら、このポーズから枠を測り直す。
		// 枠は毎フレームは測らない。測り直すとアニメで大きさが揺れて見えるため。
		bool Render(const ModelWork& model, const View& view, bool refit);

		// 最後に Render した時のカメラで、モデルの1頂点（今のポーズ。スキン込み）が描画先のどこに来るかを返す。
		// outUv は描画先の UV（左上 0,0 / 右下 1,1）。顔の位置にエフェクトを付ける時などに使う。
		bool ProjectVertex(const ModelWork& model, size_t partIndex, size_t vertexIndex, DirectX::XMFLOAT2& outUv) const;

		bool IsReady() const { return m_ready; }
		bool HasImage() const { return m_hasImage; }
		ID3D12DescriptorHeap* GetSrvHeap() const { return m_srvHeap.Get(); }
		D3D12_GPU_DESCRIPTOR_HANDLE GetSrv() const { return m_srvGpu; }
		const std::string& GetLastError() const { return m_lastError; }

	private:
		struct PartConstants
		{
			DirectX::XMFLOAT4X4 world;
			DirectX::XMFLOAT4X4 viewProj;
			DirectX::XMFLOAT4X4 view;
			DirectX::XMFLOAT4 lightView;   // xyz: 光が来る向き（ビュー空間）, w: skinned
			DirectX::XMFLOAT4 baseColor;   // テクスチャが無い時の色
			DirectX::XMFLOAT4 uvTransform; // xy: 倍率, zw: ずらし（Material の UV 範囲）
			DirectX::XMFLOAT4 colorKeep;   // x: 1 なら色相・彩度を渡す（View::colorPart）
		};

		static constexpr uint32_t kMaxBones = 256;
		static constexpr uint32_t kMaxParts = 32;

		struct BoneConstants
		{
			DirectX::XMFLOAT4X4 bones[kMaxBones];
		};

		bool CreatePipeline();
		bool CreatePso();
		// シェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
		bool ReloadPipelines();
		bool CreateTargets(uint32_t size);
		void Fit(const ModelWork& model, const DirectX::XMMATRIX& view);

		bool m_ready = false;
		bool m_hasImage = false;
		uint32_t m_size = 0;
		std::string m_lastError;

		RenderTarget m_color;
		Microsoft::WRL::ComPtr<ID3D12Resource> m_depth;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
		D3D12_GPU_DESCRIPTOR_HANDLE m_srvGpu{};

		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
		ShaderReloadHandle m_shaderReload;
		ConstantBuffer<PartConstants> m_partCb;
		ConstantBuffer<BoneConstants> m_boneCb;
		std::shared_ptr<Texture> m_white;

		// ビュー空間での枠（中心と半分の大きさ）。正射影の範囲に使う。
		bool m_fitted = false;
		bool m_hasLastViewProj = false;
		DirectX::XMFLOAT4X4 m_lastViewProj{};
		DirectX::XMFLOAT2 m_fitCenter{ 0.0f, 0.0f };
		float m_fitHalf = 1.0f;
		float m_fitNear = 0.0f;
		float m_fitFar = 10.0f;
	};
}
