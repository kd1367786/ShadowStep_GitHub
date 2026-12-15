#include "Pch.h"
#include "GtaoShader.h"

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
			OutputDebugStringW((L"[GTAO] Shader compile failed: " + path + L"\n").c_str());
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

bool GtaoShader::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("GTAO", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	if (!CreateRootSignature(device)) return false;
	if (!CreatePipelineState(device)) return false;
	if (!m_cb.Init(device, Dx12Device::GetFrameCount())) return false;
	return true;
}

void GtaoShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_psoComposite.Reset();
	m_psoRaw.Reset();
	m_psoLegacy.Reset();
	m_rootSig.Reset();
}

bool GtaoShader::CreateRootSignature(ID3D12Device* device)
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

bool GtaoShader::CreatePipelineState(ID3D12Device* device)
{
	if (!CreateFullscreenPso(device, m_rootSig.Get(), L"EngineCore/Scr/Framework/Shader/GTAOShader/GTAO_Raw_PS.hlsl", m_psoRaw))
		return false;
	if (!CreateFullscreenPso(device, m_rootSig.Get(), L"EngineCore/Scr/Framework/Shader/GTAOShader/GTAO_Composite_PS.hlsl", m_psoComposite))
		return false;

	CreateFullscreenPso(device, m_rootSig.Get(), L"EngineCore/Scr/Framework/Shader/GTAOShader/GTAO_PS.hlsl", m_psoLegacy);
	return true;
}

bool GtaoShader::DrawInternal(
	ID3D12GraphicsCommandList* cmd,
	ID3D12PipelineState* pso,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthOrAoSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE normalOrFallbackSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE materialOrFallbackSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	bool hasNormalBuffer,
	bool hasMaterialBuffer)
{
	if (!cmd || !sceneColorTex || !pso) return false;
	if (!m_rootSig) return false;
	if (outputRtv.ptr == 0 || depthOrAoSrvGpu.ptr == 0) return false;
	if (renderW == 0 || renderH == 0) return false;

	D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0) return false;

	if (normalOrFallbackSrvGpu.ptr == 0) normalOrFallbackSrvGpu = depthOrAoSrvGpu;
	if (materialOrFallbackSrvGpu.ptr == 0) materialOrFallbackSrvGpu = depthOrAoSrvGpu;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	GtaoCB cb{};
	cb.InvProjection = invProjection;
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	cb.Params0 = DirectX::XMFLOAT4(
		std::clamp(settings.radius, 0.05f, 3.0f),
		std::clamp(settings.strength, 0.0f, 8.0f),
		std::clamp(settings.power, 0.25f, 3.0f),
		std::clamp(settings.bias, 0.0f, 0.30f));
	cb.Params1 = DirectX::XMFLOAT4(
		std::clamp(settings.thickness, 0.05f, 1.50f),
		static_cast<float>(std::clamp(settings.directionCount, 2, 8)),
		static_cast<float>(std::clamp(settings.stepCount, 1, 4)),
		static_cast<float>(std::clamp(settings.debugMode, 0, 2)));
	cb.Params2 = DirectX::XMFLOAT4(
		hasNormalBuffer ? 1.0f : 0.0f,
		hasMaterialBuffer ? 1.0f : 0.0f,
		0.0f,
		0.0f);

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
	cmd->SetGraphicsRootDescriptorTable(2, depthOrAoSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(3, normalOrFallbackSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(4, materialOrFallbackSrvGpu);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool GtaoShader::DrawRaw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu)
{
	if (!IsReady()) return false;
	const bool hasNormal = normalRoughnessSrvGpu.ptr != 0;
	const bool hasMaterial = materialSrvGpu.ptr != 0;
	return DrawInternal(cmd, m_psoRaw.Get(), sceneColorTex, depthSrvGpu, normalRoughnessSrvGpu, materialSrvGpu,
		outputRtv, invProjection, renderW, renderH, settings, hasNormal, hasMaterial);
}

bool GtaoShader::DrawComposite(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	const Texture* aoTex,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings)
{
	if (!IsReady() || !aoTex) return false;
	D3D12_GPU_DESCRIPTOR_HANDLE aoSrv = aoTex->GetSrvGpuHandle();
	if (aoSrv.ptr == 0) return false;
	return DrawInternal(cmd, m_psoComposite.Get(), sceneColorTex, aoSrv, aoSrv, aoSrv,
		outputRtv, invProjection, renderW, renderH, settings, false, false);
}

bool GtaoShader::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrvGpu)
{
	if (!IsLegacyReady()) return false;
	const bool hasNormal = normalRoughnessSrvGpu.ptr != 0;
	const bool hasMaterial = materialSrvGpu.ptr != 0;
	return DrawInternal(cmd, m_psoLegacy.Get(), sceneColorTex, depthSrvGpu, normalRoughnessSrvGpu, materialSrvGpu,
		outputRtv, invProjection, renderW, renderH, settings, hasNormal, hasMaterial);
}

bool GtaoShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	// 起動時に初期化できていなかった（シェーダーエラー等）なら、全体を初期化し直す機会にする。
	if (!(IsReady())) return Init(device);
	return CreatePipelineState(device);
}
