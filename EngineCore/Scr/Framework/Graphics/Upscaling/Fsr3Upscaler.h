#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include <cstdint>
#include <string>
#include <vector>
#include <wrl.h>
#include <d3d12.h>

// FidelityFX FSR3 のヘッダーは ./MyLibrary 配下に置く想定。
#include "FidelityFX/host/ffx_fsr3upscaler.h"
#include "FidelityFX/host/backends/dx12/ffx_dx12.h"

class ENGINECORE_API Fsr3Upscaler
{
public:
	bool Init(ID3D12Device* device, uint32_t displayW, uint32_t displayH);
	void Term();

	// デバッグ / UI用。
	bool IsReady() const { return (m_device != nullptr) && m_sharedCreated; }
	uint32_t GetDisplayWidth() const { return m_displayW; }
	uint32_t GetDisplayHeight() const { return m_displayH; }

	// 呼び出しに失敗した場合、理由をここへ保持する。
	const char* GetLastError() const { return m_lastError.c_str(); }

	// FidelityFX Frame Interpolation / Frame Generation で必要になる共有リソース。
	// これらはアップスケーラDispatchで生成される。
	ID3D12Resource* GetDilatedDepth() const { return m_dilatedDepth.Get(); }
	ID3D12Resource* GetDilatedMotionVectors() const { return m_dilatedMotionVectors.Get(); }
	ID3D12Resource* GetReconstructedPrevNearestDepth() const { return m_reconstructedPrevNearestDepth.Get(); }

	const FfxResourceDescription& GetDilatedDepthDesc() const { return m_dilatedDepthDesc; }
	const FfxResourceDescription& GetDilatedMotionVectorsDesc() const { return m_dilatedMotionVectorsDesc; }
	const FfxResourceDescription& GetReconstructedPrevNearestDepthDesc() const { return m_reconstructedPrevNearestDepthDesc; }

	// cpp側の補助関数から使えるようpublicにしている補助関数。
	static DXGI_FORMAT SurfaceFormatToDxgi(FfxSurfaceFormat fmt);
	static D3D12_RESOURCE_STATES ToD3D12State(FfxResourceStates state);

	bool Dispatch(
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
		float preExposure = 1.0f,
		bool enableSharpening = true,
		float sharpness = 0.25f,
		float jitterOffsetX = 0.0f,
		float jitterOffsetY = 0.0f,
		// 任意。GenerateReactiveMask の出力（NON_PIXEL_SHADER_RESOURCE 状態で渡す）。
		ID3D12Resource* reactiveMask = nullptr
	);

	// 不透明だけのカラーと、半透明/エフェクト込みのカラーの差から reactive マスクを作る。
	// 両カラーは NON_PIXEL_SHADER_RESOURCE、outReactive（R8_UNORM, UAV 可）は UNORDERED_ACCESS 状態で渡す。
	bool GenerateReactiveMask(
		ID3D12GraphicsCommandList* cmd,
		ID3D12Resource* colorOpaqueOnly,
		ID3D12Resource* colorPreUpscale,
		ID3D12Resource* outReactive,
		uint32_t renderW,
		uint32_t renderH);

private:
	bool CreateContext();
	bool CreateSharedResources();

	void SetError(const char* msg);
	void ClearError();

	static FfxResourceDescription MakeDescFromD3D12(ID3D12Resource* res, DXGI_FORMAT overrideFormat = DXGI_FORMAT_UNKNOWN);

private:
	ID3D12Device* m_device = nullptr;

	uint32_t m_displayW = 0;
	uint32_t m_displayH = 0;

	// FidelityFXバックエンドとコンテキスト。
	FfxFsr3UpscalerContext m_context{};
	FfxInterface           m_interface{};
	std::vector<uint8_t>   m_scratch;

	bool m_sharedCreated = false;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_dilatedDepth;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_dilatedMotionVectors;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_reconstructedPrevNearestDepth;

	// FidelityFX内部リソースの実際のD3D12リソース状態を追跡する。
	// 注意: D3D12の遷移バリアでは StateBefore が正確に一致している必要がある。
	D3D12_RESOURCE_STATES m_dilatedDepthState = D3D12_RESOURCE_STATE_COMMON;
	D3D12_RESOURCE_STATES m_dilatedMotionVectorsState = D3D12_RESOURCE_STATE_COMMON;
	D3D12_RESOURCE_STATES m_reconstructedPrevNearestDepthState = D3D12_RESOURCE_STATE_COMMON;

	FfxResourceDescription m_dilatedDepthDesc{};
	FfxResourceDescription m_dilatedMotionVectorsDesc{};
	FfxResourceDescription m_reconstructedPrevNearestDepthDesc{};

	std::string m_lastError;
	FfxErrorCode m_lastFfx = FFX_OK;
};
