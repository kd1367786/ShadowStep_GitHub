#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include <cstdint>

namespace RuntimeDisplaySettings
{
	enum class FramePacingMode : int
	{
		Unlimited = 0,
		Fixed30 = 1,
		Fixed60 = 2,
		Fixed120 = 3,
		Fixed144 = 4,
		VSync = 5,
		LowLatency = 6,
	};

	enum class DxgiLatencyPreset : int
	{
		LowLatency = 0,
		Balanced = 1,
		Performance = 2,
	};

	struct WindowSizeRequest
	{
		uint32_t width = 1280;
		uint32_t height = 720;
		bool fullScreen = false;
	};

	struct FramePacingRequest
	{
		FramePacingMode mode = FramePacingMode::Fixed60;
		DxgiLatencyPreset latencyPreset = DxgiLatencyPreset::Balanced;
	};

	ENGINECORE_API void RequestWindowSize(uint32_t width, uint32_t height, bool fullScreen) noexcept;
	ENGINECORE_API bool ConsumeWindowSizeRequest(WindowSizeRequest& outRequest) noexcept;

	ENGINECORE_API void RequestFramePacing(FramePacingMode mode, DxgiLatencyPreset latencyPreset) noexcept;
	ENGINECORE_API bool ConsumeFramePacingRequest(FramePacingRequest& outRequest) noexcept;

	// ESCキーでアプリケーションを終了する既定動作。
	// NodeGraphから一時的に無効化したい設定画面・キーコンフィグ画面向け。
	ENGINECORE_API void SetEscExitEnabled(bool enabled) noexcept;
	ENGINECORE_API bool IsEscExitEnabled() noexcept;

	// NodeGraphやUIからアプリケーション終了を安全なフレーム境界へ予約する。
	// 実際の終了処理はApplicationメインループ側でConsumeして行う。
	ENGINECORE_API void RequestApplicationExit() noexcept;
	ENGINECORE_API bool ConsumeApplicationExitRequest() noexcept;

	// フレーム生成（FSR3 Frame Interpolation）が今のフレームで動いたか。Application が毎フレーム書き、
	// FPS 表示が「画面に出ている枚数（生成したフレームを含む）」を出すのに使う。
	ENGINECORE_API void SetFrameGenerationActive(bool active) noexcept;
	ENGINECORE_API bool IsFrameGenerationActive() noexcept;

	// テンポラル履歴（FSR3 アップスケーラ / フレーム生成 / TAA / SSGI / GTAO）を次の描画で捨てる要求。
	// 同じカメラのまま視点が瞬間移動する時（周回カメラのワープ、スキップなど）に呼ぶ。
	// カメラ切替と違って FrameRenderer からは見分けられないので、動かした側が明示的に伝える。
	ENGINECORE_API void RequestTemporalHistoryReset() noexcept;
	ENGINECORE_API bool ConsumeTemporalHistoryResetRequest() noexcept;


	ENGINECORE_API const char* FramePacingModeLabel(FramePacingMode mode) noexcept;
	ENGINECORE_API const char* DxgiLatencyPresetLabel(DxgiLatencyPreset preset) noexcept;
}
