#include "Pch.h"
#include "TemporalAccumulationShader.h"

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
				return candidate.wstring();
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
			OutputDebugStringW((L"[TemporalAccumulation] Shader compile failed: " + path + L"\n").c_str());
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
}

bool TemporalAccumulationShader::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("TemporalAccumulation", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	if (!CreateAccumRootSignature(device)) return false;
	if (!CreateDepthRootSignature(device)) return false;
	if (!CreateAccumPipelineState(device)) return false;
	if (!CreateDepthPipelineState(device)) return false;

	if (!m_accumCB.Init(device, Dx12Device::GetFrameCount())) return false;
	if (!m_depthCB.Init(device, Dx12Device::GetFrameCount())) return false;
	return true;
}

void TemporalAccumulationShader::Term()
{
	m_shaderReload.Reset();
	m_depthCB.Term();
	m_accumCB.Term();
	m_depthPso.Reset();
	m_depthRootSig.Reset();
	m_accumPso.Reset();
	m_accumRootSig.Reset();
}

bool TemporalAccumulationShader::CreateAccumRootSignature(ID3D12Device* device)
{
	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)            // b0
	  .AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(2, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(3, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(4, 1, D3D12_SHADER_VISIBILITY_PIXEL)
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

	return rs.Build(device, m_accumRootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
}

bool TemporalAccumulationShader::CreateDepthRootSignature(ID3D12Device* device)
{
	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)            // b0
	  .AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddStaticSampler(0,
		  D3D12_FILTER_MIN_MAG_MIP_POINT,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_SHADER_VISIBILITY_PIXEL);

	return rs.Build(device, m_depthRootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
}

bool TemporalAccumulationShader::CreateAccumPipelineState(ID3D12Device* device)
{
	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> ps;

	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs)) return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/TemporalAccumulationShader/TemporalAccumulation_PS.hlsl", "main", "ps_5_1", ps)) return false;

	GraphicsPipelineDesc desc{};
	desc.inputElements = nullptr;
	desc.inputElementCount = 0;
	desc.numRenderTargets = 1;
	desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.depthMode = DepthMode::ZDisable;
	desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	desc.blendMode = BlendMode::Opaque;
	desc.cullMode = D3D12_CULL_MODE_NONE;

	return CreateGraphicsPipelineState(device, m_accumRootSig.Get(), desc, vs.Get(), ps.Get(), m_accumPso);
}

bool TemporalAccumulationShader::CreateDepthPipelineState(ID3D12Device* device)
{
	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> ps;

	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs)) return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/TemporalAccumulationShader/TemporalDepthCopy_PS.hlsl", "main", "ps_5_1", ps)) return false;

	GraphicsPipelineDesc desc{};
	desc.inputElements = nullptr;
	desc.inputElementCount = 0;
	desc.numRenderTargets = 1;
	desc.rtvFormat = DXGI_FORMAT_R32_FLOAT;
	desc.depthMode = DepthMode::ZDisable;
	desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	desc.blendMode = BlendMode::Opaque;
	desc.cullMode = D3D12_CULL_MODE_NONE;

	return CreateGraphicsPipelineState(device, m_depthRootSig.Get(), desc, vs.Get(), ps.Get(), m_depthPso);
}

bool TemporalAccumulationShader::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* currentColorTex,
	const Texture* historyColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE currentDepthSrvGpu,
	const Texture* previousDepthTex,
	const Texture* motionVectorsTex,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	bool resetHistory)
{
	if (!cmd || !currentColorTex || !historyColorTex || !previousDepthTex || !motionVectorsTex) return false;
	if (!m_accumRootSig || !m_accumPso) return false;
	if (outputRtv.ptr == 0 || currentDepthSrvGpu.ptr == 0) return false;
	if (renderW == 0 || renderH == 0) return false;

	D3D12_GPU_DESCRIPTOR_HANDLE currentSrv = currentColorTex->GetSrvGpuHandle();
	D3D12_GPU_DESCRIPTOR_HANDLE historySrv = historyColorTex->GetSrvGpuHandle();
	D3D12_GPU_DESCRIPTOR_HANDLE prevDepthSrv = previousDepthTex->GetSrvGpuHandle();
	D3D12_GPU_DESCRIPTOR_HANDLE motionSrv = motionVectorsTex->GetSrvGpuHandle();
	if (currentSrv.ptr == 0 || historySrv.ptr == 0 || prevDepthSrv.ptr == 0 || motionSrv.ptr == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	AccumCB cb{};
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	cb.Params0 = DirectX::XMFLOAT4(
		std::clamp(settings.historyWeight, 0.0f, 0.97f),
		std::clamp(settings.depthReject, 0.00001f, 0.10f),
		std::clamp(settings.clampStrength, 0.0f, 1.0f),
		std::clamp(settings.clampMargin, 0.0f, 2.0f));
	cb.Params1 = DirectX::XMFLOAT4(
		std::clamp(settings.motionReject, 1.0f, 4096.0f),
		std::clamp(settings.reactiveFactor, 0.0f, 2.0f),
		resetHistory ? 1.0f : 0.0f,
		static_cast<float>(std::clamp(settings.debugMode, 0, 4)));

	m_accumCB.UpdateFrame(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_accumRootSig.Get());
	cmd->SetPipelineState(m_accumPso.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, renderW, renderH);

	cmd->SetGraphicsRootConstantBufferView(0, m_accumCB.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, currentSrv);
	cmd->SetGraphicsRootDescriptorTable(2, historySrv);
	cmd->SetGraphicsRootDescriptorTable(3, currentDepthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(4, prevDepthSrv);
	cmd->SetGraphicsRootDescriptorTable(5, motionSrv);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool TemporalAccumulationShader::CopyDepth(
	ID3D12GraphicsCommandList* cmd,
	D3D12_GPU_DESCRIPTOR_HANDLE currentDepthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	uint32_t renderW,
	uint32_t renderH)
{
	if (!cmd || !m_depthRootSig || !m_depthPso) return false;
	if (outputRtv.ptr == 0 || currentDepthSrvGpu.ptr == 0) return false;
	if (renderW == 0 || renderH == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();
	DepthCopyCB cb{};
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	m_depthCB.UpdateFrame(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_depthRootSig.Get());
	cmd->SetPipelineState(m_depthPso.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, renderW, renderH);

	cmd->SetGraphicsRootConstantBufferView(0, m_depthCB.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, currentDepthSrvGpu);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool TemporalAccumulationShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	if (!m_accumRootSig || !m_depthRootSig || !m_accumPso || !m_depthPso) return Init(device);
	return CreateAccumPipelineState(device) && CreateDepthPipelineState(device);
}
