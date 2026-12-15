#include "Pch.h"
#include "VelocityShader.h"
#include "Framework/Core/Logger.h"

#include "Framework/Shader/StandardShader/MeshShaderPipelineUtils.h"

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

static bool CompileFromFile(
	const std::wstring& path,
	const std::string& entry,
	const std::string& target,
	ComPtr<ID3DBlob>& outBlob)
{
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

	ComPtr<ID3DBlob> err;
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
			Debug::Logger::Instance().Error("VelocityShader", "D3DCompileFromFile failed: %s", static_cast<const char*>(err->GetBufferPointer()));
		}
		return false;
	}
	return true;
}

bool VelocityShader::Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig)
{
	if (!dev || !commonRootSig) return false;

	const std::wstring vsPath = L"EngineCore/Scr/Framework/Shader/StandardShader/Velocity/Velocity_VS.hlsl";
	const std::wstring psPath = L"EngineCore/Scr/Framework/Shader/StandardShader/Velocity/Velocity_PS.hlsl";

	ComPtr<ID3DBlob> vs, ps;
	if (!CompileFromFile(vsPath, "main", "vs_5_1", vs)) return false;
	if (!CompileFromFile(psPath, "main", "ps_5_1", ps)) return false;

	// このプロジェクトの頂点レイアウトに合わせる（SimpleVertex）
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

	// MotionVectors RT は R16G16_FLOAT を推奨（FSR用）
	desc.rtvFormat = DXGI_FORMAT_R16G16_FLOAT;
	desc.dsvFormat = DXGI_FORMAT_D32_FLOAT;

	// 深度テストはON、書き込みはOFF（既に作った深度に合わせて速度だけ描く）
	desc.depthMode = DepthMode::ZWriteDisable;

	// Velocity に来るのは不透明パス（Lit / Unlit / Cartoon、どれも裏面カリング）で描いた物だけなので、同じく裏面を捨てる。
	// カリングなしだと、両面にするため裏向きの三角形を重ねて持つメッシュ（草）が同じ画素を2回塗っていた。
	desc.cullMode = D3D12_CULL_MODE_BACK;
	desc.blendMode = BlendMode::Opaque;
	desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

	if (!CreateStandardPipelineState(dev, commonRootSig, desc, vs.Get(), ps.Get(), m_pso))
		return false;
	{
		StandardPipelineDesc twoSided = desc;
		twoSided.cullMode = D3D12_CULL_MODE_NONE;
		if (!CreateStandardPipelineState(dev, commonRootSig, twoSided, vs.Get(), ps.Get(), m_psoTwoSided))
			m_psoTwoSided.Reset(); // 作れなければ通常の PSO で描く
	}

	// --- Mesh Shader PSO ---
	// Velocity は RT へ motion vector を出力するため、MS + Velocity_PS の構成にする。
	// depth-only Shadow と違い Pixel Shader は省略しない。
	m_meshPsoReady = false;
	m_meshPso.Reset();
#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI && ENGINECORE_HAS_MESH_SHADER_API
	std::string supportStatus;
	if (StandardMeshShader::IsDeviceSupported(dev, supportStatus))
	{
		Microsoft::WRL::ComPtr<IDxcBlob> ms;
		Microsoft::WRL::ComPtr<IDxcBlob> meshPs;
		std::string compileStatus;
		const bool compiled =
			StandardMeshShader::CompileDxilShader(
				L"EngineCore/Scr/Framework/Shader/StandardShader/Velocity/Velocity_MS.hlsl",
				L"main",
				L"ms_6_5",
				ms,
				compileStatus) &&
			StandardMeshShader::CompileDxilShader(
				L"EngineCore/Scr/Framework/Shader/StandardShader/Velocity/Velocity_PS.hlsl",
				L"main",
				L"ps_6_0",
				meshPs,
				compileStatus);

		if (compiled)
		{
			std::string psoStatus;
			m_meshPsoReady = StandardMeshShader::CreateMeshPipelineState(
				dev,
				commonRootSig,
				desc,
				ms.Get(),
				meshPs.Get(),
				m_meshPso,
				psoStatus);

			if (!m_meshPsoReady && !psoStatus.empty())
			{
				Debug::Logger::Instance().Warn("VelocityShader", "Mesh PSO: %s", psoStatus.c_str());
			}
		}
		else if (!compileStatus.empty())
		{
			Debug::Logger::Instance().Warn("VelocityShader", "Mesh compile: %s", compileStatus.c_str());
		}
	}
	else if (!supportStatus.empty())
	{
		Debug::Logger::Instance().Warn("VelocityShader", "Mesh support: %s", supportStatus.c_str());
	}
#endif

	return true;
}

void VelocityShader::Term()
{
	m_meshPso.Reset();
	m_meshPsoReady = false;
	m_pso.Reset();
	m_psoTwoSided.Reset();
}

void VelocityShader::BeginTwoSided(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoTwoSided ? m_psoTwoSided.Get() : m_pso.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

void VelocityShader::Begin(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

bool VelocityShader::BeginMesh(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_meshPsoReady || !m_meshPso) return false;
	cmd->SetPipelineState(m_meshPso.Get());
	return true;
}
