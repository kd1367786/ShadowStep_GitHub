#include "Framework/Graphics/RayTracing/DxrReflection.h"
#include "Framework/Core/Logger.h"
#include <d3d12shader.h>
#pragma comment(lib, "d3dcompiler.lib")
#if __has_include(<dxcapi.h>)
#include <dxcapi.h>
#else
#error "dxcapi.h not found. Configure MyLibrary/DirectXShaderCompiler/include in EngineCore include directories."
#endif
#include <cstdarg>

#ifndef D3D12_RAYTRACING_TIER_1_1
#define D3D12_RAYTRACING_TIER_1_1 ((D3D12_RAYTRACING_TIER)11)
#endif
#ifndef D3D_SHADER_MODEL_6_5
#define D3D_SHADER_MODEL_6_5 ((D3D_SHADER_MODEL)0x0065)
#endif

using Microsoft::WRL::ComPtr;

namespace
{
	double CpuNowMsForDxrReflection()
	{
		static LARGE_INTEGER freq = []()
		{
			LARGE_INTEGER f{};
			QueryPerformanceFrequency(&f);
			return f;
		}();

		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);
		return (static_cast<double>(now.QuadPart) * 1000.0) / static_cast<double>(freq.QuadPart);
	}
}
using namespace DirectX;

namespace
{
	constexpr float kMinimumDxrDistance = 1.0f;
	constexpr float kMaxFiniteTransformAbs = 10000000.0f;
	constexpr float kSkinnedCasterDistancePenalty = 250.0f;

	static UINT64 AlignUp(UINT64 v, UINT64 a) { return (v + a - 1) & ~(a - 1); }


	static bool IsFiniteTransform(const XMFLOAT4X4& w)
	{
		const float* f = &w._11;
		for (int i = 0; i < 16; ++i)
		{
			if (!std::isfinite(f[i])) return false;
			if (std::fabs(f[i]) > kMaxFiniteTransformAbs) return false;
		}
		return true;
	}

	static XMFLOAT3 GetInstanceTranslation(const XMFLOAT4X4& w)
	{
		return XMFLOAT3(w._41, w._42, w._43);
	}

	static float DistanceSq(const XMFLOAT3& a, const XMFLOAT3& b)
	{
		const float dx = a.x - b.x;
		const float dy = a.y - b.y;
		const float dz = a.z - b.z;
		return dx * dx + dy * dy + dz * dz;
	}

	static bool ShouldCullDxrCasterByDistance(const DxrReflection::Instance& inst, const XMFLOAT3& cameraWorldPos, const DxrReflection::Settings& settings)
	{
		if (!settings.enableCasterDistanceCull)
			return false;

		const float maxTraceDistance = std::max(kMinimumDxrDistance, settings.maxDistance);
		const float userCullDistance = std::max(kMinimumDxrDistance, settings.casterCullDistance);
		const float padding = std::max(0.0f, settings.casterCullPadding);
		const float cullDistance = std::max(maxTraceDistance, userCullDistance) + padding;
		const XMFLOAT3 p = GetInstanceTranslation(inst.world);
		return DistanceSq(p, cameraWorldPos) > cullDistance * cullDistance;
	}

	static float DxrCasterDistanceScore(const DxrReflection::Instance& inst, const XMFLOAT3& cameraWorldPos)
	{
		float score = DistanceSq(GetInstanceTranslation(inst.world), cameraWorldPos);
		if (inst.skinned) score += kSkinnedCasterDistancePenalty;
		return score;
	}

	static void ApplySkinnedCasterLimit(std::vector<DxrReflection::Instance>& instances, const XMFLOAT3& cameraWorldPos, const DxrReflection::Settings& settings, unsigned int& outCulled)
	{
		outCulled = 0;
		if (!settings.enableSkinnedCasterLimit)
			return;

		const int maxSkinned = std::max(0, settings.maxSkinnedCasters);
		const float skinnedCullDist = std::max(kMinimumDxrDistance, settings.skinnedCasterCullDistance);
		const float skinnedCullDistSq = skinnedCullDist * skinnedCullDist;

		std::sort(instances.begin(), instances.end(), [&](const DxrReflection::Instance& a, const DxrReflection::Instance& b)
		{
			return DxrCasterDistanceScore(a, cameraWorldPos) < DxrCasterDistanceScore(b, cameraWorldPos);
		});

		int keptSkinned = 0;
		const size_t before = instances.size();
		instances.erase(
			std::remove_if(
				instances.begin(),
				instances.end(),
				[&](const DxrReflection::Instance& inst)
				{
					if (!inst.skinned)
						return false;
					if (DxrCasterDistanceScore(inst, cameraWorldPos) > skinnedCullDistSq)
						return true;
					if (keptSkinned >= maxSkinned)
						return true;
					++keptSkinned;
					return false;
				}),
			instances.end());

		outCulled = static_cast<unsigned int>(before > instances.size() ? before - instances.size() : 0u);
	}

	static void ApplyDxrInstanceBudget(std::vector<DxrReflection::Instance>& instances, const XMFLOAT3& cameraWorldPos, const DxrReflection::Settings& settings, unsigned int& outCulled)
	{
		outCulled = 0;
		if (!settings.enableInstanceBudget)
			return;

		const size_t maxInstances = static_cast<size_t>(std::max(1, settings.maxDxrInstances));
		if (instances.size() <= maxInstances)
			return;

		const size_t before = instances.size();
		auto score = [&](const DxrReflection::Instance& inst)
		{
			return DxrCasterDistanceScore(inst, cameraWorldPos);
		};

		std::nth_element(instances.begin(), instances.begin() + static_cast<std::ptrdiff_t>(maxInstances), instances.end(),
			[&](const DxrReflection::Instance& a, const DxrReflection::Instance& b) { return score(a) < score(b); });
		instances.resize(maxInstances);
		std::sort(instances.begin(), instances.end(),
			[&](const DxrReflection::Instance& a, const DxrReflection::Instance& b) { return score(a) < score(b); });

		outCulled = static_cast<unsigned int>(before - instances.size());
	}

	static uint64_t HashU64(uint64_t h, uint64_t v)
	{
		h ^= v;
		h *= 1099511628211ull;
		return h;
	}

	static uint32_t QuantizeMatrixValue(float v)
	{
		if (!std::isfinite(v)) return 0u;
		v = std::clamp(v, -1000000.0f, 1000000.0f);
		const int32_t q = static_cast<int32_t>(std::lround(v * 1000.0f));
		return static_cast<uint32_t>(q);
	}

	static uint64_t HashFloatQuantized(uint64_t h, float v)
	{
		return HashU64(h, QuantizeMatrixValue(v));
	}

	static uint64_t HashMatrixQuantized(uint64_t h, const XMFLOAT4X4& m)
	{
		const float* f = &m._11;
		for (int i = 0; i < 16; ++i)
			h = HashFloatQuantized(h, f[i]);
		return h;
	}

	static uint64_t MakeReflectionReuseSignature(
		const std::vector<DxrReflection::Instance>& instances,
		const DxrReflection::Settings& settings,
		const XMFLOAT4X4& invView,
		const XMFLOAT4X4& invProj,
		const XMFLOAT4X4& viewProj)
	{
		uint64_t h = 1469598103934665603ull;

		h = HashMatrixQuantized(h, invView);
		h = HashMatrixQuantized(h, invProj);
		h = HashMatrixQuantized(h, viewProj);

		h = HashFloatQuantized(h, settings.strength);
		h = HashFloatQuantized(h, settings.maxDistance);
		h = HashFloatQuantized(h, settings.normalBias);
		h = HashFloatQuantized(h, settings.roughnessFadeStart);
		h = HashFloatQuantized(h, settings.roughnessFadeEnd);
		h = HashU64(h, static_cast<uint64_t>(std::clamp(settings.traceResolutionDivisor, 1, 4)));
		h = HashU64(h, settings.checkerboardTrace ? 1ull : 0ull);
		h = HashU64(h, settings.fastMaterialOnlyHits ? 1ull : 0ull);
		h = HashU64(h, settings.resolveMaterialOnlyColorFromScene ? 1ull : 0ull);
		h = HashU64(h, settings.enableCasterDistanceCull ? 1ull : 0ull);
		h = HashFloatQuantized(h, settings.casterCullDistance);
		h = HashFloatQuantized(h, settings.casterCullPadding);
		h = HashU64(h, settings.enableInstanceBudget ? 1ull : 0ull);
		h = HashU64(h, static_cast<uint64_t>(std::max(0, settings.maxDxrInstances)));
		h = HashU64(h, settings.enableSkinnedCasterLimit ? 1ull : 0ull);
		h = HashU64(h, static_cast<uint64_t>(std::max(0, settings.maxSkinnedCasters)));
		h = HashFloatQuantized(h, settings.skinnedCasterCullDistance);
		h = HashU64(h, static_cast<uint64_t>(instances.size()));

		for (const DxrReflection::Instance& inst : instances)
		{
			h = HashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(inst.mesh)));
			h = HashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(inst.baseColorTexture)));
			h = HashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(inst.metallicRoughnessTexture)));
			h = HashMatrixQuantized(h, inst.world);
			h = HashFloatQuantized(h, inst.baseColor.x);
			h = HashFloatQuantized(h, inst.baseColor.y);
			h = HashFloatQuantized(h, inst.baseColor.z);
			h = HashFloatQuantized(h, inst.baseColor.w);
			h = HashFloatQuantized(h, inst.metallic);
			h = HashFloatQuantized(h, inst.roughness);
			h = HashU64(h, inst.skinned ? 1ull : 0ull);
			h = HashU64(h, static_cast<uint64_t>(inst.skinMatrices.size()));
			if (inst.skinned)
			{
				for (const XMFLOAT4X4& skin : inst.skinMatrices)
					h = HashMatrixQuantized(h, skin);
			}
		}

		return h;
	}



	static uint64_t MakeInstanceKey(const Mesh* mesh, const XMFLOAT4X4& w, const XMFLOAT4& c, float metallic, float roughness, const Texture* tex, const Texture* mrTex)
	{
		uint64_t h = 1469598103934665603ull;
		h = HashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mesh)));
		h = HashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tex)));
		h = HashU64(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mrTex)));
		const float* m = &w._11;
		for (int i = 0; i < 16; ++i) h = HashU64(h, QuantizeMatrixValue(m[i]));
		h = HashU64(h, QuantizeMatrixValue(c.x));
		h = HashU64(h, QuantizeMatrixValue(c.y));
		h = HashU64(h, QuantizeMatrixValue(c.z));
		h = HashU64(h, QuantizeMatrixValue(c.w));
		h = HashU64(h, QuantizeMatrixValue(metallic));
		h = HashU64(h, QuantizeMatrixValue(roughness));
		return h;
	}

	static uint64_t HashSkinMatricesForKey(uint64_t h, const std::vector<XMFLOAT4X4>& skinMatrices)
	{
		h = HashU64(h, static_cast<uint64_t>(skinMatrices.size()));
		for (const XMFLOAT4X4& mtx : skinMatrices)
		{
			const float* f = &mtx._11;
			for (int i = 0; i < 16; ++i)
				h = HashU64(h, QuantizeMatrixValue(f[i]));
		}
		return h;
	}

	static D3D12_RESOURCE_DESC BufferDesc(UINT64 bytes, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
	{
		D3D12_RESOURCE_DESC d{};
		d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		d.Width = bytes;
		d.Height = 1;
		d.DepthOrArraySize = 1;
		d.MipLevels = 1;
		d.Format = DXGI_FORMAT_UNKNOWN;
		d.SampleDesc.Count = 1;
		d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		d.Flags = flags;
		return d;
	}

	static std::string HrToString(HRESULT hr)
	{
		char buf[32]{};
		std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned int>(hr));
		return std::string(buf);
	}

	static void AddAncestorSearchRoots(std::vector<std::filesystem::path>& roots, std::filesystem::path p)
	{
		std::error_code ec;
		p = std::filesystem::weakly_canonical(p, ec);
		if (ec) p.clear();
		for (int i = 0; i < 12 && !p.empty(); ++i)
		{
			roots.push_back(p);
			auto q = p.parent_path();
			if (q.empty() || q == p) break;
			p = q;
		}
	}

	static std::vector<std::filesystem::path> BuildSearchRoots()
	{
		std::vector<std::filesystem::path> roots;
		std::error_code ec;
		AddAncestorSearchRoots(roots, std::filesystem::current_path(ec));

		wchar_t exe[MAX_PATH]{};
		DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
		if (n > 0 && n < MAX_PATH)
			AddAncestorSearchRoots(roots, std::filesystem::path(exe).parent_path());

		HMODULE self = nullptr;
		if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&BuildSearchRoots), &self))
		{
			wchar_t mod[MAX_PATH]{};
			DWORD m = GetModuleFileNameW(self, mod, MAX_PATH);
			if (m > 0 && m < MAX_PATH)
				AddAncestorSearchRoots(roots, std::filesystem::path(mod).parent_path());
		}
		return roots;
	}

	static std::wstring FindShader(const wchar_t* relative)
	{
		std::error_code ec;
		for (const auto& r : BuildSearchRoots())
		{
			auto p = r / relative;
			if (std::filesystem::exists(p, ec)) return p.wstring();
		}
		return relative;
	}

	using PFN_DxcCreateInstance = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);

	static HMODULE               g_dxcModule = nullptr;
	static PFN_DxcCreateInstance g_dxcCreateInstance = nullptr;
	static std::wstring          g_dxcPath;

	static std::wstring FindDxcCompilerDll()
	{
		std::error_code ec;
		for (const auto& r : BuildSearchRoots())
		{
			const std::filesystem::path candidates[] =
			{
				r / L"MyLibrary/DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				r / L"../MyLibrary/DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				r / L"DirectXShaderCompiler/bin/x64/dxcompiler.dll",
				r / L"bin/x64/dxcompiler.dll"
			};

			for (const auto& p : candidates)
			{
				if (std::filesystem::exists(p, ec)) return std::filesystem::weakly_canonical(p, ec).wstring();
			}
		}
		return {};
	}

	static bool EnsureDxcLoaded(std::string& status)
	{
		if (g_dxcCreateInstance) return true;

		const std::wstring dllPath = FindDxcCompilerDll();
		if (dllPath.empty())
		{
			status = "dxcompiler.dll was not found. Expected MyLibrary/DirectXShaderCompiler/bin/x64/dxcompiler.dll";
			return false;
		}

		HMODULE module = LoadLibraryExW(
			dllPath.c_str(),
			nullptr,
			LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);

		if (!module)
			module = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (!module)
			module = LoadLibraryW(dllPath.c_str());
		if (!module)
		{
			status = "LoadLibrary(dxcompiler.dll) failed. Keep dxil.dll in the same MyLibrary/DirectXShaderCompiler/bin/x64 folder.";
			return false;
		}

		auto proc = reinterpret_cast<PFN_DxcCreateInstance>(GetProcAddress(module, "DxcCreateInstance"));
		if (!proc)
		{
			FreeLibrary(module);
			status = "DxcCreateInstance was not exported by dxcompiler.dll.";
			return false;
		}

		g_dxcModule = module;
		g_dxcCreateInstance = proc;
		g_dxcPath = dllPath;
		status = "DXC loaded from MyLibrary.";
		return true;
	}

	static HRESULT CreateDxcInstance(REFCLSID clsid, REFIID iid, void** ppv, std::string& status)
	{
		if (!EnsureDxcLoaded(status)) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
		HRESULT hr = g_dxcCreateInstance(clsid, iid, ppv);
		if (FAILED(hr)) status = "DxcCreateInstance failed: " + HrToString(hr);
		return hr;
	}

	template <class T>
	static HRESULT CreateDxcInstance(REFCLSID clsid, Microsoft::WRL::ComPtr<T>& out, std::string& status)
	{
		return CreateDxcInstance(clsid, __uuidof(T), reinterpret_cast<void**>(out.ReleaseAndGetAddressOf()), status);
	}

	static bool CompileDxil(const wchar_t* pathRel, const wchar_t* entry, const wchar_t* target, ComPtr<IDxcBlob>& out, std::string& status)
	{
		ComPtr<IDxcUtils> utils;
		HRESULT hr = CreateDxcInstance(CLSID_DxcUtils, utils, status);
		if (FAILED(hr)) return false;

		const std::wstring path = FindShader(pathRel);
		const std::filesystem::path shaderPath(path);
		// DXC のコンパイルは検証できないので、ホットリロードでは監視だけする（変わったら作り直す）。
		ShaderHotReload::Instance().RecordWatchOnly(shaderPath);
		const std::uint64_t dependencyStamp = EngineShaderBytecodeCache::ComputeDependencyStamp(shaderPath);
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		constexpr std::string_view kModeTag = "dxr_dxc_debug_zi_od_hv2021";
#else
		constexpr std::string_view kModeTag = "dxr_dxc_release_o3_hv2021";
#endif
		const std::uint64_t cacheKey = EngineShaderBytecodeCache::BuildWideShaderCacheKey(
			shaderPath,
			entry ? std::wstring_view(entry) : std::wstring_view{},
			target ? std::wstring_view(target) : std::wstring_view{},
			kModeTag);
		std::vector<std::uint8_t> cachedDxil;
		if (EngineShaderBytecodeCache::TryLoadRawPayload(
			EngineShaderBytecodeCache::DxilCachePath(cacheKey),
			0x4C495844u,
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
				status = "DXR DXIL loaded from persistent cache.";
				return true;
			}
		}

		ComPtr<IDxcCompiler3> compiler;
		hr = CreateDxcInstance(CLSID_DxcCompiler, compiler, status);
		if (FAILED(hr)) return false;

		ComPtr<IDxcBlobEncoding> source;
		hr = utils->LoadFile(path.c_str(), nullptr, &source);
		if (FAILED(hr))
		{
			status = "DXR shader file not found or could not be read: " + HrToString(hr);
			return false;
		}

		DxcBuffer buf{};
		buf.Ptr = source->GetBufferPointer();
		buf.Size = source->GetBufferSize();
		buf.Encoding = DXC_CP_UTF8;

#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		LPCWSTR args[] = { L"-E", entry, L"-T", target, L"-Zi", L"-Qembed_debug", L"-Od", L"-HV", L"2021" };
#else
		LPCWSTR args[] = { L"-E", entry, L"-T", target, L"-O3", L"-HV", L"2021" };
#endif
		ComPtr<IDxcResult> result;
		hr = compiler->Compile(&buf, args, _countof(args), nullptr, IID_PPV_ARGS(&result));
		if (FAILED(hr))
		{
			status = "DXC Compile() call failed: " + HrToString(hr);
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
			status = "DXC shader compile failed: ";
			if (errors && errors->GetStringLength() > 0)
				status += errors->GetStringPointer();
			else
				status += HrToString(compileStatus);
			return false;
		}

		hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&out), nullptr);
		if (FAILED(hr) || !out)
		{
			status = "DXC output object was not created: " + HrToString(hr);
			return false;
		}
		EngineShaderBytecodeCache::StoreRawPayload(
			EngineShaderBytecodeCache::DxilCachePath(cacheKey),
			0x4C495844u,
			1u,
			dependencyStamp,
			out->GetBufferPointer(),
			out->GetBufferSize());
		status = "DXC shader compiled and cached.";
		return true;
	}

	static bool CompileLegacyShader(const wchar_t* pathRel, const char* entry, const char* target, ComPtr<ID3DBlob>& out, std::string& status)
	{
		const std::wstring path = FindShader(pathRel);
		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
		ComPtr<ID3DBlob> errors;
		HRESULT hr = CachedD3DCompileFromFile(
			path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
			entry, target, flags, 0, out.ReleaseAndGetAddressOf(), errors.GetAddressOf());
		if (FAILED(hr))
		{
			status = "D3DCompileFromFile failed: " + HrToString(hr);
			if (errors && errors->GetBufferPointer())
			{
				OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
				status += " ";
				status += static_cast<const char*>(errors->GetBufferPointer());
			}
			return false;
		}
		return true;
	}

	static bool SerializeRootSignature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc, ComPtr<ID3D12RootSignature>& out, std::string& status)
	{
		ComPtr<ID3DBlob> blob;
		ComPtr<ID3DBlob> errors;
		HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf());
		if (FAILED(hr))
		{
			status = "D3D12SerializeRootSignature failed: " + HrToString(hr);
			if (errors && errors->GetBufferPointer())
			{
				OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
				status += " ";
				status += static_cast<const char*>(errors->GetBufferPointer());
			}
			return false;
		}
		hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(out.ReleaseAndGetAddressOf()));
		if (FAILED(hr))
		{
			status = "CreateRootSignature failed: " + HrToString(hr);
			return false;
		}
		return true;
	}
}

DxrReflection& DxrReflection::InstanceRef()
{
	static DxrReflection s;
	return s;
}

void DxrReflection::SetStatus(const char* fmt, ...)
{
	char buf[1024]{};
	va_list args;
	va_start(args, fmt);
	vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
	va_end(args);
	m_statusText = buf;
}

bool DxrReflection::Init(uint32_t width, uint32_t height, DXGI_FORMAT outputFormat)
{
	Term();
	m_shaderReload = ShaderHotReload::Instance().Register("DXRReflection", [this]() { return ReloadPipelines(); });
	if (!CheckSupport())
	{
		Debug::Logger::Instance().Warn("DXR", "%s", m_statusText.c_str());
		return false;
	}

	m_frameResources.clear();
	m_frameResources.resize(std::max<uint32_t>(1u, Dx12Device::GetFrameCount()));
	m_activeFrameResource = Dx12Device::Instance().GetFrameIndex() % static_cast<uint32_t>(m_frameResources.size());

	const bool okOutput = EnsureOutput(width, height, outputFormat);
	const bool okPipeline = okOutput && EnsureInlinePipeline();
	m_initialized = okOutput && okPipeline;

	if (m_initialized)
	{
		SetStatus("DXR inline reflection ready. DXC is loaded from MyLibrary/DirectXShaderCompiler/bin/x64. %ux%u", width, height);
		Debug::Logger::Instance().Info("DXR", "%s", m_statusText.c_str());
	}
	else
	{
		Debug::Logger::Instance().Warn("DXR", "DXR reflection initialization failed: %s", m_statusText.c_str());
	}
	return m_initialized;
}

void DxrReflection::Term()
{
	m_shaderReload.Reset();
	m_instances.clear();
	m_instanceKeys.clear();
	m_registrationCameraValid = false;
	m_registrationDistanceCullEnabled = false;
	m_registrationCullDistanceSq = 0.0f;
	m_registrationBudgetEnabled = false;
	m_registrationMaxInstances = 0;
	m_registrationRejectAllSkinned = false;
	m_tlasRangesScratch.clear();
	m_dynamicVerticesScratch.clear();
	m_dynamicIndicesScratch.clear();
	m_instanceDescScratch.clear();
	m_instanceGpuScratch.clear();
	m_receiverGeometryCache.clear();
	m_blas.clear();
	m_staticExactGeometry = {};
	m_hasReusableReflectionOutput = false;
	m_lastReflectionReuseSignature = 0;
	m_frameResources.clear();
	m_activeFrameResource = 0;
	m_inlineRootSig.Reset();
	m_inlinePso.Reset();
	m_compositeRootSig.Reset();
	m_compositePso.Reset();
	if (m_outputSrvIndex != UINT32_MAX) { gSrvAllocator.Free(m_outputSrvIndex); m_outputSrvIndex = UINT32_MAX; }
	if (m_outputUavIndex != UINT32_MAX) { gSrvAllocator.Free(m_outputUavIndex); m_outputUavIndex = UINT32_MAX; }
	m_output.Reset();
	m_outputState = D3D12_RESOURCE_STATE_COMMON;
	m_initialized = false;
}

bool DxrReflection::CheckSupport()
{
	m_supported = false;
	m_inlineSupported = false;
	m_device5.Reset();

	ID3D12Device* base = Dx12Device::Instance().GetDevice();
	if (!base)
	{
		SetStatus("D3D12 device is null.");
		return false;
	}
	HRESULT hr = base->QueryInterface(IID_PPV_ARGS(&m_device5));
	if (FAILED(hr))
	{
		SetStatus("ID3D12Device5 is unavailable: %s", HrToString(hr).c_str());
		return false;
	}

	D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt{};
	hr = base->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opt, sizeof(opt));
	if (FAILED(hr))
	{
		SetStatus("D3D12_OPTIONS5 check failed: %s", HrToString(hr).c_str());
		return false;
	}

	if (opt.RaytracingTier == D3D12_RAYTRACING_TIER_NOT_SUPPORTED)
	{
		SetStatus("GPU/driver does not support DXR raytracing.");
		return false;
	}
	m_supported = true;

	D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{};
	shaderModel.HighestShaderModel = D3D_SHADER_MODEL_6_5;
	hr = base->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel));
	if (FAILED(hr) || shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_5)
	{
		SetStatus("DXR inline reflection needs Shader Model 6.5. HighestShaderModel check failed or is lower.");
		return false;
	}

	if (opt.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
	{
		SetStatus("DXR inline ray query needs RaytracingTier 1.1. Current tier is lower.");
		return false;
	}

	m_inlineSupported = true;
	SetStatus("DXR supported. RaytracingTier=%d, ShaderModel=0x%X", static_cast<int>(opt.RaytracingTier), static_cast<unsigned int>(shaderModel.HighestShaderModel));
	return true;
}

bool DxrReflection::EnsureDefaultBuffer(UINT64 byteSize, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initialState, ComPtr<ID3D12Resource>& buffer)
{
	byteSize = std::max<UINT64>(byteSize, 1);
	if (buffer && buffer->GetDesc().Width >= byteSize) return true;
	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;
	auto desc = BufferDesc(byteSize, flags);
	HRESULT hr = m_device5->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr, IID_PPV_ARGS(buffer.ReleaseAndGetAddressOf()));
	if (FAILED(hr))
	{
		SetStatus("CreateCommittedResource(DEFAULT buffer, %llu bytes) failed: %s", static_cast<unsigned long long>(byteSize), HrToString(hr).c_str());
		return false;
	}
	return true;
}

bool DxrReflection::EnsureUploadBuffer(UINT64 byteSize, ComPtr<ID3D12Resource>& buffer)
{
	byteSize = std::max<UINT64>(byteSize, 1);
	if (buffer && buffer->GetDesc().Width >= byteSize) return true;
	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_UPLOAD;
	auto desc = BufferDesc(byteSize);
	HRESULT hr = m_device5->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(buffer.ReleaseAndGetAddressOf()));
	if (FAILED(hr))
	{
		SetStatus("CreateCommittedResource(UPLOAD buffer, %llu bytes) failed: %s", static_cast<unsigned long long>(byteSize), HrToString(hr).c_str());
		return false;
	}
	return true;
}

bool DxrReflection::UpdateUploadBuffer(ID3D12Resource* buffer, const void* data, UINT64 byteSize)
{
	if (!buffer || !data || byteSize == 0) return false;
	void* mapped = nullptr;
	D3D12_RANGE readRange{ 0, 0 };
	HRESULT hr = buffer->Map(0, &readRange, &mapped);
	if (FAILED(hr))
	{
		SetStatus("Upload buffer Map failed: %s", HrToString(hr).c_str());
		return false;
	}
	std::memcpy(mapped, data, static_cast<size_t>(byteSize));
	buffer->Unmap(0, nullptr);
	return true;
}

bool DxrReflection::UpdateUploadBufferRegion(ID3D12Resource* buffer, UINT64 offsetBytes, const void* data, UINT64 byteSize)
{
	if (!buffer || !data || byteSize == 0) return false;
	if (offsetBytes + byteSize > buffer->GetDesc().Width)
	{
		SetStatus("Upload buffer region write overflow: offset=%llu, bytes=%llu, capacity=%llu",
			static_cast<unsigned long long>(offsetBytes),
			static_cast<unsigned long long>(byteSize),
			static_cast<unsigned long long>(buffer->GetDesc().Width));
		return false;
	}

	void* mapped = nullptr;
	D3D12_RANGE readRange{ 0, 0 };
	HRESULT hr = buffer->Map(0, &readRange, &mapped);
	if (FAILED(hr))
	{
		SetStatus("Upload buffer Map failed: %s", HrToString(hr).c_str());
		return false;
	}
	std::memcpy(static_cast<unsigned char*>(mapped) + offsetBytes, data, static_cast<size_t>(byteSize));
	buffer->Unmap(0, nullptr);
	return true;
}

bool DxrReflection::EnsureOutput(uint32_t width, uint32_t height, DXGI_FORMAT format)
{
	if (m_output && m_width == width && m_height == height && m_format == format) return true;

	m_width = width;
	m_height = height;
	m_format = format;

	if (m_outputSrvIndex != UINT32_MAX) { gSrvAllocator.Free(m_outputSrvIndex); m_outputSrvIndex = UINT32_MAX; }
	if (m_outputUavIndex != UINT32_MAX) { gSrvAllocator.Free(m_outputUavIndex); m_outputUavIndex = UINT32_MAX; }
	m_output.Reset();
	m_hasReusableReflectionOutput = false;
	m_lastReflectionReuseSignature = 0;

	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = D3D12_HEAP_TYPE_DEFAULT;

	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Width = width;
	desc.Height = height;
	desc.DepthOrArraySize = 1;
	desc.MipLevels = 1;
	desc.Format = format;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

	HRESULT hr = m_device5->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&m_output));
	if (FAILED(hr))
	{
		SetStatus("Create DXR reflection output texture failed: %s", HrToString(hr).c_str());
		return false;
	}
	m_outputState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

	m_outputSrvIndex = gSrvAllocator.Allocate();
	m_outputUavIndex = gSrvAllocator.Allocate();
	if (m_outputSrvIndex == UINT32_MAX || m_outputUavIndex == UINT32_MAX)
	{
		SetStatus("DescriptorAllocator failed to allocate DXR output SRV/UAV.");
		return false;
	}

	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = format;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Texture2D.MipLevels = 1;

	D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
	uav.Format = format;
	uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

	m_device5->CreateShaderResourceView(m_output.Get(), &srv, gSrvAllocator.GetCpuHandle(m_outputSrvIndex));
	m_device5->CreateUnorderedAccessView(m_output.Get(), nullptr, &uav, gSrvAllocator.GetCpuHandle(m_outputUavIndex));
	m_outputSrvGpu = gSrvAllocator.GetGpuHandle(m_outputSrvIndex);
	m_outputUavGpu = gSrvAllocator.GetGpuHandle(m_outputUavIndex);
	return true;
}

void DxrReflection::BeginScene()
{
	m_currentCpuProfile = {};
	m_lastCpuProfile = m_currentCpuProfile;
	m_instances.clear();
	m_instanceKeys.clear();
	m_registrationCameraValid = false;
	m_registrationDistanceCullEnabled = false;
	m_registrationCullDistanceSq = 0.0f;
	m_registrationBudgetEnabled = false;
	m_registrationMaxInstances = 0;
	m_registrationRejectAllSkinned = false;
	m_hasDynamicReceiverThisFrame = false;
}

void DxrReflection::BeginScene(const Settings& settings, const XMFLOAT3& cameraWorldPos)
{
	BeginScene();

	m_registrationCameraValid =
		std::isfinite(cameraWorldPos.x) &&
		std::isfinite(cameraWorldPos.y) &&
		std::isfinite(cameraWorldPos.z);
	m_registrationCameraWorldPos = cameraWorldPos;
	m_registrationDistanceCullEnabled = m_registrationCameraValid && settings.enableCasterDistanceCull;
	if (m_registrationDistanceCullEnabled)
	{
		const float maxTraceDistance = std::max(kMinimumDxrDistance, settings.maxDistance);
		const float userCullDistance = std::max(kMinimumDxrDistance, settings.casterCullDistance);
		const float padding = std::max(0.0f, settings.casterCullPadding);
		const float cullDistance = std::max(maxTraceDistance, userCullDistance) + padding;
		m_registrationCullDistanceSq = cullDistance * cullDistance;
	}

	// The bounded nearest-candidate set is exact when skinned casters are either
	// unrestricted or fully rejected. A positive skinned quota needs the later
	// mixed static/skinned limiter, so keep the legacy full candidate path there.
	const bool boundedBudgetCompatible =
		!settings.enableSkinnedCasterLimit || settings.maxSkinnedCasters <= 0;
	m_registrationBudgetEnabled =
		m_registrationCameraValid && settings.enableInstanceBudget && boundedBudgetCompatible;
	m_registrationMaxInstances = m_registrationBudgetEnabled
		? static_cast<uint32_t>(std::max(1, settings.maxDxrInstances))
		: 0u;
	m_registrationRejectAllSkinned = settings.enableSkinnedCasterLimit && settings.maxSkinnedCasters <= 0;

	if (m_registrationBudgetEnabled && m_instances.capacity() < m_registrationMaxInstances)
		m_instances.reserve(m_registrationMaxInstances);
}

bool DxrReflection::ShouldConsiderCandidate(const XMFLOAT4X4& world, bool skinned) const
{
	if (!m_registrationCameraValid)
		return true;

	const XMFLOAT3 position = GetInstanceTranslation(world);
	const float distanceSq = DistanceSq(position, m_registrationCameraWorldPos);
	if (m_registrationDistanceCullEnabled && distanceSq > m_registrationCullDistanceSq)
		return false;

	if (!m_registrationBudgetEnabled || m_registrationMaxInstances == 0u ||
		m_instances.size() < static_cast<size_t>(m_registrationMaxInstances))
		return true;

	const float candidateScore = distanceSq + (skinned ? kSkinnedCasterDistancePenalty : 0.0f);
	float worstScore = DxrCasterDistanceScore(m_instances.front(), m_registrationCameraWorldPos);
	for (size_t index = 1; index < m_instances.size(); ++index)
	{
		worstScore = (std::max)(worstScore, DxrCasterDistanceScore(m_instances[index], m_registrationCameraWorldPos));
	}
	return candidateScore < worstScore;
}

bool DxrReflection::IsLikelyReflectionReceiverOnlyCached(const Mesh* mesh, float metallic, float roughness, const XMFLOAT4& baseColor)
{
	if (baseColor.w < 0.70f) return true;
	if (!mesh || !mesh->HasCpuData()) return false;

	auto cacheIt = m_receiverGeometryCache.find(mesh);
	if (cacheIt == m_receiverGeometryCache.end())
	{
		ReceiverGeometryInfo info{};
		const auto& vertices = mesh->GetCpuVertices();
		if (!vertices.empty())
		{
			XMFLOAT3 mn = vertices.front().position;
			XMFLOAT3 mx = vertices.front().position;
			for (const SimpleVertex& v : vertices)
			{
				mn.x = (std::min)(mn.x, v.position.x); mn.y = (std::min)(mn.y, v.position.y); mn.z = (std::min)(mn.z, v.position.z);
				mx.x = (std::max)(mx.x, v.position.x); mx.y = (std::max)(mx.y, v.position.y); mx.z = (std::max)(mx.z, v.position.z);
			}
			const float ex = std::fabs(mx.x - mn.x);
			const float ey = std::fabs(mx.y - mn.y);
			const float ez = std::fabs(mx.z - mn.z);
			info.maxExtent = (std::max)(ex, (std::max)(ey, ez));
			info.minExtent = (std::min)(ex, (std::min)(ey, ez));
			info.valid = true;
		}
		cacheIt = m_receiverGeometryCache.emplace(mesh, info).first;
	}

	const ReceiverGeometryInfo& info = cacheIt->second;
	if (!info.valid) return false;
	const bool largeFlatMesh = (info.maxExtent >= 3.0f) &&
		(info.minExtent <= info.maxExtent * 0.090f || info.minExtent <= 0.035f);
	const bool veryLargeReceiverLikeMesh = (info.maxExtent >= 18.0f) &&
		(info.minExtent <= info.maxExtent * 0.28f);
	const bool transparentReceiverPlane = (baseColor.w < 0.78f) && (largeFlatMesh || veryLargeReceiverLikeMesh);
	const bool smoothWaterOrMirrorPlane = largeFlatMesh && (info.maxExtent >= 6.0f) && (metallic < 0.35f) && (roughness <= 0.12f);
	const bool roughTerrainPlate = veryLargeReceiverLikeMesh && (metallic < 0.35f) && (roughness >= 0.38f);
	return transparentReceiverPlane || smoothWaterOrMirrorPlane || roughTerrainPlate;
}

bool DxrReflection::TryRegisterCandidate(Instance&& instance, uint64_t key)
{
	if (m_instanceKeys.find(key) != m_instanceKeys.end())
		return false;

	if (m_registrationDistanceCullEnabled)
	{
		const XMFLOAT3 position = GetInstanceTranslation(instance.world);
		if (DistanceSq(position, m_registrationCameraWorldPos) > m_registrationCullDistanceSq)
			return false;
	}

	instance.registrationKey = key;
	if (!m_registrationBudgetEnabled || m_registrationMaxInstances == 0u)
	{
		m_instanceKeys.insert(key);
		m_instances.push_back(std::move(instance));
		return true;
	}

	const size_t maxInstances = static_cast<size_t>(m_registrationMaxInstances);
	if (m_instances.size() < maxInstances)
	{
		m_instanceKeys.insert(key);
		m_instances.push_back(std::move(instance));
		return true;
	}

	const float candidateScore = DxrCasterDistanceScore(instance, m_registrationCameraWorldPos);
	size_t worstIndex = 0;
	float worstScore = DxrCasterDistanceScore(m_instances[0], m_registrationCameraWorldPos);
	for (size_t index = 1; index < m_instances.size(); ++index)
	{
		const float score = DxrCasterDistanceScore(m_instances[index], m_registrationCameraWorldPos);
		if (score > worstScore)
		{
			worstScore = score;
			worstIndex = index;
		}
	}

	if (candidateScore >= worstScore)
		return false;

	m_instanceKeys.erase(m_instances[worstIndex].registrationKey);
	m_instances[worstIndex] = std::move(instance);
	m_instanceKeys.insert(key);
	return true;
}

void DxrReflection::MarkDynamicReceiverThisFrame()
{
	m_hasDynamicReceiverThisFrame = true;
}

void DxrReflection::RegisterInstance(const Mesh* mesh, const XMMATRIX& world, const XMFLOAT4& c, float m, float r, const Texture* baseColorTexture, const Texture* metallicRoughnessTexture)
{
	XMFLOAT4X4 w{};
	XMStoreFloat4x4(&w, world);
	RegisterInstance(mesh, w, c, m, r, baseColorTexture, metallicRoughnessTexture);
}

void DxrReflection::RegisterInstance(const Mesh* mesh, const XMFLOAT4X4& world, const XMFLOAT4& c, float m, float r, const Texture* baseColorTexture, const Texture* metallicRoughnessTexture)
{
	if (!mesh || !mesh->GetVertexResource() || !mesh->GetIndexResource() || mesh->GetIndexCount() == 0) return;
	if (!mesh->HasCpuData()) return;
	if (!IsFiniteTransform(world)) return;
	if (!ShouldConsiderCandidate(world, false)) return;

	const Texture* validTexture = (baseColorTexture && baseColorTexture->GetResource() && baseColorTexture->GetSrvGpuHandle().ptr != 0 && baseColorTexture->GetSrvIndex() != UINT32_MAX) ? baseColorTexture : nullptr;
	const Texture* validMetallicRoughnessTexture = (metallicRoughnessTexture && metallicRoughnessTexture->GetResource() && metallicRoughnessTexture->GetSrvGpuHandle().ptr != 0 && metallicRoughnessTexture->GetSrvIndex() != UINT32_MAX) ? metallicRoughnessTexture : nullptr;
	const float metallic = std::clamp(m, 0.0f, 1.0f);
	const float roughness = std::clamp(r, 0.0f, 1.0f);

	if (IsLikelyReflectionReceiverOnlyCached(mesh, metallic, roughness, c)) return;

	const uint64_t key = MakeInstanceKey(mesh, world, c, metallic, roughness, validTexture, validMetallicRoughnessTexture);

	Instance i{};
	i.mesh = mesh;
	i.world = world;
	i.baseColor = c;
	i.metallic = metallic;
	i.roughness = roughness;
	i.baseColorTexture = validTexture;
	i.metallicRoughnessTexture = validMetallicRoughnessTexture;
	TryRegisterCandidate(std::move(i), key);
}

void DxrReflection::RegisterSkinnedInstance(const Mesh* mesh, const XMMATRIX& world, const XMFLOAT4& c, float m, float r, const std::vector<XMFLOAT4X4>& skinMatrices, const Texture* baseColorTexture, const Texture* metallicRoughnessTexture)
{
	XMFLOAT4X4 w{};
	XMStoreFloat4x4(&w, world);
	RegisterSkinnedInstance(mesh, w, c, m, r, skinMatrices, baseColorTexture, metallicRoughnessTexture);
}

void DxrReflection::RegisterSkinnedInstance(const Mesh* mesh, const XMFLOAT4X4& world, const XMFLOAT4& c, float m, float r, const std::vector<XMFLOAT4X4>& skinMatrices, const Texture* baseColorTexture, const Texture* metallicRoughnessTexture)
{
	if (!mesh || !mesh->GetVertexResource() || !mesh->GetIndexResource() || mesh->GetIndexCount() == 0) return;
	if (!mesh->HasCpuData()) return;
	if (!IsFiniteTransform(world)) return;
	if (skinMatrices.empty())
	{
		RegisterInstance(mesh, world, c, m, r, baseColorTexture, metallicRoughnessTexture);
		return;
	}
	if (m_registrationRejectAllSkinned) return;
	if (!ShouldConsiderCandidate(world, true)) return;

	const Texture* validTexture = (baseColorTexture && baseColorTexture->GetResource() && baseColorTexture->GetSrvGpuHandle().ptr != 0 && baseColorTexture->GetSrvIndex() != UINT32_MAX) ? baseColorTexture : nullptr;
	const Texture* validMetallicRoughnessTexture = (metallicRoughnessTexture && metallicRoughnessTexture->GetResource() && metallicRoughnessTexture->GetSrvGpuHandle().ptr != 0 && metallicRoughnessTexture->GetSrvIndex() != UINT32_MAX) ? metallicRoughnessTexture : nullptr;
	const float metallic = std::clamp(m, 0.0f, 1.0f);
	const float roughness = std::clamp(r, 0.0f, 1.0f);

	uint64_t key = MakeInstanceKey(mesh, world, c, metallic, roughness, validTexture, validMetallicRoughnessTexture);
	key = HashU64(key, 0x534B494E4E454455ull);
	key = HashSkinMatricesForKey(key, skinMatrices);

	Instance i{};
	i.mesh = mesh;
	i.world = world;
	i.baseColor = c;
	i.metallic = metallic;
	i.roughness = roughness;
	i.baseColorTexture = validTexture;
	i.metallicRoughnessTexture = validMetallicRoughnessTexture;
	i.skinned = true;
	i.skinMatrices = skinMatrices;
	TryRegisterCandidate(std::move(i), key);
}

bool DxrReflection::EnsureInlinePipeline()
{
	if (m_inlineRootSig && m_inlinePso) return true;

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev) { SetStatus("D3D12 device is null while creating DXR inline pipeline."); return false; }

	std::array<D3D12_DESCRIPTOR_RANGE, 6> ranges{};
	ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
	ranges[0].NumDescriptors = 1;
	ranges[0].BaseShaderRegister = 0;
	ranges[0].RegisterSpace = 0;
	ranges[0].OffsetInDescriptorsFromTableStart = 0;

	for (UINT i = 1; i < 5; ++i)
	{
		ranges[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		ranges[i].NumDescriptors = 1;
		ranges[i].BaseShaderRegister = i;
		ranges[i].RegisterSpace = 0;
		ranges[i].OffsetInDescriptorsFromTableStart = 0;
	}
	ranges[4].BaseShaderRegister = 5;

	ranges[5].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	ranges[5].NumDescriptors = 32768;
	ranges[5].BaseShaderRegister = 8;
	ranges[5].RegisterSpace = 0;
	ranges[5].OffsetInDescriptorsFromTableStart = 0;

	std::array<D3D12_ROOT_PARAMETER, 11> params{};
	params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
	params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[0].Descriptor.ShaderRegister = 0;

	params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
	params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[1].Descriptor.ShaderRegister = 0;

	params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[2].DescriptorTable.NumDescriptorRanges = 1;
	params[2].DescriptorTable.pDescriptorRanges = &ranges[0]; // u0

	params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[3].DescriptorTable.NumDescriptorRanges = 1;
	params[3].DescriptorTable.pDescriptorRanges = &ranges[1];

	params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[4].DescriptorTable.NumDescriptorRanges = 1;
	params[4].DescriptorTable.pDescriptorRanges = &ranges[2];

	params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[5].DescriptorTable.NumDescriptorRanges = 1;
	params[5].DescriptorTable.pDescriptorRanges = &ranges[3];

	params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
	params[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[6].Descriptor.ShaderRegister = 4;

	params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[7].DescriptorTable.NumDescriptorRanges = 1;
	params[7].DescriptorTable.pDescriptorRanges = &ranges[4];

	params[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
	params[8].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[8].Descriptor.ShaderRegister = 6;

	params[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
	params[9].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[9].Descriptor.ShaderRegister = 7;

	params[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[10].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
	params[10].DescriptorTable.NumDescriptorRanges = 1;
	params[10].DescriptorTable.pDescriptorRanges = &ranges[5];

	D3D12_STATIC_SAMPLER_DESC sampler{};
	sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	sampler.MipLODBias = 0.0f;
	sampler.MaxAnisotropy = 1;
	sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
	sampler.MinLOD = 0.0f;
	sampler.MaxLOD = D3D12_FLOAT32_MAX;
	sampler.ShaderRegister = 0;
	sampler.RegisterSpace = 0;
	sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

	D3D12_ROOT_SIGNATURE_DESC rsDesc{};
	rsDesc.NumParameters = static_cast<UINT>(params.size());
	rsDesc.pParameters = params.data();
	rsDesc.NumStaticSamplers = 1;
	rsDesc.pStaticSamplers = &sampler;
	rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
	std::string status;
	if (!SerializeRootSignature(dev, rsDesc, m_inlineRootSig, status))
	{
		SetStatus("DXR inline root signature failed: %s", status.c_str());
		return false;
	}

	ComPtr<IDxcBlob> cs;
	if (!CompileDxil(L"EngineCore/Scr/Framework/Shader/DXRReflectionShader/DxrReflectionInline_CS.hlsl", L"main", L"cs_6_5", cs, status))
	{
		SetStatus("DXR inline compute shader failed: %s", status.c_str());
		return false;
	}

	D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
	pso.pRootSignature = m_inlineRootSig.Get();
	pso.CS = { cs->GetBufferPointer(), cs->GetBufferSize() };
	HRESULT hr = dev->CreateComputePipelineState(&pso, IID_PPV_ARGS(m_inlinePso.ReleaseAndGetAddressOf()));
	if (FAILED(hr))
	{
		SetStatus("CreateComputePipelineState(DXR inline reflection) failed: %s", HrToString(hr).c_str());
		return false;
	}

	return true;
}

bool DxrReflection::EnsureCompositePipeline()
{
	if (m_compositeRootSig && m_compositePso) return true;

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev) { SetStatus("D3D12 device is null while creating DXR composite pipeline."); return false; }

	D3D12_DESCRIPTOR_RANGE ranges[4]{};
	for (UINT i = 0; i < 4; ++i)
	{
		ranges[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		ranges[i].NumDescriptors = 1;
		ranges[i].BaseShaderRegister = i;
		ranges[i].RegisterSpace = 0;
		ranges[i].OffsetInDescriptorsFromTableStart = 0;
	}

	D3D12_ROOT_PARAMETER params[5]{};
	params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
	params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
	params[0].Descriptor.ShaderRegister = 0;

	for (UINT i = 0; i < 4; ++i)
	{
		params[i + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		params[i + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		params[i + 1].DescriptorTable.NumDescriptorRanges = 1;
		params[i + 1].DescriptorTable.pDescriptorRanges = &ranges[i];
	}

	D3D12_STATIC_SAMPLER_DESC sampler{};
	sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
	sampler.MipLODBias = 0.0f;
	sampler.MaxAnisotropy = 1;
	sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
	sampler.MinLOD = 0.0f;
	sampler.MaxLOD = D3D12_FLOAT32_MAX;
	sampler.ShaderRegister = 0;
	sampler.RegisterSpace = 0;
	sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

	D3D12_ROOT_SIGNATURE_DESC rsDesc{};
	rsDesc.NumParameters = _countof(params);
	rsDesc.pParameters = params;
	rsDesc.NumStaticSamplers = 1;
	rsDesc.pStaticSamplers = &sampler;
	rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
	std::string status;
	if (!SerializeRootSignature(dev, rsDesc, m_compositeRootSig, status))
	{
		SetStatus("DXR composite root signature failed: %s", status.c_str());
		return false;
	}

	ComPtr<ID3DBlob> vs, ps;
	if (!CompileLegacyShader(L"EngineCore/Scr/Framework/Shader/PostProcessShader/PostProcess_VS.hlsl", "main", "vs_5_1", vs, status))
	{
		SetStatus("DXR composite VS failed: %s", status.c_str());
		return false;
	}
	if (!CompileLegacyShader(L"EngineCore/Scr/Framework/Shader/DXRReflectionShader/DXRReflectionComposite_PS.hlsl", "main", "ps_5_1", ps, status))
	{
		SetStatus("DXR composite PS failed: %s", status.c_str());
		return false;
	}

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
	pso.pRootSignature = m_compositeRootSig.Get();
	pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
	pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
	pso.InputLayout = { nullptr, 0 };
	pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	pso.RasterizerState.FrontCounterClockwise = FALSE;
	pso.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
	pso.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
	pso.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
	pso.RasterizerState.DepthClipEnable = TRUE;
	pso.RasterizerState.MultisampleEnable = FALSE;
	pso.RasterizerState.AntialiasedLineEnable = FALSE;
	pso.RasterizerState.ForcedSampleCount = 0;
	pso.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
	pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	pso.DepthStencilState.DepthEnable = FALSE;
	pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
	pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
	pso.DepthStencilState.StencilEnable = FALSE;
	pso.SampleMask = UINT_MAX;
	pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pso.NumRenderTargets = 1;
	pso.RTVFormats[0] = m_format;
	pso.SampleDesc.Count = 1;

	if (!CreateCachedGraphicsPipelineState(dev, pso, m_compositePso))
	{
		SetStatus("CreateGraphicsPipelineState(DXR composite) failed.");
		return false;
	}
	return true;
}

bool DxrReflection::EnsureBlas(const Mesh* mesh, ID3D12GraphicsCommandList4* cmd)
{
	if (!mesh || !cmd || !mesh->GetVertexResource() || !mesh->GetIndexResource() || !mesh->HasCpuData()) return false;
	auto it = m_blas.find(mesh);
	if (it != m_blas.end() && it->second.result && !mesh->IsDynamic()) return true;
	if (it != m_blas.end() && mesh->IsDynamic()) m_blas.erase(it);

	D3D12_RAYTRACING_GEOMETRY_DESC geo{};
	geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
	geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
	geo.Triangles.VertexBuffer.StartAddress = mesh->GetVertexResource()->GetGPUVirtualAddress();
	geo.Triangles.VertexBuffer.StrideInBytes = mesh->GetVertexStride();
	geo.Triangles.VertexCount = static_cast<UINT>(mesh->GetCpuVertices().size());
	geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
	geo.Triangles.IndexBuffer = mesh->GetIndexResource()->GetGPUVirtualAddress();
	geo.Triangles.IndexCount = mesh->GetIndexCount();
	geo.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;

	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
	inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
	inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	inputs.NumDescs = 1;
	inputs.pGeometryDescs = &geo;
	inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;

	Blas b{};
	if (!PrepareAccelerationStructure(inputs, b.result, b.scratch, "BLAS prebuild returned zero size."))
		return false;

	D3D12_RESOURCE_BARRIER toRead[2]{};
	D3D12_RESOURCE_BARRIER toDraw[2]{};
	UINT barrierCount = 0;
	if (!mesh->IsDynamic())
	{
		toRead[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		toRead[0].Transition.pResource = mesh->GetVertexResource();
		toRead[0].Transition.StateBefore = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
		toRead[0].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
		toRead[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		toRead[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		toRead[1].Transition.pResource = mesh->GetIndexResource();
		toRead[1].Transition.StateBefore = D3D12_RESOURCE_STATE_INDEX_BUFFER;
		toRead[1].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
		toRead[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		toDraw[0] = toRead[0];
		std::swap(toDraw[0].Transition.StateBefore, toDraw[0].Transition.StateAfter);
		toDraw[1] = toRead[1];
		std::swap(toDraw[1].Transition.StateBefore, toDraw[1].Transition.StateAfter);
		barrierCount = 2;
		cmd->ResourceBarrier(barrierCount, toRead);
	}

	RecordAccelerationStructureBuild(cmd, inputs, b.result.Get(), b.scratch.Get());

	if (barrierCount > 0)
		cmd->ResourceBarrier(barrierCount, toDraw);

	m_blas[mesh] = std::move(b);
	return true;
}

namespace
{
	// DXR のインスタンス変換は 3x4 の行優先。XMFLOAT4X4 (行ベクトル形式) を転置して詰める。
	void FillDxrInstanceTransform(D3D12_RAYTRACING_INSTANCE_DESC& d, const XMFLOAT4X4& w)
	{
		d.Transform[0][0] = w._11; d.Transform[0][1] = w._21; d.Transform[0][2] = w._31; d.Transform[0][3] = w._41;
		d.Transform[1][0] = w._12; d.Transform[1][1] = w._22; d.Transform[1][2] = w._32; d.Transform[1][3] = w._42;
		d.Transform[2][0] = w._13; d.Transform[2][1] = w._23; d.Transform[2][2] = w._33; d.Transform[2][3] = w._43;
	}

	const XMFLOAT4X4 kIdentityTransform(
		1.0f, 0.0f, 0.0f, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f);

	// 4ボーンのスキニングを CPU で行い、ワールド空間の位置と法線を返す。
	void SkinVertexToWorld(const SimpleVertex& v, const std::vector<XMFLOAT4X4>& skinMatrices, FXMMATRIX world, XMFLOAT3& outPosition, XMFLOAT3& outNormal)
	{
		XMVECTOR p = XMLoadFloat3(&v.position);
		XMVECTOR n = XMLoadFloat3(&v.normal);

		const uint32_t jointIdx[4] = { v.boneIndex.x, v.boneIndex.y, v.boneIndex.z, v.boneIndex.w };
		const float weights[4] = { v.boneWeight.x, v.boneWeight.y, v.boneWeight.z, v.boneWeight.w };

		XMVECTOR skinnedP = XMVectorZero();
		XMVECTOR skinnedN = XMVectorZero();
		float weightSum = 0.0f;
		for (int b = 0; b < 4; ++b)
		{
			const float weight = weights[b];
			const uint32_t joint = jointIdx[b];
			if (weight <= 0.00001f || joint >= skinMatrices.size()) continue;

			XMMATRIX skin = XMLoadFloat4x4(&skinMatrices[joint]);
			skinnedP += XMVector3TransformCoord(p, skin) * weight;
			skinnedN += XMVector3TransformNormal(n, skin) * weight;
			weightSum += weight;
		}

		if (weightSum > 0.00001f)
		{
			const float invWeight = 1.0f / weightSum;
			p = skinnedP * invWeight;
			n = skinnedN * invWeight;
		}

		XMStoreFloat3(&outPosition, XMVector3TransformCoord(p, world));
		XMStoreFloat3(&outNormal, XMVector3Normalize(XMVector3TransformNormal(n, world)));
	}

	bool IsSkinnedDxrInstance(const DxrReflection::Instance& inst)
	{
		return inst.skinned && !inst.skinMatrices.empty();
	}

	// シェーダーから SRV 番号で読めるテクスチャか。
	bool IsBindlessReadable(const Texture* tex)
	{
		return tex && tex->GetResource() && tex->GetSrvGpuHandle().ptr != 0 && tex->GetSrvIndex() != UINT32_MAX;
	}
}

// 静的メッシュは BLAS を使い回し、スキンメッシュはこのフレームの姿勢で CPU スキニングした BLAS を作って、
// 両方を1つの TLAS にまとめる。反射シェーダーが読む頂点・インスタンス情報も同じ順で用意する。
bool DxrReflection::BuildTlas(ID3D12GraphicsCommandList4* cmd, const XMFLOAT3& cameraWorldPos, const Settings& settings)
{
	if (!cmd || m_instances.empty())
	{
		SetStatus("No DXR instances were registered this frame. Check StandardShader::RegisterInstance path.");
		return false;
	}

	TlasCullCounts culled{};
	if (!CullTlasInstances(cameraWorldPos, settings, culled))
		return false;

	FrameResources& fr = AcquireFrameResources();
	const UINT instanceCount = static_cast<UINT>(std::min<size_t>(m_instances.size(), 65535));

	// m_fastMaterialOnlyHits が OFF の時は、静的メッシュも三角形単位の正確な陰影を出すため頂点を GPU へ渡す。
	const bool exactStaticShading = !m_fastMaterialOnlyHits;
	UINT skinnedCount = 0;
	bool staticGeometryRebuilt = false;
	if (exactStaticShading && !RefreshStaticExactGeometry(instanceCount, staticGeometryRebuilt))
		return false;
	if (!PackInstanceGeometry(instanceCount, exactStaticShading, skinnedCount))
		return false;
	if (!UploadInstanceGeometry(fr, exactStaticShading))
		return false;
	if (!BuildSkinnedBlases(cmd, fr, instanceCount))
		return false;
	if (!WriteInstanceDescs(cmd, fr, instanceCount))
		return false;
	if (!WriteInstanceMaterials(cmd, fr, instanceCount))
		return false;
	if (!BuildTopLevel(cmd, fr, instanceCount))
		return false;

	SetStatus("DXR AS build OK. instances=%u, skinnedBLAS=%u, materialOnly=%s, staticExactCache=%s, distCull=%u, skinCull=%u, budgetCull=%u",
		static_cast<unsigned int>(instanceCount),
		static_cast<unsigned int>(skinnedCount),
		m_fastMaterialOnlyHits ? "on" : "off",
		exactStaticShading ? (staticGeometryRebuilt ? "rebuilt" : "reused") : "off",
		culled.distance,
		culled.skinnedLimit,
		culled.budget);
	return true;
}

bool DxrReflection::CullTlasInstances(const XMFLOAT3& cameraWorldPos, const Settings& settings, TlasCullCounts& outCulled)
{
	const size_t beforeDistanceCull = m_instances.size();
	if (settings.enableCasterDistanceCull)
	{
		m_instances.erase(
			std::remove_if(
				m_instances.begin(),
				m_instances.end(),
				[&](const Instance& inst) { return ShouldCullDxrCasterByDistance(inst, cameraWorldPos, settings); }),
			m_instances.end());

		if (m_instances.empty())
		{
			SetStatus("DXR TLAS skipped: all %u instances were culled by distance. maxDistance=%.1f casterCull=%.1f",
				static_cast<unsigned int>(beforeDistanceCull),
				static_cast<double>(settings.maxDistance),
				static_cast<double>(settings.casterCullDistance));
			return false;
		}
	}
	outCulled.distance = static_cast<unsigned int>(beforeDistanceCull - m_instances.size());

	ApplySkinnedCasterLimit(m_instances, cameraWorldPos, settings, outCulled.skinnedLimit);
	if (m_instances.empty())
	{
		SetStatus("DXR TLAS skipped: all instances were removed by the skinned caster limit.");
		return false;
	}

	ApplyDxrInstanceBudget(m_instances, cameraWorldPos, settings, outCulled.budget);
	if (m_instances.empty())
	{
		SetStatus("DXR TLAS skipped: instance budget removed all casters.");
		return false;
	}
	return true;
}

DxrReflection::FrameResources& DxrReflection::AcquireFrameResources()
{
	if (m_frameResources.empty())
		m_frameResources.resize(std::max<uint32_t>(1u, Dx12Device::GetFrameCount()));
	m_activeFrameResource = Dx12Device::Instance().GetFrameIndex() % static_cast<uint32_t>(m_frameResources.size());
	return m_frameResources[m_activeFrameResource];
}

bool DxrReflection::RefreshStaticExactGeometry(UINT instanceCount, bool& outRebuilt)
{
	// 静的メッシュの並びが前フレームと同じなら、ワールド変換は TLAS 側で掛けるので頂点はそのまま使い回せる。
	uint64_t staticSequenceHash = 1469598103934665603ull;
	uint32_t staticInstanceCount = 0;
	for (UINT i = 0; i < instanceCount; ++i)
	{
		const Instance& inst = m_instances[i];
		const Mesh* mesh = inst.mesh;
		if (!mesh || !mesh->HasCpuData()) return false;
		if (IsSkinnedDxrInstance(inst)) continue;

		const auto& srcVertices = mesh->GetCpuVertices();
		const auto& srcIndices = mesh->GetCpuIndices();
		if (srcVertices.empty() || srcIndices.empty()) return false;

		staticSequenceHash = HashU64(staticSequenceHash, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mesh)));
		staticSequenceHash = HashU64(staticSequenceHash, static_cast<uint64_t>(srcVertices.size()));
		staticSequenceHash = HashU64(staticSequenceHash, static_cast<uint64_t>(srcIndices.size()));
		++staticInstanceCount;
	}

	outRebuilt = m_staticExactGeometry.sequenceHash != staticSequenceHash || m_staticExactGeometry.instanceCount != staticInstanceCount;
	if (!outRebuilt)
		return true;

	StaticExactGeometryCache& cache = m_staticExactGeometry;
	cache = {};
	cache.sequenceHash = staticSequenceHash;
	cache.instanceCount = staticInstanceCount;
	cache.ranges.reserve(staticInstanceCount);
	for (UINT i = 0; i < instanceCount; ++i)
	{
		const Instance& inst = m_instances[i];
		if (IsSkinnedDxrInstance(inst)) continue;

		const auto& srcVertices = inst.mesh->GetCpuVertices();
		const auto& srcIndices = inst.mesh->GetCpuIndices();

		PackedInstanceRange range{};
		range.vertexOffset = static_cast<uint32_t>(cache.vertices.size());
		range.indexOffset = static_cast<uint32_t>(cache.indices.size());
		range.indexCount = static_cast<uint32_t>(srcIndices.size());
		range.vertexCount = static_cast<uint32_t>(srcVertices.size());
		range.skinned = false;
		cache.ranges.push_back(range);

		for (const SimpleVertex& v : srcVertices)
		{
			VertexGpu gv{};
			gv.position = v.position;
			XMStoreFloat3(&gv.normal, XMVector3Normalize(XMLoadFloat3(&v.normal)));
			gv.color = v.color;
			gv.uv = v.texcoord;
			cache.vertices.push_back(gv);
		}
		cache.indices.insert(cache.indices.end(), srcIndices.begin(), srcIndices.end());
	}
	cache.vertexCount = static_cast<uint32_t>(cache.vertices.size());
	cache.indexCount = static_cast<uint32_t>(cache.indices.size());

	// どのフレームの Upload バッファも、新しい静的頂点をまだ持っていない。
	for (FrameResources& cachedFr : m_frameResources)
	{
		cachedFr.staticExactGeometryUploaded = false;
		cachedFr.staticExactGeometryHash = 0;
	}
	return true;
}

bool DxrReflection::PackInstanceGeometry(UINT instanceCount, bool exactStaticShading, UINT& outSkinnedCount)
{
	// 頂点・インデックスバッファは [静的キャッシュ][このフレームのスキン頂点] の順に並べる。
	const uint32_t staticVertexCount = exactStaticShading ? m_staticExactGeometry.vertexCount : 0u;
	const uint32_t staticIndexCount = exactStaticShading ? m_staticExactGeometry.indexCount : 0u;
	uint32_t staticRangeCursor = 0;

	m_tlasRangesScratch.assign(instanceCount, PackedInstanceRange{});
	auto& dynamicVertices = m_dynamicVerticesScratch;
	auto& dynamicIndices = m_dynamicIndicesScratch;
	dynamicVertices.clear();
	dynamicIndices.clear();
	if (dynamicVertices.capacity() < 4096u) dynamicVertices.reserve(4096u);
	if (dynamicIndices.capacity() < 8192u) dynamicIndices.reserve(8192u);

	for (UINT i = 0; i < instanceCount; ++i)
	{
		const Instance& inst = m_instances[i];
		const Mesh* mesh = inst.mesh;
		if (!mesh || !mesh->HasCpuData()) return false;

		const auto& srcVertices = mesh->GetCpuVertices();
		const auto& srcIndices = mesh->GetCpuIndices();
		if (srcVertices.empty() || srcIndices.empty()) return false;

		if (!IsSkinnedDxrInstance(inst))
		{
			if (exactStaticShading)
			{
				if (staticRangeCursor >= m_staticExactGeometry.ranges.size())
				{
					SetStatus("DXR static exact-geometry cache mismatch.");
					return false;
				}
				m_tlasRangesScratch[i] = m_staticExactGeometry.ranges[staticRangeCursor++];
			}
			continue;
		}

		++outSkinnedCount;
		PackedInstanceRange& range = m_tlasRangesScratch[i];
		range.vertexOffset = staticVertexCount + static_cast<uint32_t>(dynamicVertices.size());
		range.indexOffset = staticIndexCount + static_cast<uint32_t>(dynamicIndices.size());
		range.indexCount = static_cast<uint32_t>(srcIndices.size());
		range.vertexCount = static_cast<uint32_t>(srcVertices.size());
		range.skinned = true;

		const XMMATRIX world = XMLoadFloat4x4(&inst.world);
		for (const SimpleVertex& v : srcVertices)
		{
			VertexGpu gv{};
			SkinVertexToWorld(v, inst.skinMatrices, world, gv.position, gv.normal);
			gv.color = v.color;
			gv.uv = v.texcoord;
			dynamicVertices.push_back(gv);
		}
		dynamicIndices.insert(dynamicIndices.end(), srcIndices.begin(), srcIndices.end());
	}
	return true;
}

bool DxrReflection::UploadInstanceGeometry(FrameResources& fr, bool exactStaticShading)
{
	const uint32_t staticVertexCount = exactStaticShading ? m_staticExactGeometry.vertexCount : 0u;
	const uint32_t staticIndexCount = exactStaticShading ? m_staticExactGeometry.indexCount : 0u;
	const auto& dynamicVertices = m_dynamicVerticesScratch;
	const auto& dynamicIndices = m_dynamicIndicesScratch;

	// 頂点が1つもないと SRV を作れないので、ダミーを1つ置く。
	const bool needsDummyGeometry = (staticVertexCount + dynamicVertices.size()) == 0;
	const uint32_t totalVertexCount = needsDummyGeometry ? 1u : (staticVertexCount + static_cast<uint32_t>(dynamicVertices.size()));
	const uint32_t totalIndexCount = needsDummyGeometry ? 1u : (staticIndexCount + static_cast<uint32_t>(dynamicIndices.size()));
	const UINT64 vertexDataBytes = AlignUp(sizeof(VertexGpu) * static_cast<UINT64>(totalVertexCount), 256);
	const UINT64 indexDataBytes = AlignUp(sizeof(uint32_t) * static_cast<UINT64>(totalIndexCount), 256);

	// バッファを作り直したら、静的キャッシュも転送し直す。
	ID3D12Resource* oldVertexUpload = fr.vertexDataUpload.Get();
	ID3D12Resource* oldIndexUpload = fr.indexDataUpload.Get();
	if (!EnsureUploadBuffer(vertexDataBytes, fr.vertexDataUpload)) return false;
	if (!EnsureUploadBuffer(indexDataBytes, fr.indexDataUpload)) return false;
	if (fr.vertexDataUpload.Get() != oldVertexUpload || fr.indexDataUpload.Get() != oldIndexUpload)
	{
		fr.staticExactGeometryUploaded = false;
		fr.staticExactGeometryHash = 0;
	}

	if (needsDummyGeometry)
	{
		VertexGpu dummy{};
		dummy.normal = XMFLOAT3(0.0f, 1.0f, 0.0f);
		dummy.color = XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
		const uint32_t dummyIndex = 0u;
		if (!UpdateUploadBuffer(fr.vertexDataUpload.Get(), &dummy, sizeof(dummy))) return false;
		if (!UpdateUploadBuffer(fr.indexDataUpload.Get(), &dummyIndex, sizeof(dummyIndex))) return false;
		fr.staticExactGeometryUploaded = false;
		fr.staticExactGeometryHash = 0;
		return true;
	}

	if (staticVertexCount > 0 && staticIndexCount > 0 &&
		(!fr.staticExactGeometryUploaded || fr.staticExactGeometryHash != m_staticExactGeometry.sequenceHash))
	{
		if (!UpdateUploadBufferRegion(fr.vertexDataUpload.Get(), 0, m_staticExactGeometry.vertices.data(), sizeof(VertexGpu) * static_cast<UINT64>(staticVertexCount))) return false;
		if (!UpdateUploadBufferRegion(fr.indexDataUpload.Get(), 0, m_staticExactGeometry.indices.data(), sizeof(uint32_t) * static_cast<UINT64>(staticIndexCount))) return false;
		fr.staticExactGeometryUploaded = true;
		fr.staticExactGeometryHash = m_staticExactGeometry.sequenceHash;
	}

	if (!dynamicVertices.empty())
	{
		const UINT64 vertexOffsetBytes = sizeof(VertexGpu) * static_cast<UINT64>(staticVertexCount);
		if (!UpdateUploadBufferRegion(fr.vertexDataUpload.Get(), vertexOffsetBytes, dynamicVertices.data(), sizeof(VertexGpu) * static_cast<UINT64>(dynamicVertices.size())))
			return false;
	}
	if (!dynamicIndices.empty())
	{
		const UINT64 indexOffsetBytes = sizeof(uint32_t) * static_cast<UINT64>(staticIndexCount);
		if (!UpdateUploadBufferRegion(fr.indexDataUpload.Get(), indexOffsetBytes, dynamicIndices.data(), sizeof(uint32_t) * static_cast<UINT64>(dynamicIndices.size())))
			return false;
	}
	return true;
}

D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS DxrReflection::PerFrameBuildFlags() const
{
	return m_preferFastDxrBuild
		? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD
		: D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
}

bool DxrReflection::PrepareAccelerationStructure(
	const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
	Microsoft::WRL::ComPtr<ID3D12Resource>& result,
	Microsoft::WRL::ComPtr<ID3D12Resource>& scratch,
	const char* zeroSizeStatus)
{
	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
	m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);
	if (info.ResultDataMaxSizeInBytes == 0)
	{
		SetStatus("%s", zeroSizeStatus);
		return false;
	}
	return EnsureDefaultBuffer(info.ResultDataMaxSizeInBytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, result) &&
		EnsureDefaultBuffer(info.ScratchDataSizeInBytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, scratch);
}

void DxrReflection::RecordAccelerationStructureBuild(
	ID3D12GraphicsCommandList4* cmd,
	const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
	ID3D12Resource* result,
	ID3D12Resource* scratch)
{
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
	build.Inputs = inputs;
	build.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
	build.DestAccelerationStructureData = result->GetGPUVirtualAddress();
	cmd->BuildRaytracingAccelerationStructure(&build, 0, nullptr);

	// 続けて読む (TLAS 構築 / レイトレース) 前に、構築の書き込みを終わらせる。
	D3D12_RESOURCE_BARRIER uav{};
	uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	uav.UAV.pResource = result;
	cmd->ResourceBarrier(1, &uav);
}

bool DxrReflection::BuildSkinnedBlases(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount)
{
	fr.instanceBlas.clear();
	fr.instanceBlas.resize(instanceCount);

	for (UINT i = 0; i < instanceCount; ++i)
	{
		const PackedInstanceRange& range = m_tlasRangesScratch[i];
		if (!range.skinned) continue;
		if (range.vertexCount == 0 || range.indexCount == 0) return false;

		D3D12_RAYTRACING_GEOMETRY_DESC geo{};
		geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
		geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
		geo.Triangles.VertexBuffer.StartAddress = fr.vertexDataUpload->GetGPUVirtualAddress() + sizeof(VertexGpu) * static_cast<UINT64>(range.vertexOffset);
		geo.Triangles.VertexBuffer.StrideInBytes = sizeof(VertexGpu);
		geo.Triangles.VertexCount = range.vertexCount;
		geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
		geo.Triangles.IndexBuffer = fr.indexDataUpload->GetGPUVirtualAddress() + sizeof(uint32_t) * static_cast<UINT64>(range.indexOffset);
		geo.Triangles.IndexCount = range.indexCount;
		geo.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;

		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
		inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
		inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		inputs.NumDescs = 1;
		inputs.pGeometryDescs = &geo;
		inputs.Flags = PerFrameBuildFlags();

		Blas& blas = fr.instanceBlas[i];
		if (!PrepareAccelerationStructure(inputs, blas.result, blas.scratch, "Skinned BLAS prebuild returned zero size."))
			return false;
		RecordAccelerationStructureBuild(cmd, inputs, blas.result.Get(), blas.scratch.Get());
	}
	return true;
}

bool DxrReflection::WriteInstanceDescs(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount)
{
	const UINT64 instanceDescBytes = AlignUp(sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * static_cast<UINT64>(instanceCount), 256);
	if (!EnsureUploadBuffer(instanceDescBytes, fr.instanceDescUpload)) return false;

	m_instanceDescScratch.resize(instanceCount);
	for (UINT i = 0; i < instanceCount; ++i)
	{
		const Instance& inst = m_instances[i];
		D3D12_RAYTRACING_INSTANCE_DESC d{};
		d.InstanceID = i;
		d.InstanceMask = 0xFF;
		d.InstanceContributionToHitGroupIndex = 0;
		d.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_NONE;

		if (m_tlasRangesScratch[i].skinned)
		{
			// スキン頂点はワールド空間で作ってあるので、変換は単位行列。
			if (i >= fr.instanceBlas.size() || !fr.instanceBlas[i].result) return false;
			FillDxrInstanceTransform(d, kIdentityTransform);
			d.AccelerationStructure = fr.instanceBlas[i].result->GetGPUVirtualAddress();
		}
		else
		{
			if (!EnsureBlas(inst.mesh, cmd)) return false;
			auto blasIt = m_blas.find(inst.mesh);
			if (blasIt == m_blas.end() || !blasIt->second.result) return false;
			FillDxrInstanceTransform(d, inst.world);
			d.AccelerationStructure = blasIt->second.result->GetGPUVirtualAddress();
		}
		m_instanceDescScratch[i] = d;
	}
	return UpdateUploadBuffer(fr.instanceDescUpload.Get(), m_instanceDescScratch.data(), sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * static_cast<UINT64>(instanceCount));
}

bool DxrReflection::WriteInstanceMaterials(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount)
{
	const D3D12_RESOURCE_STATES textureReadState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	m_instanceGpuScratch.resize(instanceCount);
	for (UINT i = 0; i < instanceCount; ++i)
	{
		const Instance& inst = m_instances[i];
		const PackedInstanceRange& range = m_tlasRangesScratch[i];
		InstanceGpu& gpu = m_instanceGpuScratch[i];
		gpu.baseColor = inst.baseColor;
		gpu.metallic = inst.metallic;
		gpu.roughness = inst.roughness;
		gpu.vertexOffset = range.vertexOffset;
		gpu.indexOffset = range.indexOffset;
		gpu.indexCount = range.indexCount;

		const Texture* baseTex = inst.baseColorTexture;
		const Texture* mrTex = inst.metallicRoughnessTexture;
		const bool hasBaseTex = IsBindlessReadable(baseTex);
		const bool hasMrTex = IsBindlessReadable(mrTex);
		gpu.baseColorSrvIndex = hasBaseTex ? baseTex->GetSrvIndex() : UINT32_MAX;
		gpu.metallicRoughnessSrvIndex = hasMrTex ? mrTex->GetSrvIndex() : UINT32_MAX;
		gpu.flags = (hasBaseTex ? 1u : 0u) | (hasMrTex ? 2u : 0u);
		gpu._pad0 = 0;
		if (hasBaseTex) const_cast<Texture*>(baseTex)->Transition(cmd, textureReadState);
		if (hasMrTex) const_cast<Texture*>(mrTex)->Transition(cmd, textureReadState);

		// 法線をワールドへ戻すための行列 (列ベクトル3本)。スキン頂点は既にワールド空間。
		const XMFLOAT4X4& w = range.skinned ? kIdentityTransform : inst.world;
		gpu.worldCol0 = XMFLOAT4(w._11, w._21, w._31, w._41);
		gpu.worldCol1 = XMFLOAT4(w._12, w._22, w._32, w._42);
		gpu.worldCol2 = XMFLOAT4(w._13, w._23, w._33, w._43);
	}

	const UINT64 instanceDataBytes = AlignUp(sizeof(InstanceGpu) * static_cast<UINT64>(instanceCount), 256);
	if (!EnsureUploadBuffer(instanceDataBytes, fr.instanceDataUpload)) return false;
	return UpdateUploadBuffer(fr.instanceDataUpload.Get(), m_instanceGpuScratch.data(), sizeof(InstanceGpu) * static_cast<UINT64>(instanceCount));
}

bool DxrReflection::BuildTopLevel(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount)
{
	D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
	inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
	inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
	inputs.NumDescs = instanceCount;
	inputs.InstanceDescs = fr.instanceDescUpload->GetGPUVirtualAddress();
	inputs.Flags = PerFrameBuildFlags();

	if (!PrepareAccelerationStructure(inputs, fr.tlas, fr.tlasScratch, "TLAS prebuild returned zero size."))
		return false;
	RecordAccelerationStructureBuild(cmd, inputs, fr.tlas.Get(), fr.tlasScratch.Get());
	return true;
}


bool DxrReflection::Dispatch(
	ID3D12GraphicsCommandList* baseCmd,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSrv,
	const XMFLOAT4X4& invView,
	const XMFLOAT4X4& invProj,
	const XMFLOAT4X4& viewProj,
	const Settings& settings)
{
	if (!IsReady() || !baseCmd)
	{
		if (!IsReady()) SetStatus("DXR inline reflection is not ready: %s", m_statusText.c_str());
		return false;
	}
	if (m_instances.empty())
	{
		SetStatus("DXR dispatch skipped because no meshes were registered.");
		return false;
	}
	if (depthSrv.ptr == 0 || normalRoughnessSrv.ptr == 0 || materialSrv.ptr == 0 || sceneColorSrv.ptr == 0)
	{
		SetStatus("DXR dispatch skipped because depth/gbuffer/scene SRV is missing.");
		return false;
	}

	ComPtr<ID3D12GraphicsCommandList4> cmd4;
	HRESULT hr = baseCmd->QueryInterface(IID_PPV_ARGS(cmd4.GetAddressOf()));
	if (FAILED(hr))
	{
		SetStatus("ID3D12GraphicsCommandList4 is unavailable: %s", HrToString(hr).c_str());
		return false;
	}
	ID3D12GraphicsCommandList4* cmd = cmd4.Get();
	m_preferFastDxrBuild = settings.preferFastDxrBuild;
	m_fastMaterialOnlyHits = settings.fastMaterialOnlyHits;

	XMFLOAT3 cameraWorldPos(invView._14, invView._24, invView._34);
	if (!std::isfinite(cameraWorldPos.x) || !std::isfinite(cameraWorldPos.y) || !std::isfinite(cameraWorldPos.z) ||
		(std::fabs(cameraWorldPos.x) + std::fabs(cameraWorldPos.y) + std::fabs(cameraWorldPos.z) < 1.0e-6f))
	{
		cameraWorldPos = XMFLOAT3(invView._41, invView._42, invView._43);
	}

	const uint64_t reflectionReuseSignature = MakeReflectionReuseSignature(m_instances, settings, invView, invProj, viewProj);
	const bool signatureChanged = reflectionReuseSignature != m_lastReflectionReuseSignature;
	const bool dynamicReceiverBlocksReuse = m_hasDynamicReceiverThisFrame && !settings.allowDynamicReceiverReuse;
	const int forceRefreshInterval = std::max(0, settings.forceRefreshIntervalFrames);
	const bool forceRefreshByInterval =
		(forceRefreshInterval > 0) &&
		(m_framesSinceLastFullReflectionUpdate >= static_cast<uint32_t>(forceRefreshInterval));

	m_currentCpuProfile.signatureChanged = signatureChanged;
	m_currentCpuProfile.dynamicReceiverBlockedReuse = dynamicReceiverBlocksReuse;
	m_currentCpuProfile.framesSinceLastFullUpdate = m_framesSinceLastFullReflectionUpdate;

	const bool canReuseStaticReflection =
		settings.updateOnlyWhenNeeded &&
		settings.reuseStaticReflection &&
		settings.debugMode == 0 &&
		!dynamicReceiverBlocksReuse &&
		!forceRefreshByInterval &&
		m_hasReusableReflectionOutput &&
		m_output &&
		m_outputSrvGpu.ptr != 0 &&
		!signatureChanged;
	if (canReuseStaticReflection)
	{
		m_currentCpuProfile.reusedPreviousOutput = true;
		++m_framesSinceLastFullReflectionUpdate;
		m_lastCpuProfile = m_currentCpuProfile;
		SetStatus(
			"DXR reused previous reflection output. instances=%u, stillFrames=%u",
			static_cast<unsigned int>(m_instances.size()),
			static_cast<unsigned int>(m_framesSinceLastFullReflectionUpdate));
		return true;
	}

	const double buildStartMs = CpuNowMsForDxrReflection();
	if (!BuildTlas(cmd, cameraWorldPos, settings)) return false;
	m_currentCpuProfile.buildTlasMs = CpuNowMsForDxrReflection() - buildStartMs;
	const double dispatchRecordStartMs = CpuNowMsForDxrReflection();
	if (m_frameResources.empty())
	{
		SetStatus("DXR dispatch skipped because frame resources are missing.");
		return false;
	}
	FrameResources& fr = m_frameResources[m_activeFrameResource % static_cast<uint32_t>(m_frameResources.size())];
	if (!fr.instanceDataUpload || !fr.vertexDataUpload || !fr.indexDataUpload)
	{
		SetStatus("DXR dispatch skipped because compact mesh buffers were not built.");
		return false;
	}

	RayCB cb{};
	cb.invView = invView;
	cb.invProj = invProj;
	cb.viewProj = viewProj;
	cb.screenSize = XMFLOAT4(static_cast<float>(m_width), static_cast<float>(m_height), 1.0f / std::max(1.0f, static_cast<float>(m_width)), 1.0f / std::max(1.0f, static_cast<float>(m_height)));
	cb.params0 = XMFLOAT4(std::clamp(settings.strength, 0.0f, 2.0f), std::clamp(settings.maxDistance, 1.0f, 2000.0f), std::clamp(settings.normalBias, 0.0f, 1.0f), static_cast<float>(std::clamp(settings.debugMode, 0, 3)));
	const int traceDivisor = (settings.debugMode == 0) ? std::clamp(settings.traceResolutionDivisor, 1, 4) : 1;
	cb.params1 = XMFLOAT4(
		std::clamp(settings.roughnessFadeStart, 0.0f, 1.0f),
		std::clamp(settings.roughnessFadeEnd, 0.001f, 1.0f),
		static_cast<float>(std::min<size_t>(m_instances.size(), 65535)),
		static_cast<float>(std::clamp(settings.traceMode, 0, 1)));
	const bool useCheckerboardTrace = settings.checkerboardTrace && traceDivisor == 1 && settings.debugMode == 0;
	cb.params2 = XMFLOAT4(
		static_cast<float>(traceDivisor),
		settings.fastMaterialOnlyHits ? 1.0f : 0.0f,
		settings.resolveMaterialOnlyColorFromScene ? 1.0f : 0.0f,
		useCheckerboardTrace ? 1.0f : 0.0f);
	if (!EnsureUploadBuffer(AlignUp(sizeof(RayCB), 256), fr.rayCb)) return false;
	if (!UpdateUploadBuffer(fr.rayCb.Get(), &cb, sizeof(cb))) return false;

	TransitionOutput(baseCmd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

	Dx12Device::Instance().BindCbvSrvUavHeap(baseCmd, gSrvAllocator.GetHeap());
	baseCmd->SetComputeRootSignature(m_inlineRootSig.Get());
	baseCmd->SetPipelineState(m_inlinePso.Get());
	baseCmd->SetComputeRootConstantBufferView(0, fr.rayCb->GetGPUVirtualAddress());
	baseCmd->SetComputeRootShaderResourceView(1, fr.tlas->GetGPUVirtualAddress());
	baseCmd->SetComputeRootDescriptorTable(2, m_outputUavGpu);
	baseCmd->SetComputeRootDescriptorTable(3, depthSrv);
	baseCmd->SetComputeRootDescriptorTable(4, normalRoughnessSrv);
	baseCmd->SetComputeRootDescriptorTable(5, materialSrv);
	baseCmd->SetComputeRootShaderResourceView(6, fr.instanceDataUpload->GetGPUVirtualAddress());
	baseCmd->SetComputeRootDescriptorTable(7, sceneColorSrv);
	baseCmd->SetComputeRootShaderResourceView(8, fr.vertexDataUpload->GetGPUVirtualAddress());
	baseCmd->SetComputeRootShaderResourceView(9, fr.indexDataUpload->GetGPUVirtualAddress());
	baseCmd->SetComputeRootDescriptorTable(10, gSrvAllocator.GetGpuHandle(0));
	const uint32_t traceWidth = (m_width + static_cast<uint32_t>(traceDivisor) - 1u) / static_cast<uint32_t>(traceDivisor);
	const uint32_t traceHeight = (m_height + static_cast<uint32_t>(traceDivisor) - 1u) / static_cast<uint32_t>(traceDivisor);
	baseCmd->Dispatch((traceWidth + 7) / 8, (traceHeight + 7) / 8, 1);

	D3D12_RESOURCE_BARRIER uav{};
	uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
	uav.UAV.pResource = m_output.Get();
	baseCmd->ResourceBarrier(1, &uav);
	m_lastReflectionReuseSignature = reflectionReuseSignature;
	m_hasReusableReflectionOutput = true;
	m_framesSinceLastFullReflectionUpdate = 0;
	m_currentCpuProfile.dispatchRecordMs = CpuNowMsForDxrReflection() - dispatchRecordStartMs;
	m_lastCpuProfile = m_currentCpuProfile;
	SetStatus("DXR dispatch OK. instances=%u, traceDiv=%d, checkerboard=%s, materialOnly=%s, dynamicReceiver=%s", static_cast<unsigned int>(m_instances.size()), traceDivisor, useCheckerboardTrace ? "on" : "off", m_fastMaterialOnlyHits ? "on" : "off", m_hasDynamicReceiverThisFrame ? "on" : "off");
	return true;
}

bool DxrReflection::Composite(
	ID3D12GraphicsCommandList* cmd,
	D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
	D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	uint32_t width,
	uint32_t height,
	const Settings& settings)
{
	const double compositeStartMs = CpuNowMsForDxrReflection();
	if (!cmd || sceneColorSrv.ptr == 0 || materialSrv.ptr == 0 || normalRoughnessSrv.ptr == 0 || outputRtv.ptr == 0) return false;
	if (!m_output || m_outputSrvGpu.ptr == 0) return false;
	if (!EnsureCompositePipeline())
	{
		Debug::Logger::Instance().Warn("DXR", "DXR composite pipeline failed: %s", m_statusText.c_str());
		return false;
	}

	if (m_frameResources.empty())
		m_frameResources.resize(std::max<uint32_t>(1u, Dx12Device::GetFrameCount()));
	FrameResources& fr = m_frameResources[m_activeFrameResource % static_cast<uint32_t>(m_frameResources.size())];

	CompositeCB cb{};
	cb.params = XMFLOAT4(std::clamp(settings.strength, 0.0f, 2.0f), std::clamp(settings.roughnessFadeStart, 0.0f, 1.0f), std::clamp(settings.roughnessFadeEnd, 0.001f, 1.0f), static_cast<float>(std::clamp(settings.debugMode, 0, 3)));
	const int traceDivisorForComposite = (settings.debugMode == 0) ? std::clamp(settings.traceResolutionDivisor, 1, 4) : 1;
	const bool useCheckerboardResolve = settings.checkerboardTrace && traceDivisorForComposite == 1 && settings.debugMode == 0;
	cb.params2 = XMFLOAT4(
		static_cast<float>(traceDivisorForComposite),
		std::clamp(settings.lowResBlurStrength, 0.0f, 1.0f),
		std::clamp(settings.lowResBlurRadius, 0.0f, 24.0f),
		(settings.blurLowResReflection && traceDivisorForComposite > 1 && settings.debugMode == 0) ? 1.0f : 0.0f);
	cb.params3 = XMFLOAT4(
		useCheckerboardResolve ? 1.0f : 0.0f,
		settings.edgeAwareResolve ? 1.0f : 0.0f,
		std::clamp(settings.edgeAwareResolveStrength, 0.0f, 1.0f),
		0.0f);
	if (!EnsureUploadBuffer(AlignUp(sizeof(CompositeCB), 256), fr.compositeCb)) return false;
	if (!UpdateUploadBuffer(fr.compositeCb.Get(), &cb, sizeof(cb))) return false;

	TransitionOutput(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

	D3D12_VIEWPORT vp{};
	vp.Width = static_cast<float>(width);
	vp.Height = static_cast<float>(height);
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	D3D12_RECT sc{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	cmd->SetGraphicsRootSignature(m_compositeRootSig.Get());
	cmd->SetPipelineState(m_compositePso.Get());
	cmd->IASetVertexBuffers(0, 0, nullptr);
	cmd->IASetIndexBuffer(nullptr);
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, nullptr);
	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);
	cmd->SetGraphicsRootConstantBufferView(0, fr.compositeCb->GetGPUVirtualAddress());
	cmd->SetGraphicsRootDescriptorTable(1, sceneColorSrv);
	cmd->SetGraphicsRootDescriptorTable(2, m_outputSrvGpu);
	cmd->SetGraphicsRootDescriptorTable(3, materialSrv);
	cmd->SetGraphicsRootDescriptorTable(4, normalRoughnessSrv);
	cmd->DrawInstanced(3, 1, 0, 0);
	m_currentCpuProfile.compositeRecordMs = CpuNowMsForDxrReflection() - compositeStartMs;
	m_lastCpuProfile = m_currentCpuProfile;
	return true;
}

void DxrReflection::TransitionOutput(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES newState)
{
	if (!cmd || !m_output || m_outputState == newState) return;
	D3D12_RESOURCE_BARRIER b{};
	b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	b.Transition.pResource = m_output.Get();
	b.Transition.StateBefore = m_outputState;
	b.Transition.StateAfter = newState;
	b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	cmd->ResourceBarrier(1, &b);
	m_outputState = newState;
}

bool DxrReflection::ReloadPipelines()
{
	if (!m_initialized) return true;
	// どちらも Ensure* が必要になった時に作り直す。inline は IsReady に関わるので、ここで作っておく。
	m_inlinePso.Reset();
	m_inlineRootSig.Reset();
	m_compositePso.Reset();
	m_compositeRootSig.Reset();
	return EnsureInlinePipeline();
}
