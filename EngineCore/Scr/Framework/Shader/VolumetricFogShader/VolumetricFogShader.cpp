#include "Pch.h"
#include "VolumetricFogShader.h"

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
			OutputDebugStringW((L"[VolumetricFog] Shader compile failed: " + path + L"\n").c_str());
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

bool VolumetricFogShader::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("VolumetricFog", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	if (!CreateRootSignature(device)) return false;
	if (!CreatePipelineState(device)) return false;
	if (!m_cb.Init(device, Dx12Device::GetFrameCount())) return false;
	if (!m_glareCb.Init(device, Dx12Device::GetFrameCount())) return false;
	return true;
}

void VolumetricFogShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_glareCb.Term();
	m_psoSunGlare.Reset();
	m_psoIntegrate.Reset();
	m_psoComposite.Reset();
	m_rootSig.Reset();
}

bool VolumetricFogShader::CreateRootSignature(ID3D12Device* device)
{
	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)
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
		  D3D12_SHADER_VISIBILITY_PIXEL)
	  .AddStaticSampler(2,
		  D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		  D3D12_SHADER_VISIBILITY_PIXEL,
		  0,
		  1,
		  D3D12_COMPARISON_FUNC_LESS_EQUAL);

	return rs.Build(device, m_rootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
}

bool VolumetricFogShader::CreatePipelineState(ID3D12Device* device)
{
	ComPtr<ID3DBlob> vs;
	ComPtr<ID3DBlob> psIntegrate;
	ComPtr<ID3DBlob> psComposite;

	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs))
		return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/VolumetricFogShader/VolumetricFog_PS.hlsl", "mainIntegrate", "ps_5_1", psIntegrate))
		return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/VolumetricFogShader/VolumetricFog_PS.hlsl", "mainComposite", "ps_5_1", psComposite))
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

	if (!CreateGraphicsPipelineState(device, m_rootSig.Get(), desc, vs.Get(), psIntegrate.Get(), m_psoIntegrate))
		return false;
	if (!CreateGraphicsPipelineState(device, m_rootSig.Get(), desc, vs.Get(), psComposite.Get(), m_psoComposite))
		return false;

	// 太陽のグレアは加算でシーンへ足す。失敗してもフォグ本体は使えるようにする。
	ComPtr<ID3DBlob> psGlare;
	m_psoSunGlare.Reset();
	if (CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/VolumetricFogShader/SunGlare_PS.hlsl", "main", "ps_5_1", psGlare))
	{
		GraphicsPipelineDesc glareDesc = desc;
		glareDesc.blendMode = BlendMode::Additive;
		if (!CreateGraphicsPipelineState(device, m_rootSig.Get(), glareDesc, vs.Get(), psGlare.Get(), m_psoSunGlare))
			m_psoSunGlare.Reset();
	}
	return true;
}

bool VolumetricFogShader::DrawIntegrate(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_GPU_DESCRIPTOR_HANDLE shadowSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& invProjection,
	const DirectX::XMFLOAT4X4& invView,
	const DirectX::XMFLOAT3& cameraPos,
	const DirectX::XMFLOAT3& lightDirWS,
	const DirectX::XMFLOAT3& lightColor,
	const DirectX::XMFLOAT3& ambientColor,
	const DirectX::XMFLOAT4X4 lightViewProj[4],
	const DirectX::XMFLOAT4& cascadeSplits,
	const DirectX::XMFLOAT2& shadowMapSize,
	float shadowBias,
	float shadowDistance,
	float cascadeFade,
	uint32_t sourceW,
	uint32_t sourceH,
	uint32_t renderW,
	uint32_t renderH,
	const Settings& settings,
	const LocalLight* localLights,
	int localLightCount,
	float timeSeconds,
	const DirectX::XMFLOAT2& windDir)
{
	if (!cmd || !sceneColorTex) return false;
	if (!IsReady()) return false;
	if (outputRtv.ptr == 0 || depthSrvGpu.ptr == 0) return false;
	if (sourceW == 0 || sourceH == 0 || renderW == 0 || renderH == 0) return false;

	const D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	FogCB cb{};
	cb.InvProjection = invProjection;
	cb.InvView = invView;
	for (int i = 0; i < 4; ++i)
		cb.LightViewProj[i] = lightViewProj[i];
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(sourceW),
		static_cast<float>(sourceH),
		1.0f / static_cast<float>(sourceW),
		1.0f / static_cast<float>(sourceH));
	cb.RenderSize = DirectX::XMFLOAT4(
		static_cast<float>(renderW),
		static_cast<float>(renderH),
		1.0f / static_cast<float>(renderW),
		1.0f / static_cast<float>(renderH));
	cb.CameraPos_Start = DirectX::XMFLOAT4(cameraPos.x, cameraPos.y, cameraPos.z, std::max(settings.startDistance, 0.0f));
	cb.LightDir_MaxDist = DirectX::XMFLOAT4(lightDirWS.x, lightDirWS.y, lightDirWS.z, std::max(settings.maxDistance, 1.0f));
	cb.LightColor_Int = DirectX::XMFLOAT4(lightColor.x, lightColor.y, lightColor.z, std::max(settings.lightIntensity, 0.0f));
	cb.AmbientColor_Int = DirectX::XMFLOAT4(ambientColor.x, ambientColor.y, ambientColor.z, std::max(settings.ambientIntensity, 0.0f));
	cb.FogAlbedo_Dens = DirectX::XMFLOAT4(settings.albedo.x, settings.albedo.y, settings.albedo.z, std::max(settings.density, 0.0f));
	cb.Height_Aniso = DirectX::XMFLOAT4(
		settings.baseHeight,
		std::max(settings.heightFalloff, 0.0f),
		std::clamp(settings.anisotropy, -0.90f, 0.90f),
		static_cast<float>(std::clamp(settings.stepCount, 8, 128)));

	const float fogShadowBias = std::clamp(shadowBias * 0.35f, 0.000015f, 0.00035f);
	cb.ShadowParams0 = DirectX::XMFLOAT4(
		std::clamp(settings.shadowStrength, 0.0f, 1.5f),
		std::max(settings.shadowSoftness, 0.5f),
		fogShadowBias,
		std::max(shadowDistance, 0.0f));
	cb.ShadowParams1 = DirectX::XMFLOAT4(
		shadowMapSize.x,
		shadowMapSize.y,
		std::max(cascadeFade, 0.0f),
		shadowSrvGpu.ptr != 0 ? 1.0f : 0.0f);
	cb.CascadeSplits = cascadeSplits;
	cb.DebugMode = DirectX::XMFLOAT4(
		static_cast<float>(std::clamp(settings.debugMode, 0, 2)),
		std::clamp(settings.lightShaftStrength, 0.0f, 4.0f),
		std::clamp(settings.lightShaftFocus, 1.0f, 80.0f),
		std::clamp(settings.skyFogAmount, 0.0f, 1.0f));

	// 濃淡と風。時間は大きくなると float の精度が落ちるので、模様が一周する長さで折り返す。
	const float wrappedTime = std::isfinite(timeSeconds) ? std::fmod(std::max(timeSeconds, 0.0f), 3600.0f) : 0.0f;
	cb.Noise = DirectX::XMFLOAT4(
		wrappedTime,
		std::clamp(settings.noiseAmount, 0.0f, 1.0f),
		std::clamp(settings.noiseScale, 0.001f, 1.0f),
		std::clamp(settings.windSpeed, 0.0f, 20.0f));
	float wx = windDir.x;
	float wz = windDir.y;
	const float wLen = std::sqrt(wx * wx + wz * wz);
	if (!(wLen > 1.0e-5f)) { wx = 0.94f; wz = 0.33f; }
	else { wx /= wLen; wz /= wLen; }
	cb.Wind_Back = DirectX::XMFLOAT4(wx, wz, std::clamp(settings.backScatter, 0.0f, 0.6f), 0.0f);

	const int lightCount = (localLights && settings.localLightScattering > 0.0f)
		? std::clamp(localLightCount, 0, kMaxLocalLights) : 0;
	cb.LocalLightParams = DirectX::XMFLOAT4(
		static_cast<float>(lightCount),
		std::clamp(settings.localLightScattering, 0.0f, 8.0f),
		0.0f,
		0.0f);
	for (int i = 0; i < lightCount; ++i)
	{
		const LocalLight& l = localLights[i];
		cb.LocalPosRange[i] = DirectX::XMFLOAT4(l.position.x, l.position.y, l.position.z, std::max(l.range, 0.0f));
		cb.LocalRadiance[i] = DirectX::XMFLOAT4(l.radiance.x, l.radiance.y, l.radiance.z, std::max(l.spotFalloff, 0.15f));
		cb.LocalDirOuter[i] = DirectX::XMFLOAT4(l.direction.x, l.direction.y, l.direction.z, l.spotOuterCos);
		cb.LocalSpot[i] = DirectX::XMFLOAT4(l.spotInnerCos, l.isSpot ? 1.0f : 0.0f, 0.0f, 0.0f);
	}

	m_cb.UpdateFrame(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_psoIntegrate.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, renderW, renderH);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, sceneSrv);
	cmd->SetGraphicsRootDescriptorTable(2, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(3, shadowSrvGpu.ptr != 0 ? shadowSrvGpu : depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(4, depthSrvGpu);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool VolumetricFogShader::DrawComposite(
	ID3D12GraphicsCommandList* cmd,
	const Texture* sceneColorTex,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	const Texture* fogRawTex,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	uint32_t outputW,
	uint32_t outputH)
{
	if (!cmd || !sceneColorTex || !fogRawTex) return false;
	if (!IsReady()) return false;
	if (outputRtv.ptr == 0 || depthSrvGpu.ptr == 0 || outputW == 0 || outputH == 0) return false;

	const D3D12_GPU_DESCRIPTOR_HANDLE sceneSrv = sceneColorTex->GetSrvGpuHandle();
	const D3D12_GPU_DESCRIPTOR_HANDLE fogSrv = fogRawTex->GetSrvGpuHandle();
	if (sceneSrv.ptr == 0 || fogSrv.ptr == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_psoComposite.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, outputW, outputH);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, sceneSrv);
	cmd->SetGraphicsRootDescriptorTable(2, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(3, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(4, fogSrv);

	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool VolumetricFogShader::DrawSunGlare(
	ID3D12GraphicsCommandList* cmd,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	uint32_t outputW,
	uint32_t outputH,
	const DirectX::XMFLOAT4X4& viewProjTransposed,
	const DirectX::XMFLOAT3& sunDirWS,
	const DirectX::XMFLOAT3& sunColor,
	float master,
	float timeSeconds,
	const SunGlareSettings& settings)
{
	if (!cmd || !IsSunGlareReady()) return false;
	if (outputRtv.ptr == 0 || depthSrvGpu.ptr == 0 || outputW == 0 || outputH == 0) return false;

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();

	SunGlareCB cb{};
	cb.ViewProj = viewProjTransposed;
	cb.SunDir_Master = DirectX::XMFLOAT4(sunDirWS.x, sunDirWS.y, sunDirWS.z, std::clamp(master, 0.0f, 4.0f));
	const float wrappedTime = std::isfinite(timeSeconds) ? std::fmod(std::max(timeSeconds, 0.0f), 3600.0f) : 0.0f;
	cb.SunColor_Time = DirectX::XMFLOAT4(
		std::max(sunColor.x, 0.0f), std::max(sunColor.y, 0.0f), std::max(sunColor.z, 0.0f), wrappedTime);
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(outputW), static_cast<float>(outputH),
		1.0f / static_cast<float>(outputW), 1.0f / static_cast<float>(outputH));
	cb.Strength = DirectX::XMFLOAT4(
		std::clamp(settings.godRayStrength, 0.0f, 8.0f),
		std::clamp(settings.ghostStrength, 0.0f, 8.0f),
		std::clamp(settings.glareStrength, 0.0f, 8.0f),
		std::clamp(settings.starburstStrength, 0.0f, 8.0f));
	cb.RayParams = DirectX::XMFLOAT4(
		std::clamp(settings.godRayDecay, 0.80f, 0.999f),
		std::clamp(settings.godRayLength, 0.05f, 1.0f),
		std::clamp(settings.sunRadiusUv, 0.001f, 0.1f),
		0.0f);
	m_glareCb.UpdateFrame(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_psoSunGlare.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, outputW, outputH);

	cmd->SetGraphicsRootConstantBufferView(0, m_glareCb.GetGpuAddressFrame(fi));
	cmd->SetGraphicsRootDescriptorTable(1, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(2, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(3, depthSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(4, depthSrvGpu);
	cmd->DrawInstanced(3, 1, 0, 0);
	return true;
}

bool VolumetricFogShader::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	// 起動時に初期化できていなかった（シェーダーエラー等）なら、全体を初期化し直す機会にする。
	if (!(IsReady())) return Init(device);
	return CreatePipelineState(device);
}
