#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include <d3d12.h>
#include <wrl.h>
#include <cstdint>

class ENGINECORE_API DeferredLightingFullscreenPass
{
public:
	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		D3D12_GPU_VIRTUAL_ADDRESS cameraCb,
		D3D12_GPU_VIRTUAL_ADDRESS lightCb,
		D3D12_GPU_DESCRIPTOR_HANDLE albedoSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE emissiveSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE shadowSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE irradianceSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE prefilteredSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE brdfLutSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE pbrExtraSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE pointShadowSrv,
		uint32_t width,
		uint32_t height);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	bool EnsureReady(ID3D12Device* dev);

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ShaderReloadHandle m_shaderReload;
};
