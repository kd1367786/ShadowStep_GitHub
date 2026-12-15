#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d12.h>
#include <wrl.h>
#include <string>
#include <vector>
#include <filesystem>
#include <system_error>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cstdint>

#include "Framework/Graphics/Pipeline/PipelineState.h"
#include "Framework/Graphics/Device/D3D12MeshShaderSupport.h"
#include "Framework/Shader/ShaderBytecodeCache.h"

#ifndef ENGINECORE_STANDARD_MESH_HAS_DXCAPI
#define ENGINECORE_STANDARD_MESH_HAS_DXCAPI 0
#endif

#if __has_include(<dxcapi.h>)
#undef ENGINECORE_STANDARD_MESH_HAS_DXCAPI
#define ENGINECORE_STANDARD_MESH_HAS_DXCAPI 1
#include <dxcapi.h>
#endif

namespace StandardMeshShader
{
	using Microsoft::WRL::ComPtr;

	inline std::string HrToString(HRESULT hr)
	{
		char buf[32]{};
		std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
		return std::string(buf);
	}

#if ENGINECORE_HAS_MESH_SHADER_API
	inline std::string MeshShaderTierName(D3D12_MESH_SHADER_TIER tier)
	{
		switch (tier)
		{
		case D3D12_MESH_SHADER_TIER_NOT_SUPPORTED:
			return "NOT_SUPPORTED";
		case D3D12_MESH_SHADER_TIER_1:
			return "TIER_1";
		default:
			return "SUPPORTED_UNKNOWN(" + std::to_string(static_cast<int>(tier)) + ")";
		}
	}
#endif

	inline bool QueryDeviceSupport(
		ID3D12Device* dev,
		std::string& status,
		int* outMeshShaderTierValue = nullptr,
		std::string* outMeshShaderTierName = nullptr)
	{
		if (outMeshShaderTierValue) *outMeshShaderTierValue = -1;
		if (outMeshShaderTierName) *outMeshShaderTierName = "not queried";

#if ENGINECORE_HAS_MESH_SHADER_API
		if (!dev)
		{
			status = "Mesh Shader disabled: D3D12 device is null.";
			if (outMeshShaderTierName) *outMeshShaderTierName = "device null";
			return false;
		}

		D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7{};
		HRESULT hr = dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7));
		if (FAILED(hr))
		{
			status = "Mesh Shader disabled: CheckFeatureSupport(D3D12_OPTIONS7) failed: " + HrToString(hr) +
				". Update GPU driver and enable Agility SDK runtime export if needed.";
			if (outMeshShaderTierName) *outMeshShaderTierName = "OPTIONS7 failed";
			return false;
		}

		if (outMeshShaderTierValue) *outMeshShaderTierValue = static_cast<int>(options7.MeshShaderTier);
		if (outMeshShaderTierName) *outMeshShaderTierName = MeshShaderTierName(options7.MeshShaderTier);

		if (options7.MeshShaderTier == D3D12_MESH_SHADER_TIER_NOT_SUPPORTED)
		{
			status = "Mesh Shader disabled: GPU/driver reports MeshShaderTier NOT_SUPPORTED.";
			return false;
		}

		return true;
#else
		(void)dev;
		status = "Mesh Shader disabled: this build was compiled without Microsoft.Direct3D.D3D12 / Agility SDK Mesh Shader APIs.";
		if (outMeshShaderTierName) *outMeshShaderTierName = "ENGINECORE_HAS_MESH_SHADER_API=0";
		return false;
#endif
	}

	inline std::vector<std::filesystem::path> BuildShaderSearchRoots()
	{
		std::vector<std::filesystem::path> roots;
		auto add = [&](std::filesystem::path p)
		{
			std::error_code ec;
			if (p.empty()) return;
			p = std::filesystem::weakly_canonical(p, ec);
			if (ec) p = std::filesystem::absolute(p, ec);
			if (ec) return;
			if (std::find(roots.begin(), roots.end(), p) == roots.end()) roots.push_back(p);
		};

		add(std::filesystem::current_path());
		wchar_t exe[MAX_PATH]{};
		DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
		if (n > 0 && n < MAX_PATH) add(std::filesystem::path(exe).parent_path());
		return roots;
	}

	inline std::wstring FindShaderPath(const wchar_t* relative)
	{
		std::error_code ec;
		for (const auto& root : BuildShaderSearchRoots())
		{
			std::filesystem::path p = root / relative;
			if (std::filesystem::exists(p, ec)) return p.wstring();
			p = root / L".." / relative;
			if (std::filesystem::exists(p, ec)) return std::filesystem::weakly_canonical(p, ec).wstring();
		}
		return relative;
	}

	inline bool IsDeviceSupported(ID3D12Device* dev, std::string& status)
	{
		return QueryDeviceSupport(dev, status, nullptr, nullptr);
	}

	inline D3D12_RENDER_TARGET_BLEND_DESC MakeMeshBlend(BlendMode mode)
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

	inline D3D12_DEPTH_STENCIL_DESC MakeMeshDepth(DepthMode mode)
	{
		D3D12_DEPTH_STENCIL_DESC ds{};
		ds.StencilEnable = FALSE;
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

#if ENGINECORE_STANDARD_MESH_HAS_DXCAPI && ENGINECORE_HAS_MESH_SHADER_API
	using PFN_DxcCreateInstanceFn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
	inline HMODULE g_dxcModule = nullptr;
	inline PFN_DxcCreateInstanceFn g_dxcCreateInstance = nullptr;

	inline std::wstring FindDxcCompilerDll()
	{
		std::error_code ec;
		for (const auto& root : BuildShaderSearchRoots())
		{
			const std::filesystem::path candidates[] =
			{
				root / L"MyLibrary/DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				root / L"../MyLibrary/DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				root / L"../../MyLibrary/DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				root / L"DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				root / L"bin/x64/dxcompiler.dll"
			};
			for (const auto& p : candidates)
			{
				if (std::filesystem::exists(p, ec)) return std::filesystem::weakly_canonical(p, ec).wstring();
			}
		}
		return {};
	}

	inline bool EnsureDxcLoaded(std::string& status)
	{
		if (g_dxcCreateInstance) return true;

		const std::wstring dllPath = FindDxcCompilerDll();
		if (dllPath.empty())
		{
			status = "Mesh Shader disabled: dxcompiler.dll was not found under MyLibrary/DirectXShaderCompiler/bin/x64.";
			return false;
		}

		HMODULE module = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if (!module) module = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (!module) module = LoadLibraryW(dllPath.c_str());
		if (!module)
		{
			status = "Mesh Shader disabled: LoadLibrary(dxcompiler.dll) failed. Keep dxil.dll next to dxcompiler.dll.";
			return false;
		}

		auto proc = reinterpret_cast<PFN_DxcCreateInstanceFn>(GetProcAddress(module, "DxcCreateInstance"));
		if (!proc)
		{
			FreeLibrary(module);
			status = "Mesh Shader disabled: DxcCreateInstance was not found in dxcompiler.dll.";
			return false;
		}

		g_dxcModule = module;
		g_dxcCreateInstance = proc;
		return true;
	}

	template <class T>
	inline HRESULT CreateDxcInstance(REFCLSID clsid, ComPtr<T>& out, std::string& status)
	{
		if (!EnsureDxcLoaded(status)) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
		HRESULT hr = g_dxcCreateInstance(clsid, __uuidof(T), reinterpret_cast<void**>(out.ReleaseAndGetAddressOf()));
		if (FAILED(hr)) status = "Mesh Shader disabled: DxcCreateInstance failed: " + HrToString(hr);
		return hr;
	}

	inline bool CompileDxilShader(const wchar_t* pathRel, const wchar_t* entry, const wchar_t* target, ComPtr<IDxcBlob>& out, std::string& status)
	{
		ComPtr<IDxcUtils> utils;
		if (FAILED(CreateDxcInstance(CLSID_DxcUtils, utils, status))) return false;

		const std::wstring path = FindShaderPath(pathRel);
		const std::filesystem::path shaderPath(path);
		// DXC のコンパイルは検証できないので、ホットリロードでは監視だけする（変わったら作り直す）。
		ShaderHotReload::Instance().RecordWatchOnly(shaderPath);
		const std::uint64_t dependencyStamp = EngineShaderBytecodeCache::ComputeDependencyStamp(shaderPath);
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		constexpr std::string_view kModeTag = "mesh_dxc_debug_zi_od_hv2021";
#else
		constexpr std::string_view kModeTag = "mesh_dxc_release_o3_hv2021";
#endif
		const std::uint64_t cacheKey = EngineShaderBytecodeCache::BuildWideShaderCacheKey(
			shaderPath,
			entry ? std::wstring_view(entry) : std::wstring_view{},
			target ? std::wstring_view(target) : std::wstring_view{},
			kModeTag);
		std::vector<std::uint8_t> cachedDxil;
		if (EngineShaderBytecodeCache::TryLoadRawPayload(
			EngineShaderBytecodeCache::DxilCachePath(cacheKey),
			0x4C495844u, // "DXIL"
			1u,
			dependencyStamp,
			cachedDxil))
		{
			ComPtr<IDxcBlobEncoding> cachedBlob;
			const HRESULT cachedHr = utils->CreateBlob(
				cachedDxil.data(),
				static_cast<UINT32>(cachedDxil.size()),
				DXC_CP_ACP,
				cachedBlob.ReleaseAndGetAddressOf());
			if (SUCCEEDED(cachedHr) && cachedBlob && SUCCEEDED(cachedBlob.As(&out)) && out)
			{
				status = "Mesh Shader DXIL loaded from persistent cache.";
				return true;
			}
		}

		ComPtr<IDxcCompiler3> compiler;
		if (FAILED(CreateDxcInstance(CLSID_DxcCompiler, compiler, status))) return false;

		ComPtr<IDxcBlobEncoding> source;
		HRESULT hr = utils->LoadFile(path.c_str(), nullptr, &source);
		if (FAILED(hr) || !source)
		{
			status = "Mesh Shader disabled: shader file could not be loaded: " + HrToString(hr);
			return false;
		}

		DxcBuffer buffer{};
		buffer.Ptr = source->GetBufferPointer();
		buffer.Size = source->GetBufferSize();
		buffer.Encoding = DXC_CP_UTF8;

		ComPtr<IDxcIncludeHandler> includeHandler;
		utils->CreateDefaultIncludeHandler(&includeHandler);

		const std::filesystem::path shaderDir = shaderPath.parent_path();
		const std::filesystem::path standardShaderDir = shaderDir.parent_path();
		const std::wstring includeDir = shaderDir.wstring();
		const std::wstring standardIncludeDir = standardShaderDir.wstring();
		const std::wstring meshCommonIncludeDir = (standardShaderDir / L"MeshShader").wstring();
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		std::vector<LPCWSTR> args = {
			L"-E", entry, L"-T", target,
			L"-Zi", L"-Qembed_debug", L"-Od", L"-HV", L"2021",
			L"-I", includeDir.c_str(),
			L"-I", standardIncludeDir.c_str(),
			L"-I", meshCommonIncludeDir.c_str()
		};
#else
		std::vector<LPCWSTR> args = {
			L"-E", entry, L"-T", target,
			L"-O3", L"-HV", L"2021",
			L"-I", includeDir.c_str(),
			L"-I", standardIncludeDir.c_str(),
			L"-I", meshCommonIncludeDir.c_str()
		};
#endif
		ComPtr<IDxcResult> result;
		hr = compiler->Compile(&buffer, args.data(), static_cast<UINT32>(args.size()), includeHandler.Get(), IID_PPV_ARGS(&result));
		if (FAILED(hr))
		{
			status = "Mesh Shader disabled: DXC Compile() failed: " + HrToString(hr);
			return false;
		}

		ComPtr<IDxcBlobUtf8> errors;
		result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
		if (errors && errors->GetStringLength() > 0)
			OutputDebugStringA(errors->GetStringPointer());

		HRESULT compileStatus = S_OK;
		result->GetStatus(&compileStatus);
		if (FAILED(compileStatus))
		{
			status = "Mesh Shader disabled: DXC shader compile failed.";
			if (errors && errors->GetStringLength() > 0)
			{
				status += " ";
				status += errors->GetStringPointer();
			}
			return false;
		}

		hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&out), nullptr);
		if (FAILED(hr) || !out)
		{
			status = "Mesh Shader disabled: DXC output object was not created: " + HrToString(hr);
			return false;
		}
		EngineShaderBytecodeCache::StoreRawPayload(
			EngineShaderBytecodeCache::DxilCachePath(cacheKey),
			0x4C495844u,
			1u,
			dependencyStamp,
			out->GetBufferPointer(),
			out->GetBufferSize());
		return true;
	}

	template <typename T, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type>
	struct alignas(void*) PipelineSubobject
	{
		D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type = Type;
		T data{};
	};

	// 全 Mesh Shader PSO が共有する meshlet カリング用の増幅シェーダーをコンパイルする。
	// 背面カリング (CULL_MODE_BACK) の PSO だけ、法線コーンによる背面 meshlet カリング付きの mainCone を使う。
	// 裏面も描く PSO（両面・影・Velocity など）でコーンカリングすると、見えるはずの裏面が消えるため。
	inline bool CompileMeshletCullingAmplificationShader(D3D12_CULL_MODE cullMode, ComPtr<IDxcBlob>& out, std::string& status)
	{
		const wchar_t* entry = (cullMode == D3D12_CULL_MODE_BACK) ? L"mainCone" : L"main";
		return CompileDxilShader(
			L"EngineCore/Scr/Framework/Shader/StandardShader/MeshShader/MeshletCulling_AS.hlsl",
			entry, L"as_6_5", out, status);
	}

	inline bool CreateMeshPipelineState(
		ID3D12Device* device,
		ID3D12RootSignature* rootSignature,
		const GraphicsPipelineDesc& desc,
		IDxcBlob* msBlob,
		IDxcBlob* psBlob,
		ComPtr<ID3D12PipelineState>& out,
		std::string& status)
	{
		if (!device || !rootSignature || !msBlob) return false;

		// Mesh Shader は payload 入力を前提にしているので、増幅シェーダー無しの PSO は作らない。
		// 作れない場合は false を返し、呼び出し側は従来の indexed draw へフォールバックする。
		ComPtr<IDxcBlob> asBlob;
		if (!CompileMeshletCullingAmplificationShader(desc.cullMode, asBlob, status) || !asBlob)
		{
			status = "Mesh Shader disabled: amplification shader (MeshletCulling_AS.hlsl) compile failed. " + status;
			return false;
		}
		const D3D12_SHADER_BYTECODE asBytecode{ asBlob->GetBufferPointer(), asBlob->GetBufferSize() };

		ComPtr<ID3D12Device2> device2;
		HRESULT hr = device->QueryInterface(IID_PPV_ARGS(device2.ReleaseAndGetAddressOf()));
		if (FAILED(hr) || !device2)
		{
			status = "Mesh Shader disabled: ID3D12Device2 is not available: " + HrToString(hr);
			return false;
		}

		D3D12_BLEND_DESC blend{};
		blend.AlphaToCoverageEnable = FALSE;
		blend.IndependentBlendEnable = FALSE;
		const UINT rtCount = (std::min<UINT>)(desc.numRenderTargets, 8u);
		for (UINT i = 0; i < rtCount; ++i) blend.RenderTarget[i] = MakeMeshBlend(desc.blendMode);

		D3D12_RASTERIZER_DESC rast{};
		rast.FillMode = desc.fillMode;
		rast.CullMode = desc.cullMode;
		rast.DepthClipEnable = desc.depthClipEnable ? TRUE : FALSE;
		rast.DepthBias = desc.depthBias;
		rast.DepthBiasClamp = desc.depthBiasClamp;
		rast.SlopeScaledDepthBias = desc.slopeScaledDepthBias;

		D3D12_DEPTH_STENCIL_DESC depth = MakeMeshDepth(desc.depthMode);

		D3D12_RT_FORMAT_ARRAY rtvFormats{};
		rtvFormats.NumRenderTargets = rtCount;
		for (UINT i = 0; i < rtCount; ++i)
			rtvFormats.RTFormats[i] = (desc.rtvFormats[i] != DXGI_FORMAT_UNKNOWN) ? desc.rtvFormats[i] : desc.rtvFormat;

		D3D12_SHADER_BYTECODE msBytecode{ msBlob->GetBufferPointer(), msBlob->GetBufferSize() };
		D3D12_SHADER_BYTECODE psBytecode{};
		if (psBlob)
			psBytecode = D3D12_SHADER_BYTECODE{ psBlob->GetBufferPointer(), psBlob->GetBufferSize() };

		DXGI_FORMAT dsvFormat = (desc.depthMode == DepthMode::ZDisable) ? DXGI_FORMAT_UNKNOWN : desc.dsvFormat;
		UINT sampleMask = UINT_MAX;
		D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		DXGI_SAMPLE_DESC sampleDesc{};
		sampleDesc.Count = desc.sampleCount;
		sampleDesc.Quality = 0;

		// Stable name kept for API compatibility. Cross-process Pipeline Library loading is currently disabled.
		std::uint64_t pipelineHash = 1469598103934665603ull;
		constexpr std::uint32_t kMeshPsoSchema = 3u; // 3: 増幅シェーダー (AS) を追加
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &kMeshPsoSchema, sizeof(kMeshPsoSchema));
		std::uint64_t rootSignatureFingerprint = 0;
		const bool rootSignatureCacheSafe = PipelineCacheDetail::GetRootSignatureFingerprint(rootSignature, rootSignatureFingerprint);
		if (rootSignatureCacheSafe)
			pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &rootSignatureFingerprint, sizeof(rootSignatureFingerprint));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, asBytecode.pShaderBytecode, asBytecode.BytecodeLength);
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, msBytecode.pShaderBytecode, msBytecode.BytecodeLength);
		if (psBytecode.pShaderBytecode && psBytecode.BytecodeLength)
			pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, psBytecode.pShaderBytecode, psBytecode.BytecodeLength);
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &blend, sizeof(blend));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &sampleMask, sizeof(sampleMask));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &rast, sizeof(rast));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &depth, sizeof(depth));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &topologyType, sizeof(topologyType));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &rtvFormats, sizeof(rtvFormats));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &dsvFormat, sizeof(dsvFormat));
		pipelineHash = EngineShaderBytecodeCache::FnvAppend(pipelineHash, &sampleDesc, sizeof(sampleDesc));
		wchar_t pipelineNameChars[48]{};
		std::swprintf(pipelineNameChars, sizeof(pipelineNameChars) / sizeof(pipelineNameChars[0]),
			L"mesh_%016llx", static_cast<unsigned long long>(pipelineHash));
		const std::wstring pipelineCacheName = rootSignatureCacheSafe ? std::wstring(pipelineNameChars) : std::wstring();

		auto createWithStream = [&](auto& stream) -> bool
		{
			stream.root.data = rootSignature;
			stream.as.data = asBytecode;
			stream.ms.data = msBytecode;
			stream.blend.data = blend;
			stream.sampleMask.data = sampleMask;
			stream.rasterizer.data = rast;
			stream.depth.data = depth;
			stream.topology.data = topologyType;
			stream.rtvFormats.data = rtvFormats;
			stream.dsvFormat.data = dsvFormat;
			stream.sampleDesc.data = sampleDesc;

			D3D12_PIPELINE_STATE_STREAM_DESC streamDesc{};
			streamDesc.SizeInBytes = sizeof(stream);
			streamDesc.pPipelineStateSubobjectStream = &stream;

			if (!CreateCachedPipelineStateStream(device, pipelineCacheName.c_str(), streamDesc, out))
			{
				status = "Mesh Shader disabled: CreatePipelineState(mesh PSO) failed.";
				return false;
			}
			return true;
		};

		// Depth-only mesh passes should not carry an empty PS subobject.
		// Some drivers accept an empty PS bytecode object, but omitting the PS
		// subobject is the cleaner and cheaper path for ShadowMap / depth prepass.
		if (psBlob)
		{
			struct MeshPipelineStreamWithPS
			{
				PipelineSubobject<ID3D12RootSignature*, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE> root;
				PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS> as;
				PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS> ms;
				PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS> ps;
				PipelineSubobject<D3D12_BLEND_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND> blend;
				PipelineSubobject<UINT, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK> sampleMask;
				PipelineSubobject<D3D12_RASTERIZER_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER> rasterizer;
				PipelineSubobject<D3D12_DEPTH_STENCIL_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL> depth;
				PipelineSubobject<D3D12_PRIMITIVE_TOPOLOGY_TYPE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY> topology;
				PipelineSubobject<D3D12_RT_FORMAT_ARRAY, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS> rtvFormats;
				PipelineSubobject<DXGI_FORMAT, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT> dsvFormat;
				PipelineSubobject<DXGI_SAMPLE_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC> sampleDesc;
			} stream;
			stream.ps.data = psBytecode;
			return createWithStream(stream);
		}
		else
		{
			struct MeshPipelineStreamDepthOnly
			{
				PipelineSubobject<ID3D12RootSignature*, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE> root;
				PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS> as;
				PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS> ms;
				PipelineSubobject<D3D12_BLEND_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND> blend;
				PipelineSubobject<UINT, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK> sampleMask;
				PipelineSubobject<D3D12_RASTERIZER_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER> rasterizer;
				PipelineSubobject<D3D12_DEPTH_STENCIL_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL> depth;
				PipelineSubobject<D3D12_PRIMITIVE_TOPOLOGY_TYPE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY> topology;
				PipelineSubobject<D3D12_RT_FORMAT_ARRAY, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS> rtvFormats;
				PipelineSubobject<DXGI_FORMAT, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT> dsvFormat;
				PipelineSubobject<DXGI_SAMPLE_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC> sampleDesc;
			} stream;
			return createWithStream(stream);
		}
	}
#endif
}
