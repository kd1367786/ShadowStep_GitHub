#include "Pch.h"
#include "Framework/Shader/StandardShader/Unlit/UnLitShader.h"
#include "Framework/Core/Logger.h"
#include "Framework/Shader/StandardShader/MeshShaderPipelineUtils.h"

#pragma comment(lib, "d3dcompiler.lib")

static bool CompileFromFile(
	const std::wstring& path,
	const std::string& entry,
	const std::string& target,
	Microsoft::WRL::ComPtr<ID3DBlob>& outBlob)
{
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

	Microsoft::WRL::ComPtr<ID3DBlob> err;
	HRESULT hr = CachedD3DCompileFromFile(
		path.c_str(),
		nullptr,
		D3D_COMPILE_STANDARD_FILE_INCLUDE,
		entry.c_str(),
		target.c_str(),
		flags,
		0,
		outBlob.ReleaseAndGetAddressOf(),
		err.GetAddressOf());

	if (FAILED(hr))
	{
		if (err)
		{
			Debug::Logger::Instance().Error("UnLitShader", "D3DCompileFromFile failed: %s", static_cast<const char*>(err->GetBufferPointer()));
		}
		return false;
	}
	return true;
}

bool UnLitShader::Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig)
{
	if (!dev || !commonRootSig) return false;

	const std::wstring vsPath = L"EngineCore/Scr/Framework/Shader/StandardShader/Unlit/UnLit_VS.hlsl";
	const std::wstring psPath = L"EngineCore/Scr/Framework/Shader/StandardShader/Unlit/UnLit_PS.hlsl";
	const std::wstring psBrightMaskPath = L"EngineCore/Scr/Framework/Shader/StandardShader/Unlit/UnLit_BrightMask_PS.hlsl";

	Microsoft::WRL::ComPtr<ID3DBlob> vs, ps, psBright;
	if (!CompileFromFile(vsPath, "main", "vs_5_1", vs)) return false;
	if (!CompileFromFile(psPath, "main", "ps_5_1", ps)) return false;

	if (!CompileFromFile(psBrightMaskPath, "main", "ps_5_1", psBright)) return false;

	D3D12_INPUT_ELEMENT_DESC inputElems[] =
	{
		{ "POSITION",   0, DXGI_FORMAT_R32G32B32_FLOAT,      0, (UINT)offsetof(SimpleVertex, position),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "NORMAL",     0, DXGI_FORMAT_R32G32B32_FLOAT,      0, (UINT)offsetof(SimpleVertex, normal),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "COLOR",      0, DXGI_FORMAT_R32G32B32A32_FLOAT,   0, (UINT)offsetof(SimpleVertex, color),      D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD",   0, DXGI_FORMAT_R32G32_FLOAT,         0, (UINT)offsetof(SimpleVertex, texcoord),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "SKININDEX",  0, DXGI_FORMAT_R32G32B32A32_UINT,    0, (UINT)offsetof(SimpleVertex, boneIndex),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "SKINWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT,   0, (UINT)offsetof(SimpleVertex, boneWeight), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
	};

	StandardPipelineDesc desc{};
	desc.inputElements = inputElems;
	desc.inputElementCount = _countof(inputElems);
	desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.dsvFormat = DXGI_FORMAT_D32_FLOAT;
	desc.depthMode = DepthMode::ZEnable;
	desc.cullMode = D3D12_CULL_MODE_BACK;
	desc.blendMode = BlendMode::Opaque;

	if (!CreateStandardPipelineState(dev, commonRootSig, desc, vs.Get(), ps.Get(), m_psoOpaque))
		return false;

	// UI的に選択された3D Stage Viewは、プレイヤーや建物より必ず手前に見せる。
	// 通常Unlitと同じ見た目のままDepth Test/Writeだけ無効にした専用PSO。
	StandardPipelineDesc foregroundDesc = desc;
	foregroundDesc.depthMode = DepthMode::ZDisable;
	if (!CreateStandardPipelineState(dev, commonRootSig, foregroundDesc, vs.Get(), ps.Get(), m_psoForeground))
		return false;

	StandardPipelineDesc trailDesc = desc;
	trailDesc.blendMode = BlendMode::Alpha;
	trailDesc.depthMode = DepthMode::ZWriteDisable;
	trailDesc.cullMode = D3D12_CULL_MODE_NONE;

	if (!CreateStandardPipelineState(dev, commonRootSig, trailDesc, vs.Get(), ps.Get(), m_psoTrail))
		return false;

	// BrightMask は Additive + ZWriteOFF で描画する。
	StandardPipelineDesc bright = desc;
	bright.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	bright.blendMode = BlendMode::Additive;
	bright.depthMode = DepthMode::ZWriteDisable;

	if (!CreateStandardPipelineState(dev, commonRootSig, bright, vs.Get(), psBright.Get(), m_psoBrightMask))
		return false;

	StandardPipelineDesc brightTrail = bright;
	if (!CreateStandardPipelineState(dev, commonRootSig, brightTrail, vs.Get(), psBright.Get(), m_psoBrightMaskTrail))
		return false;

	// --- Mesh Shader PSO（Unlit は静的・非スキン・不透明/明るさ抽出のみ）---
	m_meshShaderReady = false;
#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI && ENGINECORE_HAS_MESH_SHADER_API
	std::string meshStatus;
	if (StandardMeshShader::IsDeviceSupported(dev, meshStatus))
	{
		Microsoft::WRL::ComPtr<IDxcBlob> ms;
		Microsoft::WRL::ComPtr<IDxcBlob> psMesh;
		Microsoft::WRL::ComPtr<IDxcBlob> psBrightMesh;

		const bool compiled =
			StandardMeshShader::CompileDxilShader(L"EngineCore/Scr/Framework/Shader/StandardShader/Unlit/UnLit_MS.hlsl", L"main", L"ms_6_5", ms, meshStatus) &&
			StandardMeshShader::CompileDxilShader(L"EngineCore/Scr/Framework/Shader/StandardShader/Unlit/UnLit_PS.hlsl", L"main", L"ps_6_0", psMesh, meshStatus) &&
			StandardMeshShader::CompileDxilShader(L"EngineCore/Scr/Framework/Shader/StandardShader/Unlit/UnLit_BrightMask_PS.hlsl", L"main", L"ps_6_0", psBrightMesh, meshStatus);

		if (compiled)
		{
			StandardPipelineDesc meshDesc = desc;
			meshDesc.inputElements = nullptr;
			meshDesc.inputElementCount = 0;

			StandardPipelineDesc meshBright = bright;
			meshBright.inputElements = nullptr;
			meshBright.inputElementCount = 0;

			const bool ok =
				StandardMeshShader::CreateMeshPipelineState(dev, commonRootSig, meshDesc, ms.Get(), psMesh.Get(), m_meshPsoOpaque, meshStatus) &&
				StandardMeshShader::CreateMeshPipelineState(dev, commonRootSig, meshBright, ms.Get(), psBrightMesh.Get(), m_meshPsoBrightMask, meshStatus);

			m_meshShaderReady = ok;
		}
	}
	if (!m_meshShaderReady && !meshStatus.empty())
	{
		Debug::Logger::Instance().Warn("UnLitShader", "%s", meshStatus.c_str());
	}
#endif

	return true;
}

void UnLitShader::Term()
{
	m_meshPsoBrightMask.Reset();
	m_meshPsoOpaque.Reset();
	m_meshShaderReady = false;

	m_psoBrightMaskTrail.Reset();
	m_psoBrightMask.Reset();
	m_psoForeground.Reset();
	m_psoTrail.Reset();
	m_psoOpaque.Reset();
}

void UnLitShader::Begin(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoOpaque.Get());
}

void UnLitShader::BeginTrail(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoTrail.Get());
}

void UnLitShader::BeginForeground(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_psoForeground) return;
	cmd->SetPipelineState(m_psoForeground.Get());
}

void UnLitShader::BeginBrightMask(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoBrightMask.Get());
}

void UnLitShader::BeginBrightMaskTrail(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoBrightMaskTrail.Get());
}


bool UnLitShader::BeginMesh(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_meshShaderReady || !m_meshPsoOpaque) return false;
	cmd->SetPipelineState(m_meshPsoOpaque.Get());
	return true;
}

bool UnLitShader::BeginMeshBrightMask(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_meshShaderReady || !m_meshPsoBrightMask) return false;
	cmd->SetPipelineState(m_meshPsoBrightMask.Get());
	return true;
}
