#pragma once
#include <d3d12.h>
#include <wrl.h>
#include <string>

class LitShader
{
public:
	LitShader() = default;
	~LitShader() = default;

	bool Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig);
	void Term();

	void Begin(ID3D12GraphicsCommandList* cmd) const;
	void BeginGBuffer(ID3D12GraphicsCommandList* cmd) const;
	void BeginDeferredGBuffer(ID3D12GraphicsCommandList* cmd) const;
	// clip を使わない不透明物用（[earlydepthstencil]）。PSO が無ければ通常版を使う。
	void BeginEarlyDepth(ID3D12GraphicsCommandList* cmd) const;
	void BeginGBufferEarlyDepth(ID3D12GraphicsCommandList* cmd) const;
	void BeginDeferredGBufferEarlyDepth(ID3D12GraphicsCommandList* cmd) const;
	void BeginTrail(ID3D12GraphicsCommandList* cmd) const;
	// ガラス（「透明」指定の Lit）。裏面→表面の順に2回描く。どちらもアルファブレンド・深度書き込みなし。
	void BeginGlassBackFaces(ID3D12GraphicsCommandList* cmd) const;
	void BeginGlassFrontFaces(ID3D12GraphicsCommandList* cmd) const;

	bool BeginMesh(ID3D12GraphicsCommandList* cmd) const;
	bool BeginMeshGBuffer(ID3D12GraphicsCommandList* cmd) const;
	bool BeginMeshDeferredGBuffer(ID3D12GraphicsCommandList* cmd) const;
	bool CanUseMeshShader() const { return m_meshShaderEnabled && m_meshShaderReady; }
	bool IsMeshShaderSupported() const { return m_meshShaderSupported; }
	void SetMeshShaderEnabled(bool enabled) { m_meshShaderEnabled = enabled; }
	bool IsMeshShaderEnabled() const { return m_meshShaderEnabled; }
	const std::string& GetMeshShaderStatus() const { return m_meshShaderStatus; }

	bool WasBuiltWithMeshShaderApi() const { return m_meshShaderBuildHasApi; }
	bool WasBuiltWithDxcApi() const { return m_meshShaderBuildHasDxcApi; }
	int GetMeshShaderBuildAgilitySdkVersion() const { return m_meshShaderBuildAgilitySdkVersion; }
	bool IsMeshShaderDxcFound() const { return m_meshShaderDxcFound; }
	const std::string& GetMeshShaderDxcPath() const { return m_meshShaderDxcPath; }
	int GetMeshShaderTierValue() const { return m_meshShaderTierValue; }
	const std::string& GetMeshShaderTierName() const { return m_meshShaderTierName; }
	bool IsLitMeshPsoReady() const { return m_meshShaderReady; }

	void End() const {}

private:
	// Init の段階。
	struct PassPipeline;
	void QueryMeshShaderBuildInfo();
	void InitMeshShaderPipelines(ID3D12Device* dev, ID3D12RootSignature* commonRootSig, const PassPipeline* passes, size_t passCount);
	std::string BuildMeshShaderInitLog() const;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOpaque;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOpaqueGBuffer;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoDeferredGBuffer;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOpaqueEarlyDepth;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoOpaqueGBufferEarlyDepth;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoDeferredGBufferEarlyDepth;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoTrail;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoGlassBack;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoGlassFront;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPsoOpaque;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPsoGBuffer;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_meshPsoDeferredGBuffer;
	bool m_meshShaderSupported = false;
	bool m_meshShaderReady = false;
	bool m_meshShaderEnabled = true;

	// ImGui の診断表示用。EngineCore 側で実際にビルド・初期化された状態を保持する。
	bool m_meshShaderBuildHasApi = false;
	bool m_meshShaderBuildHasDxcApi = false;
	int m_meshShaderBuildAgilitySdkVersion = 0;
	bool m_meshShaderDxcFound = false;
	std::string m_meshShaderDxcPath;
	int m_meshShaderTierValue = -1;
	std::string m_meshShaderTierName = "unknown";

	std::string m_meshShaderStatus = "Mesh Shader not initialized.";
};

using LitPass = LitShader;
