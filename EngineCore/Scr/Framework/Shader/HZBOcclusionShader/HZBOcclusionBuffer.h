#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"

#include <wrl.h>
#include <d3d12.h>
#include <cstdint>
#include <vector>

class ENGINECORE_API HZBOcclusionBuffer
{
public:
	bool Init(uint32_t sourceWidth, uint32_t sourceHeight, uint32_t resolutionDivisor = 4);
	void Term();

	bool Build(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE sourceDepthSrv);

	bool IsReady() const { return m_texture != nullptr && m_rootSig != nullptr && m_pso != nullptr; }
	bool HasValidHistory() const { return IsReady() && m_validForSampling && m_srvIndex != UINT32_MAX; }

	uint32_t GetWidth() const { return m_width; }
	uint32_t GetHeight() const { return m_height; }
	uint32_t GetSourceWidth() const { return m_sourceWidth; }
	uint32_t GetSourceHeight() const { return m_sourceHeight; }
	uint32_t GetResolutionDivisor() const { return m_resolutionDivisor; }
	uint32_t GetMipCount() const { return m_mipCount; }

	D3D12_CPU_DESCRIPTOR_HANDLE GetSrvCpuHandle() const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpuHandle() const;

	// 別の descriptor heap 上に SRV を作りたい側（StandardShader など）に渡す。
	// shader-visible heap からは CopyDescriptors できないため、リソースを直接見せる必要がある。
	ID3D12Resource* GetResource() const { return m_texture.Get(); }

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	bool CreateResource(ID3D12Device* device);
	bool CreateDescriptors(ID3D12Device* device);
	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device);

	uint32_t GetMipWidth(uint32_t mip) const;
	uint32_t GetMipHeight(uint32_t mip) const;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_texture;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ShaderReloadHandle m_shaderReload;

	uint32_t m_sourceWidth = 0;
	uint32_t m_sourceHeight = 0;
	uint32_t m_width = 0;
	uint32_t m_height = 0;
	uint32_t m_mipCount = 0;
	uint32_t m_resolutionDivisor = 4;

	D3D12_RESOURCE_STATES m_state = D3D12_RESOURCE_STATE_COMMON;
	std::vector<D3D12_RESOURCE_STATES> m_mipStates;
	bool m_validForSampling = false;

	UINT m_srvIndex = UINT32_MAX;
	std::vector<UINT> m_mipSrvIndices;
	std::vector<UINT> m_mipUavIndices;
};
