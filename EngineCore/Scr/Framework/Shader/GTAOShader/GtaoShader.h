#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Graphics/Resources/Texture.h"

#include <DirectXMath.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>

class ENGINECORE_API GtaoShader
{
public:
	struct Settings
	{
		bool  enable = true;
		float radius = 0.72f;
		float strength = 1.25f;
		float power = 1.15f;
		float bias = 0.045f;
		float thickness = 0.65f;
		int   directionCount = 4;
		int   stepCount = 2;
		int   debugMode = 0;
	};

	bool Init(ID3D12Device* device);
	void Term();

	bool IsReady() const { return m_rootSig && m_psoRaw && m_psoComposite; }
	bool IsLegacyReady() const { return m_rootSig && m_psoLegacy; }

	bool DrawRaw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings,
		D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrvGpu = {},
		D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu = {});

	bool DrawComposite(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		const Texture* aoTex,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings);

	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings,
		D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrvGpu = {},
		D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu = {});

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct GtaoCB
	{
		DirectX::XMFLOAT4X4 InvProjection;
		DirectX::XMFLOAT4 ScreenSize; // x=w, y=h, z=1/w, w=1/h
		DirectX::XMFLOAT4 Params0;
		DirectX::XMFLOAT4 Params1;
		DirectX::XMFLOAT4 Params2;
	};

	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device);
	bool DrawInternal(
		ID3D12GraphicsCommandList* cmd,
		ID3D12PipelineState* pso,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthOrAoSrvGpu,
		D3D12_GPU_DESCRIPTOR_HANDLE normalOrFallbackSrvGpu,
		D3D12_GPU_DESCRIPTOR_HANDLE materialOrFallbackSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings,
		bool hasNormalBuffer,
		bool hasMaterialBuffer);

private:
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	ShaderReloadHandle m_shaderReload;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoLegacy;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoRaw;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoComposite;
	ConstantBuffer<GtaoCB> m_cb;
};
