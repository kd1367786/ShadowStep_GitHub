#include "Pch.h"
#include "GroundIndicatorShader.h"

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
			OutputDebugStringW((L"[GroundIndicator] Shader compile failed: " + path + L"\n").c_str());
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

bool GroundIndicatorShader::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("GroundIndicator", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	if (!CreateRootSignature(device)) return false;
	if (!CreatePipelineState(device)) return false;
	if (!m_cb.Init(device, Dx12Device::GetFrameCount())) return false;
	return true;
}

void GroundIndicatorShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_pso.Reset();
	m_rootSig.Reset();
}

bool GroundIndicatorShader::CreateRootSignature(ID3D12Device* device)
{
	// 安全域オーバーレイが描画と同じ影を引くため、
	// シャドウマップと CameraCB / LightCB もここでバインドする。
	// 自前のリソースは DeferredShadowSampling.hlsli とぶつからない番号へ寄せてある。
	RootSignatureBuilder rs;
	rs.AddCBV(1, D3D12_SHADER_VISIBILITY_PIXEL)            // b1: cbGroundIndicator
	  .AddSRVTable(20, 1, D3D12_SHADER_VISIBILITY_PIXEL)   // t20: scene color
	  .AddSRVTable(21, 1, D3D12_SHADER_VISIBILITY_PIXEL)   // t21: scene depth
	  .AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)            // b0: CameraCB
	  .AddCBV(2, D3D12_SHADER_VISIBILITY_PIXEL)            // b2: LightCB
	  .AddSRVTable(5, 1, D3D12_SHADER_VISIBILITY_PIXEL)    // t5: gShadowMap
	  .AddSRVTable(10, 1, D3D12_SHADER_VISIBILITY_PIXEL)   // t10: gPointShadowMap
	  .AddStaticSampler(10,
		  D3D12_FILTER_MIN_MAG_MIP_LINEAR,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddStaticSampler(11,
		  D3D12_FILTER_MIN_MAG_MIP_POINT,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_SHADER_VISIBILITY_PIXEL)
	  // s2: 描画側 DeferredLightingFullscreenPass と同じ比較サンプラ。
	  // ここがずれると同じシャドウマップでも境界の位置が変わってしまう。
	  .AddStaticSampler(2,
		  D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT,
		  D3D12_TEXTURE_ADDRESS_MODE_BORDER,
		  D3D12_TEXTURE_ADDRESS_MODE_BORDER,
		  D3D12_TEXTURE_ADDRESS_MODE_BORDER,
		  D3D12_SHADER_VISIBILITY_PIXEL,
		  0,
		  1,
		  D3D12_COMPARISON_FUNC_LESS_EQUAL);

	return rs.Build(device, m_rootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
}

bool GroundIndicatorShader::CreatePipelineState(ID3D12Device* device)
{
	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> ps;

	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs))
		return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/GroundIndicatorShader/GroundIndicator_PS.hlsl", "main", "ps_5_1", ps))
		return false;

	GraphicsPipelineDesc desc{};
	desc.inputElements = nullptr;
	desc.inputElementCount = 0;
	desc.numRenderTargets = 1;
	desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.depthMode = DepthMode::ZDisable;
	desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	// シーンカラーを読んで合成済みの色を書き出すため、ブレンドは不要。
	desc.blendMode = BlendMode::Opaque;
	desc.cullMode = D3D12_CULL_MODE_NONE;

	return CreateGraphicsPipelineState(device, m_rootSig.Get(), desc, vs.Get(), ps.Get(), m_pso);
}

bool GroundIndicatorShader::Draw(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& invView,
	uint32_t renderW,
	uint32_t renderH,
	const RuntimeGroundIndicators::Indicator* indicators,
	uint32_t count,
	D3D12_GPU_DESCRIPTOR_HANDLE shadowMapSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE pointShadowMapSrv,
	D3D12_GPU_VIRTUAL_ADDRESS cameraCbAddress,
	D3D12_GPU_VIRTUAL_ADDRESS lightCbAddress)
{
	if (!cmd || !sceneColorTex || !indicators) return false;
	if (!IsReady()) return false;
	if (outputRtv.ptr == 0 || depthSrvGpu.ptr == 0) return false;
	if (renderW == 0 || renderH == 0) return false;
	// 影を引くための入力が揃っていないフレームは描かない。
	// SafeShadow が混ざっていた場合に未定義のリソースを読まないようにするため。
	if (shadowMapSrv.ptr == 0 || pointShadowMapSrv.ptr == 0) return false;
	if (cameraCbAddress == 0 || lightCbAddress == 0) return false;

	const uint32_t drawCount = (std::min)(count, kMaxIndicators);
	if (drawCount == 0) return false;

	const D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	IndicatorCB cb{};
	cb.InvProjection = invProjection;
	cb.InvView = invView;
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	cb.Meta = DirectX::XMFLOAT4(static_cast<float>(drawCount), 0.0f, 0.0f, 0.0f);

	for (uint32_t i = 0; i < drawCount; ++i)
	{
		const auto ind = RuntimeGroundIndicators::Sanitize(indicators[i]);

		cb.OriginRange[i] = DirectX::XMFLOAT4(ind.origin.x, ind.origin.y, ind.origin.z, ind.range);
		cb.Shape[i] = DirectX::XMFLOAT4(
			ind.forwardYawRadians,
			DirectX::XMConvertToRadians(ind.arcDegrees) * 0.5f,
			ind.innerRadius,
			static_cast<float>(static_cast<uint32_t>(ind.kind)));
		cb.BaseColor[i] = ind.baseColor;
		cb.AccentColor[i] = ind.accentColor;
		cb.EdgeColor[i] = ind.edgeColor;
		cb.Anim[i] = DirectX::XMFLOAT4(
			ind.progress01,
			ind.time,
			ind.alert,
			ind.occlusionValid ? 1.0f : 0.0f);
		cb.Fade[i] = DirectX::XMFLOAT4(
			ind.farAlphaRatio,
			ind.fadeCurve,
			ind.scanStrength,
			ind.rimStrength);
		cb.Line[i] = DirectX::XMFLOAT4(
			ind.ringThickness,
			ind.edgeThickness,
			ind.verticalFalloff,
			0.0f);

		for (uint32_t v = 0; v < kOcclusionVec4s; ++v)
		{
			const uint32_t base = v * 4u;
			cb.Occlusion[i * kOcclusionVec4s + v] = DirectX::XMFLOAT4(
				ind.occlusionDistances[base + 0u],
				ind.occlusionDistances[base + 1u],
				ind.occlusionDistances[base + 2u],
				ind.occlusionDistances[base + 3u]);
		}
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

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(fi));  // b1
	cmd->SetGraphicsRootDescriptorTable(1, sceneSrv);                        // t20
	cmd->SetGraphicsRootDescriptorTable(2, depthSrvGpu);                     // t21
	cmd->SetGraphicsRootConstantBufferView(3, cameraCbAddress);              // b0
	cmd->SetGraphicsRootConstantBufferView(4, lightCbAddress);               // b2
	cmd->SetGraphicsRootDescriptorTable(5, shadowMapSrv);                    // t5
	cmd->SetGraphicsRootDescriptorTable(6, pointShadowMapSrv);               // t10

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool GroundIndicatorShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	// 起動時に初期化できていなかった（シェーダーエラー等）なら、全体を初期化し直す機会にする。
	if (!(IsReady())) return Init(device);
	return CreatePipelineState(device);
}
