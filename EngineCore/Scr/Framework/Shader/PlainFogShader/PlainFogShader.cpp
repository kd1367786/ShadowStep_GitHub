#include "Pch.h"
#include "PlainFogShader.h"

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
			for (int i = 0; i < 6 && !p.empty(); ++i)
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
			OutputDebugStringW((L"[PlainFog] Shader compile failed: " + path + L"\n").c_str());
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

bool PlainFogShader::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("PlainFog", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	if (!CreateRootSignature(device)) return false;
	if (!CreatePipelineState(device)) return false;
	if (!m_cb.Init(device, Dx12Device::GetFrameCount())) return false;
	return true;
}

void PlainFogShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_pso.Reset();
	m_rootSig.Reset();
}

bool PlainFogShader::CreateRootSignature(ID3D12Device* device)
{
	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL)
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

bool PlainFogShader::CreatePipelineState(ID3D12Device* device)
{
	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> ps;

	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs))
		return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PlainFogShader/PlainFog_PS.hlsl", "main", "ps_5_1", ps))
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

	return CreateGraphicsPipelineState(device, m_rootSig.Get(), desc, vs.Get(), ps.Get(), m_pso);
}

bool PlainFogShader::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& invView,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings)
{
	if (!cmd || !sceneColorTex) return false;
	if (!IsReady()) return false;
	if (outputRtv.ptr == 0 || depthSrvGpu.ptr == 0) return false;
	if (renderW == 0 || renderH == 0) return false;

	D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	const float startDistance = std::max(settings.startDistance, 0.0f);
	float endDistance = std::max(settings.endDistance, startDistance + 0.01f);

	const bool baseFogEnabled = settings.enable;

	FogCB cb{};
	cb.InvProjection = invProjection;
	cb.InvView = invView;
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	cb.FogColorDensity = DirectX::XMFLOAT4(
		std::clamp(settings.color.x, 0.0f, 1.0f),
		std::clamp(settings.color.y, 0.0f, 1.0f),
		std::clamp(settings.color.z, 0.0f, 1.0f),
		baseFogEnabled ? std::max(settings.density, 0.0f) : 0.0f);
	cb.DistanceParams = DirectX::XMFLOAT4(
		startDistance,
		endDistance,
		baseFogEnabled ? std::clamp(settings.maxOpacity, 0.0f, 1.0f) : 0.0f,
		baseFogEnabled ? std::clamp(settings.skyFogAmount, 0.0f, 1.0f) : 0.0f);
	cb.HeightParams = DirectX::XMFLOAT4(
		(baseFogEnabled && settings.heightFogEnabled) ? 1.0f : 0.0f,
		settings.baseHeight,
		std::max(settings.heightFalloff, 0.0f),
		std::clamp(settings.heightStrength, 0.0f, 1.0f));

	const uint32_t pointFogCount = std::min<uint32_t>(settings.pointFogCount, RuntimePlainFogSettings::kMaxPointFogs);
	cb.PointFogMeta = DirectX::XMFLOAT4(static_cast<float>(pointFogCount), 0.0f, 0.0f, 0.0f);
	for (uint32_t i = 0; i < pointFogCount; ++i)
	{
		const auto fog = RuntimePlainFogSettings::SanitizePointFog(settings.pointFogs[i]);
		cb.PointFogA[i] = DirectX::XMFLOAT4(
			fog.position.x,
			fog.position.y,
			fog.position.z,
			std::max(fog.horizontalRadius, 0.01f));
		cb.PointFogB[i] = DirectX::XMFLOAT4(
			std::clamp(fog.color.x, 0.0f, 1.0f),
			std::clamp(fog.color.y, 0.0f, 1.0f),
			std::clamp(fog.color.z, 0.0f, 1.0f),
			std::max(fog.density, 0.0f));
		const uint32_t shape = std::min<uint32_t>(fog.shape, static_cast<uint32_t>(RuntimePlainFogSettings::PointFogShape::Donut));
		cb.PointFogC[i] = DirectX::XMFLOAT4(
			std::max(fog.innerRadius, 0.0f),
			std::clamp(fog.maxOpacity, 0.0f, 1.0f),
			std::max(fog.verticalRadius, 0.01f),
			fog.enable ? static_cast<float>(shape + 1u) : 0.0f);
	}
	for (uint32_t i = pointFogCount; i < RuntimePlainFogSettings::kMaxPointFogs; ++i)
	{
		cb.PointFogA[i] = DirectX::XMFLOAT4(0, 0, 0, 1);
		cb.PointFogB[i] = DirectX::XMFLOAT4(0, 0, 0, 0);
		cb.PointFogC[i] = DirectX::XMFLOAT4(0, 0, 1, 0);
	}

	m_cb.UpdateFrame(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, renderW, renderH);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, sceneSrv);
	cmd->SetGraphicsRootDescriptorTable(2, depthSrvGpu);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool PlainFogShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	// 起動時に初期化できていなかった（シェーダーエラー等）なら、全体を初期化し直す機会にする。
	if (!(IsReady())) return Init(device);
	return CreatePipelineState(device);
}
