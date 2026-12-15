#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Renderer/RenderConfig.h"

#include <windows.h>
#include <cstdint>

class FrameRenderer;

// 描画技術 (SSGI / GTAO / Fog / SSR / DXR / FSR3 / 影 / カラーグレーディング) とウィンドウ設定を調整するエディタ UI。
// ゲーム実行には不要で、エディタ UI 表示中だけアプリから呼ばれる。
// 描画設定は FrameRenderer を直接編集し、ウィンドウ変更は RuntimeDisplaySettings への要求として出す。
class ENGINECORE_API RenderSettingsWindow
{
public:
	// アプリ側 (ウィンドウ・フレームペーシング・CPU 計測) の状態。アプリが毎フレーム用意して渡す。
	struct Host
	{
		HWND     hwnd = nullptr;
		uint32_t width = 0;
		uint32_t height = 0;
		bool     windowFullScreen = false;
		bool     pendingWindowSizeChange = false;
		uint32_t pendingWindowWidth = 0;
		uint32_t pendingWindowHeight = 0;
		bool     pendingWindowFullScreen = false;
		FramePacingMode*        framePacingMode = nullptr;
		DxgiFrameLatencyPreset* dxgiFrameLatencyPreset = nullptr;
		const CpuFrameProfile*  lastCpuFrameProfile = nullptr;
		uint32_t*               cpuScopeProfilerFrames = nullptr;
	};

	void DrawRenderTechnologyWindow(FrameRenderer& renderer, const Host& host);

private:
	void DrawWindowSettingsUi(FrameRenderer& renderer, const Host& host);
	// 描画技術ウィンドウの各区画。
	void DrawCpuFrameProfilerSection(FrameRenderer& renderer, const Host& host);
	void DrawFramePacingControls(const Host& host);
	void DrawQualityPresetControls(FrameRenderer& renderer);
	void DrawMeshShaderSection(FrameRenderer& renderer);
	void DrawHzbControls(FrameRenderer& renderer);
	void DrawDebugPresetButtons(FrameRenderer& renderer);
	void DrawColorGradingSection(FrameRenderer& renderer, const Host& host);
	void DrawShadowSection(FrameRenderer& renderer, const Host& host);
	void DrawDxrReflectionSection(FrameRenderer& renderer, const Host& host);
	void DrawSsgiSection(FrameRenderer& renderer, const Host& host);
	void DrawGtaoSection(FrameRenderer& renderer, const Host& host);
	void DrawShadowQuerySection(FrameRenderer& renderer, const Host& host);
	void DrawGroundIndicatorSection(FrameRenderer& renderer, const Host& host);
	void DrawPlainFogSection(FrameRenderer& renderer, const Host& host);
	void DrawVolumetricFogSection(FrameRenderer& renderer, const Host& host);
	void DrawTemporalSection(FrameRenderer& renderer, const Host& host);
	void DrawFsr3Section(FrameRenderer& renderer, const Host& host);
	void DrawJobSystemSection(FrameRenderer& renderer, const Host& host);
	void DrawShaderHotReloadSection();
};
