#include "Pch.h"
#include "PostProcessShader.h"
#include "Framework/Core/Logger.h"

extern DescriptorAllocator gSrvAllocator;

using namespace DirectX;
using Microsoft::WRL::ComPtr;

static inline void SetFullscreenViewport(ID3D12GraphicsCommandList* cmd, UINT w, UINT h)
{
	D3D12_VIEWPORT vp{};
	vp.TopLeftX = 0.0f;
	vp.TopLeftY = 0.0f;
	vp.Width = (float)w;
	vp.Height = (float)h;
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;

	D3D12_RECT sc{};
	sc.left = 0;
	sc.top = 0;
	sc.right = (LONG)w;
	sc.bottom = (LONG)h;

	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);
}

static inline void DrawFullscreenTriangle(ID3D12GraphicsCommandList* cmd)
{
	// SV_VertexID を使ったフルスクリーントライアングル。
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->DrawInstanced(3, 1, 0, 0);
}

static inline float ClampFloat(float v, float lo, float hi)
{
	return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline DirectX::XMFLOAT4 MakeFinalToneMapParams(const DirectX::XMFLOAT4* params, float finalExposure)
{
	DirectX::XMFLOAT4 out = params ? *params : DirectX::XMFLOAT4(finalExposure, 0.0f, 0.0f, 0.0f);
	out.x = (out.x < 0.0f) ? 0.0f : out.x;
	return out;
}

// 出力 1 段（1LSB）の大きさを、実際に書き込むバックバッファ形式から求める。
// ディザは「丸められる幅」と同じ大きさで足さないと、効かないか粒が目立つかのどちらかになる。
static inline float MakeOutputDitherLsb(DXGI_FORMAT backBufferFormat, bool hdr10, float strength)
{
	if (strength <= 0.0f) return 0.0f;

	float levels = 255.0f; // 8bit UNORM。
	if (hdr10 || backBufferFormat == DXGI_FORMAT_R10G10B10A2_UNORM)
		levels = 1023.0f;

	return strength / levels;
}

static inline float DetectHorizontalLutSize(const Texture* tex)
{
	if (!tex) return 0.0f;
	uint32_t w = 0, h = 0;
	tex->GetSize(w, h);
	if (w == 0 || h == 0) return 0.0f;

	// 16^3 => 256x16, 32^3 => 1024x32, 64^3 => 4096x64.
	if (h >= 2 && (w % h) == 0 && (w / h) == h)
	{
		return static_cast<float>(h);
	}

	return 0.0f;
}

static inline void FillSceneGradeCB(PostProcessShader::PostCB& cb, const PostProcessShader::SceneGradeOverride& grade)
{
	cb.Params2 = DirectX::XMFLOAT4(
		ClampFloat(grade.desaturate, 0.0f, 1.0f),
		ClampFloat(grade.darken, 0.0f, 1.0f),
		ClampFloat(grade.vignette, 0.0f, 1.0f),
		ClampFloat(grade.contrast, -0.9f, 2.0f));
	cb.Params3 = DirectX::XMFLOAT4(
		ClampFloat(grade.tint.x, 0.0f, 4.0f),
		ClampFloat(grade.tint.y, 0.0f, 4.0f),
		ClampFloat(grade.tint.z, 0.0f, 4.0f),
		ClampFloat(grade.tintAmount, 0.0f, 1.0f));
	// Params1.x: 暗転（Copy_PS.hlsl の ApplySceneFade）。この CB の Params1 はコピーでは他に使っていない。
	cb.Params1 = DirectX::XMFLOAT4(ClampFloat(grade.fade, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f);
}

static inline void FillFinalColorGradingCB(
	PostProcessShader::PostCB& cb,
	const PostProcessShader::ColorGradingSettings& grade,
	float lutIntensity,
	float lutSize)
{
	cb.Reserved = DirectX::XMFLOAT4(
		ClampFloat(grade.shadowLift, 0.0f, 1.0f),
		ClampFloat(grade.shadowThreshold, 0.0001f, 2.0f),
		ClampFloat(grade.saturation, 0.0f, 3.0f),
		ClampFloat(grade.contrast, 0.0f, 3.0f));

	cb.Params2 = DirectX::XMFLOAT4(
		ClampFloat(grade.temperature, -1.0f, 1.0f),
		ClampFloat(grade.tint, -1.0f, 1.0f),
		ClampFloat(lutIntensity, 0.0f, 1.0f),
		ClampFloat(lutSize, 0.0f, 64.0f));

	cb.Params3 = DirectX::XMFLOAT4(
		ClampFloat(grade.lift.x, -1.0f, 1.0f),
		ClampFloat(grade.lift.y, -1.0f, 1.0f),
		ClampFloat(grade.lift.z, -1.0f, 1.0f),
		0.0f);

	cb.Params4 = DirectX::XMFLOAT4(
		ClampFloat(grade.gamma.x, 0.05f, 5.0f),
		ClampFloat(grade.gamma.y, 0.05f, 5.0f),
		ClampFloat(grade.gamma.z, 0.05f, 5.0f),
		0.0f);

	cb.Params5 = DirectX::XMFLOAT4(
		ClampFloat(grade.gain.x, 0.0f, 5.0f),
		ClampFloat(grade.gain.y, 0.0f, 5.0f),
		ClampFloat(grade.gain.z, 0.0f, 5.0f),
		0.0f);
}

void PostProcessShader::SetColorGradingSettings(const ColorGradingSettings& settings)
{
	m_colorGrade = settings;
	m_colorGrade.exposure = ClampFloat(m_colorGrade.exposure, 0.0f, 4.0f);
	m_colorGrade.contrast = ClampFloat(m_colorGrade.contrast, 0.0f, 3.0f);
	m_colorGrade.saturation = ClampFloat(m_colorGrade.saturation, 0.0f, 3.0f);
	m_colorGrade.temperature = ClampFloat(m_colorGrade.temperature, -1.0f, 1.0f);
	m_colorGrade.tint = ClampFloat(m_colorGrade.tint, -1.0f, 1.0f);
	m_colorGrade.shadowLift = ClampFloat(m_colorGrade.shadowLift, 0.0f, 1.0f);
	m_colorGrade.shadowThreshold = ClampFloat(m_colorGrade.shadowThreshold, 0.0001f, 2.0f);
	m_colorGrade.lift.x = ClampFloat(m_colorGrade.lift.x, -1.0f, 1.0f);
	m_colorGrade.lift.y = ClampFloat(m_colorGrade.lift.y, -1.0f, 1.0f);
	m_colorGrade.lift.z = ClampFloat(m_colorGrade.lift.z, -1.0f, 1.0f);
	m_colorGrade.gamma.x = ClampFloat(m_colorGrade.gamma.x, 0.05f, 5.0f);
	m_colorGrade.gamma.y = ClampFloat(m_colorGrade.gamma.y, 0.05f, 5.0f);
	m_colorGrade.gamma.z = ClampFloat(m_colorGrade.gamma.z, 0.05f, 5.0f);
	m_colorGrade.gain.x = ClampFloat(m_colorGrade.gain.x, 0.0f, 5.0f);
	m_colorGrade.gain.y = ClampFloat(m_colorGrade.gain.y, 0.0f, 5.0f);
	m_colorGrade.gain.z = ClampFloat(m_colorGrade.gain.z, 0.0f, 5.0f);
}

void PostProcessShader::SetColorGradingLut(const Texture* lutTex, float intensity)
{
	m_colorGradingLutTex = nullptr;
	m_colorGradingLutIntensity = 0.0f;
	m_colorGradingLutSize = 0.0f;

	if (!lutTex || intensity <= 0.0001f)
	{
		return;
	}

	const float detectedSize = DetectHorizontalLutSize(lutTex);
	if (detectedSize < 2.0f)
	{
		Debug::Logger::Instance().Warn("ColorGrading", "LUT texture layout is not recognized. Expected 256x16, 1024x32 or 4096x64.");
		return;
	}

	m_colorGradingLutTex = lutTex;
	m_colorGradingLutIntensity = ClampFloat(intensity, 0.0f, 1.0f);
	m_colorGradingLutSize = detectedSize;
}

bool PostProcessShader::Init()
{
	m_shaderReload = ShaderHotReload::Instance().Register("PostProcess", [this]() { return ReloadPipelines(); });
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	if (!CreateRootSignature()) return false;
	if (!CreatePipelineStates()) return false;

	if (!m_cb.Init(dev, 1)) return false;


	//SetBloomParams(0.03f, 0.50f, 45.0f, 12.0f); // かなり強いブルーム設定。

	SetBloomParams(
		1.25f,
		0.60f,
		0.45f,
		1.15f
	);

	m_sceneBrightStrength = 0.10f;

	return true;
}

void PostProcessShader::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();

	m_psoCopy.Reset();
	m_psoCopyR10.Reset();
	m_psoCopyHDR10.Reset();
	m_psoCopyHDR.Reset();
	m_psoExtract.Reset();
	m_psoDownsample.Reset();
	m_psoBlur.Reset();
	m_psoCombine.Reset();
	m_psoAddBloom.Reset();
	m_rootSig.Reset();

	for (uint32_t i = 0; i < kBloomMipCount; ++i)
	{
		m_rtBloomMip[i].Term();
		m_texBloomMip[i].Term();
		m_bloomMipW[i] = 0;
		m_bloomMipH[i] = 0;
	}

	m_bloomW = m_bloomH = 0;
}

bool PostProcessShader::EnsureSceneTargets()
{
	auto& std = ShaderManager::Instance().Standard();
	uint32_t w = 0, h = 0;
	std.GetOutputSize(w, h);
	if (w == 0 || h == 0)
	{
		w = Dx12Device::Instance().GetWidth();
		h = Dx12Device::Instance().GetHeight();
	}

	if (m_sceneW == w && m_sceneH == h && m_rtScene.GetRtv().ptr != 0)
		return true;

	m_rtScene.Term();
	m_texScene.Term();

	if (!m_rtScene.Init(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT))
		return false;

	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	if (!m_texScene.CreateFromRenderTarget(dev, m_rtScene.GetResource(), m_rtScene.GetFormat()))
		return false;

	m_sceneW = w;
	m_sceneH = h;
	return true;
}

bool PostProcessShader::CreateRootSignature()
{
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	RootSignatureBuilder b;
	b.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL)               // b0
		.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)       // t0
		.AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL)       // t1
		.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL);

	return b.Build(dev, m_rootSig);
}

bool PostProcessShader::CreatePipelineStates()
{
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	const std::wstring vsPath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl";
	const std::wstring psCopyPath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_PS.hlsl";
	const std::wstring psHDR10Path = L"EngineCore/Scr/Framework/Shader/PostProcessShader/HDR10_PS.hlsl";
	const std::wstring psCopyHdrPath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/Copy_PS.hlsl";
	const std::wstring psExtractPath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/BloomExtract_PS.hlsl";
	const std::wstring psDownsamplePath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/BloomDownsample_PS.hlsl";
	const std::wstring psBlurPath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/BloomBlur_PS.hlsl";
	const std::wstring psCombinePath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/BloomCombine_PS.hlsl";

	// 旧コメントを整理済み。
	const std::wstring psAddPath = L"EngineCore/Scr/Framework/Shader/PostProcessShader/BloomAdd_PS.hlsl";

	ComPtr<ID3DBlob> vs, psCopy, psHDR10, psCopyHDR, psExtract, psDownsample, psBlur, psCombine, psAdd;

	if (!CompileFromFile(vsPath, "main", "vs_5_1", vs)) return false;
	if (!CompileFromFile(psCopyPath, "main", "ps_5_1", psCopy)) return false;
	if (!CompileFromFile(psHDR10Path, "main", "ps_5_1", psHDR10)) return false;
	if (!CompileFromFile(psCopyHdrPath, "main", "ps_5_1", psCopyHDR)) return false;
	if (!CompileFromFile(psExtractPath, "main", "ps_5_1", psExtract)) return false;
	if (!CompileFromFile(psDownsamplePath, "main", "ps_5_1", psDownsample)) return false;
	if (!CompileFromFile(psBlurPath, "main", "ps_5_1", psBlur)) return false;
	if (!CompileFromFile(psCombinePath, "main", "ps_5_1", psCombine)) return false;

	// 旧コメントを整理済み。
	if (!CompileFromFile(psAddPath, "main", "ps_5_1", psAdd)) return false;

	GraphicsPipelineDesc d{};
	d.inputElements = nullptr;
	d.inputElementCount = 0;
	d.blendMode = BlendMode::Opaque;
	d.depthMode = DepthMode::ZDisable;
	d.cullMode = D3D12_CULL_MODE_BACK;

	d.rtvFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), d, vs.Get(), psCopy.Get(), m_psoCopy)) return false;

	auto dR10 = d;
	dR10.rtvFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dR10, vs.Get(), psCopy.Get(), m_psoCopyR10)) return false;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dR10, vs.Get(), psHDR10.Get(), m_psoCopyHDR10)) return false;

	auto dHDR = d;
	dHDR.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dHDR, vs.Get(), psCopyHDR.Get(), m_psoCopyHDR)) return false;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dHDR, vs.Get(), psCombine.Get(), m_psoCombine)) return false;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dHDR, vs.Get(), psExtract.Get(), m_psoExtract)) return false;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dHDR, vs.Get(), psDownsample.Get(), m_psoDownsample)) return false;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dHDR, vs.Get(), psBlur.Get(), m_psoBlur)) return false;

	{
		auto dAdd = dHDR;
		dAdd.blendMode = BlendMode::Additive;
		if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), dAdd, vs.Get(), psAdd.Get(), m_psoAddBloom)) return false;
	}

	return true;
}

bool PostProcessShader::EnsureBloomTargets(uint32_t sourceW, uint32_t sourceH)
{
	if (sourceW == 0 || sourceH == 0)
	{
		sourceW = Dx12Device::Instance().GetWidth();
		sourceH = Dx12Device::Instance().GetHeight();
	}

	uint32_t wantedW[kBloomMipCount] = {};
	uint32_t wantedH[kBloomMipCount] = {};
	for (uint32_t i = 0; i < kBloomMipCount; ++i)
	{
		const uint32_t divisor = 2u << i; // 2, 4, 8, 16, 32
		wantedW[i] = (sourceW > divisor) ? (sourceW / divisor) : 1u;
		wantedH[i] = (sourceH > divisor) ? (sourceH / divisor) : 1u;
	}

	bool sameSize = (m_bloomW == wantedW[0] && m_bloomH == wantedH[0]);
	for (uint32_t i = 0; i < kBloomMipCount; ++i)
	{
		sameSize = sameSize &&
			(m_bloomMipW[i] == wantedW[i]) &&
			(m_bloomMipH[i] == wantedH[i]) &&
			(m_rtBloomMip[i].GetRtv().ptr != 0);
	}
	if (sameSize)
	{
		return true;
	}

	for (uint32_t i = 0; i < kBloomMipCount; ++i)
	{
		m_rtBloomMip[i].Term();
		m_texBloomMip[i].Term();
		m_bloomMipW[i] = 0;
		m_bloomMipH[i] = 0;
	}

	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	for (uint32_t i = 0; i < kBloomMipCount; ++i)
	{
		if (!m_rtBloomMip[i].Init(wantedW[i], wantedH[i], DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
		if (!m_texBloomMip[i].CreateFromRenderTarget(dev, m_rtBloomMip[i].GetResource(), m_rtBloomMip[i].GetFormat())) return false;

		m_bloomMipW[i] = wantedW[i];
		m_bloomMipH[i] = wantedH[i];
	}

	m_bloomW = wantedW[0];
	m_bloomH = wantedH[0];
	return true;
}

bool PostProcessShader::BuildMultiMipBloom(const Texture* sceneTex, const Texture* brightMaskTex, float sceneBrightStrength, float brightMaskStrength)
{
	if (!sceneTex) return false;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return false;

	uint32_t sourceW = 0;
	uint32_t sourceH = 0;
	sceneTex->GetSize(sourceW, sourceH);
	if (!EnsureBloomTargets(sourceW, sourceH)) return false;

	auto hScene = sceneTex->GetSrvGpuHandle();
	if (hScene.ptr == 0) return false;

	auto hMask = brightMaskTex ? brightMaskTex->GetSrvGpuHandle() : hScene;
	if (hMask.ptr == 0)
	{
		hMask = hScene;
		brightMaskStrength = 0.0f;
	}

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	{
		m_rtBloomMip[0].Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtBloomMip[0].GetRtv();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		SetFullscreenViewport(cmd, m_bloomMipW[0], m_bloomMipH[0]);

		cmd->SetPipelineState(m_psoExtract.Get());

		PostCB cb{};
		cb.Params0 = XMFLOAT4(m_threshold, m_softKnee, m_intensity, m_blurScale);
		cb.Params1 = XMFLOAT4(sceneBrightStrength, brightMaskStrength, 0.0f, 0.0f);
		cb.ScreenSize = XMFLOAT4((float)sourceW, (float)sourceH, sourceW > 0 ? 1.0f / (float)sourceW : 0.0f, sourceH > 0 ? 1.0f / (float)sourceH : 0.0f);

		const uint32_t cbIdx = PushPostCB(cb);
		cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));
		cmd->SetGraphicsRootDescriptorTable(1, hScene);
		cmd->SetGraphicsRootDescriptorTable(2, hMask);

		DrawFullscreenTriangle(cmd);
		m_rtBloomMip[0].Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}

	for (uint32_t i = 1; i < kBloomMipCount; ++i)
	{
		m_rtBloomMip[i].Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtBloomMip[i].GetRtv();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		SetFullscreenViewport(cmd, m_bloomMipW[i], m_bloomMipH[i]);

		cmd->SetPipelineState(m_psoDownsample.Get());

		const float invSrcW = (m_bloomMipW[i - 1] > 0) ? (1.0f / (float)m_bloomMipW[i - 1]) : 0.0f;
		const float invSrcH = (m_bloomMipH[i - 1] > 0) ? (1.0f / (float)m_bloomMipH[i - 1]) : 0.0f;

		PostCB cb{};
		cb.Params0 = XMFLOAT4(0, 0, 0, 0);
		cb.Params1 = XMFLOAT4(invSrcW, invSrcH, 0.0f, 0.0f);
		cb.ScreenSize = XMFLOAT4((float)m_bloomMipW[i - 1], (float)m_bloomMipH[i - 1], invSrcW, invSrcH);

		const uint32_t cbIdx = PushPostCB(cb);
		cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

		auto hSrc = m_texBloomMip[i - 1].GetSrvGpuHandle();
		if (hSrc.ptr == 0) return false;
		cmd->SetGraphicsRootDescriptorTable(1, hSrc);
		cmd->SetGraphicsRootDescriptorTable(2, hSrc);

		DrawFullscreenTriangle(cmd);
		m_rtBloomMip[i].Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}

	static const float kUpsampleGain[kBloomMipCount] = { 0.0f, 0.62f, 0.68f, 0.74f, 0.80f };
	for (int i = (int)kBloomMipCount - 1; i >= 1; --i)
	{
		const uint32_t dst = (uint32_t)(i - 1);
		const uint32_t src = (uint32_t)i;

		m_rtBloomMip[dst].Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtBloomMip[dst].GetRtv();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		SetFullscreenViewport(cmd, m_bloomMipW[dst], m_bloomMipH[dst]);

		cmd->SetPipelineState(m_psoAddBloom.Get());

		const float invSrcW = (m_bloomMipW[src] > 0) ? (1.0f / (float)m_bloomMipW[src]) : 0.0f;
		const float invSrcH = (m_bloomMipH[src] > 0) ? (1.0f / (float)m_bloomMipH[src]) : 0.0f;
		const float tentRadius = (m_blurScale > 0.05f) ? m_blurScale : 1.0f;

		PostCB cb{};
		cb.Params0 = XMFLOAT4(0, 0, kUpsampleGain[src], 0);
		cb.Params1 = XMFLOAT4(tentRadius, invSrcW, invSrcH, 0.0f);
		cb.ScreenSize = XMFLOAT4((float)m_bloomMipW[src], (float)m_bloomMipH[src], invSrcW, invSrcH);

		const uint32_t cbIdx = PushPostCB(cb);
		cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

		auto hSrc = m_texBloomMip[src].GetSrvGpuHandle();
		if (hSrc.ptr == 0) return false;
		cmd->SetGraphicsRootDescriptorTable(1, hSrc);
		cmd->SetGraphicsRootDescriptorTable(2, hSrc);

		DrawFullscreenTriangle(cmd);
		m_rtBloomMip[dst].Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}

	return true;
}


bool PostProcessShader::CompileFromFile(
	const std::wstring& path,
	const std::string& entry,
	const std::string& target,
	ComPtr<ID3DBlob>& outBlob)
{
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
	ComPtr<ID3DBlob> err;
	HRESULT hr = CachedD3DCompileFromFile(
		path.c_str(),
		nullptr,
		D3D_COMPILE_STANDARD_FILE_INCLUDE,
		entry.c_str(),
		target.c_str(),
		flags, 0,
		outBlob.ReleaseAndGetAddressOf(),
		err.GetAddressOf());

	if (FAILED(hr))
	{
		if (err) OutputDebugStringA((char*)err->GetBufferPointer());
		return false;
	}
	return true;
}

void PostProcessShader::Draw(const Texture* srcTex, const DirectX::XMFLOAT4* params)
{
	if (!srcTex) return;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	GpuScopedSection _gpu(Dx12Device::Instance().GetGpuProfiler(), cmd, "Bloom");

	DrawFinalToRtv(
		srcTex,
		Dx12Device::Instance().GetCurrentBackBufferRTV(),
		Dx12Device::Instance().GetWidth(),
		Dx12Device::Instance().GetHeight(),
		params);
}

// Present(Draw)と同じトーンマップ/カラーグレーディング/出力エンコードで任意のRTVへ描く。
// dstRtvのフォーマットはバックバッファと同じであること(PSOをバックバッファ形式で選ぶため)。
// FSR3 Frame GenerationのHUDless入力は、2D/UIを描く前の画像をこれで作り、
// バックバッファとの差分でUIを判定させる。
void PostProcessShader::DrawFinalToRtv(const Texture* srcTex, D3D12_CPU_DESCRIPTOR_HANDLE dstRtv, uint32_t outW, uint32_t outH, const DirectX::XMFLOAT4* params)
{
	if (!srcTex) return;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	BeginPostCBFrame();

	auto h0 = srcTex->GetSrvGpuHandle();
	if (h0.ptr == 0) return;

	cmd->OMSetRenderTargets(1, &dstRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, outW, outH);
	D3D12_RECT outSc{ 0, 0, (LONG)outW, (LONG)outH };
	cmd->RSSetScissorRects(1, &outSc);

	cmd->SetGraphicsRootSignature(m_rootSig.Get());

	auto& dx = Dx12Device::Instance();
	if (dx.IsHDR10OutputEnabled() && m_psoCopyHDR10.Get())
	{
		cmd->SetPipelineState(m_psoCopyHDR10.Get());
	}
	else if (dx.GetBackBufferFormat() == DXGI_FORMAT_R10G10B10A2_UNORM && m_psoCopyR10.Get())
	{
		cmd->SetPipelineState(m_psoCopyR10.Get());
	}
	else
	{
		cmd->SetPipelineState(m_psoCopy.Get());
	}

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	PostCB cb{};
	cb.Params0 = MakeFinalToneMapParams(params, m_colorGrade.exposure);
	cb.Params1 = DirectX::XMFLOAT4(
		dx.GetHDR10SDRWhiteNits(),
		dx.GetHDR10PeakNits(),
		MakeOutputDitherLsb(dx.GetBackBufferFormat(), dx.IsHDR10OutputEnabled(), m_ditherStrength),
		0);
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(outW),
		static_cast<float>(outH),
		1.0f / static_cast<float>(outW),
		1.0f / static_cast<float>(outH));
	const D3D12_GPU_DESCRIPTOR_HANDLE lutHandle =
		(m_colorGradingLutTex && m_colorGradingLutIntensity > 0.0001f)
		? m_colorGradingLutTex->GetSrvGpuHandle()
		: D3D12_GPU_DESCRIPTOR_HANDLE{};
	FillFinalColorGradingCB(cb, m_colorGrade, lutHandle.ptr ? m_colorGradingLutIntensity : 0.0f, lutHandle.ptr ? m_colorGradingLutSize : 0.0f);

	const uint32_t cbIdx = PushPostCB(cb);
	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

	cmd->SetGraphicsRootDescriptorTable(1, h0);
	cmd->SetGraphicsRootDescriptorTable(2, lutHandle.ptr ? lutHandle : h0);

	DrawFullscreenTriangle(cmd);
}

void PostProcessShader::DrawToRtv(const Texture* srcTex, D3D12_CPU_DESCRIPTOR_HANDLE dstRtv, uint32_t outW, uint32_t outH, const DirectX::XMFLOAT4* params)
{
	if (!srcTex) return;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	BeginPostCBFrame();

	auto h0 = srcTex->GetSrvGpuHandle();
	if (h0.ptr == 0) return;

	cmd->OMSetRenderTargets(1, &dstRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, outW, outH);

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_psoCopyHDR.Get());

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	PostCB cb{};
	cb.Params0 = params ? *params : DirectX::XMFLOAT4(0, 0, 0, 0);
	cb.Params1 = DirectX::XMFLOAT4(0, 0, 0, 0);
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(outW),
		static_cast<float>(outH),
		1.0f / static_cast<float>(outW),
		1.0f / static_cast<float>(outH));
	cb.Reserved = DirectX::XMFLOAT4(0, 0, 0, 0);
	if (m_applySceneGradeToCopy)
	{
		FillSceneGradeCB(cb, m_sceneGrade);
		// 暗転を最終トーンマップで見た明るさに合わせるため、最終トーンマップと同じ露出を渡す（Copy_PS.hlsl の ApplySceneFade）。
		cb.Params1.y = MakeFinalToneMapParams(nullptr, m_colorGrade.exposure).x;
		FillCinematicCB(cb, outW, outH);
	}

	const uint32_t cbIdx = PushPostCB(cb);
	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

	cmd->SetGraphicsRootDescriptorTable(1, h0);
	cmd->SetGraphicsRootDescriptorTable(2, h0);

	DrawFullscreenTriangle(cmd);
}

void PostProcessShader::DrawToRtvSDR(const Texture* srcTex, D3D12_CPU_DESCRIPTOR_HANDLE dstRtv, uint32_t outW, uint32_t outH, const DirectX::XMFLOAT4* params)
{
	if (!srcTex) return;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	BeginPostCBFrame();

	auto h0 = srcTex->GetSrvGpuHandle();
	if (h0.ptr == 0) return;

	cmd->OMSetRenderTargets(1, &dstRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, outW, outH);

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_psoCopy.Get());

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	PostCB cb{};
	cb.Params0 = MakeFinalToneMapParams(params, m_colorGrade.exposure);
	// この経路は常に SDR（m_psoCopy）なので、8bit 相当の LSB を渡す。
	cb.Params1 = DirectX::XMFLOAT4(
		0,
		0,
		MakeOutputDitherLsb(DXGI_FORMAT_R8G8B8A8_UNORM, false, m_ditherStrength),
		0);
	cb.ScreenSize = DirectX::XMFLOAT4(
		static_cast<float>(outW),
		static_cast<float>(outH),
		1.0f / static_cast<float>(outW),
		1.0f / static_cast<float>(outH));
	const D3D12_GPU_DESCRIPTOR_HANDLE lutHandle =
		(m_colorGradingLutTex && m_colorGradingLutIntensity > 0.0001f)
		? m_colorGradingLutTex->GetSrvGpuHandle()
		: D3D12_GPU_DESCRIPTOR_HANDLE{};
	FillFinalColorGradingCB(cb, m_colorGrade, lutHandle.ptr ? m_colorGradingLutIntensity : 0.0f, lutHandle.ptr ? m_colorGradingLutSize : 0.0f);

	const uint32_t cbIdx = PushPostCB(cb);
	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

	cmd->SetGraphicsRootDescriptorTable(1, h0);
	cmd->SetGraphicsRootDescriptorTable(2, lutHandle.ptr ? lutHandle : h0);

	DrawFullscreenTriangle(cmd);
}

void PostProcessShader::DrawBloom(const Texture* sceneTex)
{
	if (!sceneTex) return;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	GpuScopedSection _gpu(Dx12Device::Instance().GetGpuProfiler(), cmd, "BloomMultiMipBuild");
	BeginPostCBFrame();

	BuildMultiMipBloom(sceneTex, nullptr, 1.0f, 0.0f);
}


void PostProcessShader::DrawBrightBloom(const Texture* sceneTex)
{
	Draw(sceneTex);
	m_brightUsed = false;
}

void PostProcessShader::DrawBrightBloom(const Texture* sceneTex, D3D12_CPU_DESCRIPTOR_HANDLE outRtv, UINT outW, UINT outH)
{
	BeginPostCBFrame();
	if (!sceneTex) return;

	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	if (!m_brightUsed)
	{
		if (!BuildMultiMipBloom(sceneTex, nullptr, m_sceneBrightStrength, 0.0f))
		{
			m_applySceneGradeToCopy = true;
			DrawToRtv(sceneTex, outRtv, outW, outH, nullptr);
			m_applySceneGradeToCopy = false;
			return;
		}
	}
	else
	{
		m_rtScene.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		if (!BuildMultiMipBloom(sceneTex, &m_texScene, m_sceneBrightStrength, 1.0f))
		{
			m_brightUsed = false;
			m_applySceneGradeToCopy = true;
			DrawToRtv(sceneTex, outRtv, outW, outH, nullptr);
			m_applySceneGradeToCopy = false;
			return;
		}
	}

	cmd->OMSetRenderTargets(1, &outRtv, FALSE, nullptr);
	SetFullscreenViewport(cmd, outW, outH);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	{
		cmd->SetPipelineState(m_psoCopyHDR.Get());

		PostCB cb{};
		cb.Params0 = XMFLOAT4(0, 0, 0, 0);
		cb.Params1 = XMFLOAT4(0, 0, 0, 0);
		cb.ScreenSize = XMFLOAT4((float)outW, (float)outH, outW > 0 ? 1.0f / (float)outW : 0.0f, outH > 0 ? 1.0f / (float)outH : 0.0f);
		// 3Dシーンだけの色の変化（死亡演出など）。この後に描く 2D / UI には掛からない。
		FillSceneGradeCB(cb, m_sceneGrade);
		// 暗転を最終トーンマップで見た明るさに合わせるため、最終トーンマップと同じ露出を渡す（Copy_PS.hlsl の ApplySceneFade）。
		cb.Params1.y = MakeFinalToneMapParams(nullptr, m_colorGrade.exposure).x;
		FillCinematicCB(cb, outW, outH);

		const uint32_t cbIdx = PushPostCB(cb);
		cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

		auto hScene = sceneTex->GetSrvGpuHandle();
		if (hScene.ptr == 0)
		{
			m_brightUsed = false;
			return;
		}
		cmd->SetGraphicsRootDescriptorTable(1, hScene);
		cmd->SetGraphicsRootDescriptorTable(2, hScene);

		DrawFullscreenTriangle(cmd);
	}

	{
		cmd->SetPipelineState(m_psoAddBloom.Get());

		const float invBloomW = (m_bloomMipW[0] > 0) ? (1.0f / (float)m_bloomMipW[0]) : 0.0f;
		const float invBloomH = (m_bloomMipH[0] > 0) ? (1.0f / (float)m_bloomMipH[0]) : 0.0f;
		const float tentRadius = (m_blurScale > 0.05f) ? m_blurScale : 1.0f;

		PostCB cb{};
		// シーンの色を抜いている時は、光の滲みも一緒に弱める（白黒の中で色つきの光だけ浮かないように）。
		// 暗転中は光の滲みも消す。滲みは足し算なので、景色より速く（3乗で）消さないと黒の中に光だけ残る。
		const float fadeKeep = 1.0f - ClampFloat(m_sceneGrade.fade, 0.0f, 1.0f);
		const float bloomGrade = (1.0f - ClampFloat(m_sceneGrade.darken, 0.0f, 1.0f)) *
			(1.0f - 0.5f * ClampFloat(m_sceneGrade.desaturate, 0.0f, 1.0f)) *
			fadeKeep * fadeKeep * fadeKeep;
		cb.Params0 = XMFLOAT4(m_threshold, m_softKnee, m_intensity * bloomGrade, m_blurScale);
		cb.Params1 = XMFLOAT4(tentRadius, invBloomW, invBloomH, 0.0f);
		cb.ScreenSize = XMFLOAT4((float)m_bloomMipW[0], (float)m_bloomMipH[0], invBloomW, invBloomH);

		const uint32_t cbIdx = PushPostCB(cb);
		cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(cbIdx));

		auto hBloom = m_texBloomMip[0].GetSrvGpuHandle();
		if (hBloom.ptr != 0)
		{
			cmd->SetGraphicsRootDescriptorTable(1, hBloom);
			cmd->SetGraphicsRootDescriptorTable(2, hBloom);
			DrawFullscreenTriangle(cmd);
		}
	}

	m_brightUsed = false;
}



void PostProcessShader::BeginRit(const float clearColor[4])
{
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	if (!EnsureSceneTargets()) return;


	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	if (frame != m_brightFrame)
	{
		m_brightFrame = frame;
		m_brightUsed = false;
	}
	m_rtScene.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	(void)clearColor;
	const float black[4] = { 0,0,0,0 };
	if (!m_brightUsed)
	{
		m_rtScene.Clear(black, cmd);
	}

	auto& std = ShaderManager::Instance().Standard();

	D3D12_CPU_DESCRIPTOR_HANDLE outRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE outDsv{};
	if (!std.GetOutputTargets(outRtv, outDsv))
	{
		outDsv = Dx12Device::Instance().GetDepthStencilView();
	}

	std.SetBrightMaskTargets(m_rtScene.GetRtv(), outDsv);
	std.BeginBrightScope();

	m_brightUsed = true;
}


void PostProcessShader::EndBright(bool enableBloom)
{
	// enableBloom が false の場合はブルームをスキップする。
	(void)enableBloom;
	auto& std = ShaderManager::Instance().Standard();
	std.EndBrightScope();
}

// 3Dシーン → PostRT のコピー（Copy_PS.hlsl）へ、映画的な空気感の値を渡す。
// Params4: x=有効, y=色ずれ(px), z=グレイン, w=周辺減光
// Params5: x=フレームの種, y=彩度を沈める量, z=スプリットトーン, w=黒の持ち上げ
// Params6 は無いので、霧の色は Reserved（このパスでは未使用）へ入れる。
void PostProcessShader::FillCinematicCB(PostCB& cb, uint32_t outW, uint32_t outH)
{
	const CinematicLookSettings& s = m_cinematic;
	if (!s.enable)
	{
		cb.Params4 = DirectX::XMFLOAT4(0, 0, 0, 0);
		cb.Params5 = DirectX::XMFLOAT4(0, 0, 0, 0);
		return;
	}

	m_cinematicFrame = (m_cinematicFrame + 1u) & 1023u;
	// 色ずれは 1080p 基準のピクセル数で持ち、解像度が変わっても見た目の量を揃える。
	const float resScale = (outH > 0) ? static_cast<float>(outH) / 1080.0f : 1.0f;
	(void)outW;

	cb.Params4 = DirectX::XMFLOAT4(
		1.0f,
		ClampFloat(s.chromaticAberration, 0.0f, 8.0f) * resScale,
		ClampFloat(s.grain, 0.0f, 0.3f),
		ClampFloat(s.vignette, 0.0f, 1.0f));
	cb.Params5 = DirectX::XMFLOAT4(
		static_cast<float>(m_cinematicFrame),
		ClampFloat(s.muted, 0.0f, 1.0f),
		ClampFloat(s.splitTone, 0.0f, 1.0f),
		ClampFloat(s.blackHaze, 0.0f, 0.05f));
	cb.Reserved = DirectX::XMFLOAT4(
		ClampFloat(s.hazeColor.x, 0.0f, 2.0f),
		ClampFloat(s.hazeColor.y, 0.0f, 2.0f),
		ClampFloat(s.hazeColor.z, 0.0f, 2.0f),
		0.0f);
}

bool PostProcessShader::ReloadPipelines()
{
	if (!m_rootSig) return true; // まだ Init されていない
	return CreatePipelineStates();
}
