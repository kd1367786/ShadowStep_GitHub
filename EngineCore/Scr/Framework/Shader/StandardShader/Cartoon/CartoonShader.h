#pragma once

// “LitShader” が本体。互換のため LitPass でも呼べるように alias を用意。
class CartoonShader
{
public:
	CartoonShader() = default;
	~CartoonShader() = default;
	bool Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig);
	void Term();

	void Begin(ID3D12GraphicsCommandList* cmd) const;
	void BeginTrail(ID3D12GraphicsCommandList* cmd) const;
	void BeginOutline(ID3D12GraphicsCommandList* cmd) const;
	bool BeginMesh(ID3D12GraphicsCommandList* cmd) const;
	bool CanUseMeshShader() const { return m_meshShaderReady; }
	bool IsMeshPsoReady() const { return m_meshShaderReady && m_meshPsoOpaque.Get() != nullptr; }
	void End() const {}

private:
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOpaque;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoTrail;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOutline;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPsoOpaque;
	bool m_meshShaderReady = false;
};
