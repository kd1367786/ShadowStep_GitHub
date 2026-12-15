#include "Pch.h"
#include "Framework/Shader/DeferredLightingShader/DeferredLightingFullscreenPass.h"

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace
{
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
			OutputDebugStringW((L"[DeferredLighting] Shader compile failed: " + path + L"\n").c_str());
			if (errors)
			{
				OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			}
			return false;
		}
		return true;
	}
}

bool DeferredLightingFullscreenPass::Draw(
	ID3D12GraphicsCommandList* cmd,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	D3D12_GPU_VIRTUAL_ADDRESS cameraCb,
	D3D12_GPU_VIRTUAL_ADDRESS lightCb,
	D3D12_GPU_DESCRIPTOR_HANDLE albedoSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE emissiveSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE shadowSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE irradianceSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE prefilteredSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE brdfLutSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE pbrExtraSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE pointShadowSrv,
	uint32_t width,
	uint32_t height)
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!cmd || !dev || outputRtv.ptr == 0 || width == 0 || height == 0) return false;
	if (cameraCb == 0 || lightCb == 0) return false;
	if (albedoSrv.ptr == 0 || normalRoughnessSrv.ptr == 0 || materialSrv.ptr == 0 || emissiveSrv.ptr == 0 || depthSrv.ptr == 0 || pbrExtraSrv.ptr == 0) return false;

	// ルートディスクリプタテーブルに null は渡せない。IBL が未準備のときは安全な代替 SRV を使う。
	if (irradianceSrv.ptr == 0) irradianceSrv = albedoSrv;
	if (prefilteredSrv.ptr == 0) prefilteredSrv = albedoSrv;
	if (brdfLutSrv.ptr == 0) brdfLutSrv = materialSrv;
	if (pointShadowSrv.ptr == 0) pointShadowSrv = shadowSrv.ptr != 0 ? shadowSrv : depthSrv;
	if (!EnsureReady(dev)) return false;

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
	cmd->SetGraphicsRootConstantBufferView(0, cameraCb);
	cmd->SetGraphicsRootConstantBufferView(1, lightCb);
	cmd->SetGraphicsRootDescriptorTable(2, albedoSrv);
	cmd->SetGraphicsRootDescriptorTable(3, normalRoughnessSrv);
	cmd->SetGraphicsRootDescriptorTable(4, materialSrv);
	cmd->SetGraphicsRootDescriptorTable(5, emissiveSrv);
	cmd->SetGraphicsRootDescriptorTable(6, depthSrv);
	cmd->SetGraphicsRootDescriptorTable(7, shadowSrv.ptr != 0 ? shadowSrv : depthSrv);
	cmd->SetGraphicsRootDescriptorTable(8, irradianceSrv);
	cmd->SetGraphicsRootDescriptorTable(9, prefilteredSrv);
	cmd->SetGraphicsRootDescriptorTable(10, brdfLutSrv);
	cmd->SetGraphicsRootDescriptorTable(11, pbrExtraSrv);
	cmd->SetGraphicsRootDescriptorTable(12, pointShadowSrv);
	cmd->SetPipelineState(m_pso.Get());
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool DeferredLightingFullscreenPass::EnsureReady(ID3D12Device* dev)
{
	if (m_rootSig && m_pso) return true;
	if (!m_shaderReload.IsRegistered())
		m_shaderReload = ShaderHotReload::Instance().Register("DeferredLighting", [this]() { return ReloadPipelines(); });
	m_rootSig.Reset();
	m_pso.Reset();

	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddCBV(2, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(2, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(3, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(4, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(5, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(6, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(7, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(8, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(9, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(10, 1, D3D12_SHADER_VISIBILITY_PIXEL)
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
			D3D12_SHADER_VISIBILITY_PIXEL)
		.AddStaticSampler(2,
			D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_SHADER_VISIBILITY_PIXEL,
			0,
			1,
			D3D12_COMPARISON_FUNC_LESS_EQUAL);

	if (!rs.Build(dev, m_rootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT))
	{
		return false;
	}

	ComPtr<ID3DBlob> vs, ps;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs)) return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/DeferredLightingShader/DeferredLighting_PS.hlsl", "main", "ps_5_1", ps)) return false;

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

	return CreateCachedGraphicsPipelineState(dev, pso, m_pso);
}

bool DeferredLightingFullscreenPass::ReloadPipelines()
{
	// EnsureReady が次の描画で作り直す。
	m_pso.Reset();
	m_rootSig.Reset();
	return true;
}
