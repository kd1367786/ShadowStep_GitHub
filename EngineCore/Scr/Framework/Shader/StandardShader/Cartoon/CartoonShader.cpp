#include "CartoonShader.h"
#include "Framework/Core/Logger.h"
#include "Framework/Shader/StandardShader/MeshShaderPipelineUtils.h"

#pragma comment(lib, "d3dcompiler.lib")

static bool CompileShaderFromFile(const std::wstring& path, const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& out)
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
		if (errors)
		{
			Debug::Logger::Instance().Error("CartoonShader", "%s", static_cast<const char*>(errors->GetBufferPointer()));
		}
		return false;
	}
	return true;
}

bool CartoonShader::Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig)
{
	if (!dev || !commonRootSig) return false;

	Microsoft::WRL::ComPtr<ID3DBlob> vs, ps;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Cartoon/Cartoon_VS.hlsl", "main", "vs_5_0", vs)) return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Cartoon/Cartoon_PS.hlsl", "main", "ps_5_0", ps)) return false;

	// --- 入力レイアウト: StandardShader と SimpleVertex を共有 ---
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

	// --- Trail 用PSO（アルファブレンド + ZWriteOFF）---
	StandardPipelineDesc trailDesc = desc;
	trailDesc.blendMode = BlendMode::Alpha;
	trailDesc.depthMode = DepthMode::ZWriteDisable;
	trailDesc.cullMode = D3D12_CULL_MODE_NONE;

	if (!CreateStandardPipelineState(dev, commonRootSig, trailDesc, vs.Get(), ps.Get(), m_psoTrail))
		return false;

	// --- Editor selection outline PSO ---
	Microsoft::WRL::ComPtr<ID3DBlob> outlineVs, outlinePs;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Cartoon/Cartoon_Outline_VS.hlsl", "main", "vs_5_0", outlineVs)) return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Cartoon/Cartoon_Outline_PS.hlsl", "main", "ps_5_0", outlinePs)) return false;

	StandardPipelineDesc outlineDesc = desc;
	outlineDesc.blendMode = BlendMode::Opaque;
	outlineDesc.depthMode = DepthMode::ZWriteDisable;
	outlineDesc.cullMode = D3D12_CULL_MODE_FRONT;
	if (!CreateStandardPipelineState(dev, commonRootSig, outlineDesc, outlineVs.Get(), outlinePs.Get(), m_psoOutline))
		return false;

	// --- Mesh Shader PSO（Cartoon は静的・非スキン・不透明のみ）---
	m_meshShaderReady = false;
#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI && ENGINECORE_HAS_MESH_SHADER_API
	std::string meshStatus;
	if (StandardMeshShader::IsDeviceSupported(dev, meshStatus))
	{
		Microsoft::WRL::ComPtr<IDxcBlob> ms;
		Microsoft::WRL::ComPtr<IDxcBlob> psMesh;

		const bool compiled =
			StandardMeshShader::CompileDxilShader(L"EngineCore/Scr/Framework/Shader/StandardShader/Cartoon/Cartoon_MS.hlsl", L"main", L"ms_6_5", ms, meshStatus) &&
			StandardMeshShader::CompileDxilShader(L"EngineCore/Scr/Framework/Shader/StandardShader/Cartoon/Cartoon_PS.hlsl", L"main", L"ps_6_0", psMesh, meshStatus);

		if (compiled)
		{
			StandardPipelineDesc meshDesc = desc;
			meshDesc.inputElements = nullptr;
			meshDesc.inputElementCount = 0;

			m_meshShaderReady = StandardMeshShader::CreateMeshPipelineState(dev, commonRootSig, meshDesc, ms.Get(), psMesh.Get(), m_meshPsoOpaque, meshStatus);
		}
	}
	if (!m_meshShaderReady && !meshStatus.empty())
	{
		Debug::Logger::Instance().Warn("CartoonShader", "%s", meshStatus.c_str());
	}
#endif

	return true;
}

void CartoonShader::Term()
{
	m_psoOutline.Reset();
	m_meshPsoOpaque.Reset();
	m_meshShaderReady = false;
	m_psoTrail.Reset();
	m_psoOpaque.Reset();
}

void CartoonShader::Begin(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoOpaque.Get());
}

void CartoonShader::BeginTrail(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoTrail.Get());
}

void CartoonShader::BeginOutline(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_psoOutline) return;
	cmd->SetPipelineState(m_psoOutline.Get());
}

bool CartoonShader::BeginMesh(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_meshShaderReady || !m_meshPsoOpaque) return false;
	cmd->SetPipelineState(m_meshPsoOpaque.Get());
	return true;
}
