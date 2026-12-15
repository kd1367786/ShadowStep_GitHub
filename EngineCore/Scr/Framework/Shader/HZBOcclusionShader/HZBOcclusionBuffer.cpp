#include "Pch.h"
#include "HZBOcclusionBuffer.h"

#include "Framework/Graphics/Pipeline/ResourceStateUtil.h"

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
			OutputDebugStringW((L"[HZB] Shader compile failed: " + path + L"\n").c_str());
			if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			return false;
		}
		return true;
	}

	static void CreateDescriptorTableRange(
		D3D12_DESCRIPTOR_RANGE& range,
		D3D12_DESCRIPTOR_RANGE_TYPE type,
		UINT baseRegister)
	{
		range.RangeType = type;
		range.NumDescriptors = 1;
		range.BaseShaderRegister = baseRegister;
		range.RegisterSpace = 0;
		range.OffsetInDescriptorsFromTableStart = 0;
	}
}

bool HZBOcclusionBuffer::Init(uint32_t sourceWidth, uint32_t sourceHeight, uint32_t resolutionDivisor)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("HZBOcclusion", [this]() { return ReloadPipelines(); });

	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;

	m_sourceWidth = (std::max)(1u, sourceWidth);
	m_sourceHeight = (std::max)(1u, sourceHeight);
	m_resolutionDivisor = (std::max)(1u, (std::min)(resolutionDivisor, 8u));

	// HZBはmeshlet単位の粗いOcclusion判定用なので、フル解像度で作るとコストの割に効果が薄い。
	// 既定は1/4解像度。必要になったらImGui側から再初期化して上げる。
	m_width = (std::max)(1u, (m_sourceWidth + m_resolutionDivisor - 1u) / m_resolutionDivisor);
	m_height = (std::max)(1u, (m_sourceHeight + m_resolutionDivisor - 1u) / m_resolutionDivisor);

	const uint32_t maxSide = (std::max)(m_width, m_height);
	m_mipCount = 1;
	while ((1u << m_mipCount) < maxSide && m_mipCount < 12u)
		++m_mipCount;

	if (!CreateResource(device)) { Term(); return false; }
	if (!CreateDescriptors(device)) { Term(); return false; }
	if (!CreateRootSignature(device)) { Term(); return false; }
	if (!CreatePipelineState(device)) { Term(); return false; }
	return true;
}

void HZBOcclusionBuffer::Term()
{
	m_shaderReload.Reset();
	for (UINT idx : m_mipUavIndices)
	{
		if (idx != UINT32_MAX) gSrvAllocator.Free(idx);
	}
	m_mipUavIndices.clear();

	for (UINT idx : m_mipSrvIndices)
	{
		if (idx != UINT32_MAX) gSrvAllocator.Free(idx);
	}
	m_mipSrvIndices.clear();

	if (m_srvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_srvIndex);
		m_srvIndex = UINT32_MAX;
	}

	m_texture.Reset();
	m_pso.Reset();
	m_rootSig.Reset();
	m_sourceWidth = 0;
	m_sourceHeight = 0;
	m_width = 0;
	m_height = 0;
	m_mipCount = 0;
	m_resolutionDivisor = 4;
	m_state = D3D12_RESOURCE_STATE_COMMON;
	m_mipStates.clear();
	m_validForSampling = false;
}

bool HZBOcclusionBuffer::CreateResource(ID3D12Device* device)
{
	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;
	heap.CreationNodeMask = 1;
	heap.VisibleNodeMask = 1;

	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Width = m_width;
	desc.Height = m_height;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = static_cast<UINT16>(m_mipCount);
	desc.Format = DXGI_FORMAT_R32_FLOAT;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

	const HRESULT hr = device->CreateCommittedResource(
		&heap,
		D3D12_HEAP_FLAG_NONE,
		&desc,
		D3D12_RESOURCE_STATE_COMMON,
		nullptr,
		IID_PPV_ARGS(m_texture.ReleaseAndGetAddressOf()));

	m_state = D3D12_RESOURCE_STATE_COMMON;
	m_mipStates.assign(m_mipCount, D3D12_RESOURCE_STATE_COMMON);
	return SUCCEEDED(hr);
}

bool HZBOcclusionBuffer::CreateDescriptors(ID3D12Device* device)
{
	if (!device || !gSrvAllocator.GetHeap()) return false;

	m_srvIndex = gSrvAllocator.Allocate();
	if (m_srvIndex == UINT32_MAX) return false;

	D3D12_SHADER_RESOURCE_VIEW_DESC srvAll{};
	srvAll.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srvAll.Format = DXGI_FORMAT_R32_FLOAT;
	srvAll.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srvAll.Texture2D.MostDetailedMip = 0;
	srvAll.Texture2D.MipLevels = m_mipCount;
	srvAll.Texture2D.PlaneSlice = 0;
	srvAll.Texture2D.ResourceMinLODClamp = 0.0f;
	device->CreateShaderResourceView(m_texture.Get(), &srvAll, gSrvAllocator.GetCpuHandle(m_srvIndex));

	m_mipSrvIndices.assign(m_mipCount, UINT32_MAX);
	m_mipUavIndices.assign(m_mipCount, UINT32_MAX);

	for (uint32_t mip = 0; mip < m_mipCount; ++mip)
	{
		const UINT srvIndex = gSrvAllocator.Allocate();
		const UINT uavIndex = gSrvAllocator.Allocate();
		if (srvIndex == UINT32_MAX || uavIndex == UINT32_MAX)
		{
			if (srvIndex != UINT32_MAX) gSrvAllocator.Free(srvIndex);
			if (uavIndex != UINT32_MAX) gSrvAllocator.Free(uavIndex);
			return false;
		}

		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = DXGI_FORMAT_R32_FLOAT;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MostDetailedMip = mip;
		srv.Texture2D.MipLevels = 1;
		srv.Texture2D.PlaneSlice = 0;
		srv.Texture2D.ResourceMinLODClamp = 0.0f;
		device->CreateShaderResourceView(m_texture.Get(), &srv, gSrvAllocator.GetCpuHandle(srvIndex));

		D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
		uav.Format = DXGI_FORMAT_R32_FLOAT;
		uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		uav.Texture2D.MipSlice = mip;
		uav.Texture2D.PlaneSlice = 0;
		device->CreateUnorderedAccessView(m_texture.Get(), nullptr, &uav, gSrvAllocator.GetCpuHandle(uavIndex));

		m_mipSrvIndices[mip] = srvIndex;
		m_mipUavIndices[mip] = uavIndex;
	}

	return true;
}

bool HZBOcclusionBuffer::CreateRootSignature(ID3D12Device* device)
{
	if (!device) return false;

	D3D12_DESCRIPTOR_RANGE ranges[2]{};
	CreateDescriptorTableRange(ranges[0], D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0);
	CreateDescriptorTableRange(ranges[1], D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0);

	D3D12_ROOT_PARAMETER params[3]{};
	params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
	params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[0].Constants.ShaderRegister = 0;
	params[0].Constants.RegisterSpace = 0;
	params[0].Constants.Num32BitValues = 4;

	params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[1].DescriptorTable.NumDescriptorRanges = 1;
	params[1].DescriptorTable.pDescriptorRanges = &ranges[0];

	params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[2].DescriptorTable.NumDescriptorRanges = 1;
	params[2].DescriptorTable.pDescriptorRanges = &ranges[1];

	D3D12_ROOT_SIGNATURE_DESC desc{};
	desc.NumParameters = _countof(params);
	desc.pParameters = params;
	desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

	ComPtr<ID3DBlob> blob;
	ComPtr<ID3DBlob> error;
	const HRESULT hrSerialize = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), error.GetAddressOf());
	if (FAILED(hrSerialize))
	{
		if (error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
		return false;
	}

	return SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(m_rootSig.ReleaseAndGetAddressOf())));
}

bool HZBOcclusionBuffer::CreatePipelineState(ID3D12Device* device)
{
	if (!device || !m_rootSig) return false;

	ComPtr<ID3DBlob> cs;
	if (!CompileShaderFromFile(L"EngineCore/Scr/Framework/Shader/HZBOcclusionShader/HZB_Build_CS.hlsl", "main", "cs_5_1", cs))
		return false;

	D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
	desc.pRootSignature = m_rootSig.Get();
	desc.CS.pShaderBytecode = cs->GetBufferPointer();
	desc.CS.BytecodeLength = cs->GetBufferSize();

	return SUCCEEDED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(m_pso.ReleaseAndGetAddressOf())));
}

uint32_t HZBOcclusionBuffer::GetMipWidth(uint32_t mip) const
{
	return (std::max)(1u, m_width >> mip);
}

uint32_t HZBOcclusionBuffer::GetMipHeight(uint32_t mip) const
{
	return (std::max)(1u, m_height >> mip);
}

bool HZBOcclusionBuffer::Build(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE sourceDepthSrv)
{
	if (!cmd || !IsReady() || sourceDepthSrv.ptr == 0 || m_mipCount == 0)
		return false;

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	cmd->SetComputeRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());

	for (uint32_t mip = 0; mip < m_mipCount; ++mip)
	{
		if (m_mipStates.size() != m_mipCount)
			m_mipStates.assign(m_mipCount, D3D12_RESOURCE_STATE_COMMON);

		TransitionResource(cmd, m_texture.Get(), m_mipStates[mip], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, mip);

		const uint32_t srcW = (mip == 0) ? m_sourceWidth : GetMipWidth(mip - 1);
		const uint32_t srcH = (mip == 0) ? m_sourceHeight : GetMipHeight(mip - 1);
		const uint32_t dstW = GetMipWidth(mip);
		const uint32_t dstH = GetMipHeight(mip);

		const UINT cb[4] = { srcW, srcH, dstW, dstH };
		cmd->SetComputeRoot32BitConstants(0, 4, cb, 0);
		cmd->SetComputeRootDescriptorTable(1, (mip == 0) ? sourceDepthSrv : gSrvAllocator.GetGpuHandle(m_mipSrvIndices[mip - 1]));
		cmd->SetComputeRootDescriptorTable(2, gSrvAllocator.GetGpuHandle(m_mipUavIndices[mip]));

		cmd->Dispatch((dstW + 7u) / 8u, (dstH + 7u) / 8u, 1u);

		D3D12_RESOURCE_BARRIER uav{};
		uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
		uav.UAV.pResource = m_texture.Get();
		cmd->ResourceBarrier(1, &uav);

		TransitionResource(cmd, m_texture.Get(), m_mipStates[mip], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, mip);
	}

	m_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	m_validForSampling = true;
	return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE HZBOcclusionBuffer::GetSrvCpuHandle() const
{
	D3D12_CPU_DESCRIPTOR_HANDLE h{};
	if (m_srvIndex == UINT32_MAX) return h;
	return gSrvAllocator.GetCpuHandle(m_srvIndex);
}

D3D12_GPU_DESCRIPTOR_HANDLE HZBOcclusionBuffer::GetSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE h{};
	if (m_srvIndex == UINT32_MAX) return h;
	return gSrvAllocator.GetGpuHandle(m_srvIndex);
}

bool HZBOcclusionBuffer::ReloadPipelines()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;
	if (!m_rootSig) return true; // まだ Init されていない（解像度が決まった時に FrameRenderer が作る）
	return CreatePipelineState(device);
}
