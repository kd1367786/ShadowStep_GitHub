#include "Pch.h"
#include "ShadowQueryPass.h"

#include "Framework/Graphics/Pipeline/ResourceStateUtil.h"

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr uint32_t kThreadsPerGroup = 64; // ShadowQuery_CS.hlsl の numthreads と揃えること。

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

	bool CompileShaderFromFile(const std::wstring& relativePath, const char* entry, const char* target, ComPtr<ID3DBlob>& out)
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
			OutputDebugStringW((L"[ShadowQuery] Shader compile failed: " + path + L"\n").c_str());
			if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			return false;
		}
		return true;
	}

	void MakeSrvRange(D3D12_DESCRIPTOR_RANGE& range, UINT baseRegister)
	{
		range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		range.NumDescriptors = 1;
		range.BaseShaderRegister = baseRegister;
		range.RegisterSpace = 0;
		range.OffsetInDescriptorsFromTableStart = 0;
	}
}

bool ShadowQueryPass::Init(ID3D12Device* device)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("ShadowQuery", [this]() { return ReloadPipelines(); });
	if (!device) { m_lastError = "device is null"; return false; }

	if (!CreateRootSignature(device)) { Term(); return false; }
	if (!CreatePipelineState(device)) { Term(); return false; }
	if (!CreateBuffers(device)) { Term(); return false; }

	m_lastError = "";
	return true;
}

void ShadowQueryPass::Term()
{
	m_shaderReload.Reset();
	for (auto& slot : m_slots)
	{
		slot.upload.Reset();
		slot.readback.Reset();
		slot.fenceValue = 0;
		slot.count = 0;
		slot.frameIndex = 0;
		slot.pending = false;
	}
	m_resultBuffer.Reset();
	m_resultState = D3D12_RESOURCE_STATE_COMMON;
	m_pso.Reset();
	m_rootSig.Reset();
	m_writeSlot = 0;
}

bool ShadowQueryPass::CreateRootSignature(ID3D12Device* device)
{
	D3D12_DESCRIPTOR_RANGE ranges[2]{};
	MakeSrvRange(ranges[0], 5);   // t5  : gShadowMap
	MakeSrvRange(ranges[1], 10);  // t10 : gPointShadowMap

	D3D12_ROOT_PARAMETER params[7]{};

	params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;          // b0 CameraCB
	params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[0].Descriptor.ShaderRegister = 0;

	params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;          // b2 LightCB
	params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[1].Descriptor.ShaderRegister = 2;

	params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; // b3 ShadowQueryCB
	params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[2].Constants.ShaderRegister = 3;
	params[2].Constants.Num32BitValues = 4;

	params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; // t5
	params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[3].DescriptorTable.NumDescriptorRanges = 1;
	params[3].DescriptorTable.pDescriptorRanges = &ranges[0];

	params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; // t10
	params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[4].DescriptorTable.NumDescriptorRanges = 1;
	params[4].DescriptorTable.pDescriptorRanges = &ranges[1];

	params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;          // t11 gQueryPoints
	params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[5].Descriptor.ShaderRegister = 11;

	params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;          // u0 gQueryResults
	params[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[6].Descriptor.ShaderRegister = 0;

	// 描画側 DeferredLightingFullscreenPass の s2 と同じ設定にする。
	// ここがずれると同じシャドウマップでも判定結果が変わってしまう。
	D3D12_STATIC_SAMPLER_DESC sampler{};
	sampler.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
	sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
	sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
	sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
	sampler.MipLODBias = 0.0f;
	sampler.MaxAnisotropy = 1;
	sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
	sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
	sampler.MinLOD = 0.0f;
	sampler.MaxLOD = D3D12_FLOAT32_MAX;
	sampler.ShaderRegister = 2;
	sampler.RegisterSpace = 0;
	sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

	D3D12_ROOT_SIGNATURE_DESC desc{};
	desc.NumParameters = _countof(params);
	desc.pParameters = params;
	desc.NumStaticSamplers = 1;
	desc.pStaticSamplers = &sampler;
	desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

	ComPtr<ID3DBlob> blob;
	ComPtr<ID3DBlob> error;
	if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), error.GetAddressOf())))
	{
		if (error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
		m_lastError = "root signature serialize failed";
		return false;
	}

	if (FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
		IID_PPV_ARGS(m_rootSig.ReleaseAndGetAddressOf()))))
	{
		m_lastError = "root signature creation failed";
		return false;
	}
	return true;
}

bool ShadowQueryPass::CreatePipelineState(ID3D12Device* device)
{
	ComPtr<ID3DBlob> cs;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/ShadowQueryShader/ShadowQuery_CS.hlsl", "main", "cs_5_1", cs))
	{
		m_lastError = "ShadowQuery_CS.hlsl compile failed";
		return false;
	}

	D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
	desc.pRootSignature = m_rootSig.Get();
	desc.CS.pShaderBytecode = cs->GetBufferPointer();
	desc.CS.BytecodeLength = cs->GetBufferSize();

	if (FAILED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(m_pso.ReleaseAndGetAddressOf()))))
	{
		m_lastError = "compute PSO creation failed";
		return false;
	}
	return true;
}

bool ShadowQueryPass::CreateBuffers(ID3D12Device* device)
{
	const UINT64 pointBytes = sizeof(RuntimeShadowQuery::Point) * RuntimeShadowQuery::kMaxPoints;
	const UINT64 resultBytes = sizeof(RuntimeShadowQuery::Result) * RuntimeShadowQuery::kMaxPoints;

	auto makeBuffer = [&](D3D12_HEAP_TYPE heapType, UINT64 bytes, D3D12_RESOURCE_FLAGS flags,
		D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& out) -> bool
	{
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = heapType;
		heap.CreationNodeMask = 1;
		heap.VisibleNodeMask = 1;

		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = bytes;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_UNKNOWN;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		desc.Flags = flags;

		return SUCCEEDED(device->CreateCommittedResource(
			&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
			IID_PPV_ARGS(out.ReleaseAndGetAddressOf())));
	};

	if (!makeBuffer(D3D12_HEAP_TYPE_DEFAULT, resultBytes,
		D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON, m_resultBuffer))
	{
		m_lastError = "result buffer creation failed";
		return false;
	}
	m_resultState = D3D12_RESOURCE_STATE_COMMON;

	for (auto& slot : m_slots)
	{
		if (!makeBuffer(D3D12_HEAP_TYPE_UPLOAD, pointBytes,
			D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, slot.upload))
		{
			m_lastError = "upload buffer creation failed";
			return false;
		}
		if (!makeBuffer(D3D12_HEAP_TYPE_READBACK, resultBytes,
			D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, slot.readback))
		{
			m_lastError = "readback buffer creation failed";
			return false;
		}
	}
	return true;
}

bool ShadowQueryPass::Dispatch(
	ID3D12GraphicsCommandList* cmd,
	const RuntimeShadowQuery::Point* points,
	uint32_t pointCount,
	float sunAboveHorizon,
	D3D12_GPU_DESCRIPTOR_HANDLE shadowMapSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE pointShadowMapSrv,
	D3D12_GPU_VIRTUAL_ADDRESS cameraCbAddress,
	D3D12_GPU_VIRTUAL_ADDRESS lightCbAddress,
	uint64_t frameIndex)
{
	if (!cmd || !IsReady() || !points) return false;
	if (pointCount == 0) return false;
	if (shadowMapSrv.ptr == 0 || pointShadowMapSrv.ptr == 0) return false;
	if (cameraCbAddress == 0 || lightCbAddress == 0) return false;

	const uint32_t count = (std::min)(pointCount, RuntimeShadowQuery::kMaxPoints);
	Slot& slot = m_slots[m_writeSlot];

	// 判定点を Upload ヒープへ書く。
	{
		void* mapped = nullptr;
		D3D12_RANGE readNothing{ 0, 0 };
		if (FAILED(slot.upload->Map(0, &readNothing, &mapped)) || !mapped)
		{
			m_lastError = "upload map failed";
			return false;
		}
		std::memcpy(mapped, points, sizeof(RuntimeShadowQuery::Point) * count);
		const D3D12_RANGE written{ 0, sizeof(RuntimeShadowQuery::Point) * count };
		slot.upload->Unmap(0, &written);
	}

	TransitionResource(cmd, m_resultBuffer.Get(), m_resultState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

	cmd->SetComputeRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());

	// ShadowQueryCB は uint 1つ + float 1つ + padding。
	// 型が混ざるので、ビットパターンをそのまま並べる。
	uint32_t constants[4]{};
	constants[0] = count;
	const float sunFactor = std::clamp(sunAboveHorizon, 0.0f, 1.0f);
	std::memcpy(&constants[1], &sunFactor, sizeof(float));
	cmd->SetComputeRoot32BitConstants(2, 4, constants, 0);

	cmd->SetComputeRootConstantBufferView(0, cameraCbAddress);
	cmd->SetComputeRootConstantBufferView(1, lightCbAddress);
	cmd->SetComputeRootDescriptorTable(3, shadowMapSrv);
	cmd->SetComputeRootDescriptorTable(4, pointShadowMapSrv);
	cmd->SetComputeRootShaderResourceView(5, slot.upload->GetGPUVirtualAddress());
	cmd->SetComputeRootUnorderedAccessView(6, m_resultBuffer->GetGPUVirtualAddress());

	cmd->Dispatch((count + kThreadsPerGroup - 1u) / kThreadsPerGroup, 1u, 1u);

	// 結果を読み戻し用バッファへコピーする。
	TransitionResource(cmd, m_resultBuffer.Get(), m_resultState, D3D12_RESOURCE_STATE_COPY_SOURCE);
	cmd->CopyBufferRegion(
		slot.readback.Get(), 0,
		m_resultBuffer.Get(), 0,
		sizeof(RuntimeShadowQuery::Result) * count);

	slot.count = count;
	slot.frameIndex = frameIndex;
	slot.pending = true;
	// このフレームのコマンドが完了したとみなせるフェンス値。
	// Present 時に signal される値は必ずこれ以上になる。
	slot.fenceValue = Dx12Device::Instance().GetNextFenceValue();

	m_writeSlot = (m_writeSlot + 1u) % kSlotCount;
	return true;
}

bool ShadowQueryPass::TryFetchResults(
	RuntimeShadowQuery::Result* outResults,
	uint32_t& outCount,
	uint64_t& outFrameIndex)
{
	if (!outResults || !IsReady()) return false;

	const uint64_t completed = Dx12Device::Instance().GetCompletedFenceValue();

	// GPU が書き終わっているスロットのうち、最も新しいものを選ぶ。
	// 待たないので、遅延は「完了済みで最新」の分だけで済む。
	int best = -1;
	uint64_t bestFrame = 0;
	for (uint32_t i = 0; i < kSlotCount; ++i)
	{
		const Slot& slot = m_slots[i];
		if (!slot.pending || slot.count == 0) continue;
		if (completed < slot.fenceValue) continue;
		if (best < 0 || slot.frameIndex > bestFrame)
		{
			best = static_cast<int>(i);
			bestFrame = slot.frameIndex;
		}
	}
	if (best < 0) return false;

	Slot& slot = m_slots[static_cast<uint32_t>(best)];
	const size_t bytes = sizeof(RuntimeShadowQuery::Result) * slot.count;

	void* mapped = nullptr;
	const D3D12_RANGE readRange{ 0, bytes };
	if (FAILED(slot.readback->Map(0, &readRange, &mapped)) || !mapped)
	{
		m_lastError = "readback map failed";
		return false;
	}
	std::memcpy(outResults, mapped, bytes);
	const D3D12_RANGE wroteNothing{ 0, 0 };
	slot.readback->Unmap(0, &wroteNothing);

	outCount = slot.count;
	outFrameIndex = slot.frameIndex;

	// 同じ結果を何度も配り直さない。次の Dispatch が新しい値を入れる。
	slot.pending = false;
	return true;
}

bool ShadowQueryPass::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	// 起動時に初期化できていなかった（シェーダーエラー等）なら、全体を初期化し直す機会にする。
	if (!(IsReady())) return Init(device);
	return CreatePipelineState(device);
}
