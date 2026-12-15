#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include <vector>
#include <algorithm>
#include <utility>
#include <wrl.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <cstdint>
#include <cstddef>

using Microsoft::WRL::ComPtr;

namespace PipelineCacheDetail
{
	inline const GUID kRootSignatureFingerprintGuid =
	{ 0x5f88be2d, 0x79ec, 0x4c31, { 0x96, 0x4d, 0x71, 0x4f, 0x29, 0xa4, 0xe2, 0x17 } };

	inline std::uint64_t HashRootSignatureBytes(const void* data, std::size_t bytes) noexcept
	{
		std::uint64_t h = 1469598103934665603ull;
		const auto* p = static_cast<const std::uint8_t*>(data);
		for (std::size_t i = 0; i < bytes; ++i)
		{
			h ^= static_cast<std::uint64_t>(p[i]);
			h *= 1099511628211ull;
		}
		return h;
	}

	inline bool GetRootSignatureFingerprint(ID3D12RootSignature* root, std::uint64_t& out) noexcept
	{
		out = 0;
		if (!root) return false;
		UINT bytes = static_cast<UINT>(sizeof(out));
		return SUCCEEDED(root->GetPrivateData(kRootSignatureFingerprintGuid, &bytes, &out)) && bytes == sizeof(out);
	}
}

// ブレンド
enum class BlendMode
{
	Opaque = 0,
	Alpha,
	Additive,
	// アルファで重みを付けた加算（SrcAlpha, One）。光のエフェクト用。
	// 下の色を消さずに光だけを足すので、モデルの上に重なっても形が隠れにくく、アルファでフェードもできる。
	AlphaAdditive,
};

// 深度
enum class DepthMode
{
	ZEnable,
	ZWriteDisable,
	ZDisable
};

// 共通PSO設定（3D/2D/ポスト全部で使う）
struct GraphicsPipelineDesc
{
	// 入力レイアウト（VertexIDだけで描くなら nullptr/0 でOK）
	const D3D12_INPUT_ELEMENT_DESC* inputElements = nullptr;
	UINT inputElementCount = 0;

	// rtvFormat は単一 RT の既存コード互換用。
	// numRenderTargets > 1 の場合は rtvFormats[] を使う（GBuffer / MRT 用）。
	DXGI_FORMAT rtvFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	DXGI_FORMAT rtvFormats[8] = {};
	DXGI_FORMAT dsvFormat = DXGI_FORMAT_D32_FLOAT;
	UINT        numRenderTargets = 1;
	UINT        sampleCount = 1;

	// トポロジ（IAの TRIANGLELIST/STRIP は別。ここは “種類”）
	D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

	// ラスタライザ。
	D3D12_CULL_MODE cullMode = D3D12_CULL_MODE_BACK;
	D3D12_FILL_MODE fillMode = D3D12_FILL_MODE_SOLID;
	bool depthClipEnable = true;

	BlendMode blendMode = BlendMode::Opaque;
	DepthMode depthMode = DepthMode::ZEnable;

	// Shadow / DepthBias (主に ShadowMap 用)
	int   depthBias = 0;
	float depthBiasClamp = 0.0f;
	float slopeScaledDepthBias = 0.0f;


};

// 既存コード互換（あなたの現状の StandardPipelineDesc を壊さない）
using StandardPipelineDesc = GraphicsPipelineDesc;

// RootSignatureをDX11っぽく “組み立て” できるやつ
class RootSignatureBuilder
{
public:
	RootSignatureBuilder& AddCBV(UINT shaderRegister,
		D3D12_SHADER_VISIBILITY vis = D3D12_SHADER_VISIBILITY_ALL,
		UINT registerSpace = 0)
	{
		D3D12_ROOT_PARAMETER p{};
		p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		p.ShaderVisibility = vis;
		p.Descriptor.ShaderRegister = shaderRegister;
		p.Descriptor.RegisterSpace = registerSpace;
		m_params.push_back(p);
		return *this;
	}

	RootSignatureBuilder& AddRootSRV(UINT shaderRegister,
		D3D12_SHADER_VISIBILITY vis = D3D12_SHADER_VISIBILITY_ALL,
		UINT registerSpace = 0)
	{
		D3D12_ROOT_PARAMETER p{};
		p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
		p.ShaderVisibility = vis;
		p.Descriptor.ShaderRegister = shaderRegister;
		p.Descriptor.RegisterSpace = registerSpace;
		m_params.push_back(p);
		return *this;
	}

	RootSignatureBuilder& Add32BitConstants(UINT shaderRegister, UINT num32BitValues,
		D3D12_SHADER_VISIBILITY vis = D3D12_SHADER_VISIBILITY_ALL,
		UINT registerSpace = 0)
	{
		D3D12_ROOT_PARAMETER p{};
		p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		p.ShaderVisibility = vis;
		p.Constants.ShaderRegister = shaderRegister;
		p.Constants.RegisterSpace = registerSpace;
		p.Constants.Num32BitValues = num32BitValues;
		m_params.push_back(p);
		return *this;
	}

	// SRVテーブル（テクスチャをまとめて扱える）
	RootSignatureBuilder& AddSRVTable(UINT baseShaderRegister, UINT numDescriptors,
		D3D12_SHADER_VISIBILITY vis = D3D12_SHADER_VISIBILITY_PIXEL,
		UINT registerSpace = 0)
	{
		std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
		ranges.resize(1);

		ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		ranges[0].NumDescriptors = numDescriptors;
		ranges[0].BaseShaderRegister = baseShaderRegister;
		ranges[0].RegisterSpace = registerSpace;
		ranges[0].OffsetInDescriptorsFromTableStart = 0;

		m_ranges.push_back(std::move(ranges));
		const size_t rangeIndex = m_ranges.size() - 1;

		D3D12_ROOT_PARAMETER p{};
		p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		p.ShaderVisibility = vis;
		p.DescriptorTable.NumDescriptorRanges = 1;
		p.DescriptorTable.pDescriptorRanges = nullptr; // Buildで差し込む
		m_params.push_back(p);

		m_tableFixups.push_back({ m_params.size() - 1, rangeIndex });
		return *this;
	}

	RootSignatureBuilder& AddStaticSampler(UINT shaderRegister,
		D3D12_FILTER filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR,
		D3D12_TEXTURE_ADDRESS_MODE addressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP,
		D3D12_TEXTURE_ADDRESS_MODE addressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP,
		D3D12_TEXTURE_ADDRESS_MODE addressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP,
		D3D12_SHADER_VISIBILITY vis = D3D12_SHADER_VISIBILITY_PIXEL,
		UINT registerSpace = 0,
		UINT maxAnisotropy = 1,
		D3D12_COMPARISON_FUNC comparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS,
		float minLod = 0.0f,
		float maxLod = D3D12_FLOAT32_MAX
	)
	{
		D3D12_STATIC_SAMPLER_DESC s{};
		s.Filter = filter;
		s.AddressU = addressU;
		s.AddressV = addressV;
		s.AddressW = addressW;
		s.MipLODBias = 0.0f;
		s.MaxAnisotropy = maxAnisotropy;
		s.ComparisonFunc = comparisonFunc;


		if (addressU == D3D12_TEXTURE_ADDRESS_MODE_BORDER ||
			addressV == D3D12_TEXTURE_ADDRESS_MODE_BORDER ||
			addressW == D3D12_TEXTURE_ADDRESS_MODE_BORDER)
		{
			s.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
		}
		else
		{
			s.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
		}

		s.MinLOD = minLod;
		s.MaxLOD = (std::max)(minLod, maxLod);
		s.ShaderRegister = shaderRegister;
		s.RegisterSpace = registerSpace;
		s.ShaderVisibility = vis;
		m_samplers.push_back(s);
		return *this;
	}

	bool Build(ID3D12Device* device, ComPtr<ID3D12RootSignature>& outRootSignature,
		D3D12_ROOT_SIGNATURE_FLAGS flags =
		D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT) const
	{
		if (!device) return false;

		// pDescriptorRanges のポインタは “コピーしたparams” に刺す
		std::vector<D3D12_ROOT_PARAMETER> params = m_params;
		for (const auto& fx : m_tableFixups)
		{
			params[fx.paramIndex].DescriptorTable.NumDescriptorRanges =
				(UINT)m_ranges[fx.rangeIndex].size();
			params[fx.paramIndex].DescriptorTable.pDescriptorRanges =
				m_ranges[fx.rangeIndex].data();
		}

		D3D12_ROOT_SIGNATURE_DESC rs{};
		rs.NumParameters = (UINT)params.size();
		rs.pParameters = params.empty() ? nullptr : params.data();
		rs.NumStaticSamplers = (UINT)m_samplers.size();
		rs.pStaticSamplers = m_samplers.empty() ? nullptr : m_samplers.data();
		rs.Flags = flags;

		ComPtr<ID3DBlob> blob;
		ComPtr<ID3DBlob> err;
		HRESULT hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1,
			blob.GetAddressOf(), err.GetAddressOf());
		if (FAILED(hr))
		{
			if (err) OutputDebugStringA((char*)err->GetBufferPointer());
			return false;
		}

		hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
			IID_PPV_ARGS(outRootSignature.GetAddressOf()));
		if (FAILED(hr) || !outRootSignature) return false;

		const std::uint64_t fingerprint = PipelineCacheDetail::HashRootSignatureBytes(
			blob->GetBufferPointer(), blob->GetBufferSize());
		(void)outRootSignature->SetPrivateData(
			PipelineCacheDetail::kRootSignatureFingerprintGuid,
			static_cast<UINT>(sizeof(fingerprint)), &fingerprint);
		return true;
	}

private:
	struct Fixup { size_t paramIndex; size_t rangeIndex; };

	std::vector<D3D12_ROOT_PARAMETER> m_params;
	std::vector<std::vector<D3D12_DESCRIPTOR_RANGE>> m_ranges;
	std::vector<Fixup> m_tableFixups;
	std::vector<D3D12_STATIC_SAMPLER_DESC> m_samplers;

};

// Standard用（現状互換のまま残す）
bool CreateStandardRootSignature(
	ID3D12Device* device,
	ComPtr<ID3D12RootSignature>& outRootSignature);

// Mesh Shader など D3D12 pipeline-state stream 用。
// stableName は互換性のため残すが、現在はプロセス跨ぎPipeline Libraryを使わず安全に直接生成する。
ENGINECORE_API bool CreateCachedPipelineStateStream(
	ID3D12Device* device,
	const wchar_t* stableName,
	const D3D12_PIPELINE_STATE_STREAM_DESC& streamDesc,
	ComPtr<ID3D12PipelineState>& outPipelineState);

// 任意の D3D12_GRAPHICS_PIPELINE_STATE_DESC を安全に作成する共通入口。
// API名は互換性のためCachedのままだが、D3D12Core AV回避のためディスクPipeline Libraryは使用しない。
ENGINECORE_API bool CreateCachedGraphicsPipelineState(
	ID3D12Device* device,
	const D3D12_GRAPHICS_PIPELINE_STATE_DESC& pso,
	ComPtr<ID3D12PipelineState>& outPipelineState);

// 汎用PSO作成（2D/3D/ポスト全部これでOK）
bool CreateGraphicsPipelineState(
	ID3D12Device* device,
	ID3D12RootSignature* rootSignature,
	const GraphicsPipelineDesc& desc,
	ID3DBlob* vsBlob,
	ID3DBlob* psBlob,
	ComPtr<ID3D12PipelineState>& outPipelineState);

// 旧Pipeline Library保存APIとのABI互換用。現在は安全のためno-op。
ENGINECORE_API void FlushGraphicsPipelineStateDiskCache();

// 既存コード互換
inline bool CreateStandardPipelineState(
	ID3D12Device* device,
	ID3D12RootSignature* rootSignature,
	const StandardPipelineDesc& desc,
	ID3DBlob* vsBlob,
	ID3DBlob* psBlob,
	ComPtr<ID3D12PipelineState>& outPipelineState)
{
	return CreateGraphicsPipelineState(device, rootSignature, desc, vsBlob, psBlob, outPipelineState);
}
