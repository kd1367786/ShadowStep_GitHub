#include "Pch.h"
#include "PipelineState.h"
#include "Framework/Core/Logger.h"

bool CreateStandardRootSignature(
	ID3D12Device* device,
	ComPtr<ID3D12RootSignature>& outRootSignature)
{
	if (!device) return false;

	RootSignatureBuilder b;
	b.AddCBV(0, D3D12_SHADER_VISIBILITY_ALL)                  // b0
		.Add32BitConstants(1, 5, D3D12_SHADER_VISIBILITY_ALL) // b1（5番目は Mesh Shader の Dispatch meshlet 数）
		.AddCBV(2, D3D12_SHADER_VISIBILITY_ALL)               // b2
		.AddSRVTable(0, 12, D3D12_SHADER_VISIBILITY_PIXEL)   // t0..t11 (point shadow cube array)
		.AddRootSRV(32, D3D12_SHADER_VISIBILITY_ALL)          // t32: ObjectData（VS/MS共用）
		.AddCBV(3, D3D12_SHADER_VISIBILITY_ALL)               // b3 : Bones（VS/MS共用）
		.AddRootSRV(33, D3D12_SHADER_VISIBILITY_ALL)          // t33: Mesh Shader vertex buffer
		.AddRootSRV(34, D3D12_SHADER_VISIBILITY_ALL)          // t34: Meshlet vertex indices
		.AddRootSRV(35, D3D12_SHADER_VISIBILITY_ALL)          // t35: Meshlet local triangles
		.AddRootSRV(36, D3D12_SHADER_VISIBILITY_ALL)          // t36: Meshlets
		.AddRootSRV(37, D3D12_SHADER_VISIBILITY_ALL)          // t37: Mesh Shader skin stream
		// t38: 前フレーム深度から作った HZB（Meshlet オクルージョンカリング用）。
		// Texture2D は root descriptor にできないため、1枚だけのテーブルとして持つ。
		.AddSRVTable(38, 1, D3D12_SHADER_VISIBILITY_ALL)      // t38: HZB

		// s0: テクスチャ用サンプラ（WRAP）。
		.AddStaticSampler(
			0,
			D3D12_FILTER_ANISOTROPIC,
			D3D12_TEXTURE_ADDRESS_MODE_WRAP,
			D3D12_TEXTURE_ADDRESS_MODE_WRAP,
			D3D12_TEXTURE_ADDRESS_MODE_WRAP,
			D3D12_SHADER_VISIBILITY_PIXEL,
			0.0f,
			16
		)

		.AddStaticSampler(
			1,
			D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, // 生成と初期化。
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_SHADER_VISIBILITY_PIXEL,
			0,
			1,
			D3D12_COMPARISON_FUNC_LESS_EQUAL                 // dv
		)

		.AddStaticSampler(
			2,
			D3D12_FILTER_MIN_MAG_MIP_POINT,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_TEXTURE_ADDRESS_MODE_BORDER,
			D3D12_SHADER_VISIBILITY_PIXEL
		)

		.AddStaticSampler(
			3,
			D3D12_FILTER_ANISOTROPIC,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL,
			0.0f,
			16
		);

	return b.Build(device, outRootSignature);
}

static D3D12_RENDER_TARGET_BLEND_DESC MakeBlendRT(BlendMode mode)
{
	D3D12_RENDER_TARGET_BLEND_DESC rt{};
	rt.LogicOpEnable = FALSE;
	rt.LogicOp = D3D12_LOGIC_OP_NOOP;
	rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

	switch (mode)
	{
	default:
	case BlendMode::Opaque:
		rt.BlendEnable = FALSE;
		rt.SrcBlend = D3D12_BLEND_ONE;
		rt.DestBlend = D3D12_BLEND_ZERO;
		rt.BlendOp = D3D12_BLEND_OP_ADD;
		rt.SrcBlendAlpha = D3D12_BLEND_ONE;
		rt.DestBlendAlpha = D3D12_BLEND_ZERO;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		break;

	case BlendMode::Alpha:
		rt.BlendEnable = TRUE;
		rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
		rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
		rt.BlendOp = D3D12_BLEND_OP_ADD;
		rt.SrcBlendAlpha = D3D12_BLEND_ONE;
		rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		break;

	case BlendMode::AlphaAdditive:
		rt.BlendEnable = TRUE;
		rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
		rt.DestBlend = D3D12_BLEND_ONE;
		rt.BlendOp = D3D12_BLEND_OP_ADD;
		// 出力先のアルファは触らない。
		rt.SrcBlendAlpha = D3D12_BLEND_ZERO;
		rt.DestBlendAlpha = D3D12_BLEND_ONE;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		break;

	case BlendMode::Additive:
		rt.BlendEnable = TRUE;
		rt.SrcBlend = D3D12_BLEND_ONE;
		rt.DestBlend = D3D12_BLEND_ONE;
		rt.BlendOp = D3D12_BLEND_OP_ADD;

		rt.SrcBlendAlpha = D3D12_BLEND_ONE;
		rt.DestBlendAlpha = D3D12_BLEND_ONE;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		break;

	}
	return rt;
}

static D3D12_DEPTH_STENCIL_DESC MakeDepthStencil(DepthMode mode)
{
	D3D12_DEPTH_STENCIL_DESC ds{};
	ds.StencilEnable = FALSE;
	ds.StencilReadMask = 0;
	ds.StencilWriteMask = 0;

	switch (mode)
	{
	default:
	case DepthMode::ZEnable:
		ds.DepthEnable = TRUE;
		ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
		ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		break;

	case DepthMode::ZWriteDisable:
		ds.DepthEnable = TRUE;
		ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		break;

	case DepthMode::ZDisable:
		ds.DepthEnable = FALSE;
		ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		ds.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
		break;
	}

	return ds;
}

// NOTE:
// The cross-process D3D12 Pipeline Library cache was intentionally disabled.
// Some drivers/D3D12Core builds may dereference invalid shader bytecode while
// LoadGraphicsPipeline() restores a serialized PSO from a previous process.
// Keep the public "Cached" APIs for ABI/source compatibility, but create PSOs
// directly from the currently-live shader bytecode/root signature instead.
bool CreateCachedPipelineStateStream(
	ID3D12Device* device,
	const wchar_t* stableName,
	const D3D12_PIPELINE_STATE_STREAM_DESC& streamDesc,
	ComPtr<ID3D12PipelineState>& outPipelineState)
{
	(void)stableName;
	if (!device) return false;

	outPipelineState.Reset();
	ComPtr<ID3D12Device2> device2;
	if (FAILED(device->QueryInterface(IID_PPV_ARGS(device2.ReleaseAndGetAddressOf()))) || !device2)
		return false;

	const HRESULT hr = device2->CreatePipelineState(
		&streamDesc,
		IID_PPV_ARGS(outPipelineState.ReleaseAndGetAddressOf()));
	if (FAILED(hr))
	{
		// 失敗理由の切り分け用。詳細は PROJECT1_D3D12_DEBUG_LAYER=1 の検証メッセージも併せて見る。
		Debug::Logger::Instance().Warn("PSO", "CreatePipelineState(stream) failed: hr=0x%08X name=%ls",
			static_cast<unsigned>(hr), (stableName && *stableName) ? stableName : L"(none)");
	}
	return SUCCEEDED(hr) && outPipelineState;
}

bool CreateCachedGraphicsPipelineState(
	ID3D12Device* device,
	const D3D12_GRAPHICS_PIPELINE_STATE_DESC& pso,
	ComPtr<ID3D12PipelineState>& outPipelineState)
{
	if (!device) return false;

	outPipelineState.Reset();
	const HRESULT hr = device->CreateGraphicsPipelineState(
		&pso,
		IID_PPV_ARGS(outPipelineState.ReleaseAndGetAddressOf()));
	return SUCCEEDED(hr) && outPipelineState;
}

bool CreateGraphicsPipelineState(
	ID3D12Device* device,
	ID3D12RootSignature* rootSignature,
	const GraphicsPipelineDesc& desc,
	ID3DBlob* vsBlob,
	ID3DBlob* psBlob,
	ComPtr<ID3D12PipelineState>& outPipelineState)
{
	if (!device || !rootSignature || !vsBlob) return false;

	if (desc.numRenderTargets != 0 && !psBlob) return false;

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
	pso.pRootSignature = rootSignature;

	pso.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
	if (psBlob)
		pso.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
	else
		pso.PS = { nullptr, 0 }; // 破棄。

	pso.InputLayout = { desc.inputElements, desc.inputElementCount };

	// ラスタライザ。
	pso.RasterizerState.FillMode = desc.fillMode;
	pso.RasterizerState.CullMode = desc.cullMode;

	pso.RasterizerState.DepthClipEnable = desc.depthClipEnable ? TRUE : FALSE;

	pso.RasterizerState.DepthBias = desc.depthBias;
	pso.RasterizerState.DepthBiasClamp = desc.depthBiasClamp;
	pso.RasterizerState.SlopeScaledDepthBias = desc.slopeScaledDepthBias;

	pso.BlendState.AlphaToCoverageEnable = FALSE;
	pso.BlendState.IndependentBlendEnable = FALSE;
	const UINT rtCount = (std::min<UINT>)(desc.numRenderTargets, 8u);
	for (UINT i = 0; i < rtCount; ++i)
	{
		pso.BlendState.RenderTarget[i] = MakeBlendRT(desc.blendMode);
	}

	pso.SampleMask = UINT_MAX;
	pso.PrimitiveTopologyType = desc.topologyType;

	pso.NumRenderTargets = rtCount;
	for (UINT i = 0; i < rtCount; ++i)
	{
		const DXGI_FORMAT fmt = (desc.rtvFormats[i] != DXGI_FORMAT_UNKNOWN)
			? desc.rtvFormats[i]
			: desc.rtvFormat;
		pso.RTVFormats[i] = fmt;
	}
	pso.SampleDesc.Count = desc.sampleCount;

	pso.DepthStencilState = MakeDepthStencil(desc.depthMode);
	pso.DSVFormat = (desc.depthMode == DepthMode::ZDisable) ? DXGI_FORMAT_UNKNOWN : desc.dsvFormat;

	return CreateCachedGraphicsPipelineState(device, pso, outPipelineState);
}


void FlushGraphicsPipelineStateDiskCache()
{
	// Intentionally no-op. Cross-process Pipeline Library serialization is
	// disabled because it caused D3D12Core.dll AVs on subsequent launches.
	// Shader bytecode (.cso/.dxil) and all non-PSO persistent caches remain active.
}
