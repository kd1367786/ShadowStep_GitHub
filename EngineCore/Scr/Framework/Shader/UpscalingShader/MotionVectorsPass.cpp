#include "Pch.h"
#include "MotionVectorsPass.h"
#include "Framework/Core/Logger.h"

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

static bool CompileShaderFromFile(const std::wstring& path, const char* entry, const char* target, ComPtr<ID3DBlob>& out)
{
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
		out.GetAddressOf(),
		errors.GetAddressOf());

	if (FAILED(hr))
	{
		if (errors) Debug::Logger::Instance().Error("MotionVectors", "%s", static_cast<const char*>(errors->GetBufferPointer()));
		return false;
	}
	return true;
}

bool MotionVectorsPass::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("MotionVectors", [this]() { return ReloadPipelines(); });
	if (!device) return false;

	RootSignatureBuilder rs;
	rs.AddCBV(0, D3D12_SHADER_VISIBILITY_PIXEL);
	rs.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL);
	rs.AddStaticSampler(0,
		D3D12_FILTER_MIN_MAG_MIP_POINT,
		D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
		D3D12_SHADER_VISIBILITY_PIXEL);
	if (!rs.Build(device, m_rootSig, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT))
		return false;

	if (!CreatePipelineState(device))
		return false;

	m_cb.Init(device, Dx12Device::GetFrameCount());
	return true;
}

bool MotionVectorsPass::CreatePipelineState(ID3D12Device* device)
{
	if (!device || !m_rootSig) return false;

	ComPtr<ID3DBlob> vs, ps;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/UpscalingShader/MotionVectors_VS.hlsl", "main", "vs_5_1", vs))
		return false;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/UpscalingShader/MotionVectors_PS.hlsl", "main", "ps_5_1", ps))
		return false;

	GraphicsPipelineDesc psoDesc{};
	psoDesc.inputElements = nullptr;
	psoDesc.inputElementCount = 0;
	psoDesc.numRenderTargets = 1;
	psoDesc.rtvFormat = DXGI_FORMAT_R16G16_FLOAT;
	psoDesc.depthMode = DepthMode::ZDisable;
	psoDesc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	psoDesc.blendMode = BlendMode::Opaque;
	psoDesc.cullMode = D3D12_CULL_MODE_NONE;

	return CreateGraphicsPipelineState(device, m_rootSig.Get(), psoDesc, vs.Get(), ps.Get(), m_pso);
}

void MotionVectorsPass::Term()
{
	m_shaderReload.Reset();
	m_cb.Term();
	m_pso.Reset();
	m_rootSig.Reset();
}

void MotionVectorsPass::Draw(
	ID3D12GraphicsCommandList* cmd,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	const DirectX::XMFLOAT4X4& currViewProjInv,
	const DirectX::XMFLOAT4X4& currViewProj,
	const DirectX::XMFLOAT4X4& prevViewProj,
	const DirectX::XMFLOAT2& jitterPixels,
	const DirectX::XMFLOAT2& prevJitterPixels,
	uint32_t renderW,
	uint32_t renderH)
{
	if (!cmd || outputRtv.ptr == 0 || depthSrvGpu.ptr == 0) return;
	if (!m_rootSig || !m_pso) return;

	MotionCB cb{};
	cb.currViewProjInv = currViewProjInv;
	cb.currViewProj = currViewProj;
	cb.prevViewProj = prevViewProj;
	cb.jitter = jitterPixels;
	cb.prevJitter = prevJitterPixels;
	cb.renderSize = { (float)renderW, (float)renderH };
	cb.invRenderSize = { renderW ? 1.0f / (float)renderW : 0.0f, renderH ? 1.0f / (float)renderH : 0.0f };

	const uint32_t fi = Dx12Device::Instance().GetFrameIndex();
	m_cb.Update(cb, fi);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	cmd->SetGraphicsRootConstantBufferView(0, m_cb.GetGpuAddress(fi));

	cmd->SetGraphicsRootDescriptorTable(1, depthSrvGpu);

	// RT
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);

	D3D12_VIEWPORT vp{};
	vp.Width = (float)renderW;
	vp.Height = (float)renderH;
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	vp.TopLeftX = 0.0f;
	vp.TopLeftY = 0.0f;
	cmd->RSSetViewports(1, &vp);

	D3D12_RECT sc{ 0, 0, (LONG)renderW, (LONG)renderH };
	cmd->RSSetScissorRects(1, &sc);

	cmd->DrawInstanced(3, 1, 0, 0);
}

bool MotionVectorsPass::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	if (!m_rootSig || !m_pso) return Init(device);
	return CreatePipelineState(device);
}
