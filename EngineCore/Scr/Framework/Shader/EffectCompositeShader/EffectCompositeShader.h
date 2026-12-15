#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"

#include <DirectXMath.h>
#include <d3d12.h>
#include <wrl.h>
#include <cstdint>

class Texture;

class ENGINECORE_API EffectCompositeShader final
{
public:
	struct Settings
	{
		int mode = 0;
		float strength = 1.0f;
		float param0 = 3.0f;
		float param1 = 1.0f;
		DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
	};

	bool Init(ID3D12Device* device, DXGI_FORMAT renderTargetFormat);
	void Term();

	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* effectTexture,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		uint32_t width,
		uint32_t height,
		const Settings& settings);

	bool IsReady() const { return m_rootSig && m_pso && m_cbReady; }

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct EffectCompositeCB
	{
		DirectX::XMFLOAT4 params;      // x=mode, y=strength, z=param0, w=param1
		DirectX::XMFLOAT4 effectColor; // silhouette color
	};

	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device, DXGI_FORMAT renderTargetFormat);

private:
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ShaderReloadHandle m_shaderReload;
	// ホットリロードで PSO を作り直す時に使う。
	DXGI_FORMAT m_renderTargetFormat = DXGI_FORMAT_UNKNOWN;
	ConstantBuffer<EffectCompositeCB> m_cb;
	bool m_cbReady = false;
};
