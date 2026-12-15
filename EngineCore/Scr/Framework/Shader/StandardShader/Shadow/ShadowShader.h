#pragma once

class ShadowShader
{
public:
	ShadowShader() = default;
	~ShadowShader() = default;

	bool Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig);
	void Term();

	void Begin(ID3D12GraphicsCommandList* cmd) const;
	void BeginSceneDepth(ID3D12GraphicsCommandList* cmd) const;

	// alphaClip=false は Pixel Shader なしの depth-only Mesh PSO。
	// alphaClip=true は従来の Shadow_PS.hlsl で alpha clip する Mesh PSO。
	bool BeginMesh(ID3D12GraphicsCommandList* cmd, bool alphaClip = false) const;
	bool BeginMeshSceneDepth(ID3D12GraphicsCommandList* cmd, bool alphaClip = false) const;

	bool CanUseMeshShader() const { return m_meshDepthOnlyReady || m_meshAlphaClipReady; }
	bool IsMeshDepthOnlyPsoReady() const { return m_meshDepthOnlyReady; }
	bool IsMeshAlphaClipPsoReady() const { return m_meshAlphaClipReady; }
	bool IsMeshSceneDepthOnlyPsoReady() const { return m_meshSceneDepthOnlyReady; }
	bool IsMeshSceneDepthAlphaClipPsoReady() const { return m_meshSceneDepthAlphaClipReady; }

	void End() const {}

private:
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoSceneDepth;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshDepthOnlyPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshSceneDepthOnlyPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshAlphaClipPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshSceneDepthAlphaClipPso;

	bool m_meshDepthOnlyReady = false;
	bool m_meshSceneDepthOnlyReady = false;
	bool m_meshAlphaClipReady = false;
	bool m_meshSceneDepthAlphaClipReady = false;
};
