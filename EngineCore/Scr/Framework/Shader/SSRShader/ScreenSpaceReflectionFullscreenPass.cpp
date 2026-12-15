#include "Pch.h"
#include "Framework/Shader/SSRShader/ScreenSpaceReflectionFullscreenPass.h"

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr float kSsrMinStrength = 0.0f;
	constexpr float kSsrMaxStrength = 2.0f;
	constexpr float kSsrMinDistance = 1.0f;
	constexpr float kSsrMaxDistance = 240.0f;
	constexpr float kSsrMinThickness = 0.005f;
	constexpr float kSsrMaxThickness = 3.0f;
	constexpr float kSsrMaxNormalBias = 0.80f;
	constexpr int kSsrMinStepCount = 8;
	constexpr int kSsrMaxStepCount = 128;
	constexpr int kSsrMaxBinarySearchSteps = 6;
	constexpr float kSsrMinEdgeFade = 0.001f;
	constexpr float kSsrMaxEdgeFade = 0.35f;
	constexpr int kSsrMaxDebugMode = 3;

	std::filesystem::path GetExeDir()
	{
		wchar_t path[MAX_PATH] = {};
		const DWORD n = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
		if (n == 0)
		{
			return {};
		}
		return std::filesystem::path(std::wstring(path, path + n)).parent_path();
	}

	std::wstring ResolveShaderPath(const std::wstring& relative)
	{
		std::error_code ec;
		std::vector<std::filesystem::path> roots;

		const auto cwd = std::filesystem::current_path(ec);
		if (!cwd.empty()) roots.push_back(cwd);

		const auto exeDir = GetExeDir();
		if (!exeDir.empty()) roots.push_back(exeDir);

		auto addParents = [&](std::filesystem::path p)
		{
			constexpr int kMaxParentSearchDepth = 8;
			for (int i = 0; i < kMaxParentSearchDepth && !p.empty(); ++i)
			{
				roots.push_back(p);
				auto parent = p.parent_path();
				if (parent == p) break;
				p = parent;
			}
		};
		if (!cwd.empty()) addParents(cwd);
		if (!exeDir.empty()) addParents(exeDir);

		for (const auto& root : roots)
		{
			const auto candidate = root / relative;
			ec.clear();
			if (std::filesystem::exists(candidate, ec) && std::filesystem::is_regular_file(candidate, ec))
			{
				return candidate.wstring();
			}
		}

		return relative;
	}

	bool CompileShaderFromFile(const std::wstring& relativePath, const char* entry, const char* target, ComPtr<ID3DBlob>& out)
	{
		const std::wstring path = ResolveShaderPath(relativePath);

		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

		ComPtr<ID3DBlob> errors;
		const HRESULT hr = CachedD3DCompileFromFile(
			path.c_str(),
			nullptr,
			D3D_COMPILE_STANDARD_FILE_INCLUDE,
			entry,
			target,
			flags,
			0,
			out.ReleaseAndGetAddressOf(),
			errors.GetAddressOf());
		if (FAILED(hr))
		{
			OutputDebugStringW((L"[SSR] Shader compile failed: " + path + L"\n").c_str());
			if (errors)
			{
				OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			}
			return false;
		}
		return true;
	}
}

bool ScreenSpaceReflectionFullscreenPass::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE albedoSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE pbrExtraSrv,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& projection,
	uint32_t width,
	uint32_t height,
	const ScreenSpaceReflectionSettings& settings)
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!cmd || !dev || !sceneColorTex || width == 0 || height == 0) return false;
	if (outputRtv.ptr == 0 || depthSrv.ptr == 0) return false;
	if (!EnsureReady(dev)) return false;

	D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0) return false;

	// GBuffer が一部未生成でもルートディスクリプタを null にしない。
	if (normalRoughnessSrv.ptr == 0) normalRoughnessSrv = depthSrv;
	if (materialSrv.ptr == 0) materialSrv = depthSrv;
	if (albedoSrv.ptr == 0) albedoSrv = sceneSrv;
	if (pbrExtraSrv.ptr == 0) pbrExtraSrv = materialSrv;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();
	SsrCB cb{};
	cb.InvProjection = invProjection;
	cb.Projection = projection;
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(width),
		static_cast<float>(height),
		1.0f / static_cast<float>(width),
		1.0f / static_cast<float>(height));
	cb.Params0 = DirectX::XMFLOAT4(
		std::clamp(settings.strength, kSsrMinStrength, kSsrMaxStrength),
		std::clamp(settings.maxDistance, kSsrMinDistance, kSsrMaxDistance),
		std::clamp(settings.thickness, kSsrMinThickness, kSsrMaxThickness),
		std::clamp(settings.normalBias, 0.0f, kSsrMaxNormalBias));
	cb.Params1 = DirectX::XMFLOAT4(
		static_cast<float>(std::clamp(settings.stepCount, kSsrMinStepCount, kSsrMaxStepCount)),
		static_cast<float>(std::clamp(settings.binarySearchSteps, 0, kSsrMaxBinarySearchSteps)),
		std::clamp(settings.roughnessFadeStart, 0.0f, 1.0f),
		std::clamp(settings.roughnessFadeEnd, 0.0f, 1.0f));
	cb.Params2 = DirectX::XMFLOAT4(
		std::clamp(settings.edgeFade, kSsrMinEdgeFade, kSsrMaxEdgeFade),
		static_cast<float>(std::clamp(settings.debugMode, 0, kSsrMaxDebugMode)),
		0.0f,
		0.0f);
	m_cb.UpdateFrame(cb, fi);

	D3D12_VIEWPORT vp{};
	vp.TopLeftX = 0.0f;
	vp.TopLeftY = 0.0f;
	vp.Width = static_cast<float>(width);
	vp.Height = static_cast<float>(height);
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	D3D12_RECT sc{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, sceneSrv);
	cmd->SetGraphicsRootDescriptorTable(2, depthSrv);
	cmd->SetGraphicsRootDescriptorTable(3, normalRoughnessSrv);
	cmd->SetGraphicsRootDescriptorTable(4, materialSrv);
	cmd->SetGraphicsRootDescriptorTable(5, albedoSrv);
	cmd->SetGraphicsRootDescriptorTable(6, pbrExtraSrv);
	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

void ScreenSpaceReflectionFullscreenPass::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_cbReady = false;
	m_pso.Reset();
	m_rootSig.Reset();
}

bool ScreenSpaceReflectionFullscreenPass::IsReady() const
{
	return m_rootSig && m_pso && m_cbReady;
}

bool ScreenSpaceReflectionFullscreenPass::EnsureReady(ID3D12Device* dev)
{
	if (m_rootSig && m_pso && m_cbReady) return true;
	if (!m_shaderReload.IsRegistered())
		m_shaderReload = ShaderHotReload::Instance().Register("SSR", [this]() { return ReloadPipelines(); });
	if (!dev) return false;
	m_cb.Term();
	m_cbReady = false;
	m_rootSig.Reset();
	m_pso.Reset();

	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(2, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(3, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(4, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(5, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL)
		.AddStaticSampler(1,
			D3D12_FILTER_MIN_MAG_MIP_POINT,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL);

	if (!rs.Build(dev, m_rootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT))
	{
		return false;
	}

	ComPtr<ID3DBlob> vs, ps;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs)) return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/SSRShader/SSR_Composite_PS.hlsl", "main", "ps_5_1", ps)) return false;

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
	pso.pRootSignature = m_rootSig.Get();
	pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
	pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
	pso.InputLayout = { nullptr, 0 };
	pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	pso.RasterizerState.FrontCounterClockwise = FALSE;
	pso.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
	pso.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
	pso.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
	pso.RasterizerState.DepthClipEnable = TRUE;
	pso.RasterizerState.MultisampleEnable = FALSE;
	pso.RasterizerState.AntialiasedLineEnable = FALSE;
	pso.RasterizerState.ForcedSampleCount = 0;
	pso.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

	pso.BlendState.AlphaToCoverageEnable = FALSE;
	pso.BlendState.IndependentBlendEnable = FALSE;
	pso.BlendState.RenderTarget[0].BlendEnable = FALSE;
	pso.BlendState.RenderTarget[0].LogicOpEnable = FALSE;
	pso.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
	pso.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
	pso.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
	pso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
	pso.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
	pso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
	pso.BlendState.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
	pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

	pso.DepthStencilState.DepthEnable = FALSE;
	pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
	pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	pso.DepthStencilState.StencilEnable = FALSE;
	pso.DepthStencilState.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
	pso.DepthStencilState.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;

	pso.SampleMask = UINT_MAX;
	pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pso.NumRenderTargets = 1;
	pso.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
	pso.SampleDesc.Count = 1;
	pso.SampleDesc.Quality = 0;

	if (!CreateCachedGraphicsPipelineState(dev, pso, m_pso))
	{
		return false;
	}

	m_cbReady = m_cb.Init(dev, Dx12Device::GetFrameCount());
	return m_cbReady;
}

bool ScreenSpaceReflectionFullscreenPass::ReloadPipelines()
{
	// EnsureReady が次の描画で作り直す。
	m_pso.Reset();
	m_rootSig.Reset();
	return true;
}
