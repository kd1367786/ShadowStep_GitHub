#include "Pch.h"
#include "EffectCompositeShader.h"

#pragma comment(lib, "d3dcompiler.lib")

extern DescriptorAllocator gSrvAllocator;

using Microsoft::WRL::ComPtr;

namespace
{
	std::filesystem::path GetExeDir()
	{
		wchar_t path[MAX_PATH] = {};
		const DWORD n = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
		if (n == 0) return {};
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

		auto addParents = [&roots](std::filesystem::path path)
			{
				constexpr int kMaxParentSearchDepth = 8;
				for (int i = 0; i < kMaxParentSearchDepth && !path.empty(); ++i)
				{
					roots.push_back(path);
					const auto parent = path.parent_path();
					if (parent == path) break;
					path = parent;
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

	bool CompileShaderFromFile(
		const std::wstring& relativePath,
		const char* entry,
		const char* target,
		ComPtr<ID3DBlob>& out)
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
			OutputDebugStringW((L"[EffectComposite] Shader compile failed: " + path + L"\n").c_str());
			if (errors)
			{
				OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			}
			return false;
		}
		return true;
	}

	void SetFullscreenViewport(ID3D12GraphicsCommandList* cmd, uint32_t width, uint32_t height)
	{
		D3D12_VIEWPORT viewport{};
		viewport.TopLeftX = 0.0f;
		viewport.TopLeftY = 0.0f;
		viewport.Width = static_cast<float>(width);
		viewport.Height = static_cast<float>(height);
		viewport.MinDepth = 0.0f;
		viewport.MaxDepth = 1.0f;

		D3D12_RECT scissor{};
		scissor.left = 0;
		scissor.top = 0;
		scissor.right = static_cast<LONG>(width);
		scissor.bottom = static_cast<LONG>(height);

		cmd->RSSetViewports(1, &viewport);
		cmd->RSSetScissorRects(1, &scissor);
	}
}

bool EffectCompositeShader::Init(ID3D12Device* device, DXGI_FORMAT renderTargetFormat)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("EffectComposite", [this]() { return ReloadPipelines(); });
	if (!device || renderTargetFormat == DXGI_FORMAT_UNKNOWN) return false;
	m_renderTargetFormat = renderTargetFormat;

	if (!CreateRootSignature(device)) return false;
	if (!CreatePipelineState(device, renderTargetFormat)) return false;

	m_cbReady = m_cb.Init(device, Dx12Device::GetFrameCount());
	return m_cbReady;
}

void EffectCompositeShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_cbReady = false;
	m_pso.Reset();
	m_rootSig.Reset();
}

bool EffectCompositeShader::CreateRootSignature(ID3D12Device* device)
{
	RootSignatureBuilder rootSignature;
	rootSignature
		.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddStaticSampler(
			0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL);

	return rootSignature.Build(
		device,
		m_rootSig,
		D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
}

bool EffectCompositeShader::CreatePipelineState(ID3D12Device* device, DXGI_FORMAT renderTargetFormat)
{
	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> ps;

	if (!CompileShaderFromFile(
		L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl",
		"main",
		"vs_5_1",
		vs))
	{
		return false;
	}

	if (!CompileShaderFromFile(
		L"EngineCore/Scr/Framework/Shader/EffectCompositeShader/EffectComposite_PS.hlsl",
		"main",
		"ps_5_1",
		ps))
	{
		return false;
	}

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

	// EffectRTは透明黒へ描画されるためRGBは実質premultiplied colorになる。
	// ONE / INV_SRC_ALPHAでsceneRTへ戻し、alphaを二重に掛けない。
	auto& blend = pso.BlendState.RenderTarget[0];
	pso.BlendState.AlphaToCoverageEnable = FALSE;
	pso.BlendState.IndependentBlendEnable = FALSE;
	blend.BlendEnable = TRUE;
	blend.LogicOpEnable = FALSE;
	blend.SrcBlend = D3D12_BLEND_ONE;
	blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
	blend.BlendOp = D3D12_BLEND_OP_ADD;
	blend.SrcBlendAlpha = D3D12_BLEND_ONE;
	blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
	blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
	blend.LogicOp = D3D12_LOGIC_OP_NOOP;
	blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

	pso.DepthStencilState.DepthEnable = FALSE;
	pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
	pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	pso.DepthStencilState.StencilEnable = FALSE;

	pso.SampleMask = UINT_MAX;
	pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pso.NumRenderTargets = 1;
	pso.RTVFormats[0] = renderTargetFormat;
	pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
	pso.SampleDesc.Count = 1;
	pso.SampleDesc.Quality = 0;

	return CreateCachedGraphicsPipelineState(device, pso, m_pso);
}

bool EffectCompositeShader::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* effectTexture,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	uint32_t width,
	uint32_t height,
	const Settings& settings)
{
	if (!cmd || !effectTexture || !IsReady()) return false;
	if (outputRtv.ptr == 0 || width == 0 || height == 0) return false;

	const D3D12_GPU_DESCRIPTOR_HANDLE effectSrv = effectTexture->GetSrvGpuHandle();
	if (effectSrv.ptr == 0) return false;

	const uint32_t frameIndex = Dx12Device::Instance().GetFrameIndex();

	EffectCompositeCB cb{};
	cb.params = DirectX::XMFLOAT4(
		static_cast<float>((std::clamp)(settings.mode, 0, 5)),
		(std::clamp)(std::isfinite(settings.strength) ? settings.strength : 1.0f, 0.0f, 1.0f),
		std::isfinite(settings.param0) ? settings.param0 : 3.0f,
		std::isfinite(settings.param1) ? settings.param1 : 1.0f);
	cb.effectColor = DirectX::XMFLOAT4(
		(std::clamp)(std::isfinite(settings.color.x) ? settings.color.x : 1.0f, 0.0f, 1.0f),
		(std::clamp)(std::isfinite(settings.color.y) ? settings.color.y : 1.0f, 0.0f, 1.0f),
		(std::clamp)(std::isfinite(settings.color.z) ? settings.color.z : 1.0f, 0.0f, 1.0f),
		(std::clamp)(std::isfinite(settings.color.w) ? settings.color.w : 1.0f, 0.0f, 1.0f));
	m_cb.UpdateFrame(cb, frameIndex);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, width, height);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(frameIndex));
	cmd->SetGraphicsRootDescriptorTable(1, effectSrv);
	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool EffectCompositeShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	if (m_renderTargetFormat == DXGI_FORMAT_UNKNOWN) return true; // まだ Init されていない
	if (!m_rootSig || !m_pso) return Init(device, m_renderTargetFormat);
	return CreatePipelineState(device, m_renderTargetFormat);
}
