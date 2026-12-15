#pragma once

#include <wrl/client.h>
#include <d3d12.h>

class VelocityShader
{
public:
	bool Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig);
	void Begin(ID3D12GraphicsCommandList* cmd) const;
	// 両面描き（カリングなし）版。Early-Z 指定の物（草）は裏面の三角形を持たず、カリングなしで両面を描く。
	void BeginTwoSided(ID3D12GraphicsCommandList* cmd) const;

	// Velocity Pass 用 Mesh Shader PSO。
	// FSR / TAA / SSGI Temporal などで Lit と Velocity の描画経路がズレないよう、
	// 静的・非スキン meshlet バッチは DispatchMesh で速度を書けるようにする。
	bool BeginMesh(ID3D12GraphicsCommandList* cmd) const;
	bool CanUseMeshShader() const { return m_meshPsoReady; }
	bool IsMeshPsoReady() const { return m_meshPsoReady; }

	void Term();

private:
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoTwoSided;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPso;
	bool m_meshPsoReady = false;
};
