#include "ShadowShader.h"
#include "Framework/Core/Logger.h"
#include "Framework/Shader/StandardShader/MeshShaderPipelineUtils.h"

#pragma comment(lib, "d3dcompiler.lib")

static bool CompileShaderFromFile(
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
		if (errors)
			Debug::Logger::Instance().Error("ShadowShader", "%s", static_cast<const char*>(errors->GetBufferPointer()));
		return false;
	}
	return true;
}

bool ShadowShader::Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig)
{
	if (!dev || !commonRootSig) return false;

	Microsoft::WRL::ComPtr<ID3DBlob> vs;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Shadow/Shadow_VS.hlsl", "main", "vs_5_0", vs))
		return false;

	Microsoft::WRL::ComPtr<ID3DBlob> ps;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Shadow/Shadow_PS.hlsl", "main", "ps_5_0", ps))
		return false;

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

	desc.numRenderTargets = 0;
	desc.rtvFormat = DXGI_FORMAT_UNKNOWN;
	desc.dsvFormat = DXGI_FORMAT_D32_FLOAT;

	desc.depthMode = DepthMode::ZEnable;
	desc.blendMode = BlendMode::Opaque;

	// Shadow casters are double-sided. Thin walls/fences can contain one-sided triangles,
	// so back-face culling made their shadows disappear when the sun crossed the wall plane.
	desc.cullMode = D3D12_CULL_MODE_NONE;

	desc.depthBias = 60;
	desc.slopeScaledDepthBias = 0.75f;
	desc.depthBiasClamp = 0.0005f;

	if (!CreateStandardPipelineState(dev, commonRootSig, desc, vs.Get(), ps.Get(), m_pso))
		return false;

	StandardPipelineDesc sceneDepthDesc = desc;
	sceneDepthDesc.depthBias = 0;
	sceneDepthDesc.slopeScaledDepthBias = 0.0f;
	sceneDepthDesc.depthBiasClamp = 0.0f;
	if (!CreateStandardPipelineState(dev, commonRootSig, sceneDepthDesc, vs.Get(), ps.Get(), m_psoSceneDepth))
		return false;

	// --- Mesh Shader PSO ---
	// Shadow の大半は alpha clip 不要なので、Pixel Shader なしの depth-only PSO を優先する。
	// base texture を持つ batch だけ alpha clip 版に分け、透明部分が影を落とす事故を避ける。
	m_meshDepthOnlyReady = false;
	m_meshSceneDepthOnlyReady = false;
	m_meshAlphaClipReady = false;
	m_meshSceneDepthAlphaClipReady = false;
#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI && ENGINECORE_HAS_MESH_SHADER_API
	std::string supportStatus;
	if (!StandardMeshShader::IsDeviceSupported(dev, supportStatus))
	{
		if (!supportStatus.empty()) Debug::Logger::Instance().Warn("ShadowShader", "%s", supportStatus.c_str());
		return true;
	}

	// 影用 (depth bias あり) とシーン深度用の2つを同じ Shader で作る。失敗は通常描画へ戻るだけなのでログに残す。
	const auto createPair = [&](const char* logTag, const wchar_t* msPath, const wchar_t* psPath,
		Microsoft::WRL::ComPtr<ID3D12PipelineState>& shadowPso, bool& shadowReady,
		Microsoft::WRL::ComPtr<ID3D12PipelineState>& sceneDepthPso, bool& sceneDepthReady)
	{
		std::string status;
		Microsoft::WRL::ComPtr<IDxcBlob> ms;
		Microsoft::WRL::ComPtr<IDxcBlob> ps;
		const bool compiled = StandardMeshShader::CompileDxilShader(msPath, L"main", L"ms_6_5", ms, status) &&
			(!psPath || StandardMeshShader::CompileDxilShader(psPath, L"main", L"ps_6_0", ps, status));
		if (compiled)
		{
			std::string psoStatus;
			shadowReady = StandardMeshShader::CreateMeshPipelineState(dev, commonRootSig, desc, ms.Get(), ps.Get(), shadowPso, psoStatus);
			sceneDepthReady = StandardMeshShader::CreateMeshPipelineState(dev, commonRootSig, sceneDepthDesc, ms.Get(), ps.Get(), sceneDepthPso, psoStatus);
			if (shadowReady && sceneDepthReady) return;
			status = psoStatus;
		}
		if (!status.empty()) Debug::Logger::Instance().Warn("ShadowShader", "%s%s", logTag, status.c_str());
	};
	createPair("[ShadowShader][MeshDepthOnly] ",
		L"EngineCore/Scr/Framework/Shader/StandardShader/Shadow/Shadow_DepthOnly_MS.hlsl", nullptr,
		m_meshDepthOnlyPso, m_meshDepthOnlyReady, m_meshSceneDepthOnlyPso, m_meshSceneDepthOnlyReady);
	createPair("[ShadowShader][MeshAlphaClip] ",
		L"EngineCore/Scr/Framework/Shader/StandardShader/Shadow/Shadow_MS.hlsl",
		L"EngineCore/Scr/Framework/Shader/StandardShader/Shadow/Shadow_PS.hlsl",
		m_meshAlphaClipPso, m_meshAlphaClipReady, m_meshSceneDepthAlphaClipPso, m_meshSceneDepthAlphaClipReady);
#endif

	return true;
}

void ShadowShader::Term()
{
	m_meshSceneDepthAlphaClipPso.Reset();
	m_meshAlphaClipPso.Reset();
	m_meshSceneDepthOnlyPso.Reset();
	m_meshDepthOnlyPso.Reset();
	m_meshDepthOnlyReady = false;
	m_meshSceneDepthOnlyReady = false;
	m_meshAlphaClipReady = false;
	m_meshSceneDepthAlphaClipReady = false;

	m_psoSceneDepth.Reset();
	m_pso.Reset();
}

void ShadowShader::Begin(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || m_pso == nullptr) return;
	cmd->SetPipelineState(m_pso.Get());
}

void ShadowShader::BeginSceneDepth(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || m_psoSceneDepth == nullptr) return;
	cmd->SetPipelineState(m_psoSceneDepth.Get());
}

bool ShadowShader::BeginMesh(ID3D12GraphicsCommandList* cmd, bool alphaClip) const
{
	if (!cmd) return false;
	if (alphaClip)
	{
		if (!m_meshAlphaClipReady || !m_meshAlphaClipPso) return false;
		cmd->SetPipelineState(m_meshAlphaClipPso.Get());
		return true;
	}

	if (!m_meshDepthOnlyReady || !m_meshDepthOnlyPso) return false;
	cmd->SetPipelineState(m_meshDepthOnlyPso.Get());
	return true;
}

bool ShadowShader::BeginMeshSceneDepth(ID3D12GraphicsCommandList* cmd, bool alphaClip) const
{
	if (!cmd) return false;
	if (alphaClip)
	{
		if (!m_meshSceneDepthAlphaClipReady || !m_meshSceneDepthAlphaClipPso) return false;
		cmd->SetPipelineState(m_meshSceneDepthAlphaClipPso.Get());
		return true;
	}

	if (!m_meshSceneDepthOnlyReady || !m_meshSceneDepthOnlyPso) return false;
	cmd->SetPipelineState(m_meshSceneDepthOnlyPso.Get());
	return true;
}
