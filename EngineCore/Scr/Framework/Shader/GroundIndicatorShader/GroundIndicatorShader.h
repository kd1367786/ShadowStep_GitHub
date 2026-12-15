#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Runtime/RuntimeGroundIndicators.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Graphics/Resources/Texture.h"

#include <DirectXMath.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>

// 地面投影インジケーターのフルスクリーンパス。
//
// 深度からワールド座標を復元し、ピクセルごとに扇形／輪の内外を判定して
// シーンカラーへ重ねる。メッシュを組まないので、
//  - 分割数が無い（距離を変えても縁が滑らか）
//  - 地面追従が自動（深度が実際の面そのもの）
//  - Zファイティングが起きない（深度テストもデプス書き込みもしない）
// という性質になる。
//
// PlainFogShader と同じ構成。フルスクリーン三角形1枚 + 深度SRV + シーンカラーSRV。
class ENGINECORE_API GroundIndicatorShader
{
public:
	bool Init(ID3D12Device* device);
	void Term();

	bool IsReady() const { return m_rootSig && m_pso; }

	// indicators は RuntimeGroundIndicators::GetData() をそのまま渡してよい。
	// count が 0 のときは何もせず false を返す（呼び出し側でRT差し替えを避けるため）。
	// shadowMapSrv / pointShadowMapSrv / cameraCb / lightCb は
	// 安全域オーバーレイ（SafeShadow）が描画と同じ影を引くために要る。
	// 他の種別しか無いフレームでも、バインドは常に行うこと。
	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		const DirectX::XMFLOAT4X4& invView,
		uint32_t renderW,
		uint32_t renderH,
		const RuntimeGroundIndicators::Indicator* indicators,
		uint32_t count,
		D3D12_GPU_DESCRIPTOR_HANDLE shadowMapSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE pointShadowMapSrv,
		D3D12_GPU_VIRTUAL_ADDRESS cameraCbAddress,
		D3D12_GPU_VIRTUAL_ADDRESS lightCbAddress);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	static constexpr uint32_t kMaxIndicators = RuntimeGroundIndicators::kMaxIndicators;
	// 遮蔽テーブルは float4 に4つずつ詰める。
	static constexpr uint32_t kOcclusionVec4s = RuntimeGroundIndicators::kOcclusionSlots / 4u;

	struct IndicatorCB
	{
		DirectX::XMFLOAT4X4 InvProjection;
		DirectX::XMFLOAT4X4 InvView;
		DirectX::XMFLOAT4   ScreenSize;   // xy=size, zw=1/size
		DirectX::XMFLOAT4   Meta;         // x=count, yzw=reserved

		// xyz = origin, w = range
		DirectX::XMFLOAT4 OriginRange[kMaxIndicators];
		// x = forwardYaw, y = halfArcRadians, z = innerRadius, w = kind
		DirectX::XMFLOAT4 Shape[kMaxIndicators];
		// rgb = baseColor, a = baseAlpha
		DirectX::XMFLOAT4 BaseColor[kMaxIndicators];
		// rgb = accentColor, a = accentStrength
		DirectX::XMFLOAT4 AccentColor[kMaxIndicators];
		// rgb = edgeColor, a = edgeStrength
		DirectX::XMFLOAT4 EdgeColor[kMaxIndicators];
		// x = progress01, y = time, z = alert, w = occlusionValid
		DirectX::XMFLOAT4 Anim[kMaxIndicators];
		// x = farAlphaRatio, y = fadeCurve, z = scanStrength, w = rimStrength
		DirectX::XMFLOAT4 Fade[kMaxIndicators];
		// x = ringThickness, y = edgeThickness, z = verticalFalloff, w = reserved
		DirectX::XMFLOAT4 Line[kMaxIndicators];
		// 遮蔽距離。[indicator * kOcclusionVec4s + v] に4スロットずつ。
		DirectX::XMFLOAT4 Occlusion[kMaxIndicators * kOcclusionVec4s];
	};

	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device);

private:
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	ShaderReloadHandle m_shaderReload;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ConstantBuffer<IndicatorCB> m_cb;
};
