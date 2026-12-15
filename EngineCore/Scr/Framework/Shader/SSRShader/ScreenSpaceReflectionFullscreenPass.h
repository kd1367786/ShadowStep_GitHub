#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"

#include <DirectXMath.h>
#include <d3d12.h>
#include <wrl.h>
#include <cstdint>

class Texture;

struct ScreenSpaceReflectionSettings
{
	bool  enable = true;
	float strength = 0.52f;
	float maxDistance = 88.0f;
	float thickness = 0.32f;
	float normalBias = 0.045f;
	int   stepCount = 80;
	int   binarySearchSteps = 4;
	float roughnessFadeStart = 0.22f;
	float roughnessFadeEnd = 0.84f;
	float edgeFade = 0.085f;
	int   debugMode = 0; // 0=通常, 1=ヒット表示, 2=反射のみ, 3=サーフェス応答
};

class ENGINECORE_API ScreenSpaceReflectionFullscreenPass
{
public:
	struct SsrCB
	{
		DirectX::XMFLOAT4X4 InvProjection;
		DirectX::XMFLOAT4X4 Projection;
		DirectX::XMFLOAT4 ScreenSize; // x=w, y=h, z=1/w, w=1/h
		DirectX::XMFLOAT4 Params0;
		DirectX::XMFLOAT4 Params1;
		DirectX::XMFLOAT4 Params2;
	};

	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE albedoSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE pbrExtraSrv,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		const DirectX::XMFLOAT4X4& projection,
		uint32_t width,
		uint32_t height,
		const ScreenSpaceReflectionSettings& settings);

	void Term();
	bool IsReady() const;

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	bool EnsureReady(ID3D12Device* dev);

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ShaderReloadHandle m_shaderReload;
	ConstantBuffer<SsrCB> m_cb;
	bool m_cbReady = false;
};
