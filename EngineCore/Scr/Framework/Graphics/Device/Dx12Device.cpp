#include "Framework/Graphics/Device/Dx12Device.h"

#include "Framework/Graphics/Pipeline/ResourceStateUtil.h"
#include "Framework/Core/Logger.h"

// FSR3 Frame Generation 用の Frame Interpolation SwapChain。
#include "FidelityFX/host/backends/dx12/ffx_dx12.h"


#if defined(_DEBUG)
#include <dxgidebug.h>
#pragma comment(lib, "dxguid.lib")
#endif

using Microsoft::WRL::ComPtr;

namespace
{
	double CpuNowMsForDx12()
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

	bool IsTruthyEnvironmentVariable(const wchar_t* name)
	{
		if (!name || !*name) return false;

		wchar_t value[32]{};
		const DWORD capacity = static_cast<DWORD>(_countof(value));
		const DWORD len = ::GetEnvironmentVariableW(name, value, capacity);
		if (len == 0 || len >= capacity) return false;

		return _wcsicmp(value, L"1") == 0 ||
			_wcsicmp(value, L"true") == 0 ||
			_wcsicmp(value, L"yes") == 0 ||
			_wcsicmp(value, L"on") == 0;
	}
}

namespace
{
	static std::string WideToUtf8(const std::wstring& w)
	{
		if (w.empty()) return {};
		int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if (n <= 0) return {};
		// nには終端nullも含まれる。
		std::string s;
		s.resize((size_t)n);
		WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
		if (!s.empty() && s.back() == '\0') s.pop_back();
		return s;
	}


#if defined(_DEBUG)
	// Win32例外0x87Dを発生させるDXGI/D3D12 debug-layerの「break on severity」を無効化する。
	// Visual Studioでは「Unhandled exception in KernelBase.dll」と表示されることがあるが、実体はdebug-breakトリガー。
	static void DisableDxgiDebugBreaks()
	{
		// Releaseでの強い依存を避けるため、dxgidebug.dllは動的に読み込む。
		HMODULE dxgiDebug = ::LoadLibraryW(L"dxgidebug.dll");
		if (!dxgiDebug) return;

		using PFN_DXGIGetDebugInterface1 = HRESULT(WINAPI*)(UINT, REFIID, void**);
		auto pGet = reinterpret_cast<PFN_DXGIGetDebugInterface1>(::GetProcAddress(dxgiDebug, "DXGIGetDebugInterface1"));
		if (!pGet) return;

		Microsoft::WRL::ComPtr<IDXGIInfoQueue> dxgiInfoQueue;
		if (SUCCEEDED(pGet(0, IID_PPV_ARGS(&dxgiInfoQueue))) && dxgiInfoQueue)
		{
			dxgiInfoQueue->SetBreakOnSeverity(DXGI_DEBUG_ALL, DXGI_INFO_QUEUE_MESSAGE_SEVERITY_CORRUPTION, FALSE);
			dxgiInfoQueue->SetBreakOnSeverity(DXGI_DEBUG_ALL, DXGI_INFO_QUEUE_MESSAGE_SEVERITY_ERROR, FALSE);
			dxgiInfoQueue->SetBreakOnSeverity(DXGI_DEBUG_ALL, DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING, FALSE);
			dxgiInfoQueue->SetBreakOnSeverity(DXGI_DEBUG_ALL, DXGI_INFO_QUEUE_MESSAGE_SEVERITY_INFO, FALSE);
			dxgiInfoQueue->SetBreakOnSeverity(DXGI_DEBUG_ALL, DXGI_INFO_QUEUE_MESSAGE_SEVERITY_MESSAGE, FALSE);
		}
	}
#endif

	static bool IsHDR10DisplayForWindow(IDXGIFactory6* factory, HWND hWnd)
	{
		if (!factory || !hWnd) return false;

		const HMONITOR targetMonitor = ::MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
		if (!targetMonitor) return false;

		for (UINT adapterIndex = 0;; ++adapterIndex)
		{
			Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
			if (factory->EnumAdapters1(adapterIndex, &adapter) == DXGI_ERROR_NOT_FOUND)
			{
				break;
			}
			if (!adapter) continue;

			DXGI_ADAPTER_DESC1 adapterDesc{};
			adapter->GetDesc1(&adapterDesc);
			if (adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

			for (UINT outputIndex = 0;; ++outputIndex)
			{
				Microsoft::WRL::ComPtr<IDXGIOutput> output;
				if (adapter->EnumOutputs(outputIndex, &output) == DXGI_ERROR_NOT_FOUND)
				{
					break;
				}
				if (!output) continue;

				Microsoft::WRL::ComPtr<IDXGIOutput6> output6;
				if (FAILED(output.As(&output6)) || !output6) continue;

				DXGI_OUTPUT_DESC1 desc{};
				if (FAILED(output6->GetDesc1(&desc))) continue;
				if (desc.Monitor != targetMonitor) continue;

				// 表示経路がHDR対応で、
				// そのディスプレイでWindows HDRが有効な場合だけ、DXGIはここでPQ/Rec.2020を返す。
				return desc.BitsPerColor >= 10 &&
					desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
			}
		}

		return false;
	}

	static void ApplyHDR10Metadata(IDXGISwapChain4* swapChain, float peakNits, float sdrWhiteNits)
	{
		if (!swapChain) return;

		DXGI_HDR_METADATA_HDR10 meta{};
		// Rec.2020の色度。値はDXGIの0.00002単位。
		meta.RedPrimary[0] = 35400;
		meta.RedPrimary[1] = 14600;
		meta.GreenPrimary[0] = 8500;
		meta.GreenPrimary[1] = 39850;
		meta.BluePrimary[0] = 6550;
		meta.BluePrimary[1] = 2300;
		meta.WhitePoint[0] = 15635;
		meta.WhitePoint[1] = 16450;

		const UINT maxLum = static_cast<UINT>((std::max)(100.0f, peakNits));
		const UINT avgLum = static_cast<UINT>((std::max)(80.0f, sdrWhiteNits));
		meta.MaxMasteringLuminance = maxLum;
		meta.MinMasteringLuminance = 0;
		meta.MaxContentLightLevel = maxLum;
		meta.MaxFrameAverageLightLevel = avgLum;

		swapChain->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(meta), &meta);
	}

}




bool Dx12Device::Init(HWND hWnd, uint32_t width, uint32_t height)
{
	const UINT dxgiFactoryFlags = EnableDebugLayers();
	if (FAILED(CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&m_factory))))
	{
		return false;
	}

	// tearing対応を確認する（DXGI_PRESENT_ALLOW_TEARINGに必要）。
	BOOL allowTearing = FALSE;
	m_allowTearing = SUCCEEDED(m_factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))) && allowTearing;

#if defined(_DEBUG)
	if (m_debugLayerEnabled)
	{
		DisableDxgiDebugBreaks();
	}
#endif

	if (!CreateDeviceOnPreferredAdapter()) return false;

	// deviceレベルのリソース（depth SRVなど）が安全に確保できるよう、ここでglobal SRV allocatorを一度だけ初期化する。
	// StandardShaderなどが後でEnsureCapacity()を呼ぶことはあるが、heapを再作成してはいけない。
	constexpr UINT kGlobalSrvCapacity = 262144;
	if (!gSrvAllocator.GetHeap())
	{
		if (!gSrvAllocator.Init(m_device.Get(), kGlobalSrvCapacity)) return false;
	}
	else
	{
		gSrvAllocator.EnsureCapacity(kGlobalSrvCapacity);
	}

#if defined(_DEBUG)
	if (m_debugLayerEnabled)
	{
		ConfigureDebugInfoQueue();
	}
#endif

	if (!CreateDirectCommandQueue()) return false;
	if (!CreateSwapChain(hWnd, width, height)) return false;
	if (!EnsureRtvHeap() || !CreateBackBufferRtvs()) return false;
	if (!CreateDepthBuffer(width, height)) return false;
	if (!CreateFrameCommandObjects()) return false;

	m_width = width;
	m_height = height;

	m_gpuProfiler.Init(m_device.Get(), m_cmdQueue.Get(), FrameCount, 128);
	return true;
}

UINT Dx12Device::EnableDebugLayers()
{
	UINT dxgiFactoryFlags = 0;
#if defined(_DEBUG)
	// D3D12 debug layerはGPU/CPU同期とメッセージ検証のコストが大きく、
	// Visual Studioやブラウザが同時に動いている時のフレーム時間スパイクを増幅しやすい。
	// 実行FPSを既定にし、必要な調査時だけ環境変数 PROJECT1_D3D12_DEBUG_LAYER=1 で有効化する。
	m_debugLayerEnabled = IsTruthyEnvironmentVariable(L"PROJECT1_D3D12_DEBUG_LAYER");
	if (m_debugLayerEnabled)
	{
		ComPtr<ID3D12Debug> debugController;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
		{
			debugController->EnableDebugLayer();
			dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
		}
		else
		{
			m_debugLayerEnabled = false;
		}
	}
	else
	{
		Debug::Logger::Instance().Info("DX12", "D3D12 debug layer disabled for runtime performance. Set PROJECT1_D3D12_DEBUG_LAYER=1 to enable validation.");
	}
#else
	m_debugLayerEnabled = false;
#endif

	// GPU が止まった（デバイス削除）時に、どの処理で止まったかを調べるための DRED。
	// 調査時だけ PROJECT1_D3D12_DRED=1 で有効にする（パンくずの記録に少しコストがかかる）。
	m_dredEnabled = IsTruthyEnvironmentVariable(L"PROJECT1_D3D12_DRED");
	if (m_dredEnabled)
	{
		ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dred;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred))))
		{
			dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
			dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
			dred->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
		}
		else
		{
			m_dredEnabled = false;
		}
	}
	return dxgiFactoryFlags;
}

bool Dx12Device::CreateDeviceOnPreferredAdapter()
{
	// 利用可能なら高性能NVIDIAアダプタ（RTX）を優先する。
	// 誤ってiGPU上にD3D12デバイスを作成し、DLSSが使えなくなるのを避けるため。
	ComPtr<IDXGIAdapter1> selectedAdapter;
	DXGI_ADAPTER_DESC1 selectedDesc{};
	for (UINT i = 0;; ++i)
	{
		ComPtr<IDXGIAdapter1> adapter;
		const HRESULT hr = m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
		if (hr == DXGI_ERROR_NOT_FOUND) break;
		if (FAILED(hr) || !adapter) continue;

		DXGI_ADAPTER_DESC1 desc{};
		adapter->GetDesc1(&desc);
		// ソフトウェアアダプタは除外する。
		if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
		// このアダプタでD3D12デバイスを作成できるか確認する。
		if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) continue;

		// NVIDIAがあれば優先する。それ以外では、最初に見つかった互換高性能アダプタを保持する。
		const bool isNvidia = desc.VendorId == 0x10DE;
		if (isNvidia || !selectedAdapter)
		{
			selectedAdapter = adapter;
			selectedDesc = desc;
		}
		if (isNvidia) break;
	}

	if (!selectedAdapter)
	{
		// フォールバック: OSにアダプタ選択を任せる。
		return SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
	}

	// 一時std::stringのc_str()を可変長loggerへ渡さない。
	// logger実装によっては整形が遅延し、ポインタがdanglingになる可能性がある。
	const std::string adapterNameUtf8 = WideToUtf8(selectedDesc.Description);
	Debug::Logger::Instance().Info("DX12", "Using adapter: %s (VendorId=0x%04X, DeviceId=0x%04X)",
		adapterNameUtf8.c_str(),
		static_cast<unsigned>(selectedDesc.VendorId),
		static_cast<unsigned>(selectedDesc.DeviceId));
	return SUCCEEDED(D3D12CreateDevice(selectedAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
}

#if defined(_DEBUG)
void Dx12Device::ConfigureDebugInfoQueue()
{
	// 「Break on Severity」が有効な場合でも、debug layerがWin32例外0x87Dを発生させないようにする。
	// Outputウィンドウにはメッセージを出しつつ、アプリは停止させない。
	ComPtr<ID3D12InfoQueue> infoQueue;
	if (SUCCEEDED(m_device.As(&infoQueue)) && infoQueue)
	{
		infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
		infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
		infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_WARNING, FALSE);
		infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_INFO, FALSE);
		infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_MESSAGE, FALSE);
	}
	// 検証メッセージ（エラー・警告）をログにも出す（PROJECT1_LOG_FILE で自動テストから読めるように）。
	ComPtr<ID3D12InfoQueue1> infoQueue1;
	if (SUCCEEDED(m_device.As(&infoQueue1)) && infoQueue1)
	{
		DWORD cookie = 0;
		infoQueue1->RegisterMessageCallback(
			[](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR description, void*)
			{
				if (severity > D3D12_MESSAGE_SEVERITY_WARNING || !description) return;
				static int s_count = 0;
				if (++s_count > 400) return; // 同じ内容が毎フレーム続く時にログを埋めない
				if (severity == D3D12_MESSAGE_SEVERITY_WARNING)
					Debug::Logger::Instance().Warn("D3D12", "[%d] %s", static_cast<int>(id), description);
				else
					Debug::Logger::Instance().Error("D3D12", "[%d] %s", static_cast<int>(id), description);
			},
			D3D12_MESSAGE_CALLBACK_FLAG_NONE, nullptr, &cookie);
	}
}
#endif

bool Dx12Device::CreateDirectCommandQueue()
{
	D3D12_COMMAND_QUEUE_DESC desc = {};
	desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
	desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;

	// ブラウザの動画/Canvas、別ウィンドウのGPU描画などと競合した時も、
	// ゲームのDirect Queueが長く後回しにならないよう、対応GPUではHigh priorityを使う。
	D3D12_FEATURE_DATA_COMMAND_QUEUE_PRIORITY prioritySupport{};
	prioritySupport.CommandListType = D3D12_COMMAND_LIST_TYPE_DIRECT;
	prioritySupport.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
	if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_COMMAND_QUEUE_PRIORITY, &prioritySupport, sizeof(prioritySupport))) &&
		prioritySupport.PriorityForTypeIsSupported)
	{
		desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
	}

	HRESULT queueHr = m_device->CreateCommandQueue(&desc, IID_PPV_ARGS(&m_cmdQueue));
	if (FAILED(queueHr) && desc.Priority != D3D12_COMMAND_QUEUE_PRIORITY_NORMAL)
	{
		// ドライバ側がHighを拒否する環境では従来のNormalへ安全にフォールバックする。
		desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
		m_cmdQueue.Reset();
		queueHr = m_device->CreateCommandQueue(&desc, IID_PPV_ARGS(&m_cmdQueue));
	}
	if (FAILED(queueHr)) return false;

	m_highPriorityCommandQueue = (desc.Priority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH);
	Debug::Logger::Instance().Info("DX12", "Direct command queue priority: %s", m_highPriorityCommandQueue ? "HIGH" : "NORMAL");
	return true;
}

bool Dx12Device::CreateSwapChain(HWND hWnd, uint32_t width, uint32_t height)
{
	// HDR10 を要求していて、ウィンドウのあるディスプレイが HDR の時だけ 10bit のバックバッファにする。
	m_hdr10DisplayDetected = IsHDR10DisplayForWindow(m_factory.Get(), hWnd);
	m_backBufferFormat = (m_hdr10Requested && m_hdr10DisplayDetected) ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;

	DXGI_SWAP_CHAIN_DESC1 scDesc = {};
	scDesc.BufferCount = FrameCount;
	scDesc.Width = width;
	scDesc.Height = height;
	scDesc.Format = m_backBufferFormat;
	scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	scDesc.SampleDesc.Count = 1;
	scDesc.SampleDesc.Quality = 0;
	scDesc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	if (m_allowTearing)
	{
		scDesc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
	}

	ComPtr<IDXGISwapChain1> swapChain1;
	if (FAILED(m_factory->CreateSwapChainForHwnd(m_cmdQueue.Get(), hWnd, &scDesc, nullptr, nullptr, &swapChain1))) return false;
	if (FAILED(swapChain1.As(&m_swapChain))) return false;
	m_hWnd = hWnd;
	m_frameInterpolationSwapChain = false;

	// HDR10 の色空間はここで決まる (失敗時は SDR の色空間へ戻す)。
	ConfigureSwapChainColorSpace();

	// 既定は Balanced。1 は低遅延だが CPU/GPU 同期が強すぎて、
	// CPU/GPU使用率が低いのにFPSが伸びない原因になりやすい。
	// LowLatencyモード時だけ Application 側から 1 に切り替える。
	m_maxFrameLatency = 2;
	m_swapChain->SetMaximumFrameLatency(m_maxFrameLatency);
	m_frameLatencyWaitableObject = m_swapChain->GetFrameLatencyWaitableObject();
	m_factory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
	return true;
}

bool Dx12Device::EnsureRtvHeap()
{
	if (m_rtvHeap) return true;

	D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
	heapDesc.NumDescriptors = FrameCount;
	heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	if (FAILED(m_device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_rtvHeap)))) return false;
	m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
	return true;
}

bool Dx12Device::CreateBackBufferRtvs()
{
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	for (UINT i = 0; i < FrameCount; ++i)
	{
		if (FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_renderTargets[i])))) return false;
		m_device->CreateRenderTargetView(m_renderTargets[i].Get(), nullptr, rtvHandle);
		rtvHandle.ptr += m_rtvDescriptorSize;
		m_backBufferState[i] = D3D12_RESOURCE_STATE_PRESENT;
	}
	return true;
}

// デバイス既定の深度バッファ (D32) と、その DSV / SRV を作る。
bool Dx12Device::CreateDepthBuffer(uint32_t width, uint32_t height)
{
	D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
	dsvHeapDesc.NumDescriptors = 1;
	dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	if (FAILED(m_device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap)))) return false;

	D3D12_HEAP_PROPERTIES heapProps = {};
	heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
	heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	heapProps.CreationNodeMask = 1;
	heapProps.VisibleNodeMask = 1;

	// SRV でも読めるよう TYPELESS で作り、DSV は D32_FLOAT、SRV は R32_FLOAT で見る。
	D3D12_RESOURCE_DESC depthDesc = {};
	depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	depthDesc.Width = width;
	depthDesc.Height = height;
	depthDesc.DepthOrArraySize = 1;
	depthDesc.MipLevels = 1;
	depthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	depthDesc.SampleDesc.Count = 1;
	depthDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

	D3D12_CLEAR_VALUE clearValue = {};
	clearValue.Format = DXGI_FORMAT_D32_FLOAT;
	clearValue.DepthStencil.Depth = 1.0f;
	clearValue.DepthStencil.Stencil = 0;

	if (FAILED(m_device->CreateCommittedResource(
		&heapProps, D3D12_HEAP_FLAG_NONE, &depthDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue, IID_PPV_ARGS(&m_depthStencil))))
	{
		return false;
	}

	D3D12_DEPTH_STENCIL_VIEW_DESC dsvViewDesc = {};
	dsvViewDesc.Format = DXGI_FORMAT_D32_FLOAT;
	dsvViewDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
	dsvViewDesc.Flags = D3D12_DSV_FLAG_NONE;
	m_device->CreateDepthStencilView(m_depthStencil.Get(), &dsvViewDesc, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());

	// SRV 枠が足りない時は深度を読めないだけで、描画は続けられる。
	m_depthSrvIndex = gSrvAllocator.Allocate();
	if (m_depthSrvIndex != UINT32_MAX)
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
		srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MostDetailedMip = 0;
		srvDesc.Texture2D.MipLevels = 1;
		srvDesc.Texture2D.PlaneSlice = 0;
		srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
		m_device->CreateShaderResourceView(m_depthStencil.Get(), &srvDesc, gSrvAllocator.GetCpuHandle(m_depthSrvIndex));
	}
	m_depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
	return true;
}

// フレームごとのコマンドアロケータ、描画用コマンドリスト、フレーム同期用フェンス。
bool Dx12Device::CreateFrameCommandObjects()
{
	for (UINT i = 0; i < FrameCount; ++i)
	{
		if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_cmdAlloc[i])))) return false;
	}

	if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_cmdAlloc[m_frameIndex].Get(), nullptr, IID_PPV_ARGS(&m_cmdList))))
	{
		return false;
	}
	// BeginFrame で Reset してから記録するので、作ったら一度閉じておく。
	m_cmdList->Close();

	if (FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)))) return false;
	m_fenceValue = 1;
	m_lastFrameFence = 0;
	m_olderFrameFence = 0;
	ZeroMemory(m_frameFenceValue, sizeof(m_frameFenceValue));

	m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	return m_fenceEvent != nullptr;
}


bool Dx12Device::Resize(uint32_t width, uint32_t height)
{
	if (!m_device || !m_swapChain || width == 0 || height == 0)
		return false;

	if (m_width == width && m_height == height)
		return true;

	if (m_frameInterpolationSwapChain)
	{
		// 代理スワップチェーンの提示スレッドが補間フレームを出し終わるまで待つ。
		ffxWaitForPresents(ffxGetSwapchainDX12(m_swapChain.Get()));
	}
	WaitForGpu();
	InvalidateCbvSrvUavHeapCache();

	m_depthState = D3D12_RESOURCE_STATE_COMMON;
	if (m_depthSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_depthSrvIndex);
		m_depthSrvIndex = UINT32_MAX;
	}
	m_depthStencil.Reset();
	m_dsvHeap.Reset();

	for (uint32_t i = 0; i < FrameCount; ++i)
	{
		m_renderTargets[i].Reset();
		m_backBufferState[i] = D3D12_RESOURCE_STATE_PRESENT;
	}

	UINT resizeFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
	if (m_allowTearing)
	{
		resizeFlags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
	}

	HRESULT hr = m_swapChain->ResizeBuffers(FrameCount, width, height, m_backBufferFormat, resizeFlags);
	if (FAILED(hr))
	{
		HRESULT hrRemoved = m_device ? m_device->GetDeviceRemovedReason() : E_FAIL;
		Debug::Logger::Instance().Error("DX12", "ResizeBuffers failed (hr=0x%08X, removedReason=0x%08X)", (unsigned)hr, (unsigned)hrRemoved);
		m_deviceLost.store(true);
		return false;
	}

	m_swapChain->SetMaximumFrameLatency(m_maxFrameLatency);
	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

	if (!EnsureRtvHeap() || !CreateBackBufferRtvs()) return false;
	if (!CreateDepthBuffer(width, height)) return false;

	m_width = width;
	m_height = height;
	m_isOccluded = false;
	Debug::Logger::Instance().Info("DX12", "Swapchain resized: %ux%u", width, height);
	return true;
}


void Dx12Device::SetMaximumFrameLatency(UINT maxLatency)
{
	if (maxLatency < 1) maxLatency = 1;
	if (maxLatency > 16) maxLatency = 16;

	m_maxFrameLatency = maxLatency;
	if (m_swapChain)
	{
		m_swapChain->SetMaximumFrameLatency(m_maxFrameLatency);
	}
}

void Dx12Device::SetFrameLatencyWaitEnabled(bool enabled)
{
	m_frameLatencyWaitEnabled = enabled;
}



void Dx12Device::DeferSharedRelease(std::shared_ptr<void> resource, uint32_t minFrames)
{
	if (!resource) return;

	DeferredSharedRelease pending{};
	pending.resource = std::move(resource);
	// BeginFrame～EndFrameの途中なら、現在記録中のCommandListが次にSignalするFenceまで保持する。
	// フレーム外なら、最後にSignal済みのFenceだけを待てばよい。
	pending.fenceValue = m_frameCommandListOpen.load()
		? m_fenceValue
		: GetLastSignaledFenceValue();
	pending.readyFrameSerial = m_frameSerial + static_cast<std::uint64_t>((std::max)(1u, minFrames));

	std::lock_guard<std::mutex> lock(m_deferredReleaseMutex);
	m_deferredSharedReleases.emplace_back(std::move(pending));
}

void Dx12Device::DeferCpuByteBuffer(std::vector<std::uint8_t>&& bytes, uint32_t minFrames)
{
	if (bytes.empty()) return;

	DeferredCpuByteBuffer pending{};
	pending.bytes = std::move(bytes);
	pending.readyFrameSerial = m_frameSerial + static_cast<std::uint64_t>((std::max)(1u, minFrames));

	std::lock_guard<std::mutex> lock(m_deferredReleaseMutex);
	m_deferredCpuByteBuffers.emplace_back(std::move(pending));
}

void Dx12Device::CollectDeferredReleases()
{
	// デストラクタはDescriptorAllocator::Freeなど別のエンジン処理を呼ぶため、
	// キューMutexの外で実行する。1フレームの解放数も制限して解放スパイクを防ぐ。
	std::vector<std::shared_ptr<void>> sharedToRelease;
	std::vector<std::vector<std::uint8_t>> cpuBuffersToRelease;
	sharedToRelease.reserve(2);
	cpuBuffersToRelease.reserve(2);

	const UINT64 completedFence = GetCompletedFenceValue();
	{
		std::lock_guard<std::mutex> lock(m_deferredReleaseMutex);

		constexpr size_t kSharedReleaseBudgetPerFrame = 2;
		for (auto it = m_deferredSharedReleases.begin();
			it != m_deferredSharedReleases.end() && sharedToRelease.size() < kSharedReleaseBudgetPerFrame;)
		{
			if (it->readyFrameSerial <= m_frameSerial && it->fenceValue <= completedFence)
			{
				sharedToRelease.emplace_back(std::move(it->resource));
				it = m_deferredSharedReleases.erase(it);
			}
			else
			{
				++it;
			}
		}

		constexpr size_t kCpuBufferReleaseBudgetPerFrame = 2;
		for (auto it = m_deferredCpuByteBuffers.begin();
			it != m_deferredCpuByteBuffers.end() && cpuBuffersToRelease.size() < kCpuBufferReleaseBudgetPerFrame;)
		{
			if (it->readyFrameSerial <= m_frameSerial)
			{
				cpuBuffersToRelease.emplace_back(std::move(it->bytes));
				it = m_deferredCpuByteBuffers.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	// scope終了時に少数ずつ破棄される。
}

void Dx12Device::BeginFrame(const float clearColor[4], bool clearBackBuffer)
{
	m_currentCpuWaitStats = {};
	if (m_frameLatencyWaitEnabled && m_frameLatencyWaitableObject && !m_isOccluded)
	{
		const double waitStartMs = CpuNowMsForDx12();
		DWORD r = WaitForSingleObject(m_frameLatencyWaitableObject, 100);
		if (r == WAIT_TIMEOUT)
		{
			::Sleep(1);
		}
		m_currentCpuWaitStats.dxgiFrameLatencyWaitMs = CpuNowMsForDx12() - waitStartMs;
	}
	else if (m_isOccluded)
	{
		const double waitStartMs = CpuNowMsForDx12();
		::Sleep(16);
		m_currentCpuWaitStats.dxgiFrameLatencyWaitMs = CpuNowMsForDx12() - waitStartMs;
	}

	{
		const double waitStartMs = CpuNowMsForDx12();
		WaitForFrame(m_frameIndex);
		// フレームレート上限なしの時は、前のフレームを GPU が描き終えてから次を始める。
		// CPU が何フレームも先行すると（300fps 以上）、ボリュームフォグ使用時に GPU が止まる（デバイス削除）ことがあった。
		// 上限なしの時は GPU 側が律速なので、待っても速さはほとんど変わらず、入力の遅れも減る。
		if (m_waitPreviousFrame)
		{
			// 固定フレームレート時は2つ前のフレームだけを待ち、前フレームの GPU 描画と今フレームの記録を重ねる。
			// 直前のフレームまで待つと「GPU 時間 + CPU 記録時間」が 16.6ms を超えた時点で 60fps を割っていた
			// （GPU 10ms でも 17.6ms/フレームになっていた）。
			if (m_allowOneFrameGpuOverlap) WaitForFenceValue(m_olderFrameFence);
			else WaitForGpu();
		}
		m_currentCpuWaitStats.fenceWaitMs = CpuNowMsForDx12() - waitStartMs;
	}

	GarbageCollectUploadResources();
	++m_frameSerial;
	if (m_frameSerial == 0) m_frameSerial = 1;
	CollectDeferredReleases();


	m_gpuProfiler.Collect(m_frameIndex);

	m_cmdAlloc[m_frameIndex]->Reset();
	m_cmdList->Reset(m_cmdAlloc[m_frameIndex].Get(), nullptr);
	m_frameCommandListOpen.store(true);

	m_gpuProfiler.BeginFrame(m_cmdList.Get(), m_frameIndex);

	m_boundCbvSrvUavHeap = nullptr;

#if defined(_DEBUG)
	m_cmdList->BeginEvent(0, L"Frame", sizeof(L"Frame"));
#endif

	D3D12_RESOURCE_BARRIER barrier = {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	barrier.Transition.pResource = m_renderTargets[m_frameIndex].Get();
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = m_backBufferState[m_frameIndex];
	barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
	m_backBufferState[m_frameIndex] = D3D12_RESOURCE_STATE_RENDER_TARGET;

	m_cmdList->ResourceBarrier(1, &barrier);

	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	rtvHandle.ptr += m_rtvDescriptorSize * m_frameIndex;

	D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

	if (clearBackBuffer)
	{
		m_cmdList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);
	}

	TransitionDepth(m_cmdList.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE);

	m_cmdList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

	m_cmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);

	const float w = static_cast<float>(m_width);
	const float h = static_cast<float>(m_height);

	D3D12_VIEWPORT vp = {};
	vp.Width = w;
	vp.Height = h;
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	vp.TopLeftX = 0.0f;
	vp.TopLeftY = 0.0f;
	m_cmdList->RSSetViewports(1, &vp);

	D3D12_RECT scissor = {};
	scissor.left = 0;
	scissor.top = 0;
	scissor.right = static_cast<LONG>(m_width);
	scissor.bottom = static_cast<LONG>(m_height);
	m_cmdList->RSSetScissorRects(1, &scissor);
}



void Dx12Device::BindCbvSrvUavHeap(ID3D12GraphicsCommandList* cmd, ID3D12DescriptorHeap* heap)
{
	std::lock_guard<std::mutex> lock(m_heapCacheMutex);
	if (!cmd || !heap) return;
	if (m_boundCbvSrvUavHeap == heap) return;

	ID3D12DescriptorHeap* heaps[] = { heap };
	cmd->SetDescriptorHeaps(1, heaps);
	m_boundCbvSrvUavHeap = heap;
}



void Dx12Device::EndFrame()
{

	m_gpuProfiler.EndFrame(m_cmdList.Get(), m_frameIndex);

#if defined(_DEBUG)
	m_cmdList->EndEvent();
#endif

	D3D12_RESOURCE_BARRIER barrier = {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
	barrier.Transition.pResource = m_renderTargets[m_frameIndex].Get();
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = m_backBufferState[m_frameIndex];
	barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
	m_backBufferState[m_frameIndex] = D3D12_RESOURCE_STATE_PRESENT;

	m_cmdList->ResourceBarrier(1, &barrier);

	m_cmdList->Close();
	m_frameCommandListOpen.store(false);

	ID3D12CommandList* cmdLists[] = { m_cmdList.Get() };
	m_cmdQueue->ExecuteCommandLists(1, cmdLists);

	// 撮影の予約があれば、Present で手放す前にバックバッファを読み戻して保存する。
	if (m_capturePending) SavePendingBackBufferCapture();

	const UINT syncInterval = m_vsyncEnabled ? 1u : 0u;
	UINT presentFlags = 0u;
	if (!m_vsyncEnabled && m_allowTearing)
	{
		presentFlags |= DXGI_PRESENT_ALLOW_TEARING;
	}
	const double presentStartMs = CpuNowMsForDx12();
	HRESULT hrPresent = m_swapChain->Present(syncInterval, presentFlags);
	m_currentCpuWaitStats.presentMs = CpuNowMsForDx12() - presentStartMs;

	m_isOccluded = (hrPresent == DXGI_STATUS_OCCLUDED);
	// 起動直後はウィンドウを非表示のまま準備フレームを描くので、その間は待たずに進める。
	if (m_isOccluded && (!m_hWnd || ::IsWindowVisible(m_hWnd)))
	{
		::Sleep(16);
	}

	if (FAILED(hrPresent) && hrPresent != DXGI_STATUS_OCCLUDED)
	{
		HRESULT hrRemoved = m_device ? m_device->GetDeviceRemovedReason() : E_FAIL;
		Debug::Logger::Instance().Error("DX12", "Present failed (hr=0x%08X), removedReason=0x%08X", (unsigned)hrPresent, (unsigned)hrRemoved);
		if (FAILED(hrRemoved)) DumpDredOnce();
		return;
	}

	const UINT64 fenceThisFrame = m_fenceValue++;
	m_cmdQueue->Signal(m_fence.Get(), fenceThisFrame);
	m_frameFenceValue[m_frameIndex] = fenceThisFrame;
	m_olderFrameFence = m_lastFrameFence;
	m_lastFrameFence = fenceThisFrame;

	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
	m_lastCpuWaitStats = m_currentCpuWaitStats;
}

void Dx12Device::RequestBackBufferCapture(const std::wstring& pngPath)
{
	if (pngPath.empty()) return;
	m_capturePath = pngPath;
	m_capturePending = true;
}

void Dx12Device::SavePendingBackBufferCapture()
{
	m_capturePending = false;
	++m_captureAttemptCount;

	ID3D12Resource* backBuffer = m_renderTargets[m_frameIndex].Get();
	if (!backBuffer || !m_cmdQueue)
	{
		Debug::Logger::Instance().Error("DX12", "BackBuffer capture skipped: no back buffer.");
		return;
	}

	// 専用のコマンドリストでバックバッファを読み戻し用バッファへコピーし、GPU の完了を待つ。
	// 直前に ExecuteCommandLists したこのフレームの描画より後に実行されるので、完成した絵が取れる。
	// （使っている DirectXTex には D3D12 版 CaptureTexture が入っていないため自前で行う。）
	const D3D12_RESOURCE_DESC desc = backBuffer->GetDesc();
	D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
	UINT64 totalBytes = 0;
	m_device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &totalBytes);

	D3D12_HEAP_PROPERTIES readbackHeap{};
	readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;
	D3D12_RESOURCE_DESC bufferDesc{};
	bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	bufferDesc.Width = totalBytes;
	bufferDesc.Height = 1;
	bufferDesc.DepthOrArraySize = 1;
	bufferDesc.MipLevels = 1;
	bufferDesc.SampleDesc.Count = 1;
	bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	Microsoft::WRL::ComPtr<ID3D12Resource> readback;
	Microsoft::WRL::ComPtr<ID3D12CommandAllocator> alloc;
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
	Microsoft::WRL::ComPtr<ID3D12Fence> fence;
	HRESULT hr = m_device->CreateCommittedResource(&readbackHeap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
	if (SUCCEEDED(hr)) hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
	if (SUCCEEDED(hr)) hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
	if (SUCCEEDED(hr)) hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
	if (FAILED(hr))
	{
		Debug::Logger::Instance().Error("DX12", "BackBuffer capture setup failed (hr=0x%08X).", (unsigned)hr);
		return;
	}

	D3D12_RESOURCE_BARRIER toCopy{};
	toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	toCopy.Transition.pResource = backBuffer;
	toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
	toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
	list->ResourceBarrier(1, &toCopy);

	D3D12_TEXTURE_COPY_LOCATION dst{};
	dst.pResource = readback.Get();
	dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	dst.PlacedFootprint = footprint;
	D3D12_TEXTURE_COPY_LOCATION src{};
	src.pResource = backBuffer;
	src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	src.SubresourceIndex = 0;
	list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

	D3D12_RESOURCE_BARRIER toPresent = toCopy;
	toPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
	toPresent.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
	list->ResourceBarrier(1, &toPresent);
	list->Close();

	ID3D12CommandList* lists[] = { list.Get() };
	m_cmdQueue->ExecuteCommandLists(1, lists);
	m_cmdQueue->Signal(fence.Get(), 1);
	if (fence->GetCompletedValue() < 1)
	{
		HANDLE ev = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (ev)
		{
			fence->SetEventOnCompletion(1, ev);
			::WaitForSingleObject(ev, 10000);
			::CloseHandle(ev);
		}
	}
	if (fence->GetCompletedValue() < 1)
	{
		Debug::Logger::Instance().Error("DX12", "BackBuffer capture timed out.");
		return;
	}

	DirectX::ScratchImage captured;
	hr = captured.Initialize2D(desc.Format, static_cast<size_t>(desc.Width), desc.Height, 1, 1);
	if (FAILED(hr))
	{
		Debug::Logger::Instance().Error("DX12", "BackBuffer capture image alloc failed (hr=0x%08X).", (unsigned)hr);
		return;
	}
	{
		const DirectX::Image* target = captured.GetImage(0, 0, 0);
		void* mapped = nullptr;
		D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(totalBytes) };
		if (FAILED(readback->Map(0, &readRange, &mapped)) || !mapped)
		{
			Debug::Logger::Instance().Error("DX12", "BackBuffer capture map failed.");
			return;
		}
		const uint8_t* srcBytes = static_cast<const uint8_t*>(mapped) + footprint.Offset;
		const size_t copyBytes = (std::min)(static_cast<size_t>(footprint.Footprint.RowPitch), target->rowPitch);
		for (size_t y = 0; y < target->height; ++y)
		{
			std::memcpy(target->pixels + y * target->rowPitch, srcBytes + y * footprint.Footprint.RowPitch, copyBytes);
		}
		D3D12_RANGE noWrite{ 0, 0 };
		readback->Unmap(0, &noWrite);
	}

	const DirectX::Image* image = captured.GetImage(0, 0, 0);
	DirectX::ScratchImage converted;
	if (image->format != DXGI_FORMAT_R8G8B8A8_UNORM)
	{
		// HDR10 (R10G10B10A2) などは 8bit RGBA へ変換してから保存する。
		hr = DirectX::Convert(*image, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT,
			DirectX::TEX_THRESHOLD_DEFAULT, converted);
		if (FAILED(hr))
		{
			Debug::Logger::Instance().Error("DX12", "BackBuffer capture convert failed (hr=0x%08X).", (unsigned)hr);
			return;
		}
		image = converted.GetImage(0, 0, 0);
	}

	// バックバッファのアルファは不定なので、透けた PNG にならないよう不透明にする。
	for (size_t y = 0; y < image->height; ++y)
	{
		uint8_t* row = image->pixels + y * image->rowPitch;
		for (size_t x = 0; x < image->width; ++x) row[x * 4 + 3] = 0xFF;
	}

	hr = DirectX::SaveToWICFile(*image, DirectX::WIC_FLAGS_NONE,
		DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), m_capturePath.c_str(), nullptr);
	if (FAILED(hr))
	{
		Debug::Logger::Instance().Error("DX12", "BackBuffer capture save failed (hr=0x%08X).", (unsigned)hr);
		return;
	}
	++m_captureSuccessCount;
	Debug::Logger::Instance().Info("DX12", "BackBuffer captured (%ux%u).", (unsigned)image->width, (unsigned)image->height);
}

void Dx12Device::Term()
{
	if (m_depthSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_depthSrvIndex);
		m_depthSrvIndex = UINT32_MAX;
	}
	m_depthState = D3D12_RESOURCE_STATE_COMMON;

	if (m_frameLatencyWaitableObject)
	{
		CloseHandle(m_frameLatencyWaitableObject);
		m_frameLatencyWaitableObject = nullptr;
	}

	if (m_openUploadCtx >= 0)
	{
		EndUploadCommandsAndWait();
		m_trackedUploadResources.clear();
		m_uploadBatchDepth = 0;
	}
	if (m_device)
	{
		WaitForGpu();
	}

	// GPU停止後なので、残っている遅延解放資源を安全にまとめて破棄できる。
	// 実際のデストラクタはMutex外で動かす。
	std::deque<DeferredSharedRelease> deferredShared;
	std::deque<DeferredCpuByteBuffer> deferredCpu;
	{
		std::lock_guard<std::mutex> lock(m_deferredReleaseMutex);
		deferredShared.swap(m_deferredSharedReleases);
		deferredCpu.swap(m_deferredCpuByteBuffers);
	}
	deferredShared.clear();
	deferredCpu.clear();
	m_frameSerial = 0;

	m_gpuProfiler.Term();

	m_boundCbvSrvUavHeap = nullptr;

	m_cmdList.Reset();
	for (uint32_t i = 0; i < FrameCount; ++i)
	{
		m_cmdAlloc[i].Reset();
		m_renderTargets[i].Reset();
		m_frameFenceValue[i] = 0;
	}

	m_depthStencil.Reset();
	m_dsvHeap.Reset();

	m_rtvHeap.Reset();
	m_swapChain.Reset();
	m_frameInterpolationSwapChain = false;
	m_hWnd = nullptr;
	m_cmdQueue.Reset();

	m_fence.Reset();
	m_uploadFence.Reset();
	for (uint32_t i = 0; i < UploadRingSize; ++i)
	{
		m_uploadCtx[i].list.Reset();
		m_uploadCtx[i].alloc.Reset();
		m_uploadCtx[i].inFlightFence = 0;
		m_uploadCtx[i].open = false;
	}
	m_uploadCmdListOpenPtr = nullptr;
	m_openUploadCtx = -1;
	m_uploadCtxCursor = 0;
	m_trackedUploadResources.clear();
	m_pendingUploadResources.clear();

	m_device.Reset();
	m_factory.Reset();

	if (m_fenceEvent)
	{
		CloseHandle(m_fenceEvent);
		m_fenceEvent = nullptr;
	}
	if (m_uploadFenceEvent)
	{
		CloseHandle(m_uploadFenceEvent);
		m_uploadFenceEvent = nullptr;
	}

	m_frameIndex = 0;
	m_fenceValue = 1;
	m_lastFrameFence = 0;
	m_olderFrameFence = 0;
	m_uploadFenceValue = 1;
	m_uploadBatchDepth = 0;
	m_frameCommandListOpen.store(false);
	m_width = 0;
	m_height = 0;
	m_backBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	m_backBufferColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
	m_hdr10DisplayDetected = false;
	m_hdr10Enabled = false;
	m_highPriorityCommandQueue = false;
	m_debugLayerEnabled = false;
}



D3D12_CPU_DESCRIPTOR_HANDLE Dx12Device::GetCurrentBackBufferRTV() const
{
	D3D12_CPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;

	if (!m_rtvHeap) return handle;

	handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
	handle.ptr += static_cast<SIZE_T>(m_rtvDescriptorSize) * m_frameIndex;
	return handle;
}

ID3D12Resource* Dx12Device::GetCurrentBackBufferResource() const
{
	return m_renderTargets[m_frameIndex].Get();
}

void Dx12Device::TransitionCurrentBackBuffer(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState)
{
	if (!cmdList || !m_renderTargets[m_frameIndex]) return;
	if (m_backBufferState[m_frameIndex] == newState) return;

	D3D12_RESOURCE_BARRIER barrier = {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = m_renderTargets[m_frameIndex].Get();
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = m_backBufferState[m_frameIndex];
	barrier.Transition.StateAfter = newState;
	cmdList->ResourceBarrier(1, &barrier);
	m_backBufferState[m_frameIndex] = newState;
}

void Dx12Device::ConfigureSwapChainColorSpace()
{
	m_hdr10Enabled = false;
	m_backBufferColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;

	if (m_backBufferFormat == DXGI_FORMAT_R10G10B10A2_UNORM && m_hdr10Requested && m_hdr10DisplayDetected)
	{
		UINT colorSpaceSupport = 0;
		const DXGI_COLOR_SPACE_TYPE hdr10ColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
		if (SUCCEEDED(m_swapChain->CheckColorSpaceSupport(hdr10ColorSpace, &colorSpaceSupport)) &&
			(colorSpaceSupport & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
			SUCCEEDED(m_swapChain->SetColorSpace1(hdr10ColorSpace)))
		{
			m_hdr10Enabled = true;
			m_backBufferColorSpace = hdr10ColorSpace;
			ApplyHDR10Metadata(m_swapChain.Get(), m_hdr10PeakNits, m_hdr10SDRWhiteNits);
			Debug::Logger::Instance().Info("HDR", "HDR10 output enabled: backbuffer=R10G10B10A2, SDRWhite=%.0f nits, Peak=%.0f nits",
				m_hdr10SDRWhiteNits, m_hdr10PeakNits);
		}
		else
		{
			Debug::Logger::Instance().Warn("HDR", "HDR10 display detected, but SetColorSpace1/CheckColorSpaceSupport failed. Falling back to SDR tone mapping on R10 backbuffer.");
		}
	}
	else
	{
		Debug::Logger::Instance().Info("HDR", "HDR10 output disabled/fallback: requested=%d detected=%d backbuffer=R8G8B8A8",
			m_hdr10Requested ? 1 : 0, m_hdr10DisplayDetected ? 1 : 0);
	}
}

bool Dx12Device::AcquireSwapChainBuffers()
{
	m_swapChain->SetMaximumFrameLatency(m_maxFrameLatency);
	m_frameLatencyWaitableObject = m_swapChain->GetFrameLatencyWaitableObject();
	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
	return CreateBackBufferRtvs();
}

bool Dx12Device::SetFrameInterpolationSwapChainEnabled(bool enable)
{
	if (!m_device || !m_swapChain || !m_cmdQueue || !m_factory || !m_hWnd)
		return false;
	if (m_frameInterpolationSwapChain == enable)
		return true;
	if (m_frameCommandListOpen.load())
	{
		Debug::Logger::Instance().Error("FSR3FG", "SetFrameInterpolationSwapChainEnabled called while the frame command list is open.");
		return false;
	}

	DXGI_SWAP_CHAIN_DESC1 desc1{};
	if (FAILED(m_swapChain->GetDesc1(&desc1)))
		return false;

	if (m_frameInterpolationSwapChain)
	{
		ffxWaitForPresents(ffxGetSwapchainDX12(m_swapChain.Get()));
	}
	WaitForGpu();
	InvalidateCbvSrvUavHeapCache();

	// 同じ HWND に新しいスワップチェーンを作るには、古いスワップチェーンとバッファ参照を全部手放す必要がある。
	for (uint32_t i = 0; i < FrameCount; ++i)
	{
		m_renderTargets[i].Reset();
	}
	if (m_frameLatencyWaitableObject)
	{
		CloseHandle(m_frameLatencyWaitableObject);
		m_frameLatencyWaitableObject = nullptr;
	}
	m_swapChain.Reset();

	auto createPlain = [&]() -> bool
	{
		ComPtr<IDXGISwapChain1> swapChain1;
		if (FAILED(m_factory->CreateSwapChainForHwnd(m_cmdQueue.Get(), m_hWnd, &desc1, nullptr, nullptr, &swapChain1)))
			return false;
		return SUCCEEDED(swapChain1.As(&m_swapChain));
	};

	bool created = false;
	if (enable)
	{
		FfxSwapchain ffxSwapChain = nullptr;
		const FfxErrorCode r = ffxCreateFrameinterpolationSwapchainForHwndDX12(
			m_hWnd, &desc1, nullptr, m_cmdQueue.Get(), m_factory.Get(), ffxSwapChain);
		if (r == FFX_OK && ffxSwapChain)
		{
			// 作成時点で参照カウント1を持って返ってくるので、そのまま所有する。
			m_swapChain.Attach(ffxGetDX12SwapchainPtr(ffxSwapChain));
			created = true;
			m_frameInterpolationSwapChain = true;
			Debug::Logger::Instance().Info("FSR3FG", "Swapchain replaced with FidelityFX frame interpolation swapchain.");
		}
		else
		{
			Debug::Logger::Instance().Error("FSR3FG", "ffxCreateFrameinterpolationSwapchainForHwndDX12 failed (ffx=%d). Falling back to normal swapchain.", (int)r);
		}
	}

	if (!created)
	{
		m_frameInterpolationSwapChain = false;
		if (!createPlain())
		{
			Debug::Logger::Instance().Error("DX12", "Failed to recreate swapchain.");
			m_deviceLost.store(true);
			return false;
		}
	}

	ConfigureSwapChainColorSpace();
	if (!AcquireSwapChainBuffers())
	{
		Debug::Logger::Instance().Error("DX12", "Failed to acquire swapchain buffers after swapchain recreation.");
		m_deviceLost.store(true);
		return false;
	}
	return created == enable;
}




D3D12_CPU_DESCRIPTOR_HANDLE Dx12Device::GetDepthStencilView() const
{
	D3D12_CPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;

	if (!m_dsvHeap) return handle;

	handle = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
	return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE Dx12Device::GetDepthSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;

	if (m_depthSrvIndex == UINT32_MAX)
	{
		return handle;
	}

	return gSrvAllocator.GetGpuHandle(m_depthSrvIndex);
}

void Dx12Device::TransitionDepth(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState)
{
	TransitionResource(cmdList, m_depthStencil.Get(), m_depthState, newState);
}



bool Dx12Device::WaitForGpu(uint32_t timeout_ms)
{
	if (!m_cmdQueue || !m_fence) return true;

	if (!m_fenceEvent)
	{
		m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (!m_fenceEvent) return false;
	}

	const UINT64 fence = m_fenceValue++;
	HRESULT hr = m_cmdQueue->Signal(m_fence.Get(), fence);
	if (FAILED(hr))
		return false;

	if (m_fence->GetCompletedValue() < fence)
	{
		hr = m_fence->SetEventOnCompletion(fence, m_fenceEvent);
		if (FAILED(hr))
			return false;

		DWORD wait = WaitForSingleObject(m_fenceEvent, timeout_ms);
		if (wait == WAIT_OBJECT_0)
			return true;

		return false;
	}

	return true;
}

void Dx12Device::WaitForGpu()
{
	(void)WaitForGpu(INFINITE);
}



ID3D12GraphicsCommandList* Dx12Device::BeginUploadCommands()
{
	std::scoped_lock lock(m_uploadMutex);
	if (!m_device || !m_cmdQueue) return nullptr;

	if (!m_uploadFence)
	{
		if (FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_uploadFence))))
			return nullptr;
		m_uploadFenceValue = 1;
	}
	if (!m_uploadFenceEvent)
	{
		m_uploadFenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (!m_uploadFenceEvent)
			return nullptr;
	}

	const UINT64 completed = m_uploadFence->GetCompletedValue();

	int chosen = -1;
	for (uint32_t i = 0; i < UploadRingSize; ++i)
	{
		const uint32_t idx = (m_uploadCtxCursor + i) % UploadRingSize;
		if (m_uploadCtx[idx].open)
			continue;
		if (m_uploadCtx[idx].inFlightFence == 0 || m_uploadCtx[idx].inFlightFence <= completed)
		{
			chosen = static_cast<int>(idx);
			break;
		}
	}

	if (chosen < 0)
	{
		uint32_t idx = m_uploadCtxCursor % UploadRingSize;
		const UINT64 waitFence = m_uploadCtx[idx].inFlightFence;
		if (waitFence != 0 && completed < waitFence)
		{
			if (FAILED(m_uploadFence->SetEventOnCompletion(waitFence, m_uploadFenceEvent)))
				return nullptr;
			const DWORD waitResult = WaitForSingleObject(m_uploadFenceEvent, 15000);
			if (waitResult != WAIT_OBJECT_0 && m_uploadFence->GetCompletedValue() < waitFence)
			{
				OutputDebugStringA("[Dx12Device] Upload context wait timed out. Upload batch was cancelled instead of freezing.\n");
				return nullptr;
			}
		}
		chosen = static_cast<int>(idx);
	}

	UploadContext& ctx = m_uploadCtx[chosen];
	if (!ctx.alloc)
	{
		if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(ctx.alloc.ReleaseAndGetAddressOf()))))
			return nullptr;
	}
	if (!ctx.list)
	{
		if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ctx.alloc.Get(), nullptr, IID_PPV_ARGS(ctx.list.ReleaseAndGetAddressOf()))))
			return nullptr;
		ctx.list->Close();
	}

	if (FAILED(ctx.alloc->Reset()))
		return nullptr;
	if (FAILED(ctx.list->Reset(ctx.alloc.Get(), nullptr)))
		return nullptr;

	m_boundCbvSrvUavHeap = nullptr;

	ctx.open = true;
	m_openUploadCtx = chosen;
	m_uploadCmdListOpenPtr = ctx.list.Get();

	m_uploadCtxCursor = (static_cast<uint32_t>(chosen) + 1) % UploadRingSize;
	return ctx.list.Get();
}



void Dx12Device::EndUploadCommandsAndWait()
{
	std::scoped_lock lock(m_uploadMutex);
	if (!m_cmdQueue || !m_uploadFence) return;
	if (m_openUploadCtx < 0) return;

	UploadContext& ctx = m_uploadCtx[m_openUploadCtx];
	if (!ctx.open || !ctx.list) return;

	ctx.list->Close();
	ID3D12CommandList* lists[] = { ctx.list.Get() };
	m_cmdQueue->ExecuteCommandLists(1, lists);

	const UINT64 fenceValue = m_uploadFenceValue++;
	if (FAILED(m_cmdQueue->Signal(m_uploadFence.Get(), fenceValue)))
		return;

	if (m_uploadFence->GetCompletedValue() < fenceValue)
	{
		if (!m_uploadFenceEvent)
		{
			m_uploadFenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (!m_uploadFenceEvent) return;
		}
		if (FAILED(m_uploadFence->SetEventOnCompletion(fenceValue, m_uploadFenceEvent)))
			return;
		const DWORD waitResult = WaitForSingleObject(m_uploadFenceEvent, 15000);
		if (waitResult != WAIT_OBJECT_0 && m_uploadFence->GetCompletedValue() < fenceValue)
		{
			OutputDebugStringA("[Dx12Device] Upload fence wait timed out. Continuing with the resource kept in-flight.\n");
		}
	}

	ctx.inFlightFence = fenceValue;
	ctx.open = false;
	m_openUploadCtx = -1;
	m_uploadCmdListOpenPtr = nullptr;
}



UINT64 Dx12Device::EndUploadCommands()
{
	std::scoped_lock lock(m_uploadMutex);
	if (!m_cmdQueue || !m_uploadFence) return 0;
	if (m_openUploadCtx < 0) return 0;

	UploadContext& ctx = m_uploadCtx[m_openUploadCtx];
	if (!ctx.open || !ctx.list) return 0;

	ctx.list->Close();
	ID3D12CommandList* lists[] = { ctx.list.Get() };
	m_cmdQueue->ExecuteCommandLists(1, lists);

	const UINT64 fenceValue = m_uploadFenceValue++;
	if (FAILED(m_cmdQueue->Signal(m_uploadFence.Get(), fenceValue)))
		return 0;

	ctx.inFlightFence = fenceValue;
	ctx.open = false;
	m_openUploadCtx = -1;
	m_uploadCmdListOpenPtr = nullptr;
	return fenceValue;
}


bool Dx12Device::WaitForUploadFence(UINT64 fenceValue, uint32_t timeout_ms)
{
	std::scoped_lock lock(m_uploadMutex);
	if (fenceValue == 0 || !m_uploadFence) return true;

	if (m_uploadFence->GetCompletedValue() >= fenceValue)
	{
		return true;
	}

	if (!m_uploadFenceEvent)
	{
		m_uploadFenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (!m_uploadFenceEvent) return false;
	}

	HRESULT hr = m_uploadFence->SetEventOnCompletion(fenceValue, m_uploadFenceEvent);
	if (FAILED(hr))
	{
		return false;
	}

	const DWORD wait = WaitForSingleObject(m_uploadFenceEvent, timeout_ms);
	return wait == WAIT_OBJECT_0 || m_uploadFence->GetCompletedValue() >= fenceValue;
}


ID3D12GraphicsCommandList* Dx12Device::GetUploadCmdListIfOpen()
{
	return m_uploadCmdListOpenPtr;
}



UINT64 Dx12Device::EndUploadBatch()
{
	std::vector<ComPtr<ID3D12Resource>> tracked;

	{
		std::scoped_lock lock(m_uploadMutex);
		if (m_uploadBatchDepth <= 0)
			return 0;

		--m_uploadBatchDepth;
		if (m_uploadBatchDepth != 0)
			return 0;

		tracked = std::move(m_trackedUploadResources);
		m_trackedUploadResources.clear();
	}

	const UINT64 fenceValue = EndUploadCommands();

	if (fenceValue != 0 && !tracked.empty())
	{
		std::scoped_lock lock(m_uploadMutex);
		PendingUploadResources pending;
		pending.fenceValue = fenceValue;
		pending.resources = std::move(tracked);
		m_pendingUploadResources.emplace_back(std::move(pending));
	}
	return fenceValue;
}



void Dx12Device::GarbageCollectUploadResources()
{
	std::scoped_lock lock(m_uploadMutex);
	if (m_pendingUploadResources.empty() || !m_uploadFence)
		return;

	const UINT64 completed = m_uploadFence->GetCompletedValue();

	m_pendingUploadResources.erase(
		std::remove_if(
			m_pendingUploadResources.begin(),
			m_pendingUploadResources.end(),
			[completed](const PendingUploadResources& p)
			{
				return p.fenceValue != 0 && p.fenceValue <= completed;
			}),
		m_pendingUploadResources.end());
}



void Dx12Device::BeginUploadBatch()
{
	std::scoped_lock lock(m_uploadMutex);
	++m_uploadBatchDepth;
	if (m_uploadBatchDepth != 1)
		return;

	if (!BeginUploadCommands())
	{
		m_uploadBatchDepth = 0;
	}
}



void Dx12Device::EndUploadBatchAndWait()
{
	std::vector<ComPtr<ID3D12Resource>> tracked;
	{
		std::scoped_lock lock(m_uploadMutex);
		if (m_uploadBatchDepth <= 0)
			return;

		--m_uploadBatchDepth;
		if (m_uploadBatchDepth != 0)
			return;

		tracked = std::move(m_trackedUploadResources);
		m_trackedUploadResources.clear();
	}

	const UINT64 fenceValue = EndUploadCommands();
	if (fenceValue == 0 || WaitForUploadFence(fenceValue, 15000))
	{
		return;
	}

	// 無期限停止は避けるが、未完了Upload Resourceを解放するとGPU参照が壊れる。
	// Fence完了後にGarbageCollectUploadResources()が安全に破棄できるよう保持する。
	if (!tracked.empty())
	{
		std::scoped_lock lock(m_uploadMutex);
		PendingUploadResources pending;
		pending.fenceValue = fenceValue;
		pending.resources = std::move(tracked);
		m_pendingUploadResources.emplace_back(std::move(pending));
	}
	OutputDebugStringA("[Dx12Device] Upload batch wait timed out. Scene loading continued without an infinite wait.\n");
}



void Dx12Device::TrackUploadResource(ComPtr<ID3D12Resource> res)
{
	std::scoped_lock lock(m_uploadMutex);
	if (!res)
		return;

	if (m_openUploadCtx >= 0)
		m_trackedUploadResources.emplace_back(std::move(res));
}



void Dx12Device::WaitForFenceValue(UINT64 value)
{
	if (!m_fence || value == 0) return;
	if (m_fence->GetCompletedValue() >= value) return;
	if (!m_fenceEvent)
	{
		m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (!m_fenceEvent) return;
	}
	if (FAILED(m_fence->SetEventOnCompletion(value, m_fenceEvent))) return;
	while (m_fence->GetCompletedValue() < value)
	{
		const DWORD r = WaitForSingleObject(m_fenceEvent, 100);
		if (r == WAIT_OBJECT_0) break;
		if (r == WAIT_TIMEOUT)
		{
			if (m_device && FAILED(m_device->GetDeviceRemovedReason()))
			{
				Debug::Logger::Instance().Error("DX12", "GPU hang/device removed while waiting for previous frame fence (removedReason=0x%08X)",
					(unsigned)m_device->GetDeviceRemovedReason());
				break;
			}
			continue;
		}
		break;
	}
}

void Dx12Device::WaitForFrame(UINT frameIndex)
{
	if (!m_fence) return;

	if (!m_fenceEvent)
	{
		m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (!m_fenceEvent) return;
	}

	const UINT64 fenceToWait = m_frameFenceValue[frameIndex];
	if (fenceToWait == 0) return;

	if (m_fence->GetCompletedValue() >= fenceToWait) return;

	if (FAILED(m_fence->SetEventOnCompletion(fenceToWait, m_fenceEvent)))
		return;

	while (m_fence->GetCompletedValue() < fenceToWait)
	{
		DWORD r = WaitForSingleObject(m_fenceEvent, 100);

		if (r == WAIT_OBJECT_0)
		{
			break;
		}
		else if (r == WAIT_TIMEOUT)
		{
			if (m_device)
			{
				HRESULT removed = m_device->GetDeviceRemovedReason();
				if (FAILED(removed))
				{
					Debug::Logger::Instance().Error(
						"DX12",
						"GPU hang/device removed while waiting for frame fence (removedReason=0x%08X)",
						(unsigned)removed);
					break;
				}
			}
			continue;
		}
		else
		{
			const DWORD err = GetLastError();
			Debug::Logger::Instance().Error("DX12", "WaitForFrame failed (err=%lu)", (unsigned long)err);
			break;
		}
	}
}


Dx12Device& Dx12Device::Instance()
{
	static Dx12Device* inst = new Dx12Device();
	return *inst;
}

// デバイス削除の原因（DRED のパンくずとページフォールト）をログへ出す。1回だけ。
void Dx12Device::DumpDredOnce()
{
	if (!m_dredEnabled || m_dredDumped || !m_device) return;
	m_dredDumped = true;

	ComPtr<ID3D12DeviceRemovedExtendedData1> dred;
	if (FAILED(m_device->QueryInterface(IID_PPV_ARGS(&dred))))
	{
		Debug::Logger::Instance().Error("DRED", "DRED interface is not available.");
		return;
	}

	auto narrow = [](const wchar_t* w) -> std::string
	{
		if (!w) return std::string("(null)");
		std::string out;
		for (; *w; ++w) out.push_back(*w < 128 ? static_cast<char>(*w) : '?');
		return out;
	};

	D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 crumbs{};
	if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput1(&crumbs)))
	{
		int listIndex = 0;
		for (const D3D12_AUTO_BREADCRUMB_NODE1* node = crumbs.pHeadAutoBreadcrumbNode; node && listIndex < 16; node = node->pNext, ++listIndex)
		{
			const UINT count = node->BreadcrumbCount;
			const UINT done = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;
			if (done >= count) continue; // 最後まで終わっているコマンドリストは関係ない
			Debug::Logger::Instance().Error("DRED", "Unfinished command list '%s' on queue '%s': completed %u / %u ops",
				narrow(node->pCommandListDebugNameW).c_str(), narrow(node->pCommandQueueDebugNameW).c_str(), done, count);
			// 止まった位置より前で最後に付いた名前（どの描画区間か）。
			{
				std::string section = "(no marker)";
				UINT best = 0;
				for (UINT c = 0; c < node->BreadcrumbContextsCount; ++c)
				{
					const UINT idx = node->pBreadcrumbContexts[c].BreadcrumbIndex;
					if (idx <= done && idx >= best) { best = idx; section = narrow(node->pBreadcrumbContexts[c].pContextString); }
				}
				Debug::Logger::Instance().Error("DRED", "  stalled in section: %s (marker at op %u)", section.c_str(), best);
			}
			// 止まった所までの操作の並び（0=Marker 3=Draw 6=Dispatch 15=Barrier など）。
			{
				std::string seq;
				for (UINT i = 0; i < (std::min)(count, done + 2); ++i)
				{
					seq += std::to_string(static_cast<int>(node->pCommandHistory[i]));
					seq += (i == done) ? "* " : " ";
					if (seq.size() > 900) { Debug::Logger::Instance().Error("DRED", "  seq: %s", seq.c_str()); seq.clear(); }
				}
				if (!seq.empty()) Debug::Logger::Instance().Error("DRED", "  seq: %s", seq.c_str());
				Debug::Logger::Instance().Error("DRED", "  contexts=%u", node->BreadcrumbContextsCount);
			}
			// 止まった位置の前後と、そこに付いている文脈（イベント名）を出す。
			const UINT from = done > 6 ? done - 6 : 0;
			const UINT to = (std::min)(count, done + 4);
			for (UINT i = from; i < to; ++i)
			{
				const char* ctx = "";
				std::string ctxText;
				for (UINT c = 0; c < node->BreadcrumbContextsCount; ++c)
				{
					if (node->pBreadcrumbContexts[c].BreadcrumbIndex == i)
					{
						ctxText = narrow(node->pBreadcrumbContexts[c].pContextString);
						ctx = ctxText.c_str();
					}
				}
				Debug::Logger::Instance().Error("DRED", "  %s op[%u] = %d %s", i == done ? ">>" : "  ", i,
					static_cast<int>(node->pCommandHistory[i]), ctx);
			}
		}
	}

	D3D12_DRED_PAGE_FAULT_OUTPUT1 fault{};
	if (SUCCEEDED(dred->GetPageFaultAllocationOutput1(&fault)) && fault.PageFaultVA != 0)
	{
		Debug::Logger::Instance().Error("DRED", "Page fault at GPU VA 0x%llX", static_cast<unsigned long long>(fault.PageFaultVA));
		int n = 0;
		for (const D3D12_DRED_ALLOCATION_NODE1* a = fault.pHeadRecentFreedAllocationNode; a && n < 10; a = a->pNext, ++n)
			Debug::Logger::Instance().Error("DRED", "  recently freed: '%s' type=%d", narrow(a->ObjectNameW).c_str(), static_cast<int>(a->AllocationType));
		n = 0;
		for (const D3D12_DRED_ALLOCATION_NODE1* a = fault.pHeadExistingAllocationNode; a && n < 10; a = a->pNext, ++n)
			Debug::Logger::Instance().Error("DRED", "  existing: '%s' type=%d", narrow(a->ObjectNameW).c_str(), static_cast<int>(a->AllocationType));
	}
}
