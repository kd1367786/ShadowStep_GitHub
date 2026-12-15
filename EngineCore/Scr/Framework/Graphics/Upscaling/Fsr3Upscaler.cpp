#include "Pch.h"
#include "Fsr3Upscaler.h"

#include <cstdarg>

#include "Framework/Core/Logger.h"

using Microsoft::WRL::ComPtr;

static void LogInfo(const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	char buf[1024] = {};
	vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
	va_end(args);

	Debug::Logger::Instance().Info("FSR3", "%s", buf);
}

static void LogError(const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	char buf[1024] = {};
	vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
	va_end(args);

	Debug::Logger::Instance().Error("FSR3", "%s", buf);
}

static void Fsr3MessageCallback(FfxMsgType type, const wchar_t* message)
{
	(void)type;
	if (!message) return;
	OutputDebugStringW(L"[FSR3] ");
	OutputDebugStringW(message);
	OutputDebugStringW(L"\n");

#if !defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) || !PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	// エディタ内ログにも可能な範囲で UTF-8 として出力する。
	// ReleaseEditor では起動直後のLogger依存を減らし、黒画面時の原因を増やさない。
	{
		const int required = WideCharToMultiByte(CP_UTF8, 0, message, -1, nullptr, 0, nullptr, nullptr);
		if (required > 1)
		{
			std::string s(static_cast<size_t>(required), '\0');
			WideCharToMultiByte(CP_UTF8, 0, message, -1, s.data(), required, nullptr, nullptr);
			if (!s.empty() && s.back() == '\0') s.pop_back();
			Debug::Logger::Instance().Trace("FSR3", "%s", s.c_str());
		}
	}
#endif
}

static D3D12_HEAP_TYPE ToD3D12Heap(FfxHeapType heapType)
{
	switch (heapType)
	{
	case FFX_HEAP_TYPE_DEFAULT: return D3D12_HEAP_TYPE_DEFAULT;
	case FFX_HEAP_TYPE_UPLOAD:  return D3D12_HEAP_TYPE_UPLOAD;
	default:                    return D3D12_HEAP_TYPE_DEFAULT;
	}
}

DXGI_FORMAT Fsr3Upscaler::SurfaceFormatToDxgi(FfxSurfaceFormat fmt)
{
	switch (fmt)
	{
	case FFX_SURFACE_FORMAT_R32G32B32A32_TYPELESS:  return DXGI_FORMAT_R32G32B32A32_FLOAT;
	case FFX_SURFACE_FORMAT_R8G8B8A8_TYPELESS:      return DXGI_FORMAT_R8G8B8A8_UNORM;

	case FFX_SURFACE_FORMAT_R32G32B32A32_UINT:      return DXGI_FORMAT_R32G32B32A32_UINT;
	case FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT:     return DXGI_FORMAT_R32G32B32A32_FLOAT;
	case FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT:     return DXGI_FORMAT_R16G16B16A16_FLOAT;
	case FFX_SURFACE_FORMAT_R8G8B8A8_UNORM:         return DXGI_FORMAT_R8G8B8A8_UNORM;
	case FFX_SURFACE_FORMAT_R8G8B8A8_SNORM:         return DXGI_FORMAT_R8G8B8A8_SNORM;
	case FFX_SURFACE_FORMAT_R8G8B8A8_SRGB:          return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

	case FFX_SURFACE_FORMAT_R11G11B10_FLOAT:        return DXGI_FORMAT_R11G11B10_FLOAT;
	case FFX_SURFACE_FORMAT_R10G10B10A2_UNORM:      return DXGI_FORMAT_R10G10B10A2_UNORM;

	case FFX_SURFACE_FORMAT_R32G32_FLOAT:           return DXGI_FORMAT_R32G32_FLOAT;
	case FFX_SURFACE_FORMAT_R16G16_FLOAT:           return DXGI_FORMAT_R16G16_FLOAT;
	case FFX_SURFACE_FORMAT_R16G16_UINT:            return DXGI_FORMAT_R16G16_UINT;
	case FFX_SURFACE_FORMAT_R16G16_SINT:            return DXGI_FORMAT_R16G16_SINT;
	case FFX_SURFACE_FORMAT_R8G8_UNORM:             return DXGI_FORMAT_R8G8_UNORM;
	case FFX_SURFACE_FORMAT_R8G8_UINT:              return DXGI_FORMAT_R8G8_UINT;

	case FFX_SURFACE_FORMAT_R32_UINT:               return DXGI_FORMAT_R32_UINT;
	case FFX_SURFACE_FORMAT_R32_FLOAT:              return DXGI_FORMAT_R32_FLOAT;
	case FFX_SURFACE_FORMAT_R16_FLOAT:              return DXGI_FORMAT_R16_FLOAT;
	case FFX_SURFACE_FORMAT_R16_UINT:               return DXGI_FORMAT_R16_UINT;
	case FFX_SURFACE_FORMAT_R16_UNORM:              return DXGI_FORMAT_R16_UNORM;
	case FFX_SURFACE_FORMAT_R16_SNORM:              return DXGI_FORMAT_R16_SNORM;
	case FFX_SURFACE_FORMAT_R8_UINT:                return DXGI_FORMAT_R8_UINT;
	case FFX_SURFACE_FORMAT_R8_UNORM:               return DXGI_FORMAT_R8_UNORM;

	default:                                        return DXGI_FORMAT_UNKNOWN;
	}
}

D3D12_RESOURCE_STATES Fsr3Upscaler::ToD3D12State(FfxResourceStates state)
{
	switch (state)
	{
	case FFX_RESOURCE_STATE_UNORDERED_ACCESS:  return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
	case FFX_RESOURCE_STATE_COMPUTE_READ:      return D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	case FFX_RESOURCE_STATE_COPY_SRC:          return D3D12_RESOURCE_STATE_COPY_SOURCE;
	case FFX_RESOURCE_STATE_COPY_DEST:         return D3D12_RESOURCE_STATE_COPY_DEST;
	case FFX_RESOURCE_STATE_GENERIC_READ:      return D3D12_RESOURCE_STATE_GENERIC_READ;
	case FFX_RESOURCE_STATE_RENDER_TARGET:     return D3D12_RESOURCE_STATE_RENDER_TARGET;
	default:                                   return D3D12_RESOURCE_STATE_COMMON;
	}
}

namespace
{
	static DXGI_FORMAT NormalizeDxgiFormatForFfx(DXGI_FORMAT fmt)
	{
		switch (fmt)
		{
		case DXGI_FORMAT_R32_TYPELESS:        return DXGI_FORMAT_R32_FLOAT;
		case DXGI_FORMAT_R16_TYPELESS:        return DXGI_FORMAT_R16_FLOAT;
		case DXGI_FORMAT_R16G16_TYPELESS:     return DXGI_FORMAT_R16G16_FLOAT;
		case DXGI_FORMAT_R8_TYPELESS:         return DXGI_FORMAT_R8_UNORM;
		case DXGI_FORMAT_R8G8_TYPELESS:       return DXGI_FORMAT_R8G8_UNORM;
		case DXGI_FORMAT_R8G8B8A8_TYPELESS:   return DXGI_FORMAT_R8G8B8A8_UNORM;
		case DXGI_FORMAT_B8G8R8A8_TYPELESS:   return DXGI_FORMAT_B8G8R8A8_UNORM;
		case DXGI_FORMAT_B8G8R8X8_TYPELESS:   return DXGI_FORMAT_B8G8R8X8_UNORM;
		case DXGI_FORMAT_R10G10B10A2_TYPELESS:return DXGI_FORMAT_R10G10B10A2_UNORM;
		default:                              return fmt;
		}
	}
}

FfxResourceDescription Fsr3Upscaler::MakeDescFromD3D12(ID3D12Resource* res, DXGI_FORMAT overrideFormat)
{
	FfxResourceDescription d{};
	if (!res) return d;

	const auto rd = res->GetDesc();
	if (rd.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
	{
		d.type = FFX_RESOURCE_TYPE_BUFFER;
		d.format = FFX_SURFACE_FORMAT_UNKNOWN;
		d.size = static_cast<uint32_t>(rd.Width);
		d.stride = 0;
		d.alignment = 0;
		d.mipCount = 1;
		d.flags = FFX_RESOURCE_FLAGS_NONE;
		return d;
	}

	d.type = FFX_RESOURCE_TYPE_TEXTURE2D;
	const DXGI_FORMAT fmt = NormalizeDxgiFormatForFfx((overrideFormat != DXGI_FORMAT_UNKNOWN) ? overrideFormat : rd.Format);
	d.format = ffxGetSurfaceFormatDX12(fmt);
	d.width = static_cast<uint32_t>(rd.Width);
	d.height = static_cast<uint32_t>(rd.Height);
	d.depth = static_cast<uint32_t>(rd.DepthOrArraySize);
	d.mipCount = static_cast<uint32_t>(rd.MipLevels);
	d.flags = FFX_RESOURCE_FLAGS_NONE;
	return d;
}

static bool CreateTextureFromFfxDesc(
	ID3D12Device* device,
	const FfxCreateResourceDescription& cd,
	ComPtr<ID3D12Resource>& outRes)
{
	if (!device) return false;

	const auto& rd = cd.resourceDescription;

	D3D12_RESOURCE_DESC desc{};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	desc.Alignment = 0;
	desc.Width = std::max<uint32_t>(1u, rd.width);
	desc.Height = std::max<uint32_t>(1u, rd.height);
	desc.DepthOrArraySize = static_cast<UINT16>(std::max<uint32_t>(1u, rd.depth));
	desc.MipLevels = static_cast<UINT16>(std::max<uint32_t>(1u, rd.mipCount));
	const DXGI_FORMAT dxgiFmt = Fsr3Upscaler::SurfaceFormatToDxgi(rd.format);
	desc.Format = dxgiFmt;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = ToD3D12Heap(cd.heapType);
	heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

	const D3D12_RESOURCE_STATES initState = Fsr3Upscaler::ToD3D12State(cd.initalState);

	if (dxgiFmt == DXGI_FORMAT_UNKNOWN)
	{
		Debug::Logger::Instance().Error(
			"FSR3",
			"CreateCommittedResource skipped: unknown format (FfxSurfaceFormat=%d) w=%u h=%u depth=%u mips=%u heap=%d initState=0x%X",
			(int)rd.format, rd.width, rd.height, rd.depth, rd.mipCount, (int)cd.heapType, (unsigned)cd.initalState);
		return false;
	}

	outRes.Reset();
	const HRESULT hr = device->CreateCommittedResource(
		&heap,
		D3D12_HEAP_FLAG_NONE,
		&desc,
		initState,
		nullptr,
		IID_PPV_ARGS(outRes.GetAddressOf()));

	if (FAILED(hr))
	{
		Debug::Logger::Instance().Error(
			"FSR3",
			"CreateCommittedResource FAILED hr=0x%08X (FfxSurfaceFormat=%d dxgi=%d) w=%u h=%u depth=%u mips=%u heap=%d initState=0x%X flags=0x%X",
			(unsigned)hr, (int)rd.format, (int)dxgiFmt,
			rd.width, rd.height, rd.depth, rd.mipCount,
			(int)cd.heapType, (unsigned)cd.initalState, (unsigned)desc.Flags);
		return false;
	}

	return true;
}

bool Fsr3Upscaler::Init(ID3D12Device* device, uint32_t displayW, uint32_t displayH)
{
	Term();
	if (!device) return false;

	ClearError();

	m_device = device;
	m_displayW = displayW;
	m_displayH = displayH;

	const bool ok = CreateContext() && CreateSharedResources();
	if (ok)
	{
		Debug::Logger::Instance().Info("FSR3", "Init OK (display=%ux%u)", m_displayW, m_displayH);
	}
	else
	{
		Debug::Logger::Instance().Error("FSR3", "Init FAILED: %s", GetLastError());
	}
	return ok;
}

void Fsr3Upscaler::Term()
{
	if (m_device)
	{
		ffxFsr3UpscalerContextDestroy(&m_context);
	}

	ClearError();

	m_device = nullptr;
	m_displayW = 0;
	m_displayH = 0;

	m_sharedCreated = false;
	m_dilatedDepth.Reset();
	m_dilatedMotionVectors.Reset();
	m_reconstructedPrevNearestDepth.Reset();

	m_dilatedDepthState = D3D12_RESOURCE_STATE_COMMON;
	m_dilatedMotionVectorsState = D3D12_RESOURCE_STATE_COMMON;
	m_reconstructedPrevNearestDepthState = D3D12_RESOURCE_STATE_COMMON;

	std::memset(&m_context, 0, sizeof(m_context));
	std::memset(&m_interface, 0, sizeof(m_interface));
	m_scratch.clear();
}

void Fsr3Upscaler::SetError(const char* msg)
{
	m_lastError = msg ? msg : "unknown";
	if (m_lastFfx != FFX_OK)
	{
		m_lastError += " (ffx=";
		m_lastError += std::to_string((int)m_lastFfx);
		m_lastError += ")";
	}
	LogError("%s", m_lastError.c_str());
}

void Fsr3Upscaler::ClearError()
{
	m_lastError.clear();
	m_lastFfx = FFX_OK;
}

bool Fsr3Upscaler::CreateContext()
{
	ClearError();

	const size_t scratchSize = ffxGetScratchMemorySizeDX12(1);
	m_scratch.resize(scratchSize);

	const FfxDevice ffxDev = ffxGetDeviceDX12(m_device);
	{
		const FfxErrorCode r = ffxGetInterfaceDX12(&m_interface, ffxDev, m_scratch.data(), m_scratch.size(), 1);
		if (r != FFX_OK)
		{
			m_lastFfx = r;
			SetError("ffxGetInterfaceDX12 failed");
			return false;
		}
	}

	FfxFsr3UpscalerContextDescription desc{};
	// 入力カラーはトーンマップ前の線形 HDR（R16G16B16A16_FLOAT、1.0 を超える値を含む）。
	// HDR フラグが無いと FSR は [0,1] の LDR として扱い、明るい部分のロック判定や履歴クランプが崩れて
	// ハイライトのちらつき・残像が出やすくなる。露出は FSR 内部で自動推定させる（見た目の露出には影響しない）。
	desc.flags = FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE;
#if defined(_DEBUG)
	desc.flags |= FFX_FSR3UPSCALER_ENABLE_DEBUG_CHECKING;
#endif
	desc.maxRenderSize = { m_displayW, m_displayH };
	desc.displaySize = { m_displayW, m_displayH };
	desc.backendInterface = m_interface;
	desc.fpMessage = &Fsr3MessageCallback;

	{
		const FfxErrorCode r = ffxFsr3UpscalerContextCreate(&m_context, &desc);
		if (r != FFX_OK)
		{
			m_lastFfx = r;
			SetError("ffxFsr3UpscalerContextCreate failed");
			return false;
		}
	}

	Debug::Logger::Instance().Info("FSR3", "Context created");
	return true;
}

bool Fsr3Upscaler::CreateSharedResources()
{
	FfxFsr3UpscalerSharedResourceDescriptions shared{};
	{
		const FfxErrorCode r = ffxFsr3UpscalerGetSharedResourceDescriptions(&m_context, &shared);
		if (r != FFX_OK)
		{
			m_lastFfx = r;
			SetError("ffxFsr3UpscalerGetSharedResourceDescriptions failed");
			return false;
		}
	}

	m_reconstructedPrevNearestDepthDesc = shared.reconstructedPrevNearestDepth.resourceDescription;
	m_dilatedDepthDesc = shared.dilatedDepth.resourceDescription;
	m_dilatedMotionVectorsDesc = shared.dilatedMotionVectors.resourceDescription;

	if (!CreateTextureFromFfxDesc(m_device, shared.reconstructedPrevNearestDepth, m_reconstructedPrevNearestDepth))
	{
		SetError("Create reconstructedPrevNearestDepth failed");
		return false;
	}
	if (!CreateTextureFromFfxDesc(m_device, shared.dilatedDepth, m_dilatedDepth))
	{
		SetError("Create dilatedDepth failed");
		return false;
	}
	if (!CreateTextureFromFfxDesc(m_device, shared.dilatedMotionVectors, m_dilatedMotionVectors))
	{
		SetError("Create dilatedMotionVectors failed");
		return false;
	}

	m_reconstructedPrevNearestDepthState = ToD3D12State(shared.reconstructedPrevNearestDepth.initalState);
	m_dilatedDepthState = ToD3D12State(shared.dilatedDepth.initalState);
	m_dilatedMotionVectorsState = ToD3D12State(shared.dilatedMotionVectors.initalState);

	m_sharedCreated = true;
	Debug::Logger::Instance().Info("FSR3", "Shared resources created");
	return true;
}

static void TransitionIfNeeded(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res, D3D12_RESOURCE_STATES& before, D3D12_RESOURCE_STATES after)
{
	if (!cmd || !res) return;
	if (before == after) return;

	D3D12_RESOURCE_BARRIER b{};
	b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	b.Transition.pResource = res;
	b.Transition.StateBefore = before;
	b.Transition.StateAfter = after;
	b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	cmd->ResourceBarrier(1, &b);

	before = after;
}




bool Fsr3Upscaler::Dispatch(
	ID3D12GraphicsCommandList* cmd,
	ID3D12Resource* inputColor,
	ID3D12Resource* inputDepth,
	ID3D12Resource* motionVectors,
	ID3D12Resource* output,
	uint32_t renderW,
	uint32_t renderH,
	float dtSeconds,
	bool resetHistory,
	float cameraNear,
	float cameraFar,
	float cameraFovYRadians,
	float preExposure,
	bool enableSharpening,
	float sharpness,
	float jitterOffsetX,
	float jitterOffsetY,
	ID3D12Resource* reactiveMask
)
{
	ClearError();

	if (!cmd || !inputColor || !inputDepth || !motionVectors || !output)
	{
		SetError("Dispatch: null input");
		return false;
	}
	if (!m_device)
	{
		SetError("Dispatch: not initialized");
		return false;
	}
	if (!m_sharedCreated)
	{
		SetError("Dispatch: shared resources not created");
		return false;
	}
	if (renderW == 0 || renderH == 0)
	{
		SetError("Dispatch: invalid render size");
		return false;
	}

	TransitionIfNeeded(cmd, m_dilatedDepth.Get(), m_dilatedDepthState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	TransitionIfNeeded(cmd, m_dilatedMotionVectors.Get(), m_dilatedMotionVectorsState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	TransitionIfNeeded(cmd, m_reconstructedPrevNearestDepth.Get(), m_reconstructedPrevNearestDepthState, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

	FfxFsr3UpscalerDispatchDescription dd{};
	dd.commandList = ffxGetCommandListDX12(cmd);

	const FfxResourceDescription colorDesc = MakeDescFromD3D12(inputColor);
	const FfxResourceDescription depthDesc = MakeDescFromD3D12(inputDepth, DXGI_FORMAT_R32_FLOAT);
	const FfxResourceDescription mvDesc = MakeDescFromD3D12(motionVectors);
	const FfxResourceDescription outDesc = MakeDescFromD3D12(output);

	if (colorDesc.format == FFX_SURFACE_FORMAT_UNKNOWN ||
		depthDesc.format == FFX_SURFACE_FORMAT_UNKNOWN ||
		mvDesc.format == FFX_SURFACE_FORMAT_UNKNOWN ||
		outDesc.format == FFX_SURFACE_FORMAT_UNKNOWN)
	{
		SetError("Dispatch: unsupported/unknown resource format");
		Debug::Logger::Instance().Error(
			"FSR3",
			"Dispatch format error: color=%d depth=%d mv=%d out=%d",
			(int)colorDesc.format, (int)depthDesc.format, (int)mvDesc.format, (int)outDesc.format);
		return false;
	}

	wchar_t nameColor[] = L"FSR3_InputColor";
	wchar_t nameDepth[] = L"FSR3_InputDepth";
	wchar_t nameMV[] = L"FSR3_MotionVectors";
	wchar_t nameOut[] = L"FSR3_Output";

	dd.color = ffxGetResourceDX12(inputColor, colorDesc, nameColor, FFX_RESOURCE_STATE_COMPUTE_READ);
	dd.depth = ffxGetResourceDX12(inputDepth, depthDesc, nameDepth, FFX_RESOURCE_STATE_COMPUTE_READ);
	dd.motionVectors = ffxGetResourceDX12(motionVectors, mvDesc, nameMV, FFX_RESOURCE_STATE_COMPUTE_READ);
	dd.output = ffxGetResourceDX12(output, outDesc, nameOut, FFX_RESOURCE_STATE_UNORDERED_ACCESS);

	wchar_t nDilDepth[] = L"FSR3_DilatedDepth";
	wchar_t nDilMV[] = L"FSR3_DilatedMV";
	wchar_t nRecDepth[] = L"FSR3_ReconstructedPrevNearestDepth";

	dd.dilatedDepth = ffxGetResourceDX12(m_dilatedDepth.Get(), m_dilatedDepthDesc, nDilDepth, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
	dd.dilatedMotionVectors = ffxGetResourceDX12(m_dilatedMotionVectors.Get(), m_dilatedMotionVectorsDesc, nDilMV, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
	dd.reconstructedPrevNearestDepth = ffxGetResourceDX12(m_reconstructedPrevNearestDepth.Get(), m_reconstructedPrevNearestDepthDesc, nRecDepth, FFX_RESOURCE_STATE_UNORDERED_ACCESS);

	dd.renderSize = { renderW, renderH };

	//
	dd.motionVectorScale = { 1.0f, 1.0f };

	dd.jitterOffset = { jitterOffsetX, jitterOffsetY };

	dd.reset = resetHistory;
	const float dtMs = std::clamp(std::max(0.0f, dtSeconds) * 1000.0f, 0.0f, 100.0f);
	dd.frameTimeDelta = dtMs;

	dd.cameraNear = cameraNear;
	dd.cameraFar = cameraFar;
	dd.cameraFovAngleVertical = cameraFovYRadians;

	dd.preExposure = preExposure;
	dd.enableSharpening = enableSharpening;
	dd.sharpness = sharpness;

	dd.exposure = {};
	// 半透明・パーティクルなど、動きベクトルを持たない画素の履歴依存を下げるマスク（任意）。
	dd.reactive = reactiveMask
		? ffxGetResourceDX12(reactiveMask, MakeDescFromD3D12(reactiveMask), nullptr, FFX_RESOURCE_STATE_COMPUTE_READ)
		: FfxResource{};
	dd.transparencyAndComposition = {};

	const FfxErrorCode r = ffxFsr3UpscalerContextDispatch(&m_context, &dd);
	if (r != FFX_OK)
	{
		m_lastFfx = r;
		SetError("ffxFsr3UpscalerContextDispatch failed");
		Debug::Logger::Instance().Error(
			"FSR3",
			"Dispatch FAILED (render=%ux%u, display=%ux%u, dt=%.3fms, reset=%d)",
			renderW, renderH, m_displayW, m_displayH, dd.frameTimeDelta, resetHistory ? 1 : 0);
		return false;
	}

	return true;
}

bool Fsr3Upscaler::GenerateReactiveMask(
	ID3D12GraphicsCommandList* cmd,
	ID3D12Resource* colorOpaqueOnly,
	ID3D12Resource* colorPreUpscale,
	ID3D12Resource* outReactive,
	uint32_t renderW,
	uint32_t renderH)
{
	ClearError();
	if (!m_device || !cmd || !colorOpaqueOnly || !colorPreUpscale || !outReactive || renderW == 0 || renderH == 0)
	{
		SetError("GenerateReactiveMask: invalid args");
		return false;
	}

	FfxFsr3UpscalerGenerateReactiveDescription gd{};
	gd.commandList = ffxGetCommandListDX12(cmd);
	gd.colorOpaqueOnly = ffxGetResourceDX12(colorOpaqueOnly, MakeDescFromD3D12(colorOpaqueOnly), nullptr, FFX_RESOURCE_STATE_COMPUTE_READ);
	gd.colorPreUpscale = ffxGetResourceDX12(colorPreUpscale, MakeDescFromD3D12(colorPreUpscale), nullptr, FFX_RESOURCE_STATE_COMPUTE_READ);
	gd.outReactive = ffxGetResourceDX12(outReactive, MakeDescFromD3D12(outReactive), nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
	gd.renderSize = { renderW, renderH };
	// FidelityFX サンプルと同じ既定値。HDR 入力なので比較前に簡易トーンマップを掛ける。
	gd.scale = 1.0f;
	gd.cutoffThreshold = 0.2f;
	gd.binaryValue = 0.9f;
	// FFX_FSR3UPSCALER_AUTOREACTIVEFLAGS_*（gpu/fsr3upscaler/ffx_fsr3upscaler_resources.h）と同じ値。
	// ホスト側ヘッダーには定義が無いので、ここで同じ値を使う。
	constexpr uint32_t kApplyTonemap = 1u;
	constexpr uint32_t kApplyThreshold = 4u;
	constexpr uint32_t kUseComponentsMax = 8u;
	gd.flags = kApplyTonemap | kApplyThreshold | kUseComponentsMax;

	const FfxErrorCode r = ffxFsr3UpscalerContextGenerateReactiveMask(&m_context, &gd);
	if (r != FFX_OK)
	{
		m_lastFfx = r;
		SetError("ffxFsr3UpscalerContextGenerateReactiveMask failed");
		return false;
	}
	return true;
}
