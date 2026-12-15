#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Graphics/Resources/Texture.h"

#include <DirectXMath.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>

//
class ENGINECORE_API TemporalAccumulationShader
{
public:
	struct Settings
	{
		bool  enable = true;
		float historyWeight = 0.80f;
		float depthReject = 0.0035f;
		float clampStrength = 1.0f;
		float clampMargin = 0.060f;
		float motionReject = 96.0f;
		float reactiveFactor = 0.20f;
		int   debugMode = 0;
	};

	bool Init(ID3D12Device* device);
	void Term();

	bool IsReady() const { return m_accumRootSig && m_accumPso && m_depthRootSig && m_depthPso; }

	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* currentColorTex,
		const Texture* historyColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE currentDepthSrvGpu,
		const Texture* previousDepthTex,
		const Texture* motionVectorsTex,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings,
		bool resetHistory);

	bool CopyDepth(
		ID3D12GraphicsCommandList* cmd,
		D3D12_GPU_DESCRIPTOR_HANDLE currentDepthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		uint32_t renderW,
		uint32_t renderH);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct AccumCB
	{
		DirectX::XMFLOAT4 ScreenSize; // x=w, y=h, z=1/w, w=1/h
		DirectX::XMFLOAT4 Params0;
		DirectX::XMFLOAT4 Params1;
	};

	struct DepthCopyCB
	{
		DirectX::XMFLOAT4 ScreenSize;
	};

	bool CreateAccumRootSignature(ID3D12Device* device);
	bool CreateDepthRootSignature(ID3D12Device* device);
	bool CreateAccumPipelineState(ID3D12Device* device);
	bool CreateDepthPipelineState(ID3D12Device* device);

private:
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_accumRootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_accumPso;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_depthRootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_depthPso;
	ShaderReloadHandle m_shaderReload;

	ConstantBuffer<AccumCB> m_accumCB;
	ConstantBuffer<DepthCopyCB> m_depthCB;
};
