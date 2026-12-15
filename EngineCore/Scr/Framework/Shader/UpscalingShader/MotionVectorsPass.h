#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include "Framework/Core/EngineCoreAPI.h"
#include <wrl.h>
#include <d3d12.h>
#include <DirectXMath.h>

#include "Framework/Graphics/Resources/ConstantBuffer.h"

class ENGINECORE_API MotionVectorsPass
{
public:
	bool Init(ID3D12Device* device);
	void Term();

	void Draw(
		ID3D12GraphicsCommandList* cmd,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& currViewProjInv,
		const DirectX::XMFLOAT4X4& currViewProj,
		const DirectX::XMFLOAT4X4& prevViewProj,
		const DirectX::XMFLOAT2& jitterPixels,
		const DirectX::XMFLOAT2& prevJitterPixels,
		uint32_t renderW,
		uint32_t renderH
	);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct MotionCB
	{
		DirectX::XMFLOAT4X4 currViewProjInv;
		DirectX::XMFLOAT4X4 currViewProj;
		DirectX::XMFLOAT4X4 prevViewProj;
		DirectX::XMFLOAT2   jitter;
		DirectX::XMFLOAT2   prevJitter;
		DirectX::XMFLOAT2   renderSize;
		DirectX::XMFLOAT2   invRenderSize;
	};

	ConstantBuffer<MotionCB> m_cb;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ShaderReloadHandle m_shaderReload;
	bool CreatePipelineState(ID3D12Device* device);
};
