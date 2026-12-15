#include "Framework/Graphics/Upscaling/Fsr3FrameGenerator.h"

using Microsoft::WRL::ComPtr;

namespace
{
	// SwapChain のコールバックは関数ポインタなので、呼び出し先のインスタンスをここで持つ。
	// Frame Generation はアプリ内で 1 つしか使わない前提。
	Fsr3FrameGenerator* s_activeFrameGenerator = nullptr;
}

static D3D12_HEAP_TYPE ToD3D12Heap(FfxHeapType heap)
{
	switch (heap)
	{
	case FFX_HEAP_TYPE_DEFAULT: return D3D12_HEAP_TYPE_DEFAULT;
	case FFX_HEAP_TYPE_UPLOAD:  return D3D12_HEAP_TYPE_UPLOAD;
	default:                    return D3D12_HEAP_TYPE_DEFAULT;
	}
}

static DXGI_FORMAT SurfaceFormatToDxgi(FfxSurfaceFormat fmt)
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

// Optical Flow の出力テクスチャを作る。FFX には常に UNORDERED_ACCESS 状態として渡し、
// 読み取り時の遷移と元の状態への復帰は FFX バックエンドに任せる。
static bool CreateUavTextureFromFfxDesc(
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
	const DXGI_FORMAT dxgiFmt = SurfaceFormatToDxgi(rd.format);
	desc.Format = dxgiFmt;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

	if (dxgiFmt == DXGI_FORMAT_UNKNOWN)
	{
		Debug::Logger::Instance().Error(
			"FSR3",
			"CreateCommittedResource skipped: unknown format (FfxSurfaceFormat=%d) w=%u h=%u",
			(int)rd.format, rd.width, rd.height);
		return false;
	}

	D3D12_HEAP_PROPERTIES heap{};
	heap.Type = ToD3D12Heap(cd.heapType);
	heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

	outRes.Reset();
	const HRESULT hr = device->CreateCommittedResource(
		&heap,
		D3D12_HEAP_FLAG_NONE,
		&desc,
		D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
		nullptr,
		IID_PPV_ARGS(outRes.GetAddressOf()));
	if (FAILED(hr))
	{
		Debug::Logger::Instance().Error(
			"FSR3",
			"CreateCommittedResource FAILED hr=0x%08X (FfxSurfaceFormat=%d dxgi=%d) w=%u h=%u",
			(unsigned)hr, (int)rd.format, (int)dxgiFmt, rd.width, rd.height);
		return false;
	}
	return true;
}

void Fsr3FrameGenerator::ClearError()
{
	m_lastError.clear();
	m_lastFfx = FFX_OK;
}

void Fsr3FrameGenerator::SetError(const char* msg, FfxErrorCode code)
{
	m_lastError = msg ? msg : "unknown";
	m_lastFfx = code;
	if (m_lastFfx != FFX_OK)
	{
		m_lastError += " (ffx=";
		m_lastError += std::to_string((int)m_lastFfx);
		m_lastError += ")";
	}
	Debug::Logger::Instance().Error("FSR3", "%s", m_lastError.c_str());
}

bool Fsr3FrameGenerator::CreateInterface()
{
	ClearError();

	const uint32_t kMaxContexts = 2;
	const size_t scratchSize = ffxGetScratchMemorySizeDX12(kMaxContexts);
	m_scratch.resize(scratchSize);

	const FfxDevice ffxDev = ffxGetDeviceDX12(m_device);
	const FfxErrorCode r = ffxGetInterfaceDX12(&m_interface, ffxDev, m_scratch.data(), m_scratch.size(), kMaxContexts);
	if (r != FFX_OK)
	{
		SetError("ffxGetInterfaceDX12 failed", r);
		return false;
	}
	return true;
}

bool Fsr3FrameGenerator::CreateOpticalFlow()
{
	FfxOpticalflowContextDescription desc{};
	desc.backendInterface = m_interface;
	desc.flags = 0;
	desc.resolution = { m_displayW, m_displayH };

	const FfxErrorCode r = ffxOpticalflowContextCreate(&m_opticalflowCtx, &desc);
	if (r != FFX_OK)
	{
		SetError("ffxOpticalflowContextCreate failed", r);
		return false;
	}
	return true;
}

bool Fsr3FrameGenerator::CreateOpticalFlowSharedResources()
{
	FfxOpticalflowSharedResourceDescriptions shared{};
	const FfxErrorCode r = ffxOpticalflowGetSharedResourceDescriptions(&m_opticalflowCtx, &shared);
	if (r != FFX_OK)
	{
		SetError("ffxOpticalflowGetSharedResourceDescriptions failed", r);
		return false;
	}

	m_opticalFlowVectorDesc = shared.opticalFlowVector.resourceDescription;
	m_opticalFlowSCDDesc = shared.opticalFlowSCD.resourceDescription;

	if (!CreateUavTextureFromFfxDesc(m_device, shared.opticalFlowVector, m_opticalFlowVector))
	{
		SetError("Create opticalFlowVector resource failed");
		return false;
	}
	if (!CreateUavTextureFromFfxDesc(m_device, shared.opticalFlowSCD, m_opticalFlowSCD))
	{
		SetError("Create opticalFlowSCD resource failed");
		return false;
	}
	m_opticalFlowVector->SetName(L"FSR3FG_OpticalFlowVector");
	m_opticalFlowSCD->SetName(L"FSR3FG_OpticalFlowSCD");
	return true;
}

bool Fsr3FrameGenerator::CreateFrameInterpolation()
{
	FfxFrameInterpolationContextDescription desc{};
	desc.backendInterface = m_interface;
	desc.flags = 0;
	desc.maxRenderSize = { m_displayW, m_displayH };
	desc.displaySize = { m_displayW, m_displayH };
	desc.backBufferFormat = ffxGetSurfaceFormatDX12(m_backbufferFormat);

	const FfxErrorCode r = ffxFrameInterpolationContextCreate(&m_frameInterpCtx, &desc);
	if (r != FFX_OK)
	{
		SetError("ffxFrameInterpolationContextCreate failed", r);
		return false;
	}
	return true;
}

bool Fsr3FrameGenerator::Init(ID3D12Device* device, uint32_t displayW, uint32_t displayH, DXGI_FORMAT backbufferFormat)
{
	Term();
	if (!device) return false;

	m_device = device;
	m_displayW = displayW;
	m_displayH = displayH;
	m_backbufferFormat = backbufferFormat;

	const bool ok = CreateInterface() && CreateOpticalFlow() && CreateOpticalFlowSharedResources() && CreateFrameInterpolation();
	m_created = ok;
	if (ok)
	{
		s_activeFrameGenerator = this;
		m_pendingReset = true;
		Debug::Logger::Instance().Info("FSR3", "FrameGenerator Init OK (display=%ux%u)", m_displayW, m_displayH);
	}
	else
	{
		Debug::Logger::Instance().Error("FSR3", "FrameGenerator Init FAILED: %s", GetLastError());
	}
	return ok;
}

void Fsr3FrameGenerator::Term()
{
	// SwapChain がまだこのインスタンスのコールバックを握っているなら外し、
	// 補間フレームの提示が終わるまで待ってからコンテキストを壊す。
	if (m_configured.swapChain)
	{
		FfxFrameGenerationConfig config{};
		config.swapChain = ffxGetSwapchainDX12(m_configured.swapChain);
		config.frameGenerationEnabled = false;
		config.frameGenerationCallback = nullptr;
		config.presentCallback = nullptr;
		ffxSetFrameGenerationConfigToSwapchainDX12(&config);
		ffxWaitForPresents(config.swapChain);
	}
	m_configured = {};

	if (s_activeFrameGenerator == this)
	{
		s_activeFrameGenerator = nullptr;
	}

	if (m_created)
	{
		ffxFrameInterpolationContextDestroy(&m_frameInterpCtx);
		ffxOpticalflowContextDestroy(&m_opticalflowCtx);
	}

	m_device = nullptr;
	m_displayW = 0;
	m_displayH = 0;
	m_backbufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	m_created = false;

	m_opticalFlowVector.Reset();
	m_opticalFlowSCD.Reset();

	m_inputs = {};
	m_inputsValid = false;
	m_pendingReset = true;
	m_dispatchFlags = 0;
	m_dispatchCount = 0;

	std::memset(&m_interface, 0, sizeof(m_interface));
	std::memset(&m_opticalflowCtx, 0, sizeof(m_opticalflowCtx));
	std::memset(&m_frameInterpCtx, 0, sizeof(m_frameInterpCtx));
	m_scratch.clear();
	ClearError();
}

void Fsr3FrameGenerator::SetFrameInputs(const FrameInputs& inputs)
{
	m_inputs = inputs;
	m_inputsValid =
		inputs.dilatedDepth && inputs.dilatedMotionVectors && inputs.reconstructedPrevNearestDepth &&
		inputs.renderW > 0 && inputs.renderH > 0;
}

bool Fsr3FrameGenerator::ConfigureSwapChain(IDXGISwapChain4* swapChain, bool generate, uint32_t debugFlags, bool onlyPresentInterpolated)
{
	// 入力はフレームごとに渡し直してもらう。渡されなかったフレームで古い入力を使わないようにする。
	const bool generateThisFrame = generate && IsReady() && swapChain && m_inputsValid;
	m_inputsValid = false;

	if (!swapChain)
	{
		return false;
	}

	// 補間を止めていた間に履歴が古くなっているので、再開時は必ずリセットする。
	if (generateThisFrame && !m_configured.generate)
	{
		m_pendingReset = true;
	}
	m_dispatchFlags = debugFlags;

	const bool changed =
		m_configured.swapChain != swapChain ||
		m_configured.generate != generateThisFrame ||
		m_configured.debugFlags != debugFlags ||
		m_configured.onlyPresentInterpolated != onlyPresentInterpolated;
	if (changed)
	{
		FfxFrameGenerationConfig config{};
		config.swapChain = ffxGetSwapchainDX12(swapChain);
		config.presentCallback = nullptr;
		config.frameGenerationCallback = generateThisFrame ? &Fsr3FrameGenerator::FrameGenerationCallback : nullptr;
		config.frameGenerationEnabled = generateThisFrame;
		// 補間は Present 時にゲームキューへ積む。非同期にすると次フレームの Upscaler が
		// dilated depth / MV を上書きする前に補間が終わる保証がなくなる。
		config.allowAsyncWorkloads = false;
		config.HUDLessColor = {};
		config.flags = debugFlags;
		config.onlyPresentInterpolated = onlyPresentInterpolated;

		const FfxErrorCode r = ffxSetFrameGenerationConfigToSwapchainDX12(&config);
		if (r != FFX_OK)
		{
			SetError("ffxSetFrameGenerationConfigToSwapchainDX12 failed", r);
			m_configured = {};
			return false;
		}

		m_configured.swapChain = swapChain;
		m_configured.generate = generateThisFrame;
		m_configured.debugFlags = debugFlags;
		m_configured.onlyPresentInterpolated = onlyPresentInterpolated;
	}
	return generateThisFrame;
}

FfxErrorCode Fsr3FrameGenerator::FrameGenerationCallback(const FfxFrameGenerationDispatchDescription* desc)
{
	if (!desc || !s_activeFrameGenerator)
		return FFX_ERROR_INVALID_ARGUMENT;
	return s_activeFrameGenerator->DispatchFromSwapChain(*desc);
}

FfxErrorCode Fsr3FrameGenerator::DispatchFromSwapChain(const FfxFrameGenerationDispatchDescription& desc)
{
	if (!IsReady())
		return FFX_ERROR_INVALID_ARGUMENT;

	const bool reset = desc.reset || m_inputs.reset || m_pendingReset;
	const FfxResource hudless = m_inputs.hudlessColor
		? ffxGetResourceDX12(m_inputs.hudlessColor, GetFfxResourceDescriptionDX12(m_inputs.hudlessColor), nullptr, FFX_RESOURCE_STATE_COMPUTE_READ)
		: FfxResource{};

	const FfxResource opticalFlowVector = ffxGetResourceDX12(
		m_opticalFlowVector.Get(), m_opticalFlowVectorDesc, nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
	const FfxResource opticalFlowSCD = ffxGetResourceDX12(
		m_opticalFlowSCD.Get(), m_opticalFlowSCDDesc, nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);

	// --- Optical Flow ---
	// 表示画像同士の動きを推定する。UI が混ざらないよう、HUDless があればそちらを使う。
	{
		FfxOpticalflowDispatchDescription of{};
		of.commandList = desc.commandList;
		of.color = hudless.resource ? hudless : desc.presentColor;
		of.opticalFlowVector = opticalFlowVector;
		of.opticalFlowSCD = opticalFlowSCD;
		of.reset = reset;
		of.backbufferTransferFunction = m_inputs.transferFunction;
		of.minMaxLuminance.x = m_inputs.minLuminance;
		of.minMaxLuminance.y = m_inputs.maxLuminance;

		const FfxErrorCode r = ffxOpticalflowContextDispatch(&m_opticalflowCtx, &of);
		if (r != FFX_OK)
		{
			SetError("ffxOpticalflowContextDispatch failed", r);
			return r;
		}
	}

	// --- Frame Interpolation ---
	{
		FfxFrameInterpolationDispatchDescription fi{};
		fi.flags = m_dispatchFlags;
		fi.commandList = desc.commandList;
		fi.displaySize = { m_displayW, m_displayH };
		fi.renderSize = { m_inputs.renderW, m_inputs.renderH };
		fi.interpolationRect = { 0, 0, (int)m_displayW, (int)m_displayH };

		fi.currentBackBuffer = desc.presentColor;
		fi.currentBackBuffer_HUDLess = hudless;
		fi.output = desc.outputs[0];

		// Upscaler の共有リソースは UNORDERED_ACCESS のまま保持されている。
		fi.dilatedDepth = ffxGetResourceDX12(
			m_inputs.dilatedDepth, m_inputs.dilatedDepthDesc, nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
		fi.dilatedMotionVectors = ffxGetResourceDX12(
			m_inputs.dilatedMotionVectors, m_inputs.dilatedMotionVectorsDesc, nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
		fi.reconstructPrevNearDepth = ffxGetResourceDX12(
			m_inputs.reconstructedPrevNearestDepth, m_inputs.reconstructedPrevNearestDepthDesc, nullptr, FFX_RESOURCE_STATE_UNORDERED_ACCESS);

		fi.opticalFlowVector = opticalFlowVector;
		fi.opticalFlowSceneChangeDetection = opticalFlowSCD;
		fi.opticalFlowBufferSize = { m_opticalFlowVectorDesc.width, m_opticalFlowVectorDesc.height };
		// Optical Flow のベクトルは表示解像度のピクセル単位なので、表示サイズで UV に直す。
		fi.opticalFlowScale = { 1.0f / (float)std::max(1u, m_displayW), 1.0f / (float)std::max(1u, m_displayH) };
		fi.opticalFlowBlockSize = 8;

		fi.cameraNear = m_inputs.cameraNear;
		fi.cameraFar = m_inputs.cameraFar;
		fi.cameraFovAngleVertical = m_inputs.cameraFovYRadians;
		fi.viewSpaceToMetersFactor = m_inputs.viewSpaceToMetersFactor;
		fi.frameTimeDelta = m_inputs.dtSeconds * 1000.0f;
		fi.reset = reset;
		fi.backBufferTransferFunction = m_inputs.transferFunction;
		fi.minMaxLuminance[0] = m_inputs.minLuminance;
		fi.minMaxLuminance[1] = m_inputs.maxLuminance;

		const FfxErrorCode r = ffxFrameInterpolationDispatch(&m_frameInterpCtx, &fi);
		if (r != FFX_OK)
		{
			SetError("ffxFrameInterpolationDispatch failed", r);
			return r;
		}
	}

	m_pendingReset = false;
	++m_dispatchCount;
	return FFX_OK;
}
