#include "Framework/Debug/DebugLineRenderer.h"

#include <cassert>

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

static bool CompileShaderFromFile(const std::wstring& path,
	const char* entry, const char* target,
	ComPtr<ID3DBlob>& out)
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
		errors.GetAddressOf()
	);

	if (FAILED(hr))
	{
		if (errors)
		{
			OutputDebugStringA((const char*)errors->GetBufferPointer());
		}
		return false;
	}
	return true;
}

static uint32_t Align256(uint32_t v) { return (v + 255u) & ~255u; }

bool DebugLineRenderer::Init(ID3D12Device* device, uint32_t maxLines)
{
	if (m_inited) return true;
	if (!device) return false;
	m_shaderReload = ShaderHotReload::Instance().Register("DebugLine", [this]() { return ReloadPipelines(); });

	m_maxLines = (maxLines == 0) ? 1u : maxLines;
	m_vertexCount = 0;

	if (!CreatePipeline(device))
		return false;

	// ---- 頂点バッファ（アップロード / フレームリング） ----
	// 以前は全frameで同じupload sliceを書き換えていたため、GPUが前frameのdebug lineを
	// 読んでいる最中にCPUが次frameの頂点を上書きできた。frameごとにsliceを分離する。
	m_frameCount = (std::max)(1u, Dx12Device::GetFrameCount());
	m_currentFrame = 0;
	m_vbFrameStrideBytes = uint64_t(m_maxLines) * 2ull * sizeof(DebugLineVertex);
	const uint64_t vbSize = m_vbFrameStrideBytes * uint64_t(m_frameCount);

	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_UPLOAD;

	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = vbSize;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	HRESULT hr = device->CreateCommittedResource(
		&heap, D3D12_HEAP_FLAG_NONE, &desc,
		D3D12_RESOURCE_STATE_GENERIC_READ,
		nullptr,
		IID_PPV_ARGS(m_vb.GetAddressOf()));
	if (FAILED(hr)) return false;

	hr = m_vb->Map(0, nullptr, (void**)&m_mappedVB);
	if (FAILED(hr)) return false;

	m_vbView.BufferLocation = m_vb->GetGPUVirtualAddress();
	m_vbView.StrideInBytes = sizeof(DebugLineVertex);
	m_vbView.SizeInBytes = static_cast<UINT>(m_vbFrameStrideBytes);

	// ---- 定数バッファ（アップロード / フレームリング） ----
	m_cbStride = Align256(sizeof(LineCB));
	const uint64_t cbSize = uint64_t(m_cbStride) * uint64_t(m_frameCount);

	desc.Width = cbSize;
	hr = device->CreateCommittedResource(
		&heap, D3D12_HEAP_FLAG_NONE, &desc,
		D3D12_RESOURCE_STATE_GENERIC_READ,
		nullptr,
		IID_PPV_ARGS(m_cb.GetAddressOf()));
	if (FAILED(hr)) return false;

	hr = m_cb->Map(0, nullptr, (void**)&m_mappedCB);
	if (FAILED(hr)) return false;

	m_inited = true;
	return true;
}

void DebugLineRenderer::Term()
{
	m_shaderReload.Reset();
	if (!m_inited) return;

	if (m_vb && m_mappedVB)
	{
		m_vb->Unmap(0, nullptr);
		m_mappedVB = nullptr;
	}
	if (m_cb && m_mappedCB)
	{
		m_cb->Unmap(0, nullptr);
		m_mappedCB = nullptr;
	}

	m_vb.Reset();
	m_cb.Reset();
	m_pso.Reset();
	m_rootSig.Reset();

	m_vertexCount = 0;
	m_maxLines = 0;
	m_frameCount = 1;
	m_currentFrame = 0;
	m_vbFrameStrideBytes = 0;
	m_captureTarget = nullptr;
	m_inited = false;
}

DebugLineVertex* DebugLineRenderer::CurrentFrameVertexBase()
{
	if (!m_mappedVB) return nullptr;
	const uint64_t maxVerts = uint64_t(m_maxLines) * 2ull;
	return m_mappedVB + maxVerts * uint64_t(m_currentFrame);
}

const DebugLineVertex* DebugLineRenderer::CurrentFrameVertexBase() const
{
	if (!m_mappedVB) return nullptr;
	const uint64_t maxVerts = uint64_t(m_maxLines) * 2ull;
	return m_mappedVB + maxVerts * uint64_t(m_currentFrame);
}

void DebugLineRenderer::BeginFrame()
{
	m_captureTarget = nullptr;
	m_currentFrame = Dx12Device::Instance().GetFrameIndex() % (std::max)(1u, m_frameCount);
	m_vertexCount = 0;
}

void DebugLineRenderer::BeginCapture(std::vector<DebugLineVertex>& outVertices)
{
	outVertices.clear();
	m_captureTarget = &outVertices;
}

void DebugLineRenderer::EndCapture()
{
	m_captureTarget = nullptr;
}

void DebugLineRenderer::AppendVertices(const DebugLineVertex* vertices, size_t vertexCount)
{
	if (!m_inited || !m_mappedVB || !vertices || vertexCount == 0) return;

	// LineListなので必ず偶数頂点だけコピーする。
	vertexCount &= ~size_t(1);
	const uint32_t maxVerts = m_maxLines * 2u;
	if (m_vertexCount >= maxVerts || vertexCount == 0) return;

	const size_t writable = (std::min)(vertexCount, size_t(maxVerts - m_vertexCount));
	DebugLineVertex* dst = CurrentFrameVertexBase();
	if (!dst) return;

	std::memcpy(dst + m_vertexCount, vertices, writable * sizeof(DebugLineVertex));
	m_vertexCount += static_cast<uint32_t>(writable);
}

void DebugLineRenderer::AddLine(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, const DirectX::XMFLOAT4& color)
{
	if (m_captureTarget)
	{
		const size_t maxVerts = size_t(m_maxLines) * 2u;
		if (m_captureTarget->size() + 2u <= maxVerts)
		{
			m_captureTarget->push_back({ a, color });
			m_captureTarget->push_back({ b, color });
		}
		return;
	}

	const DebugLineVertex vertices[2] = { { a, color }, { b, color } };
	AppendVertices(vertices, 2);
}

void DebugLineRenderer::Draw(ID3D12GraphicsCommandList* cmd,
	D3D12_CPU_DESCRIPTOR_HANDLE rtv,
	D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
	if (!m_inited || !cmd) return;
	if (m_vertexCount == 0) return;
	(void)dsv; // 安定性優先のため、深度は意図的に使わない。

	// 呼び出し側が無効な RTV ハンドルを渡した場合は、
	// OMSetRenderTargets に無効なディスクリプタを渡して落ちないように何もしない。
	if (rtv.ptr == 0) return;

	const Camera* cam = Camera::GetActiveCamera();
	if (!cam) return;

	using namespace DirectX;
	const XMMATRIX view = cam->GetCameraViewMatrix();
	const XMMATRIX proj = cam->GetProjMatrix();
	const XMMATRIX viewProj = XMMatrixMultiply(view, proj);

	LineCB cb{};
	XMStoreFloat4x4(&cb.viewProj, XMMatrixTranspose(viewProj));

	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	std::memcpy(m_mappedCB + uint64_t(frame) * m_cbStride, &cb, sizeof(cb));

	D3D12_VIEWPORT vp{};
	vp.TopLeftX = 0.0f;
	vp.TopLeftY = 0.0f;
	vp.Width = (float)Dx12Device::Instance().GetWidth();
	vp.Height = (float)Dx12Device::Instance().GetHeight();
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;

	D3D12_RECT sc{};
	sc.left = 0;
	sc.top = 0;
	sc.right = (LONG)Dx12Device::Instance().GetWidth();
	sc.bottom = (LONG)Dx12Device::Instance().GetHeight();

	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);

	// 指定された RT に描画する。DSV は不要。
	cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());

	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
	D3D12_VERTEX_BUFFER_VIEW frameView = m_vbView;
	frameView.BufferLocation = m_vb->GetGPUVirtualAddress() + m_vbFrameStrideBytes * uint64_t(m_currentFrame);
	frameView.SizeInBytes = static_cast<UINT>(m_vbFrameStrideBytes);
	cmd->IASetVertexBuffers(0, 1, &frameView);

	const D3D12_GPU_VIRTUAL_ADDRESS cbAddr = m_cb->GetGPUVirtualAddress() + uint64_t(frame) * m_cbStride;
	cmd->SetGraphicsRootConstantBufferView(0, cbAddr);

	cmd->DrawInstanced(m_vertexCount, 1, 0, 0);
}

bool DebugLineRenderer::CreatePipeline(ID3D12Device* device)
{
	// ルートシグネチャ: b0 に viewProj を渡す。
	RootSignatureBuilder b;
	b.AddCBV(0, D3D12_SHADER_VISIBILITY_VERTEX);

	if (!b.Build(device, m_rootSig))
		return false;

	ComPtr<ID3DBlob> vs, ps;
	// VSの作業ディレクトリ差異（ProjectDir / x64\Debug など）で失敗しないようにフォールバックする
	const bool vsOk =
		CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/DebugLineShader/DebugLine_VS.hlsl", "main", "vs_5_0", vs) ||
		CompileShaderFromFile(L"..\\..\\Scr\\Framework\\Shader\\DebugLineShader\\DebugLine_VS.hlsl", "main", "vs_5_0", vs);
	if (!vsOk) return false;

	const bool psOk =
		CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/DebugLineShader/DebugLine_PS.hlsl", "main", "ps_5_0", ps) ||
		CompileShaderFromFile(L"..\\..\\Scr\\Framework\\Shader\\DebugLineShader\\DebugLine_PS.hlsl", "main", "ps_5_0", ps);
	if (!psOk) return false;

	D3D12_INPUT_ELEMENT_DESC layout[] =
	{
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
	};

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
	pso.pRootSignature = m_rootSig.Get();
	pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
	pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
	pso.InputLayout = { layout, _countof(layout) };
	pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;

	// ラスタライザ。
	pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	pso.RasterizerState.FrontCounterClockwise = FALSE;
	pso.RasterizerState.DepthClipEnable = TRUE;

	// ブレンド。不透明。
	pso.BlendState.AlphaToCoverageEnable = FALSE;
	pso.BlendState.IndependentBlendEnable = FALSE;
	auto& rt = pso.BlendState.RenderTarget[0];
	rt.BlendEnable = FALSE;
	rt.LogicOpEnable = FALSE;
	rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

	// 深度。
	// エンジンが一時的に想定外の深度バッファをバインドしていても、デバッグ線は安定して描画する必要がある。
	// 例えばシャドウパス後や呼び出し側の指定漏れで、深度バッファが想定外の状態でも処理を安定させる。
	// 有効な DSV が渡されない場合もある。深度テストは便利だが、
	// 安定性を優先するため、既定では深度を無効にする。
	pso.DepthStencilState.DepthEnable = FALSE;
	pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
	pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	pso.DepthStencilState.StencilEnable = FALSE;

	pso.SampleMask = UINT_MAX;
	pso.NumRenderTargets = 1;
	pso.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
	pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
	pso.SampleDesc.Count = 1;

	// 標準的な三角形描画ステートの既定値。
	pso.IBStripCutValue = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;

	return CreateCachedGraphicsPipelineState(device, pso, m_pso);
}

bool DebugLineRenderer::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	if (!m_inited) return true;
	return CreatePipeline(device);
}
