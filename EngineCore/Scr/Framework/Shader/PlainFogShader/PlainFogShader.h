#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Graphics/Resources/Texture.h"

#include <DirectXMath.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>
#include <array>

#include "Framework/Runtime/RuntimePlainFogSettings.h"

class ENGINECORE_API PlainFogShader
{
public:
	struct Settings
	{
		bool  enable = false;
		float density = 0.018f;
		float startDistance = 8.0f;
		float endDistance = 180.0f;
		float maxOpacity = 0.82f;
		float skyFogAmount = 0.08f;
		bool  heightFogEnabled = false;
		float baseHeight = 0.0f;
		float heightFalloff = 0.035f;
		float heightStrength = 0.35f;
		DirectX::XMFLOAT3 color{ 0.66f, 0.74f, 0.82f };

		uint32_t pointFogCount = 0;
		std::array<RuntimePlainFogSettings::PointFog, RuntimePlainFogSettings::kMaxPointFogs> pointFogs{};
	};

	bool Init(ID3D12Device* device);
	void Term();

	bool IsReady() const { return m_rootSig && m_pso; }

	bool Draw(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		const DirectX::XMFLOAT4X4& invView,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct FogCB
	{
		DirectX::XMFLOAT4X4 InvProjection;
		DirectX::XMFLOAT4X4 InvView;
		DirectX::XMFLOAT4 ScreenSize;
		DirectX::XMFLOAT4 FogColorDensity;
		DirectX::XMFLOAT4 DistanceParams;
		DirectX::XMFLOAT4 HeightParams;
		DirectX::XMFLOAT4 PointFogMeta;
		DirectX::XMFLOAT4 PointFogA[RuntimePlainFogSettings::kMaxPointFogs]; // xyz=center, w=horizontalRadius
		DirectX::XMFLOAT4 PointFogB[RuntimePlainFogSettings::kMaxPointFogs]; // xyz=color,  w=density
		DirectX::XMFLOAT4 PointFogC[RuntimePlainFogSettings::kMaxPointFogs]; // x=innerRadius, y=maxOpacity, z=verticalRadius, w=enabledShape(shape + 1, 0=disabled)
	};

	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device);

private:
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	ShaderReloadHandle m_shaderReload;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	ConstantBuffer<FogCB> m_cb;
};
