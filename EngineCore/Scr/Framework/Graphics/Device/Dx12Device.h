#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <windows.h>
#include <wrl.h>
#include <cstdint>
#include <vector>
#include <deque>
#include <memory>
#include <mutex>
#include <atomic>
#include <string>
#include <d3d12.h>
#include <dxgi1_6.h>
#include "Framework/Debug/GpuProfiler.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

class ENGINECORE_API Dx12Device
{
public:
	bool Init(HWND hWnd, uint32_t width, uint32_t height);
	bool Resize(uint32_t width, uint32_t height);
	void BeginFrame(const float clearColor[4], bool clearBackBuffer = true);
	void EndFrame();
	void Term();

	// FSR3 Frame Generation 用に、スワップチェーンを FidelityFX の
	// Frame Interpolation SwapChain（補間フレームの提示とペーシングを担う代理スワップチェーン）へ
	// 差し替える / 通常のスワップチェーンへ戻す。
	// バックバッファを作り直すので、BeginFrame～EndFrame の外（コマンドリストが閉じている間）でだけ呼ぶこと。
	bool SetFrameInterpolationSwapChainEnabled(bool enable);
	bool IsFrameInterpolationSwapChainEnabled() const { return m_frameInterpolationSwapChain; }
	IDXGISwapChain4* GetSwapChain() const { return m_swapChain.Get(); }

	// 現在のバックバッファの状態遷移。HUDless コピーなど、バックバッファを直接読む処理用。
	void TransitionCurrentBackBuffer(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState);

	ID3D12Device* GetDevice() { return m_device.Get(); }
	ID3D12GraphicsCommandList* GetCmdList() { return m_cmdList.Get(); }
	ID3D12CommandQueue* GetCommandQueue() { return m_cmdQueue.Get(); } // 互換用。
	UINT GetFrameIndex() const { return m_frameIndex; }
	// true の間は、BeginFrame で前のフレームの GPU 完了を待つ（CPU を1フレームより先行させない）。
	void SetWaitPreviousFrame(bool wait) { m_waitPreviousFrame = wait; }
	// SetWaitPreviousFrame(true) の時の待ち方。
	//   false: 直前に投入したフレームの完了まで待つ（CPU の描画記録と GPU 描画が並行しない）。
	//   true : 2つ前のフレームの完了まで待つ（GPU が前フレームを描いている間に CPU が次を記録できる）。
	//          GPU に積まれるのは最大で「描画中1 + 記録中1」なので、何フレームも積み上がることはない。
	void SetAllowOneFrameGpuOverlap(bool allow) { m_allowOneFrameGpuOverlap = allow; }
	static constexpr uint32_t GetFrameCount() { return FrameCount; }

	void SetMaximumFrameLatency(UINT maxLatency);
	UINT GetMaximumFrameLatency() const { return m_maxFrameLatency; }

	void SetVSyncEnabled(bool enabled) { m_vsyncEnabled = enabled; }
	bool IsVSyncEnabled() const { return m_vsyncEnabled; }

	// DXGI frame latency waitable object を BeginFrame で待つかどうか。
	// Fixed FPS / VSync では別の待機を主役にするため無効化できる。
	void SetFrameLatencyWaitEnabled(bool enabled);
	bool IsFrameLatencyWaitEnabled() const { return m_frameLatencyWaitEnabled; }
	bool IsAllowTearingSupported() const { return m_allowTearing; }
	bool IsHighPriorityCommandQueueEnabled() const { return m_highPriorityCommandQueue; }
	bool IsDebugLayerEnabled() const { return m_debugLayerEnabled; }

	void SetHDR10OutputRequested(bool enable) { m_hdr10Requested = enable; }
	bool IsHDR10OutputRequested() const { return m_hdr10Requested; }
	bool IsHDR10OutputEnabled() const { return m_hdr10Enabled; }
	bool IsHDR10DisplayDetected() const { return m_hdr10DisplayDetected; }
	DXGI_FORMAT GetBackBufferFormat() const { return m_backBufferFormat; }
	DXGI_COLOR_SPACE_TYPE GetBackBufferColorSpace() const { return m_backBufferColorSpace; }
	float GetHDR10SDRWhiteNits() const { return m_hdr10SDRWhiteNits; }
	float GetHDR10PeakNits() const { return m_hdr10PeakNits; }


	struct CpuWaitStats
	{
		double dxgiFrameLatencyWaitMs = 0.0;
		double fenceWaitMs = 0.0;
		double presentMs = 0.0;
	};

	GpuProfiler& GetGpuProfiler() { return m_gpuProfiler; }
	const GpuProfiler& GetGpuProfiler() const { return m_gpuProfiler; }
	const CpuWaitStats& GetLastCpuWaitStats() const { return m_lastCpuWaitStats; }

	void BindCbvSrvUavHeap(ID3D12GraphicsCommandList* cmd, ID3D12DescriptorHeap* heap);

	void InvalidateCbvSrvUavHeapCache() { std::lock_guard<std::mutex> lock(m_heapCacheMutex); m_boundCbvSrvUavHeap = nullptr; }

	// 互換用。
	uint32_t GetWidth()  const { return m_width; }
	uint32_t GetHeight() const { return m_height; }
	float GetAspectRatio() const
	{
		return (m_height != 0) ? static_cast<float>(m_width) / m_height : 1.0f;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentBackBufferRTV() const;
	ID3D12Resource* GetCurrentBackBufferResource() const;
	D3D12_CPU_DESCRIPTOR_HANDLE GetDepthStencilView() const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetDepthSrvGpuHandle() const;
	ID3D12Resource* GetDepthResource() const { return m_depthStencil.Get(); }
	void TransitionDepth(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState);

	void WaitForGpu();
	bool WaitForGpu(uint32_t timeout_ms);
	bool IsDeviceLost() const { return m_deviceLost.load(); }

	UINT64 GetCompletedFenceValue() const { return m_fence ? m_fence->GetCompletedValue() : 0; }
	UINT64 GetLastSignaledFenceValue() const { return (m_fenceValue > 0) ? (m_fenceValue - 1) : 0; }
	UINT64 GetNextFenceValue() const { return m_fenceValue; }

	ID3D12GraphicsCommandList* BeginUploadCommands();
	void EndUploadCommandsAndWait();
	UINT64 EndUploadCommands();
	UINT64 GetCompletedUploadFenceValue() const { return m_uploadFence ? m_uploadFence->GetCompletedValue() : 0; }
	UINT64 GetLastSignaledUploadFenceValue() const { return (m_uploadFenceValue > 0) ? (m_uploadFenceValue - 1) : 0; }
	bool WaitForUploadFence(UINT64 fenceValue, uint32_t timeout_ms);

	void BeginUploadBatch();
	void EndUploadBatchAndWait();
	UINT64 EndUploadBatch();
	void GarbageCollectUploadResources();
	bool IsUploadBatchActive() const { return m_uploadBatchDepth > 0; }
	bool IsFrameCommandListOpen() const { return m_frameCommandListOpen.load(); }
	ID3D12GraphicsCommandList* GetUploadCmdListIfOpen();
	void TrackUploadResource(Microsoft::WRL::ComPtr<ID3D12Resource> res);

	// Entity削除中にGPU/大容量CPU資源をその場で破棄すると、Debug DX12や
	// アロケータ解放がEditor UIを止めることがある。使用中Fenceを越えた後に
	// 少数ずつ解放する、エンジン共通のフレーム遅延解放キュー。
	void DeferSharedRelease(std::shared_ptr<void> resource, uint32_t minFrames = 4);
	void DeferCpuByteBuffer(std::vector<std::uint8_t>&& bytes, uint32_t minFrames = 1);

	static Dx12Device& Instance();

	// ---- 画面の撮影（ステージ選択の水晶 / 開始演出に使うステージ画像の自動撮影用） ----
	// 次の EndFrame で、Present 直前のバックバッファ（UI込みの最終画像）を PNG に保存する。
	void RequestBackBufferCapture(const std::wstring& pngPath);
	bool HasPendingBackBufferCapture() const { return m_capturePending; }
	// 保存を試みた回数と、そのうち成功した回数。撮影側が「撮れたか」を確認するために使う。
	uint32_t GetBackBufferCaptureAttemptCount() const { return m_captureAttemptCount; }
	uint32_t GetBackBufferCaptureSuccessCount() const { return m_captureSuccessCount; }
	// true の間は 2D UI（Sprite2D）と ImGui を描かない。撮影した絵に UI が写らないようにする。
	void SetCaptureHideUi(bool hide) { m_captureHideUi = hide; }
	bool IsCaptureHideUi() const { return m_captureHideUi; }

private:
	void SavePendingBackBufferCapture();

	std::wstring m_capturePath;
	bool m_capturePending = false;
	bool m_captureHideUi = false;
	uint32_t m_captureAttemptCount = 0;
	uint32_t m_captureSuccessCount = 0;

	static const uint32_t FrameCount = 4;
	bool m_waitPreviousFrame = false;
	bool m_allowOneFrameGpuOverlap = false;
	UINT64 m_lastFrameFence = 0;      // 直前のフレームの EndFrame で Signal したフェンス値。
	UINT64 m_olderFrameFence = 0;     // その1つ前のフレームのフェンス値。
	void WaitForFenceValue(UINT64 value);
	bool m_dredEnabled = false;
	bool m_dredDumped = false;
	void DumpDredOnce();
	static const uint32_t UploadRingSize = 4;


	// {
	Microsoft::WRL::ComPtr<IDXGIFactory6>             m_factory;
	Microsoft::WRL::ComPtr<ID3D12Device>              m_device;
	Microsoft::WRL::ComPtr<ID3D12CommandQueue>        m_cmdQueue;
	Microsoft::WRL::ComPtr<IDXGISwapChain4>           m_swapChain;
	HWND                                             m_hWnd = nullptr;
	// true の間、m_swapChain は FidelityFX の FrameInterpolationSwapChainDX12（代理）を指す。
	bool                                             m_frameInterpolationSwapChain = false;

	// その結果、アプリが固まったように見える。
	bool                                             m_isOccluded = false;



	std::atomic_bool                                m_deviceLost{ false }; // GPU / デバイスハング検出時に true にする。
	std::atomic_bool                                m_frameCommandListOpen{ false }; // BeginFrame～EndFrameのメイン描画記録中。
	// フレーム待機用オブジェクト。入力遅延とフレームペーシングを改善する。
	HANDLE                                           m_frameLatencyWaitableObject = nullptr;

	// スワップチェーンがキューに積める最大フレーム数。
	UINT                                             m_maxFrameLatency = 2;
	bool                                            m_allowTearing = false;
	bool                                            m_highPriorityCommandQueue = false;
	bool                                            m_debugLayerEnabled = false;
	// BeginFrameでDXGI frame latency waitable objectを待つか。
	// フレームリミッターやVSyncと同時に強く待たせるとCPU/GPUが空いていてもFPSが伸びにくくなる。
	bool                                            m_frameLatencyWaitEnabled = true;
	// 60fps固定はFrameLimiterで行うため、Presentは通常syncInterval=0で二重待機を避ける。
	bool                                            m_vsyncEnabled = false;

	// スワップチェーンの出力形式。通常のSDRでは R8G8B8A8_UNORM を使う。
	// HDR10要求かつ対応環境の場合だけ R10G10B10A2_UNORM + PQ/Rec.2020 を使う。
	DXGI_FORMAT                                     m_backBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	DXGI_COLOR_SPACE_TYPE                           m_backBufferColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
	bool                                            m_hdr10Requested = true;
	bool                                            m_hdr10DisplayDetected = false;
	bool                                            m_hdr10Enabled = false;
	float                                           m_hdr10SDRWhiteNits = 200.0f;
	float                                           m_hdr10PeakNits = 1000.0f;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_rtvHeap;
	UINT                                              m_rtvDescriptorSize = 0;
	Microsoft::WRL::ComPtr<ID3D12Resource>            m_renderTargets[FrameCount];
	// 正しいバリアを張るため、スワップチェーンのバックバッファ状態を追跡する。フレーム生成でも使う。
	D3D12_RESOURCE_STATES                            m_backBufferState[FrameCount] = {};


	// DSV用リソース。
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_dsvHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource>            m_depthStencil;
	// 深度SRV（R32_FLOAT）。グローバルなシェーダー可視SRVヒープから確保する。
	UINT                                             m_depthSrvIndex = UINT32_MAX;
	D3D12_RESOURCE_STATES                            m_depthState = D3D12_RESOURCE_STATE_COMMON;

	// コマンドリスト。
	Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    m_cmdAlloc[FrameCount];
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_cmdList;

	UINT                                              m_frameIndex = 0;

	// コマンドリスト用のキャッシュ状態。毎フレームリセットする。
	ID3D12DescriptorHeap* m_boundCbvSrvUavHeap = nullptr;

	// GPUタイムスタンププロファイラ。
	GpuProfiler m_gpuProfiler;

	CpuWaitStats m_currentCpuWaitStats{};
	CpuWaitStats m_lastCpuWaitStats{};

	// フェンス。
	Microsoft::WRL::ComPtr<ID3D12Fence>               m_fence;
	UINT64                                            m_fenceValue = 1;              // 0は未使用。
	UINT64                                            m_frameFenceValue[FrameCount] = {}; // 各フレームのフェンス値。
	HANDLE                                            m_fenceEvent = nullptr;

	mutable std::recursive_mutex m_uploadMutex;
	mutable std::mutex m_heapCacheMutex;

	struct UploadContext
	{
		Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    alloc;
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
		UINT64 inFlightFence = 0;
		bool open = false;
	};
	UploadContext                                     m_uploadCtx[UploadRingSize];
	uint32_t                                          m_uploadCtxCursor = 0;
	int                                               m_openUploadCtx = -1;
	ID3D12GraphicsCommandList* m_uploadCmdListOpenPtr = nullptr;
	Microsoft::WRL::ComPtr<ID3D12Fence>               m_uploadFence;
	UINT64                                            m_uploadFenceValue = 1;
	HANDLE                                            m_uploadFenceEvent = nullptr;
	int                                               m_uploadBatchDepth = 0;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_trackedUploadResources;
	struct PendingUploadResources
	{
		UINT64 fenceValue = 0;
		std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> resources;
	};
	std::vector<PendingUploadResources> m_pendingUploadResources;

	struct DeferredSharedRelease
	{
		std::shared_ptr<void> resource;
		UINT64 fenceValue = 0;
		std::uint64_t readyFrameSerial = 0;
	};
	struct DeferredCpuByteBuffer
	{
		std::vector<std::uint8_t> bytes;
		std::uint64_t readyFrameSerial = 0;
	};
	std::deque<DeferredSharedRelease> m_deferredSharedReleases;
	std::deque<DeferredCpuByteBuffer> m_deferredCpuByteBuffers;
	std::mutex m_deferredReleaseMutex;
	std::uint64_t m_frameSerial = 0;

	void CollectDeferredReleases();
	void WaitForFrame(UINT frameIndex);

	// スワップチェーン作成直後の共通設定（HDR10 色空間、フレーム待機オブジェクト、バックバッファ取得）。
	void ConfigureSwapChainColorSpace();
	bool AcquireSwapChainBuffers();

	// Init の段階。RTV / 深度バッファは Resize でも作り直す。
	// D3D12 debug layer と DRED を (環境変数で指定された時だけ) 有効にし、DXGI ファクトリのフラグを返す。
	UINT EnableDebugLayers();
	bool CreateDeviceOnPreferredAdapter();
#if defined(_DEBUG)
	void ConfigureDebugInfoQueue();
#endif
	bool CreateDirectCommandQueue();
	bool CreateSwapChain(HWND hWnd, uint32_t width, uint32_t height);
	bool EnsureRtvHeap();
	bool CreateBackBufferRtvs();
	bool CreateDepthBuffer(uint32_t width, uint32_t height);
	bool CreateFrameCommandObjects();

	// 互換用。
	uint32_t m_width = 0;
	uint32_t m_height = 0;


public:
	ID3D12Device* GetDevice() const
	{
		return m_device.Get();
	}

	// オフセット付きコマンドリスト管理。
	ID3D12CommandQueue* GetCommandQueue() const
	{
		return m_cmdQueue.Get();
	}


};
