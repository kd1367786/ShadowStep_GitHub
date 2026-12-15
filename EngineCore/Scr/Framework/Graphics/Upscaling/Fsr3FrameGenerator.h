#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <string>
#include <vector>

#include <wrl.h>
#include <d3d12.h>
#include <dxgi1_6.h>

// FidelityFX のヘッダーは ./MyLibrary 配下に置く想定。
#include "FidelityFX/host/ffx_frameinterpolation.h"
#include "FidelityFX/host/ffx_opticalflow.h"
#include "FidelityFX/host/backends/dx12/ffx_dx12.h"

// FSR3 Frame Generation（Frame Interpolation + Optical Flow）。
//
// 流れ:
//   1. Dx12Device のスワップチェーンを FidelityFX の Frame Interpolation SwapChain に差し替えておく。
//   2. 毎フレーム、Upscaler の Dispatch 後に SetFrameInputs() で dilated depth / MV などを渡す。
//   3. Present 前に ConfigureSwapChain() で「このフレームで補間するか」を SwapChain へ伝える。
//   4. Present 内で SwapChain がコールバックを呼び、そこで Optical Flow と Frame Interpolation を
//      SwapChain 側のコマンドリストへ記録する。補間フレームの提示とペーシングは SwapChain が行う。
//
// Fsr3Upscaler と同じく、Application 側（Project1）から使うため DLL エクスポートする。
class ENGINECORE_API Fsr3FrameGenerator
{
public:
	// 1 フレーム分の補間入力。Upscaler が書き出した共有リソースとカメラ情報。
	struct FrameInputs
	{
		ID3D12Resource*        dilatedDepth = nullptr;
		FfxResourceDescription dilatedDepthDesc{};
		ID3D12Resource*        dilatedMotionVectors = nullptr;
		FfxResourceDescription dilatedMotionVectorsDesc{};
		ID3D12Resource*        reconstructedPrevNearestDepth = nullptr;
		FfxResourceDescription reconstructedPrevNearestDepthDesc{};

		// UI を含まない表示用カラー（バックバッファと同じ形式・サイズ）。省略可。
		// NON_PIXEL_SHADER_RESOURCE 状態で渡すこと。
		// 指定するとバックバッファとの差分から UI を抽出し、UI を補間せずに上へ重ねてくれる。
		ID3D12Resource*        hudlessColor = nullptr;

		uint32_t renderW = 0;
		uint32_t renderH = 0;
		float    dtSeconds = 0.0f;
		bool     reset = false;
		float    cameraNear = 0.1f;
		float    cameraFar = 1000.0f;
		float    cameraFovYRadians = 1.0471975f;
		float    viewSpaceToMetersFactor = 1.0f;

		// バックバッファに入っている値の伝達関数。SDR なら SRGB、HDR10 なら PQ。
		FfxBackbufferTransferFunction transferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
		float minLuminance = 0.0f;
		float maxLuminance = 1.0f;
	};

	bool Init(ID3D12Device* device, uint32_t displayW, uint32_t displayH, DXGI_FORMAT backbufferFormat);
	// SwapChain に登録したコールバックを外してから破棄する。SwapChain の差し替え前に必ず呼ぶこと。
	void Term();

	bool IsReady() const { return m_device != nullptr && m_created; }
	const char* GetLastError() const { return m_lastError.c_str(); }

	void SetFrameInputs(const FrameInputs& inputs);

	// Present 直前に毎フレーム呼ぶ。generate=false または入力未設定なら補間しない。
	// debugFlags は FfxFrameInterpolationDispatchFlags（ティアライン / デバッグビュー）。
	// onlyPresentInterpolated=true で補間フレームだけを表示する（検証用）。
	// 戻り値: このフレームで補間を要求したか。
	bool ConfigureSwapChain(IDXGISwapChain4* swapChain, bool generate, uint32_t debugFlags, bool onlyPresentInterpolated);

	bool IsGenerating() const { return m_configured.generate; }
	uint64_t GetDispatchCount() const { return m_dispatchCount; }

private:
	bool CreateInterface();
	bool CreateOpticalFlow();
	bool CreateFrameInterpolation();
	bool CreateOpticalFlowSharedResources();

	static FfxErrorCode FrameGenerationCallback(const FfxFrameGenerationDispatchDescription* desc);
	FfxErrorCode DispatchFromSwapChain(const FfxFrameGenerationDispatchDescription& desc);

	void SetError(const char* msg, FfxErrorCode code = FFX_OK);
	void ClearError();

private:
	ID3D12Device* m_device = nullptr;
	uint32_t m_displayW = 0;
	uint32_t m_displayH = 0;
	DXGI_FORMAT m_backbufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

	bool m_created = false;

	FfxInterface         m_interface{};
	std::vector<uint8_t> m_scratch;

	FfxOpticalflowContext          m_opticalflowCtx{};
	FfxFrameInterpolationContext   m_frameInterpCtx{};

	// Optical Flow の出力。常に UNORDERED_ACCESS 状態で保持し、FFX 側に遷移を任せる。
	Microsoft::WRL::ComPtr<ID3D12Resource> m_opticalFlowVector;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_opticalFlowSCD;
	FfxResourceDescription                 m_opticalFlowVectorDesc{};
	FfxResourceDescription                 m_opticalFlowSCDDesc{};

	FrameInputs m_inputs{};
	bool        m_inputsValid = false;
	bool        m_pendingReset = true;

	// SwapChain に最後に設定した内容。変化したときだけ設定し直す。
	struct ConfiguredState
	{
		IDXGISwapChain4* swapChain = nullptr; // 参照は持たない（持つと SwapChain を作り直せなくなる）。
		bool     generate = false;
		uint32_t debugFlags = 0;
		bool     onlyPresentInterpolated = false;
	};
	ConfiguredState m_configured{};
	uint32_t        m_dispatchFlags = 0;

	uint64_t m_dispatchCount = 0;

	std::string m_lastError;
	FfxErrorCode m_lastFfx = FFX_OK;
};
