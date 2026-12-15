#include "LitShader.h"

#include "Framework/Graphics/Device/D3D12MeshShaderSupport.h"
#include "Framework/Shader/StandardShader/MeshShaderPipelineUtils.h"
#include "Framework/Core/Logger.h"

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
			Debug::Logger::Instance().Error("LitShader", "%s", static_cast<const char*>(errors->GetBufferPointer()));
		}
		return false;
	}
	return true;
}


namespace
{
	std::string WideToUtf8Local(const std::wstring& text)
	{
		if (text.empty()) return {};
		const int required = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if (required <= 1) return {};
		std::string result(static_cast<size_t>(required - 1), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), required, nullptr, nullptr);
		return result;
	}

}

// Lit の描画パス1つ分: Pixel Shader と出力形式、通常版と Mesh Shader 版の PSO の置き場所。
struct LitShader::PassPipeline
{
	const wchar_t* pixelShaderPath;
	StandardPipelineDesc desc;
	Microsoft::WRL::ComPtr<ID3D12PipelineState>* pso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState>* meshPso;
};

bool LitShader::Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig)
{
	QueryMeshShaderBuildInfo();
	if (!dev || !commonRootSig) return false;

	Microsoft::WRL::ComPtr<ID3DBlob> vs;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_VS.hlsl", "main", "vs_5_0", vs)) return false;

	// --- 入力レイアウト: StandardShader と SimpleVertex を共有 ---
	D3D12_INPUT_ELEMENT_DESC inputElems[] =
	{
		{ "POSITION",   0, DXGI_FORMAT_R32G32B32_FLOAT,      0, (UINT)offsetof(SimpleVertex, position),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "NORMAL",     0, DXGI_FORMAT_R32G32B32_FLOAT,      0, (UINT)offsetof(SimpleVertex, normal),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "COLOR",      0, DXGI_FORMAT_R32G32B32A32_FLOAT,   0, (UINT)offsetof(SimpleVertex, color),      D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD",   0, DXGI_FORMAT_R32G32_FLOAT,         0, (UINT)offsetof(SimpleVertex, texcoord),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TANGENT",    0, DXGI_FORMAT_R32G32B32A32_FLOAT,   0, (UINT)offsetof(SimpleVertex, tangent),    D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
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

	// Forward+ 用の GBuffer (6枚) と、Deferred 用の GBuffer (5枚)。
	StandardPipelineDesc gbufferDesc = desc;
	gbufferDesc.numRenderTargets = 6;
	gbufferDesc.rtvFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	gbufferDesc.rtvFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	gbufferDesc.rtvFormats[2] = DXGI_FORMAT_R8G8B8A8_UNORM;
	gbufferDesc.rtvFormats[3] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	gbufferDesc.rtvFormats[4] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	gbufferDesc.rtvFormats[5] = DXGI_FORMAT_R16G16B16A16_FLOAT;

	StandardPipelineDesc deferredGBufferDesc = desc;
	deferredGBufferDesc.numRenderTargets = 5;
	deferredGBufferDesc.rtvFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	deferredGBufferDesc.rtvFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
	deferredGBufferDesc.rtvFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	deferredGBufferDesc.rtvFormats[3] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	deferredGBufferDesc.rtvFormats[4] = DXGI_FORMAT_R16G16B16A16_FLOAT;

	const PassPipeline passes[] = {
		{ L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_PS.hlsl", desc, &m_psoOpaque, &m_meshPsoOpaque },
		{ L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_GBuffer_PS.hlsl", gbufferDesc, &m_psoOpaqueGBuffer, &m_meshPsoGBuffer },
		{ L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_DeferredGBuffer_PS.hlsl", deferredGBufferDesc, &m_psoDeferredGBuffer, &m_meshPsoDeferredGBuffer },
	};
	Microsoft::WRL::ComPtr<ID3DBlob> opaquePs;
	for (const PassPipeline& pass : passes)
	{
		Microsoft::WRL::ComPtr<ID3DBlob> ps;
		if (!CompileShaderFromFile(pass.pixelShaderPath, "main", "ps_5_0", ps)) return false;
		if (!CreateStandardPipelineState(dev, commonRootSig, pass.desc, vs.Get(), ps.Get(), *pass.pso)) return false;
		if (!opaquePs) opaquePs = ps;
	}

	// --- Early-Z 版（clip を使わない不透明物用。草など重なりの多い物）---
	// 通常の Lit PS は alpha clip を含むので、GPU は深度テストをピクセルシェーダーの後に回す（隠れた画素も全部塗る）。
	// [earlydepthstencil] 付きの PS なら、先に書かれた深度で隠れた画素をシェーダーの前に捨てられる。
	// 作れなくても通常の PSO で描けるので、失敗はログだけにする。
	// 草は裏面の三角形を複製せず、カリングなしで両面を描く（両面とも同じ法線で塗る作りなので見た目は同じ）。
	// 三角形の数が半分になり、頂点シェーダー（風）の負荷も下がる。
	StandardPipelineDesc twoSidedDesc = desc;
	StandardPipelineDesc twoSidedGBufferDesc = gbufferDesc;
	StandardPipelineDesc twoSidedDeferredDesc = deferredGBufferDesc;
	twoSidedDesc.cullMode = twoSidedGBufferDesc.cullMode = twoSidedDeferredDesc.cullMode = D3D12_CULL_MODE_NONE;
	const PassPipeline earlyDepthPasses[] = {
		{ L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_EarlyDepth_PS.hlsl", twoSidedDesc, &m_psoOpaqueEarlyDepth, nullptr },
		{ L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_GBuffer_EarlyDepth_PS.hlsl", twoSidedGBufferDesc, &m_psoOpaqueGBufferEarlyDepth, nullptr },
		{ L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_DeferredGBuffer_EarlyDepth_PS.hlsl", twoSidedDeferredDesc, &m_psoDeferredGBufferEarlyDepth, nullptr },
	};
	for (const PassPipeline& pass : earlyDepthPasses)
	{
		Microsoft::WRL::ComPtr<ID3DBlob> ps;
		if (!CompileShaderFromFile(pass.pixelShaderPath, "main", "ps_5_0", ps) ||
			!CreateStandardPipelineState(dev, commonRootSig, pass.desc, vs.Get(), ps.Get(), *pass.pso))
		{
			pass.pso->Reset();
			Debug::Logger::Instance().Warn("LitShader", "Early-depth PSO creation failed. Falling back to the regular Lit PSO.");
		}
	}

	// --- Mesh Shader PSO（対応環境のみ。有効化に失敗しても従来描画へフォールバック）---
	InitMeshShaderPipelines(dev, commonRootSig, passes, std::size(passes));

	// --- Trail 用PSO（アルファブレンド + ZWriteOFF）---
	StandardPipelineDesc trailDesc = desc;
	trailDesc.blendMode = BlendMode::Alpha;
	trailDesc.depthMode = DepthMode::ZWriteDisable;
	trailDesc.cullMode = D3D12_CULL_MODE_NONE;
	if (!CreateStandardPipelineState(dev, commonRootSig, trailDesc, vs.Get(), opaquePs.Get(), m_psoTrail)) return false;

	// --- ガラス用PSO（アルファブレンド + ZWriteOFF、裏面用と表面用の2つ）---
	// カリングOFFの1回描きだと、同じ物の奥の面と手前の面の順序が三角形の並び次第になり、
	// 見る向きでガラスの濃さが変わる。裏面だけ→表面だけの2回に分ければ順序が固定される。
	// 作れなくても他の描画は続けられるので、失敗はログだけにして Trail PSO で代用する。
	StandardPipelineDesc glassDesc = trailDesc;
	glassDesc.cullMode = D3D12_CULL_MODE_FRONT;
	if (!CreateStandardPipelineState(dev, commonRootSig, glassDesc, vs.Get(), opaquePs.Get(), m_psoGlassBack))
		Debug::Logger::Instance().Warn("LitShader", "Glass back-face PSO creation failed. Falling back to trail PSO.");
	glassDesc.cullMode = D3D12_CULL_MODE_BACK;
	if (!CreateStandardPipelineState(dev, commonRootSig, glassDesc, vs.Get(), opaquePs.Get(), m_psoGlassFront))
		Debug::Logger::Instance().Warn("LitShader", "Glass front-face PSO creation failed. Falling back to trail PSO.");
	return true;
}

// ビルド時に Mesh Shader API / DXC が使えるかと、実行時に dxcompiler.dll が見つかるかを記録する (診断表示用)。
void LitShader::QueryMeshShaderBuildInfo()
{
	m_meshShaderBuildHasApi = (ENGINECORE_HAS_MESH_SHADER_API != 0);
	m_meshShaderBuildHasDxcApi = (ENGINECORE_STANDARD_MESH_HAS_DXCAPI != 0);
	m_meshShaderBuildAgilitySdkVersion = ENGINECORE_D3D12_AGILITY_SDK_VERSION;
	m_meshShaderDxcFound = false;
	m_meshShaderDxcPath.clear();
	m_meshShaderTierValue = -1;
	m_meshShaderTierName = "not queried";
#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI
	const std::wstring dxcPath = StandardMeshShader::FindDxcCompilerDll();
	m_meshShaderDxcFound = !dxcPath.empty();
	m_meshShaderDxcPath = m_meshShaderDxcFound ? WideToUtf8Local(dxcPath) : "not found";
#else
	m_meshShaderDxcPath = "dxcapi.h not available at build time";
#endif
}

// 各パスの Mesh Shader 版 PSO を作る。作れなくても通常描画は使えるので、結果は状態とログに残すだけ。
void LitShader::InitMeshShaderPipelines(ID3D12Device* dev, ID3D12RootSignature* commonRootSig, const PassPipeline* passes, size_t passCount)
{
	m_meshShaderSupported = false;
	m_meshShaderReady = false;
	m_meshShaderStatus = "Mesh Shader disabled: not initialized.";

	std::string meshStatus;
	if (StandardMeshShader::QueryDeviceSupport(dev, meshStatus, &m_meshShaderTierValue, &m_meshShaderTierName))
	{
		// supported は「GPU/driver/API が Mesh Shader を公開しているか」を表す。
		// PSO 作成に失敗した場合は supported=yes / ready=no と出して、原因を切り分けやすくする。
		m_meshShaderSupported = true;
#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI && ENGINECORE_HAS_MESH_SHADER_API
		Microsoft::WRL::ComPtr<IDxcBlob> ms;
		bool ready = StandardMeshShader::CompileDxilShader(L"EngineCore/Scr/Framework/Shader/StandardShader/Lit/Lit_MS.hlsl", L"main", L"ms_6_5", ms, meshStatus);
		for (size_t i = 0; ready && i < passCount; ++i)
		{
			Microsoft::WRL::ComPtr<IDxcBlob> ps;
			StandardPipelineDesc meshDesc = passes[i].desc;
			meshDesc.inputElements = nullptr;
			meshDesc.inputElementCount = 0;
			ready = StandardMeshShader::CompileDxilShader(passes[i].pixelShaderPath, L"main", L"ps_6_0", ps, meshStatus) &&
				StandardMeshShader::CreateMeshPipelineState(dev, commonRootSig, meshDesc, ms.Get(), ps.Get(), *passes[i].meshPso, meshStatus);
		}
		if (ready)
		{
			m_meshShaderReady = true;
			m_meshShaderStatus = "Mesh Shader ready: static Lit meshlet path enabled. CPU instance culling + amplification shader meshlet culling (frustum / HZB / backface cone) enabled. "
				"Compiled with Microsoft.Direct3D.D3D12 / Agility SDK version " + std::to_string(ENGINECORE_D3D12_AGILITY_SDK_VERSION) + ".";
			Debug::Logger::Instance().Info("MeshShader", "%s", BuildMeshShaderInitLog().c_str());
			return;
		}
#else
		(void)commonRootSig; (void)passes; (void)passCount;
		meshStatus = "Mesh Shader disabled: DXC is missing or ENGINECORE_HAS_MESH_SHADER_API is not enabled. "
			"Required: MyLibrary/DirectXShaderCompiler plus Microsoft.Direct3D.D3D12 1.619.3.";
#endif
	}
	if (!meshStatus.empty()) m_meshShaderStatus = meshStatus;
	Debug::Logger::Instance().Warn("MeshShader", "%s", BuildMeshShaderInitLog().c_str());
}

std::string LitShader::BuildMeshShaderInitLog() const
{
	return std::string("[MeshShader][INIT] Lit mesh PSO ") + (m_meshShaderReady ? "ready" : "not ready") + ". api=" + (m_meshShaderBuildHasApi ? "yes" : "no")
		+ " dxc=" + (m_meshShaderBuildHasDxcApi ? "yes" : "no")
		+ " dxcFound=" + (m_meshShaderDxcFound ? "yes" : "no")
		+ " dxcPath=\"" + (m_meshShaderDxcPath.empty() ? "not found" : m_meshShaderDxcPath) + "\""
		+ " tier=" + m_meshShaderTierName + "(" + std::to_string(m_meshShaderTierValue) + ")"
		+ " status=\"" + m_meshShaderStatus + "\"\n";
}

void LitShader::Term()
{
	m_meshPsoDeferredGBuffer.Reset();
	m_meshPsoGBuffer.Reset();
	m_meshPsoOpaque.Reset();
	m_meshShaderSupported = false;
	m_meshShaderReady = false;
	m_meshShaderStatus = "Mesh Shader not initialized.";

	m_psoGlassFront.Reset();
	m_psoGlassBack.Reset();
	m_psoTrail.Reset();
	m_psoDeferredGBuffer.Reset();
	m_psoOpaqueGBuffer.Reset();
	m_psoOpaque.Reset();
	m_psoDeferredGBufferEarlyDepth.Reset();
	m_psoOpaqueGBufferEarlyDepth.Reset();
	m_psoOpaqueEarlyDepth.Reset();
}

void LitShader::BeginEarlyDepth(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	if (m_psoOpaqueEarlyDepth) cmd->SetPipelineState(m_psoOpaqueEarlyDepth.Get());
	else Begin(cmd);
}

void LitShader::BeginGBufferEarlyDepth(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	if (m_psoOpaqueGBufferEarlyDepth) cmd->SetPipelineState(m_psoOpaqueGBufferEarlyDepth.Get());
	else BeginGBuffer(cmd);
}

void LitShader::BeginDeferredGBufferEarlyDepth(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	if (m_psoDeferredGBufferEarlyDepth) cmd->SetPipelineState(m_psoDeferredGBufferEarlyDepth.Get());
	else BeginDeferredGBuffer(cmd);
}

void LitShader::Begin(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoOpaque.Get());
}

void LitShader::BeginGBuffer(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoOpaqueGBuffer ? m_psoOpaqueGBuffer.Get() : m_psoOpaque.Get());
}

void LitShader::BeginDeferredGBuffer(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoDeferredGBuffer ? m_psoDeferredGBuffer.Get() : (m_psoOpaqueGBuffer ? m_psoOpaqueGBuffer.Get() : m_psoOpaque.Get()));
}

void LitShader::BeginTrail(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoTrail.Get());
}

void LitShader::BeginGlassBackFaces(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoGlassBack ? m_psoGlassBack.Get() : m_psoTrail.Get());
}

void LitShader::BeginGlassFrontFaces(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd) return;
	cmd->SetPipelineState(m_psoGlassFront ? m_psoGlassFront.Get() : m_psoTrail.Get());
}

bool LitShader::BeginMesh(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !CanUseMeshShader() || !m_meshPsoOpaque) return false;
	cmd->SetPipelineState(m_meshPsoOpaque.Get());
	return true;
}

bool LitShader::BeginMeshGBuffer(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !CanUseMeshShader() || !m_meshPsoGBuffer) return false;
	cmd->SetPipelineState(m_meshPsoGBuffer.Get());
	return true;
}

bool LitShader::BeginMeshDeferredGBuffer(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !CanUseMeshShader() || !m_meshPsoDeferredGBuffer) return false;
	cmd->SetPipelineState(m_meshPsoDeferredGBuffer.Get());
	return true;
}
