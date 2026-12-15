#include "Pch.h"
#include "ScreenParticleRenderer.h"

#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Graphics/Device/DescriptorAllocator.h"
#include "Framework/Graphics/Pipeline/PipelineState.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/ShaderManager.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"

#pragma comment(lib, "d3dcompiler.lib")

extern DescriptorAllocator gSrvAllocator;

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
	constexpr const wchar_t* kScreenShaderPath = L"EngineCore/Scr/Framework/Shader/ParticleShader/ScreenParticle.hlsl";
	constexpr const wchar_t* kWorldShaderPath = L"EngineCore/Scr/Framework/Shader/ParticleShader/WorldParticle.hlsl";
	// 1フレームに使う量（CPUの粒 64B x 数千 + 新しいGPUの粒 + 定数）より十分大きく取る。
	constexpr std::size_t kUploadRingBytes = 16ull * 1024ull * 1024ull;
	constexpr std::size_t kUploadAlign = 256;
	constexpr std::uint32_t kComputeGroupSize = 64;
	constexpr std::uint32_t kMaxPoolCapacity = 1u << 20;
	// 深度で隠す時の余裕（m）。
	constexpr float kOcclusionBias = 0.05f;

	// 描画の定数（HLSL の cbParticleDraw と同じ並び）。
	struct GraphicsConstants
	{
		XMFLOAT4X4 viewProj;
		XMFLOAT4 screen;
		XMFLOAT4 scale;
		XMFLOAT4 params;
		XMFLOAT4 limits;
		std::uint32_t key[4];
		XMFLOAT4 depth;
		XMFLOAT4 glow;
		XMFLOAT4 fieldCenter;
		XMFLOAT4 fieldExtents;
		XMFLOAT4 palette[4];
	};

	// 画面上の粒のシミュレーションの定数（HLSL の cbSimulate。ルート定数で渡す）。
	struct SimulateConstants
	{
		std::uint32_t capacity;
		std::uint32_t spawnCount;
		std::uint32_t spawnBase;
		std::uint32_t pad0;
		float dt;
		float pad1[3];
	};
	static_assert(sizeof(SimulateConstants) == 32, "SimulateConstants must be 8 DWORDs");

	// 3Dの光の粒・漂う光のシミュレーションの定数（HLSL の cbWorldSim と同じ並び）。
	struct WorldSimConstants
	{
		std::uint32_t counts[4];
		XMFLOAT4 time;
		XMFLOAT4 breeze;
		XMFLOAT4 fieldCenter;
		XMFLOAT4 fieldExtents;
		XMFLOAT4 chest;
		XMFLOAT4 playerVel;
		XMFLOAT4 shock[4];
		XMFLOAT4 shockRadius;
		XMFLOAT4X4 viewProj;
		XMFLOAT4 depth;
		XMFLOAT4 paletteWeights;
		std::uint32_t seed[4];
	};

	std::size_t AlignUp(std::size_t v, std::size_t a) { return (v + a - 1) & ~(a - 1); }

	std::filesystem::path GetExeDir()
	{
		wchar_t path[MAX_PATH] = {};
		const DWORD n = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
		if (n == 0) return {};
		return std::filesystem::path(std::wstring(path, path + n)).parent_path();
	}

	// 作業フォルダー・exe の場所とその親を順に探す（HZB のシェーダーと同じ探し方）。
	std::wstring ResolveShaderPath(const std::wstring& relative)
	{
		std::error_code ec;
		std::vector<std::filesystem::path> roots;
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
		const auto cwd = std::filesystem::current_path(ec);
		if (!cwd.empty()) addParents(cwd);
		const auto exeDir = GetExeDir();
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

	bool CompileShader(const wchar_t* file, const char* entry, const char* target, const D3D_SHADER_MACRO* defines, ComPtr<ID3DBlob>& out)
	{
		const std::wstring path = ResolveShaderPath(file);
		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
		flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
		ComPtr<ID3DBlob> errors;
		const HRESULT hr = CachedD3DCompileFromFile(
			path.c_str(), defines, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, flags, 0,
			out.ReleaseAndGetAddressOf(), errors.GetAddressOf());
		if (FAILED(hr))
		{
			OutputDebugStringW((L"[ScreenParticle] Shader compile failed: " + path + L"\n").c_str());
			if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			return false;
		}
		return true;
	}

	bool SerializeRootSignature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc, ComPtr<ID3D12RootSignature>& out)
	{
		ComPtr<ID3DBlob> blob;
		ComPtr<ID3DBlob> err;
		if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), err.GetAddressOf())))
		{
			if (err) OutputDebugStringA(static_cast<const char*>(err->GetBufferPointer()));
			return false;
		}
		return SUCCEEDED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(out.ReleaseAndGetAddressOf())));
	}

	std::uint32_t StrideOf(GpuPoolKind kind)
	{
		switch (kind)
		{
		case GpuPoolKind::World: return sizeof(GpuWorldParticle);
		case GpuPoolKind::Mote: return sizeof(GpuMote);
		case GpuPoolKind::Screen:
		default: return sizeof(GpuScreenParticle);
		}
	}

	XMFLOAT4 ScreenConstants()
	{
		const float halfW = Sprite2DCanvas::Width() * 0.5f;
		const float halfH = Sprite2DCanvas::Height() * 0.5f;
		return XMFLOAT4(halfW, halfH, halfW > 0.0f ? 1.0f / halfW : 0.0f, halfH > 0.0f ? 1.0f / halfH : 0.0f);
	}

	XMFLOAT4X4 Transposed(const XMFLOAT4X4& m)
	{
		XMFLOAT4X4 out{};
		XMStoreFloat4x4(&out, XMMatrixTranspose(XMLoadFloat4x4(&m)));
		return out;
	}
}

// =====================================================================
// 初期化
// =====================================================================
bool ScreenParticleRenderer::Init()
{
	Term();
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;
	if (!CreateRootSignatures() || !CreatePipelines() || !CreateUploadRing())
	{
		OutputDebugStringA("[ScreenParticle] Init failed. Screen particles fall back to per-sprite drawing.\n");
		Term();
		return false;
	}
	m_ready = true;
	return true;
}

void ScreenParticleRenderer::Term()
{
	m_ready = false;
	if (m_uploadBuffer && m_uploadCpu) m_uploadBuffer->Unmap(0, nullptr);
	m_uploadCpu = nullptr;
	m_uploadBuffer.Reset();
	m_uploadSize = 0;
	m_uploadHead = 0;
	m_uploadUsed = 0;
	m_uploadSegments.clear();
	m_segmentBytes = 0;
	m_currentFence = 0;
	m_pools.clear();
	for (auto& row : m_graphicsPso)
		for (auto& pso : row) pso.Reset();
	m_clearPso.Reset();
	m_spawnPso.Reset();
	m_updatePso.Reset();
	m_worldClearPso.Reset();
	m_worldSpawnPso.Reset();
	m_worldUpdatePso.Reset();
	m_moteSeedPso.Reset();
	m_moteUpdatePso.Reset();
	m_graphicsRootSig.Reset();
	m_computeRootSig.Reset();
	m_worldComputeRootSig.Reset();
	m_sceneDepthSrv = {};
	m_sceneDepthFence = 0;
	m_boundGraphics = -1;
	m_spriteStateDirty = false;
}

bool ScreenParticleRenderer::CreateRootSignatures()
{
	auto* dev = Dx12Device::Instance().GetDevice();

	// 描画: [0] 定数 b0, [1] 粒のバッファ t0（VS）, [2] 画像 t1（PS）, [3] シーン深度 t2（VS）, 線形サンプラー s0。
	{
		D3D12_DESCRIPTOR_RANGE texRange{};
		texRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		texRange.NumDescriptors = 1;
		texRange.BaseShaderRegister = 1;
		D3D12_DESCRIPTOR_RANGE depthRange = texRange;
		depthRange.BaseShaderRegister = 2;

		D3D12_ROOT_PARAMETER params[4]{};
		params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[0].Descriptor.ShaderRegister = 0;
		params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
		params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
		params[1].Descriptor.ShaderRegister = 0;
		params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		params[2].DescriptorTable.NumDescriptorRanges = 1;
		params[2].DescriptorTable.pDescriptorRanges = &texRange;
		params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
		params[3].DescriptorTable.NumDescriptorRanges = 1;
		params[3].DescriptorTable.pDescriptorRanges = &depthRange;

		D3D12_STATIC_SAMPLER_DESC sampler{};
		sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		sampler.MaxAnisotropy = 1;
		sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
		sampler.MaxLOD = D3D12_FLOAT32_MAX;
		sampler.ShaderRegister = 0;
		sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

		D3D12_ROOT_SIGNATURE_DESC desc{};
		desc.NumParameters = _countof(params);
		desc.pParameters = params;
		desc.NumStaticSamplers = 1;
		desc.pStaticSamplers = &sampler;
		desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
		if (!SerializeRootSignature(dev, desc, m_graphicsRootSig)) return false;
	}

	// 画面上の粒のシミュレーション: [0] ルート定数 b0（8 DWORD）, [1] プール u0, [2] 新しい粒 t0。
	{
		D3D12_ROOT_PARAMETER params[3]{};
		params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[0].Constants.ShaderRegister = 0;
		params[0].Constants.Num32BitValues = sizeof(SimulateConstants) / 4;
		params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
		params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[1].Descriptor.ShaderRegister = 0;
		params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
		params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[2].Descriptor.ShaderRegister = 0;

		D3D12_ROOT_SIGNATURE_DESC desc{};
		desc.NumParameters = _countof(params);
		desc.pParameters = params;
		desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
		if (!SerializeRootSignature(dev, desc, m_computeRootSig)) return false;
	}

	// 3Dの光の粒・漂う光のシミュレーション: [0] 定数 b0, [1] プール u0, [2] 新しい粒 t0, [3] シーン深度 t1。
	{
		D3D12_DESCRIPTOR_RANGE depthRange{};
		depthRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		depthRange.NumDescriptors = 1;
		depthRange.BaseShaderRegister = 1;

		D3D12_ROOT_PARAMETER params[4]{};
		params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[0].Descriptor.ShaderRegister = 0;
		params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
		params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[1].Descriptor.ShaderRegister = 0;
		params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
		params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[2].Descriptor.ShaderRegister = 0;
		params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		params[3].DescriptorTable.NumDescriptorRanges = 1;
		params[3].DescriptorTable.pDescriptorRanges = &depthRange;

		D3D12_ROOT_SIGNATURE_DESC desc{};
		desc.NumParameters = _countof(params);
		desc.pParameters = params;
		desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
		if (!SerializeRootSignature(dev, desc, m_worldComputeRootSig)) return false;
	}
	return true;
}

bool ScreenParticleRenderer::CreatePipelines()
{
	auto* dev = Dx12Device::Instance().GetDevice();

	const D3D_SHADER_MACRO gpuDefines[] = { { "SP_GPU_PATH", "1" }, { nullptr, nullptr } };
	const D3D_SHADER_MACRO computeDefines[] = { { "SP_COMPUTE", "1" }, { nullptr, nullptr } };
	const D3D_SHADER_MACRO moteDefines[] = { { "WP_MOTE", "1" }, { nullptr, nullptr } };
	const D3D_SHADER_MACRO worldComputeDefines[] = { { "WP_COMPUTE", "1" }, { nullptr, nullptr } };
	const D3D_SHADER_MACRO moteComputeDefines[] = { { "WP_COMPUTE", "1" }, { "WP_MOTE", "1" }, { nullptr, nullptr } };

	ComPtr<ID3DBlob> vsCpu, vsGpu, vsWorld, vsMote, ps;
	ComPtr<ID3DBlob> csClear, csSpawn, csUpdate, csWorldClear, csWorldSpawn, csWorldUpdate, csMoteSeed, csMoteUpdate;
	if (!CompileShader(kScreenShaderPath, "VS_Cpu", "vs_5_1", nullptr, vsCpu)) return false;
	if (!CompileShader(kScreenShaderPath, "VS_Gpu", "vs_5_1", gpuDefines, vsGpu)) return false;
	if (!CompileShader(kScreenShaderPath, "PS", "ps_5_1", nullptr, ps)) return false;
	if (!CompileShader(kScreenShaderPath, "CS_Clear", "cs_5_1", computeDefines, csClear)) return false;
	if (!CompileShader(kScreenShaderPath, "CS_Spawn", "cs_5_1", computeDefines, csSpawn)) return false;
	if (!CompileShader(kScreenShaderPath, "CS_Update", "cs_5_1", computeDefines, csUpdate)) return false;
	if (!CompileShader(kWorldShaderPath, "VS_World", "vs_5_1", nullptr, vsWorld)) return false;
	if (!CompileShader(kWorldShaderPath, "VS_Mote", "vs_5_1", moteDefines, vsMote)) return false;
	if (!CompileShader(kWorldShaderPath, "CS_WorldClear", "cs_5_1", worldComputeDefines, csWorldClear)) return false;
	if (!CompileShader(kWorldShaderPath, "CS_WorldSpawn", "cs_5_1", worldComputeDefines, csWorldSpawn)) return false;
	if (!CompileShader(kWorldShaderPath, "CS_WorldUpdate", "cs_5_1", worldComputeDefines, csWorldUpdate)) return false;
	if (!CompileShader(kWorldShaderPath, "CS_MoteSeed", "cs_5_1", moteComputeDefines, csMoteSeed)) return false;
	if (!CompileShader(kWorldShaderPath, "CS_MoteUpdate", "cs_5_1", moteComputeDefines, csMoteUpdate)) return false;

	// SpriteShader と同じ出力先（Sprite2D パスの RT）・深度なし。頂点は SV_VertexID から作るので入力レイアウトなし。
	GraphicsPipelineDesc d{};
	d.inputElements = nullptr;
	d.inputElementCount = 0;
	d.depthMode = DepthMode::ZDisable;
	d.cullMode = D3D12_CULL_MODE_NONE;
	d.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

	ID3DBlob* vs[4] = { vsCpu.Get(), vsGpu.Get(), vsWorld.Get(), vsMote.Get() };
	for (int path = 0; path < 4; ++path)
	{
		for (int additive = 0; additive < 2; ++additive)
		{
			d.blendMode = additive ? BlendMode::AlphaAdditive : BlendMode::Alpha;
			if (!CreateGraphicsPipelineState(dev, m_graphicsRootSig.Get(), d, vs[path], ps.Get(), m_graphicsPso[path][additive]))
				return false;
		}
	}

	auto makeCompute = [&](ID3D12RootSignature* root, ID3DBlob* cs, ComPtr<ID3D12PipelineState>& out)
	{
		D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
		desc.pRootSignature = root;
		desc.CS.pShaderBytecode = cs->GetBufferPointer();
		desc.CS.BytecodeLength = cs->GetBufferSize();
		return SUCCEEDED(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(out.ReleaseAndGetAddressOf())));
	};
	ID3D12RootSignature* screenRoot = m_computeRootSig.Get();
	ID3D12RootSignature* worldRoot = m_worldComputeRootSig.Get();
	return makeCompute(screenRoot, csClear.Get(), m_clearPso) &&
		makeCompute(screenRoot, csSpawn.Get(), m_spawnPso) &&
		makeCompute(screenRoot, csUpdate.Get(), m_updatePso) &&
		makeCompute(worldRoot, csWorldClear.Get(), m_worldClearPso) &&
		makeCompute(worldRoot, csWorldSpawn.Get(), m_worldSpawnPso) &&
		makeCompute(worldRoot, csWorldUpdate.Get(), m_worldUpdatePso) &&
		makeCompute(worldRoot, csMoteSeed.Get(), m_moteSeedPso) &&
		makeCompute(worldRoot, csMoteUpdate.Get(), m_moteUpdatePso);
}

bool ScreenParticleRenderer::CreateUploadRing()
{
	auto* dev = Dx12Device::Instance().GetDevice();

	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_UPLOAD;
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = kUploadRingBytes;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_UNKNOWN;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
		nullptr, IID_PPV_ARGS(m_uploadBuffer.ReleaseAndGetAddressOf()))))
	{
		return false;
	}
	m_uploadBuffer->SetName(L"ScreenParticleUploadRing");

	D3D12_RANGE readRange{ 0, 0 };
	void* mapped = nullptr;
	if (FAILED(m_uploadBuffer->Map(0, &readRange, &mapped)) || !mapped) return false;
	m_uploadCpu = static_cast<std::uint8_t*>(mapped);
	m_uploadSize = kUploadRingBytes;
	m_uploadHead = 0;
	m_uploadUsed = 0;
	return true;
}

// =====================================================================
// フレームの区切りとアップロードリング
// =====================================================================
void ScreenParticleRenderer::BeginFrameIfNeeded()
{
	auto& device = Dx12Device::Instance();
	// 今記録しているコマンドは、この値の Signal で終わったことがわかる。値が変わったら新しいフレーム。
	const std::uint64_t fence = device.GetNextFenceValue();
	if (fence != m_currentFence)
	{
		if (m_segmentBytes > 0) m_uploadSegments.push_back({ m_currentFence, m_segmentBytes });
		m_segmentBytes = 0;
		m_currentFence = fence;
		++m_frameSerial;
		m_lastStats = m_stats;
		m_stats = {};
		// コマンドリストは毎フレーム作り直されるので、積んだ状態も忘れる。
		m_boundGraphics = -1;
		m_spriteStateDirty = false;
	}

	// GPU が終えたフレームの分を返す。
	const std::uint64_t completed = device.GetCompletedFenceValue();
	while (!m_uploadSegments.empty() && m_uploadSegments.front().fence <= completed)
	{
		m_uploadUsed -= (std::min)(m_uploadUsed, m_uploadSegments.front().bytes);
		m_uploadSegments.pop_front();
	}
}

bool ScreenParticleRenderer::AllocateUpload(std::size_t bytes, UploadAllocation& out)
{
	BeginFrameIfNeeded();
	bytes = AlignUp((std::max)(bytes, std::size_t(1)), kUploadAlign);
	if (!m_uploadCpu || bytes > m_uploadSize) return false;

	std::size_t start = m_uploadHead;
	std::size_t wasted = 0;
	if (start + bytes > m_uploadSize)
	{
		// 末尾に入りきらなければ先頭へ戻る。残りの端は使わずに捨てる（このフレームの分として返す）。
		wasted = m_uploadSize - start;
		start = 0;
	}
	if (m_uploadUsed + wasted + bytes > m_uploadSize)
	{
		// GPU がまだ読んでいる領域しか残っていない。描かずに捨てる（壊れた絵を出すよりよい）。
		return false;
	}

	m_uploadHead = start + bytes;
	if (m_uploadHead >= m_uploadSize) m_uploadHead = 0;
	m_uploadUsed += wasted + bytes;
	m_segmentBytes += wasted + bytes;
	out.cpu = m_uploadCpu + start;
	out.gpu = m_uploadBuffer->GetGPUVirtualAddress() + start;
	return true;
}

// =====================================================================
// シーンの深度
// =====================================================================
void ScreenParticleRenderer::SetSceneDepth(D3D12_GPU_DESCRIPTOR_HANDLE srv)
{
	m_sceneDepthSrv = srv;
	m_sceneDepthFence = Dx12Device::Instance().GetNextFenceValue();
}

bool ScreenParticleRenderer::HasSceneDepth() const
{
	return DepthAvailable();
}

bool ScreenParticleRenderer::DepthAvailable() const
{
	// 渡されたのが今のフレームの時だけ使う（前のフレームの深度で隠すとずれる）。
	return m_sceneDepthSrv.ptr != 0 && m_sceneDepthFence == Dx12Device::Instance().GetNextFenceValue();
}

void ScreenParticleRenderer::BindDepthTable(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE fallback, bool compute)
{
	// 深度が無いフレームは、シェーダー側で読まない（定数の z = 0）。テーブルには有効な SRV を入れておく。
	const D3D12_GPU_DESCRIPTOR_HANDLE handle = DepthAvailable() ? m_sceneDepthSrv : fallback;
	if (compute) cmd->SetComputeRootDescriptorTable(3, handle);
	else cmd->SetGraphicsRootDescriptorTable(3, handle);
}

// =====================================================================
// 描画
// =====================================================================
void ScreenParticleRenderer::BindGraphics(int pso, bool additive)
{
	auto* cmd = Dx12Device::Instance().GetCmdList();
	pso = std::clamp(pso, 0, 3);
	const int state = pso * 2 + (additive ? 1 : 0);
	if (m_boundGraphics < 0)
	{
		cmd->SetGraphicsRootSignature(m_graphicsRootSig.Get());
		cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	}
	if (m_boundGraphics != state)
	{
		cmd->SetPipelineState(m_graphicsPso[pso][additive ? 1 : 0].Get());
		m_boundGraphics = state;
	}
	m_spriteStateDirty = true;
}

void ScreenParticleRenderer::DrawInstances(const Texture& texture, const ScreenParticleInstance* instances, std::uint32_t count, bool additive,
	const float* proj33And43)
{
	if (!m_ready || !instances || count == 0) return;
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;
	const D3D12_GPU_DESCRIPTOR_HANDLE srv = texture.GetSrvGpuHandle();
	if (srv.ptr == 0) return;

	UploadAllocation data{};
	UploadAllocation constants{};
	if (!AllocateUpload(sizeof(ScreenParticleInstance) * count, data)) return;
	if (!AllocateUpload(sizeof(GraphicsConstants), constants)) return;
	std::memcpy(data.cpu, instances, sizeof(ScreenParticleInstance) * count);

	GraphicsConstants cb{};
	cb.screen = ScreenConstants();
	const bool occlusion = proj33And43 && DepthAvailable();
	cb.depth = XMFLOAT4(proj33And43 ? proj33And43[0] : 1.0f, proj33And43 ? proj33And43[1] : 0.0f, occlusion ? 1.0f : 0.0f, kOcclusionBias);
	std::memcpy(constants.cpu, &cb, sizeof(cb));

	BindGraphics(0, additive);
	cmd->SetGraphicsRootConstantBufferView(0, constants.gpu);
	cmd->SetGraphicsRootShaderResourceView(1, data.gpu);
	cmd->SetGraphicsRootDescriptorTable(2, srv);
	BindDepthTable(cmd, srv, false);
	cmd->DrawInstanced(4, count, 0, 0);

	++m_stats.drawCalls;
	m_stats.cpuInstances += count;
}

void ScreenParticleRenderer::EndBatch()
{
	if (!m_spriteStateDirty) return;
	m_spriteStateDirty = false;
	m_boundGraphics = -1;
	// SpriteShader の PSO / ルートシグネチャ / 頂点バッファへ戻す（描画スロットのカウンタは戻さない）。
	ShaderManager::Instance().Sprite2D().Rebind();
}

// =====================================================================
// GPU経路（プール）
// =====================================================================
ScreenParticleRenderer::GpuPool* ScreenParticleRenderer::FindPool(PoolHandle handle)
{
	if (handle == kInvalidPool || handle > m_pools.size()) return nullptr;
	return m_pools[handle - 1].get();
}

const ScreenParticleRenderer::GpuPool* ScreenParticleRenderer::FindPool(PoolHandle handle) const
{
	if (handle == kInvalidPool || handle > m_pools.size()) return nullptr;
	return m_pools[handle - 1].get();
}

ScreenParticleRenderer::PoolHandle ScreenParticleRenderer::CreateGpuPool(std::uint32_t capacity, GpuPoolKind kind)
{
	if (!m_ready) return kInvalidPool;
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return kInvalidPool;
	capacity = std::clamp(capacity, kComputeGroupSize, kMaxPoolCapacity);

	auto pool = std::make_unique<GpuPool>();
	pool->kind = kind;
	pool->capacity = capacity;
	// 漂う光は、まくまで描かない（中身が未定義なので消す処理もいらない）。
	pool->needsClear = (kind != GpuPoolKind::Mote);

	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;
	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = static_cast<UINT64>(StrideOf(kind)) * capacity;
	desc.Height = 1;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_UNKNOWN;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
	if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
		nullptr, IID_PPV_ARGS(pool->buffer.ReleaseAndGetAddressOf()))))
	{
		return kInvalidPool;
	}
	pool->buffer->SetName(kind == GpuPoolKind::Mote ? L"GpuMotePool" : (kind == GpuPoolKind::World ? L"GpuWorldParticlePool" : L"GpuScreenParticlePool"));

	// 空いた枠を使い回す。
	for (std::size_t i = 0; i < m_pools.size(); ++i)
	{
		if (!m_pools[i])
		{
			m_pools[i] = std::move(pool);
			return static_cast<PoolHandle>(i + 1);
		}
	}
	m_pools.push_back(std::move(pool));
	return static_cast<PoolHandle>(m_pools.size());
}

void ScreenParticleRenderer::DestroyGpuPool(PoolHandle handle)
{
	GpuPool* pool = FindPool(handle);
	if (!pool) return;
	// このフレームの描画がまだバッファを読むので、GPU が終えてから解放する。
	if (pool->buffer)
	{
		auto holder = std::make_shared<ComPtr<ID3D12Resource>>(std::move(pool->buffer));
		Dx12Device::Instance().DeferSharedRelease(std::static_pointer_cast<void>(holder));
	}
	m_pools[handle - 1].reset();
}

void ScreenParticleRenderer::ClearGpuPool(PoolHandle handle)
{
	if (GpuPool* pool = FindPool(handle))
	{
		if (pool->kind == GpuPoolKind::Mote)
		{
			pool->moteCount = 0;
			pool->moteSeedPending = 0;
			return;
		}
		pool->needsClear = true;
		pool->head = 0;
	}
}

std::uint32_t ScreenParticleRenderer::GetGpuPoolCapacity(PoolHandle handle) const
{
	const GpuPool* pool = FindPool(handle);
	return pool ? pool->capacity : 0u;
}

void ScreenParticleRenderer::TransitionPool(ID3D12GraphicsCommandList* cmd, GpuPool& pool, D3D12_RESOURCE_STATES next)
{
	// バッファは ExecuteCommandLists が終わると COMMON へ戻る（state decay）。
	// 新しいフレームでは COMMON から始まったものとして扱う。
	if (pool.stateFrame != m_frameSerial)
	{
		pool.state = D3D12_RESOURCE_STATE_COMMON;
		pool.stateFrame = m_frameSerial;
	}
	if (pool.state == next) return;

	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = pool.buffer.Get();
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = pool.state;
	barrier.Transition.StateAfter = next;
	cmd->ResourceBarrier(1, &barrier);
	pool.state = next;
}

void ScreenParticleRenderer::SimulateGpuPool(PoolHandle handle, const GpuScreenParticle* spawns, std::uint32_t spawnCount, float dt)
{
	if (!m_ready) return;
	GpuPool* pool = FindPool(handle);
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!pool || !pool->buffer || !cmd || pool->kind != GpuPoolKind::Screen) return;
	BeginFrameIfNeeded();

	if (!spawns) spawnCount = 0;
	// 容量より多く出したら、後の方（新しい粒）だけを入れる。
	if (spawnCount > pool->capacity)
	{
		spawns += (spawnCount - pool->capacity);
		spawnCount = pool->capacity;
	}

	UploadAllocation spawnData{};
	if (spawnCount > 0)
	{
		if (AllocateUpload(sizeof(GpuScreenParticle) * spawnCount, spawnData))
			std::memcpy(spawnData.cpu, spawns, sizeof(GpuScreenParticle) * spawnCount);
		else
			spawnCount = 0;
	}

	TransitionPool(cmd, *pool, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	cmd->SetComputeRootSignature(m_computeRootSig.Get());
	cmd->SetComputeRootUnorderedAccessView(1, pool->buffer->GetGPUVirtualAddress());
	// t0 は使わない Dispatch でも有効なアドレスを入れておく（デバッグレイヤーの警告を避ける）。
	cmd->SetComputeRootShaderResourceView(2, spawnCount > 0 ? spawnData.gpu : pool->buffer->GetGPUVirtualAddress());

	SimulateConstants sc{};
	sc.capacity = pool->capacity;
	sc.dt = std::isfinite(dt) ? (std::max)(dt, 0.0f) : 0.0f;

	D3D12_RESOURCE_BARRIER uavBarrier{};
	uavBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	uavBarrier.UAV.pResource = pool->buffer.Get();

	const UINT poolGroups = (pool->capacity + kComputeGroupSize - 1) / kComputeGroupSize;
	if (pool->needsClear)
	{
		cmd->SetPipelineState(m_clearPso.Get());
		cmd->SetComputeRoot32BitConstants(0, sizeof(sc) / 4, &sc, 0);
		cmd->Dispatch(poolGroups, 1, 1);
		cmd->ResourceBarrier(1, &uavBarrier);
		pool->needsClear = false;
		pool->head = 0;
		++m_stats.gpuDispatches;
	}

	// 先に新しい粒を入れてから全部を動かす。CPU版（Observe で出して、同じフレームの Simulate で動かす）と同じ順。
	if (spawnCount > 0)
	{
		SimulateConstants spawnConstants = sc;
		spawnConstants.spawnCount = spawnCount;
		spawnConstants.spawnBase = pool->head;
		cmd->SetPipelineState(m_spawnPso.Get());
		cmd->SetComputeRoot32BitConstants(0, sizeof(spawnConstants) / 4, &spawnConstants, 0);
		cmd->Dispatch((spawnCount + kComputeGroupSize - 1) / kComputeGroupSize, 1, 1);
		cmd->ResourceBarrier(1, &uavBarrier);
		pool->head = (pool->head + spawnCount) % pool->capacity;
		++m_stats.gpuDispatches;
		m_stats.gpuSpawns += spawnCount;
	}

	cmd->SetPipelineState(m_updatePso.Get());
	cmd->SetComputeRoot32BitConstants(0, sizeof(sc) / 4, &sc, 0);
	cmd->Dispatch(poolGroups, 1, 1);
	cmd->ResourceBarrier(1, &uavBarrier);
	++m_stats.gpuDispatches;

	// Compute 用のパイプラインを積んだので、描画側の PSO は積み直す。
	m_boundGraphics = -1;
	m_spriteStateDirty = true;
}

void ScreenParticleRenderer::DrawGpuPool(PoolHandle handle, const Texture& texture, const GpuScreenParticleDrawParams& params, bool additive)
{
	if (!m_ready) return;
	GpuPool* pool = FindPool(handle);
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!pool || !pool->buffer || !cmd || pool->needsClear || pool->kind != GpuPoolKind::Screen) return;
	const D3D12_GPU_DESCRIPTOR_HANDLE srv = texture.GetSrvGpuHandle();
	if (srv.ptr == 0) return;

	UploadAllocation constants{};
	if (!AllocateUpload(sizeof(GraphicsConstants), constants)) return;

	GraphicsConstants cb{};
	cb.viewProj = Transposed(params.viewProjection);
	cb.screen = ScreenConstants();
	cb.scale = XMFLOAT4(params.unitPixels, params.referenceDepth, params.depthScaleMin, params.depthScaleMax);
	cb.params = XMFLOAT4(params.sizeScale, params.alphaScale, params.flatSquash, params.ndcCull);
	cb.limits = XMFLOAT4(params.softLimitPixels, params.hardLimitPixels, 0.0f, 0.0f);
	cb.key[0] = params.drawKey;
	cb.key[1] = pool->capacity;
	std::memcpy(constants.cpu, &cb, sizeof(cb));

	TransitionPool(cmd, *pool, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	BindGraphics(1, additive);
	cmd->SetGraphicsRootConstantBufferView(0, constants.gpu);
	cmd->SetGraphicsRootShaderResourceView(1, pool->buffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootDescriptorTable(2, srv);
	BindDepthTable(cmd, srv, false);
	// 粒の数は GPU だけが知っている。プール全体を描き、VS で死んだ粒・別の絵柄の粒をつぶす。
	cmd->DrawInstanced(4, pool->capacity, 0, 0);
	++m_stats.drawCalls;
}

// =====================================================================
// GPU経路（3Dの光の粒・漂う光）
// =====================================================================
void ScreenParticleRenderer::DispatchWorld(ID3D12GraphicsCommandList* cmd, GpuPool& pool, ID3D12PipelineState* pso,
	const void* constants, std::size_t bytes, UINT groups, D3D12_GPU_VIRTUAL_ADDRESS spawns)
{
	UploadAllocation cb{};
	if (!AllocateUpload(bytes, cb)) return;
	std::memcpy(cb.cpu, constants, bytes);

	cmd->SetComputeRootSignature(m_worldComputeRootSig.Get());
	cmd->SetPipelineState(pso);
	cmd->SetComputeRootConstantBufferView(0, cb.gpu);
	cmd->SetComputeRootUnorderedAccessView(1, pool.buffer->GetGPUVirtualAddress());
	cmd->SetComputeRootShaderResourceView(2, spawns ? spawns : pool.buffer->GetGPUVirtualAddress());
	// 深度が無いフレームは定数の z = 0 にしてシェーダー側で読まない。テーブルには何かしら有効なハンドルを入れておく。
	const D3D12_GPU_DESCRIPTOR_HANDLE depth = m_sceneDepthSrv.ptr != 0 ? m_sceneDepthSrv : gSrvAllocator.GetGpuHandle(0);
	cmd->SetComputeRootDescriptorTable(3, depth);
	cmd->Dispatch((std::max)(groups, 1u), 1, 1);

	D3D12_RESOURCE_BARRIER uavBarrier{};
	uavBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	uavBarrier.UAV.pResource = pool.buffer.Get();
	cmd->ResourceBarrier(1, &uavBarrier);
	++m_stats.gpuDispatches;
}

void ScreenParticleRenderer::SimulateWorldPool(PoolHandle handle, const GpuWorldParticle* spawns, std::uint32_t spawnCount, const GpuWorldSimParams& params)
{
	if (!m_ready) return;
	GpuPool* pool = FindPool(handle);
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!pool || !pool->buffer || !cmd || pool->kind != GpuPoolKind::World) return;
	BeginFrameIfNeeded();

	if (!spawns) spawnCount = 0;
	if (spawnCount > pool->capacity)
	{
		spawns += (spawnCount - pool->capacity);
		spawnCount = pool->capacity;
	}
	UploadAllocation spawnData{};
	if (spawnCount > 0)
	{
		if (AllocateUpload(sizeof(GpuWorldParticle) * spawnCount, spawnData))
			std::memcpy(spawnData.cpu, spawns, sizeof(GpuWorldParticle) * spawnCount);
		else
			spawnCount = 0;
	}

	TransitionPool(cmd, *pool, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

	WorldSimConstants sc{};
	sc.counts[0] = pool->capacity;
	const float dt = std::isfinite(params.dt) ? (std::max)(params.dt, 0.0f) : 0.0f;
	sc.time = XMFLOAT4(dt, dt, 0.0f, params.time);
	sc.breeze = XMFLOAT4((std::max)(params.breezeStrength, 0.0f), 0.0f, 0.0f, 0.0f);
	const UINT poolGroups = (pool->capacity + kComputeGroupSize - 1) / kComputeGroupSize;

	if (pool->needsClear)
	{
		DispatchWorld(cmd, *pool, m_worldClearPso.Get(), &sc, sizeof(sc), poolGroups, 0);
		pool->needsClear = false;
		pool->head = 0;
	}
	if (spawnCount > 0)
	{
		WorldSimConstants spawnConstants = sc;
		spawnConstants.counts[1] = spawnCount;
		spawnConstants.counts[2] = pool->head;
		DispatchWorld(cmd, *pool, m_worldSpawnPso.Get(), &spawnConstants, sizeof(spawnConstants),
			(spawnCount + kComputeGroupSize - 1) / kComputeGroupSize, spawnData.gpu);
		pool->head = (pool->head + spawnCount) % pool->capacity;
		m_stats.gpuSpawns += spawnCount;
	}
	DispatchWorld(cmd, *pool, m_worldUpdatePso.Get(), &sc, sizeof(sc), poolGroups, 0);

	m_boundGraphics = -1;
	m_spriteStateDirty = true;
}

void ScreenParticleRenderer::SeedMotePool(PoolHandle handle, const GpuMoteSeedParams& params)
{
	GpuPool* pool = FindPool(handle);
	if (!pool || pool->kind != GpuPoolKind::Mote) return;
	pool->moteSeed = params;
	pool->moteSeed.count = (std::min)(params.count, pool->capacity);
	pool->moteSeedPending = 1;
	pool->moteCount = pool->moteSeed.count;
}

std::uint32_t ScreenParticleRenderer::GetMoteCount(PoolHandle handle) const
{
	const GpuPool* pool = FindPool(handle);
	return (pool && pool->kind == GpuPoolKind::Mote) ? pool->moteCount : 0u;
}

void ScreenParticleRenderer::SimulateMotePool(PoolHandle handle, const GpuMoteSimParams& params)
{
	if (!m_ready) return;
	GpuPool* pool = FindPool(handle);
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!pool || !pool->buffer || !cmd || pool->kind != GpuPoolKind::Mote) return;
	BeginFrameIfNeeded();
	if (pool->moteCount == 0) return;

	TransitionPool(cmd, *pool, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

	WorldSimConstants sc{};
	sc.counts[0] = pool->capacity;
	sc.counts[1] = pool->moteCount;
	sc.counts[3] = (std::min)(params.shockCount, 4u);
	const float dt = std::isfinite(params.dt) ? (std::max)(params.dt, 0.0f) : 0.0f;
	const float flowDt = std::isfinite(params.flowDt) ? params.flowDt : 0.0f;
	sc.time = XMFLOAT4(dt, flowDt, params.flowTime, params.time);
	sc.breeze = XMFLOAT4(0.0f, params.hasPlayer ? 1.0f : 0.0f, (std::max)(params.interaction, 0.0f), (std::max)(params.interactionRadius, 0.1f));
	sc.fieldCenter = XMFLOAT4(params.fieldCenter.x, params.fieldCenter.y, params.fieldCenter.z, 0.0f);
	sc.fieldExtents = XMFLOAT4(params.fieldExtents.x, params.fieldExtents.y, params.fieldExtents.z, 0.0f);
	sc.chest = XMFLOAT4(params.chest.x, params.chest.y, params.chest.z, 0.0f);
	sc.playerVel = XMFLOAT4(params.playerVelocity.x, params.playerVelocity.y, params.playerVelocity.z, 0.0f);
	for (int i = 0; i < 4; ++i) sc.shock[i] = params.shocks[i];
	sc.shockRadius = XMFLOAT4(params.shockRadius[0], params.shockRadius[1], params.shockRadius[2], params.shockRadius[3]);
	sc.viewProj = Transposed(params.viewProjection);
	sc.depth = XMFLOAT4(params.proj33, params.proj43, (params.occlusion && DepthAvailable()) ? 1.0f : 0.0f, kOcclusionBias);

	if (pool->moteSeedPending)
	{
		WorldSimConstants seed = sc;
		seed.counts[0] = pool->moteSeed.count;
		seed.fieldCenter = XMFLOAT4(pool->moteSeed.center.x, pool->moteSeed.center.y, pool->moteSeed.center.z, 0.0f);
		seed.fieldExtents = XMFLOAT4(pool->moteSeed.extents.x, pool->moteSeed.extents.y, pool->moteSeed.extents.z, 0.0f);
		seed.paletteWeights = XMFLOAT4(pool->moteSeed.paletteWeights[0], pool->moteSeed.paletteWeights[1],
			pool->moteSeed.paletteWeights[2], pool->moteSeed.paletteWeights[3]);
		seed.seed[0] = pool->moteSeed.seed;
		DispatchWorld(cmd, *pool, m_moteSeedPso.Get(), &seed, sizeof(seed),
			(pool->moteSeed.count + kComputeGroupSize - 1) / kComputeGroupSize, 0);
		pool->moteSeedPending = 0;
	}

	DispatchWorld(cmd, *pool, m_moteUpdatePso.Get(), &sc, sizeof(sc),
		(pool->moteCount + kComputeGroupSize - 1) / kComputeGroupSize, 0);
	m_stats.gpuMotes += pool->moteCount;

	m_boundGraphics = -1;
	m_spriteStateDirty = true;
}

namespace
{
	GraphicsConstants MakeGlowConstants(const GlowDrawParams& params, std::uint32_t count, bool depthAvailable, float bias)
	{
		GraphicsConstants cb{};
		cb.viewProj = Transposed(params.viewProjection);
		cb.screen = ScreenConstants();
		cb.key[1] = count;
		cb.depth = XMFLOAT4(params.proj33, params.proj43, (params.occlusion && depthAvailable) ? 1.0f : 0.0f, bias);
		cb.glow = XMFLOAT4(params.focalPixels, params.brightness, params.sizeScale, params.time);
		cb.fieldCenter = XMFLOAT4(params.fieldCenter.x, params.fieldCenter.y, params.fieldCenter.z, params.flowTime);
		cb.fieldExtents = XMFLOAT4(
			(std::max)(params.fieldExtents.x, 1.0e-3f), (std::max)(params.fieldExtents.y, 1.0e-3f), (std::max)(params.fieldExtents.z, 1.0e-3f), 0.0f);
		for (int i = 0; i < 4; ++i) cb.palette[i] = params.palette[i];
		return cb;
	}
}

void ScreenParticleRenderer::DrawWorldPool(PoolHandle handle, const Texture& texture, const GlowDrawParams& params)
{
	if (!m_ready) return;
	GpuPool* pool = FindPool(handle);
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!pool || !pool->buffer || !cmd || pool->needsClear || pool->kind != GpuPoolKind::World) return;
	const D3D12_GPU_DESCRIPTOR_HANDLE srv = texture.GetSrvGpuHandle();
	if (srv.ptr == 0) return;

	UploadAllocation constants{};
	if (!AllocateUpload(sizeof(GraphicsConstants), constants)) return;
	const GraphicsConstants cb = MakeGlowConstants(params, pool->capacity, DepthAvailable(), kOcclusionBias);
	std::memcpy(constants.cpu, &cb, sizeof(cb));

	TransitionPool(cmd, *pool, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	BindGraphics(2, false);
	cmd->SetGraphicsRootConstantBufferView(0, constants.gpu);
	cmd->SetGraphicsRootShaderResourceView(1, pool->buffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootDescriptorTable(2, srv);
	BindDepthTable(cmd, srv, false);
	// 1粒 = 光の広がり + 芯 の2枚。
	cmd->DrawInstanced(4, pool->capacity * 2u, 0, 0);
	++m_stats.drawCalls;
}

void ScreenParticleRenderer::DrawMotePool(PoolHandle handle, const Texture& texture, const GlowDrawParams& params)
{
	if (!m_ready) return;
	GpuPool* pool = FindPool(handle);
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!pool || !pool->buffer || !cmd || pool->kind != GpuPoolKind::Mote || pool->moteCount == 0 || pool->moteSeedPending) return;
	const D3D12_GPU_DESCRIPTOR_HANDLE srv = texture.GetSrvGpuHandle();
	if (srv.ptr == 0) return;

	UploadAllocation constants{};
	if (!AllocateUpload(sizeof(GraphicsConstants), constants)) return;
	const GraphicsConstants cb = MakeGlowConstants(params, pool->moteCount, DepthAvailable(), kOcclusionBias);
	std::memcpy(constants.cpu, &cb, sizeof(cb));

	TransitionPool(cmd, *pool, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	BindGraphics(3, false);
	cmd->SetGraphicsRootConstantBufferView(0, constants.gpu);
	cmd->SetGraphicsRootShaderResourceView(1, pool->buffer->GetGPUVirtualAddress());
	cmd->SetGraphicsRootDescriptorTable(2, srv);
	BindDepthTable(cmd, srv, false);
	cmd->DrawInstanced(4, pool->moteCount * 2u, 0, 0);
	++m_stats.drawCalls;
}
