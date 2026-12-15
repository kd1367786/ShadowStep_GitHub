#include "Pch.h"
#include "SsgiShader.h"

#pragma comment(lib, "d3dcompiler.lib")

extern DescriptorAllocator gSrvAllocator;

using Microsoft::WRL::ComPtr;

namespace
{
	static std::filesystem::path GetExeDir()
	{
		wchar_t path[MAX_PATH] = {};
		const DWORD n = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
		if (n == 0) return {};
		return std::filesystem::path(std::wstring(path, path + n)).parent_path();
	}

	static std::wstring ResolveShaderPath(const std::wstring& relative)
	{
		std::error_code ec;
		std::vector<std::filesystem::path> roots;

		const auto cwd = std::filesystem::current_path(ec);
		if (!cwd.empty()) roots.push_back(cwd);

		const auto exeDir = GetExeDir();
		if (!exeDir.empty()) roots.push_back(exeDir);

		auto addParents = [&](std::filesystem::path p)
		{
			for (int i = 0; i < 8 && !p.empty(); ++i)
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

	static bool CompileShaderFromFile(const std::wstring& relativePath, const char* entry, const char* target, ComPtr<ID3DBlob>& out)
	{
		const std::wstring path = ResolveShaderPath(relativePath);

		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

		ComPtr<ID3DBlob> errors;
		HRESULT hr = CachedD3DCompileFromFile(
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
			OutputDebugStringW((L"[SSGI] Shader compile failed: " + path + L"\n").c_str());
			if (errors) OutputDebugStringA((const char*)errors->GetBufferPointer());
			return false;
		}
		return true;
	}

	static void SetFullscreenViewport(ID3D12GraphicsCommandList* cmd, uint32_t w, uint32_t h)
	{
		D3D12_VIEWPORT vp{};
		vp.TopLeftX = 0.0f;
		vp.TopLeftY = 0.0f;
		vp.Width = static_cast<float>(w);
		vp.Height = static_cast<float>(h);
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;

		D3D12_RECT sc{};
		sc.left = 0;
		sc.top = 0;
		sc.right = static_cast<LONG>(w);
		sc.bottom = static_cast<LONG>(h);

		cmd->RSSetViewports(1, &vp);
		cmd->RSSetScissorRects(1, &sc);
	}

	static bool CreateFullscreenPso(
		ID3D12Device* device,
		ID3D12RootSignature* rootSig,
		const std::wstring& psPath,
		ComPtr<ID3D12PipelineState>& outPso)
	{
		ComPtr<ID3DBlob> vs;
		ComPtr<ID3DBlob> ps;

		if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs))
			return false;
		if (!CompileShaderFromFile(psPath, "main", "ps_5_1", ps))
			return false;

		GraphicsPipelineDesc desc{};
		desc.inputElements = nullptr;
		desc.inputElementCount = 0;
		desc.numRenderTargets = 1;
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.depthMode = DepthMode::ZDisable;
		desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		desc.blendMode = BlendMode::Opaque;
		desc.cullMode = D3D12_CULL_MODE_NONE;

		return CreateGraphicsPipelineState(device, rootSig, desc, vs.Get(), ps.Get(), outPso);
	}
}

bool SsgiShader::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("SSGI", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	if (!CreateRootSignature(device)) return false;
	if (!CreatePipelineState(device)) return false;
	if (!m_cb.Init(device, Dx12Device::GetFrameCount())) return false;
	return true;
}

void SsgiShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_psoComposite.Reset();
	m_psoRaw.Reset();
	m_psoLegacy.Reset();
	m_rootSig.Reset();
}

bool SsgiShader::CreateRootSignature(ID3D12Device* device)
{
	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)            // b0
	  .AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(2, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(3, 1, D3D12_SHADER_VISIBILITY_PIXEL)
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

	return rs.Build(device, m_rootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
}

bool SsgiShader::CreatePipelineState(ID3D12Device* device)
{
	if (!CreateFullscreenPso(device, m_rootSig.Get(), L"EngineCore/Scr/Framework/Shader/SSGIShader/SSGI_Raw_PS.hlsl", m_psoRaw))
		return false;
	if (!CreateFullscreenPso(device, m_rootSig.Get(), L"EngineCore/Scr/Framework/Shader/SSGIShader/SSGI_Composite_PS.hlsl", m_psoComposite))
		return false;

	CreateFullscreenPso(device, m_rootSig.Get(), L"EngineCore/Scr/Framework/Shader/SSGIShader/SSGI_PS.hlsl", m_psoLegacy);
	return true;
}

bool SsgiShader::DrawInternal(
	ID3D12GraphicsCommandList* cmd,
	ID3D12PipelineState* pso,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE extraSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& projection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	bool legacyParams3)
{
	if (!cmd || !sceneColorTex || !pso) return false;
	if (!m_rootSig) return false;
	if (outputRtv.ptr == 0 || depthSrvGpu.ptr == 0) return false;
	if (renderW == 0 || renderH == 0) return false;

	D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0) return false;

	if (extraSrvGpu.ptr == 0) extraSrvGpu = depthSrvGpu;
	if (materialSrvGpu.ptr == 0) materialSrvGpu = depthSrvGpu;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	SsgiCB cb{};
	cb.InvProjection = invProjection;
	cb.Projection = projection;
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	cb.Params0 = DirectX::XMFLOAT4(
		std::clamp(settings.radius, 0.10f, 8.0f),
		std::clamp(settings.intensity, 0.0f, 2.0f),
		std::clamp(settings.saturation, 0.0f, 2.0f),
		std::clamp(settings.maxBounce, 0.25f, 12.0f));
	cb.Params1 = DirectX::XMFLOAT4(
		std::clamp(settings.thickness, 0.05f, 4.0f),
		static_cast<float>(std::clamp(settings.directionCount, 4, 12)),
		static_cast<float>(std::clamp(settings.stepCount, 2, 8)),
		static_cast<float>(std::clamp(settings.debugMode, 0, 3)));
	cb.Params2 = DirectX::XMFLOAT4(
		std::clamp(settings.normalBias, 0.0f, 0.35f),
		std::clamp(settings.minRadiusPx, 1.0f, 24.0f),
		std::clamp(settings.maxRadiusPx, 8.0f, 128.0f),
		std::max(settings.fadeDistance, 1.0f));

	if (legacyParams3)
	{
		cb.Params3 = DirectX::XMFLOAT4(
			extraSrvGpu.ptr != 0 ? 1.0f : 0.0f,
			materialSrvGpu.ptr != 0 ? 1.0f : 0.0f,
			0.34f,
			24.0f);
	}
	else
	{
		cb.Params3 = DirectX::XMFLOAT4(1.05f, 1.18f, 0.34f, 0.0f);
	}

	m_cb.UpdateFrame(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(pso);
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, renderW, renderH);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, sceneSrv);
	cmd->SetGraphicsRootDescriptorTable(2, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(3, extraSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(4, materialSrvGpu);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool SsgiShader::DrawRaw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& projection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu)
{
	if (!IsReady()) return false;
	return DrawInternal(cmd, m_psoRaw.Get(), sceneColorTex, depthSrvGpu, normalRoughnessSrvGpu, materialSrvGpu,
		outputRtv, invProjection, projection, renderW, renderH, settings, false);
}

bool SsgiShader::DrawComposite(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	const Texture* rawGiTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& projection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings)
{
	if (!IsReady() || !rawGiTex) return false;
	D3D12_GPU_DESCRIPTOR_HANDLE rawSrv = rawGiTex->GetSrvGpuHandle();
	if (rawSrv.ptr == 0) return false;
	return DrawInternal(cmd, m_psoComposite.Get(), sceneColorTex, depthSrvGpu, rawSrv, rawSrv,
		outputRtv, invProjection, projection, renderW, renderH, settings, false);
}

bool SsgiShader::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& projection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu)
{
	if (!IsLegacyReady()) return false;
	return DrawInternal(cmd, m_psoLegacy.Get(), sceneColorTex, depthSrvGpu, normalRoughnessSrvGpu, materialSrvGpu,
		outputRtv, invProjection, projection, renderW, renderH, settings, true);
}

bool SsgiShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	// 起動時に初期化できていなかった（シェーダーエラー等）なら、全体を初期化し直す機会にする。
	if (!(IsReady())) return Init(device);
	return CreatePipelineState(device);
}
