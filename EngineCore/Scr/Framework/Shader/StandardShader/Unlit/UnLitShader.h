#pragma once

class UnLitShader
{
public:
	UnLitShader() = default;
	~UnLitShader() = default;

	bool Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig);
	void Term();

	// Opaque（ZWriteあり）
	void Begin(ID3D12GraphicsCommandList* cmd) const;

	// Alpha Blend（ZWriteなし）…トレイル等向け
	void BeginTrail(ID3D12GraphicsCommandList* cmd) const;

	// 選択中のStage View等を3D最前面へ描画するためのDepth TestなしOpaque。
	void BeginForeground(ID3D12GraphicsCommandList* cmd) const;

	void BeginBrightMask(ID3D12GraphicsCommandList* cmd) const;
	void BeginBrightMaskTrail(ID3D12GraphicsCommandList* cmd) const;

	bool BeginMesh(ID3D12GraphicsCommandList* cmd) const;
	bool BeginMeshBrightMask(ID3D12GraphicsCommandList* cmd) const;
	bool CanUseMeshShader() const { return m_meshShaderReady; }
	bool IsMeshOpaquePsoReady() const { return m_meshShaderReady && m_meshPsoOpaque.Get() != nullptr; }
	bool IsMeshBrightMaskPsoReady() const { return m_meshShaderReady && m_meshPsoBrightMask.Get() != nullptr; }

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoBrightMask;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoBrightMaskTrail;

private:
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOpaque;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoTrail;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoForeground;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPsoOpaque;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPsoBrightMask;
	bool m_meshShaderReady = false;
};
