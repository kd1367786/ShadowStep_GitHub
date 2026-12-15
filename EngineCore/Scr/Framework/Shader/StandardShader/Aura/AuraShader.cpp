#include "Pch.h"
#include "Framework/Shader/StandardShader/Aura/AuraShader.h"
#include "Framework/Core/Logger.h"

#pragma comment(lib, "d3dcompiler.lib")

static bool AuraCompileShaderFromFile(
	const std::wstring& path,
	const char* entry,
	const char* target,
	Microsoft::WRL::ComPtr<ID3DBlob>& out)
{
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
	Microsoft::WRL::ComPtr<ID3DBlob> errors;
	HRESULT hr = CachedD3DCompileFromFile(
		path.c_str(),
		nullptr,
		D3D_COMPILE_STANDARD_FILE_INCLUDE,
		entry,
		target,
		flags,
		0,
		out.ReleaseAndGetAddressOf(),
		errors.ReleaseAndGetAddressOf());

	if (FAILED(hr))
	{
		Debug::Logger::Instance().Error("AuraShader", "D3DCompileFromFile failed.");
		if (errors)
		{
			Debug::Logger::Instance().Error("AuraShader", "%s", static_cast<const char*>(errors->GetBufferPointer()));
		}
		return false;
	}
	return true;
}

bool AuraShader::Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig)
{
	if (!dev || !commonRootSig) return false;

	Microsoft::WRL::ComPtr<ID3DBlob> vs, ps;
	if (!AuraCompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Aura/Aura_VS.hlsl", "main", "vs_5_1", vs)) return false;
	if (!AuraCompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Aura/Aura_PS.hlsl", "main", "ps_5_1", ps)) return false;

	// 入力レイアウトは他の StandardShader 系と同じ SimpleVertex。
	D3D12_INPUT_ELEMENT_DESC inputElems[] =
	{
		{ "POSITION",   0, DXGI_FORMAT_R32G32B32_FLOAT,      0, (UINT)offsetof(SimpleVertex, position),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "NORMAL",     0, DXGI_FORMAT_R32G32B32_FLOAT,      0, (UINT)offsetof(SimpleVertex, normal),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "COLOR",      0, DXGI_FORMAT_R32G32B32A32_FLOAT,   0, (UINT)offsetof(SimpleVertex, color),      D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD",   0, DXGI_FORMAT_R32G32_FLOAT,         0, (UINT)offsetof(SimpleVertex, texcoord),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "SKININDEX",  0, DXGI_FORMAT_R32G32B32A32_UINT,    0, (UINT)offsetof(SimpleVertex, boneIndex),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "SKINWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT,   0, (UINT)offsetof(SimpleVertex, boneWeight), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
	};

	// ZWriteOFF + additive。深度は読むだけなので、後段の不透明・深度利用を壊さない。
	StandardPipelineDesc desc{};
	desc.inputElements = inputElems;
	desc.inputElementCount = _countof(inputElems);
	desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.dsvFormat = DXGI_FORMAT_D32_FLOAT;
	desc.depthMode = DepthMode::ZWriteDisable;
	desc.cullMode = D3D12_CULL_MODE_BACK;
	desc.blendMode = BlendMode::Additive;

	if (!CreateStandardPipelineState(dev, commonRootSig, desc, vs.Get(), ps.Get(), m_psoDepthTested))
		return false;

	StandardPipelineDesc throughWall = desc;
	throughWall.depthMode = DepthMode::ZDisable;
	if (!CreateStandardPipelineState(dev, commonRootSig, throughWall, vs.Get(), ps.Get(), m_psoThroughWall))
		return false;

	return true;
}

void AuraShader::Term()
{
	m_psoThroughWall.Reset();
	m_psoDepthTested.Reset();
}

void AuraShader::Begin(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_psoDepthTested) return;
	cmd->SetPipelineState(m_psoDepthTested.Get());
}

void AuraShader::BeginThroughWall(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_psoThroughWall) return;
	cmd->SetPipelineState(m_psoThroughWall.Get());
}
