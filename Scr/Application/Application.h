#pragma once
#include <memory>
#include <Windows.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>
#include <cstring>

#include "Framework/Graphics/Resources/RenderTarget.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/UpscalingShader/MotionVectorsPass.h"
#include "Framework/Graphics/Upscaling/Fsr3Upscaler.h"
#include "Framework/Graphics/Upscaling/Fsr3FrameGenerator.h"
#include "Framework/Shader/GTAOShader/GtaoShader.h"
#include "Framework/Shader/SSGIShader/SsgiShader.h"
#include "Framework/Shader/VolumetricFogShader/VolumetricFogShader.h"
#include "Framework/Shader/PlainFogShader/PlainFogShader.h"
#include "Framework/Shader/GroundIndicatorShader/GroundIndicatorShader.h"
#include "Framework/Shader/ShadowQueryShader/ShadowQueryPass.h"
#include "Framework/Shader/TemporalAccumulationShader/TemporalAccumulationShader.h"
#include "Framework/Shader/HZBOcclusionShader/HZBOcclusionBuffer.h"
#include "Framework/Environment/SolarPosition.h"
#include "Framework/Graphics/Device/Sprite2DPassTarget.h"
#include "Framework/Graphics/RayTracing/DxrReflection.h"
#include "Framework/Runtime/UserSettings.h"
#include "Framework/Shader/SSRShader/ScreenSpaceReflectionFullscreenPass.h"
#include "Framework/Shader/DeferredLightingShader/DeferredLightingFullscreenPass.h"
#include <DirectXMath.h>
#include <SimpleMath.h>

#include "Application/ApplicationConfig.h"
#include "Application/Debug/GameplayDebugHotkeys.h"
#include "Framework/Graphics/Renderer/FrameRenderer.h"
#include "Editor/RenderSettings/RenderSettingsWindow.h"
#include "Framework/Core/FrameLimiter.h"
#include "Application/StartupSplash.h"

class SceneManager;
class Camera;
class AppBenchmark;

// ウィンドウ・D3D12 デバイス・フレームループと、描画パイプラインのリソースを持つ。
// 時刻と天候は EnvironmentController、描画設定のエディタ UI は RenderSettingsWindow、
// 自動計測は AppBenchmark に分けている。
// ウィンドウ・D3D12 デバイス・フレームループとユーザー設定を管理するアプリ本体。
// 描画 (設定・GPU リソース・時刻と天候) はエンジンの FrameRenderer に任せ、
// エディタ UI (RenderSettingsWindow) へはウィンドウ状態だけを渡す。
class Application
{
public:
	bool Init(HINSTANCE hInst, uint32_t width, uint32_t height, bool fullScreen);
	void Release();
	void Execute();

private:
	// 自動ベンチマークはウィンドウ・描画設定を直接切り替える。
	friend class AppBenchmark;

	FrameRenderer        m_renderer;
	RenderSettingsWindow m_renderSettingsWindow;
	GameplayDebugHotkeys m_gameplayDebugHotkeys;

	bool CreateDevice();

	// エディタの描画設定ウィンドウへ渡すウィンドウ状態。
	RenderSettingsWindow::Host MakeRenderSettingsHost();
	void QueueWindowSizeChange(uint32_t width, uint32_t height, bool fullScreen);
	void ApplyRuntimeDisplaySettingRequests();
	// 設定画面（UserSettings）の値を画面・グラフィックへ反映する。値が変わった時だけ動く。
	void ApplyUserSettings(bool startup);
	void InitUserSettings();
	bool ApplyPendingWindowSizeChange();

	// Execute の1フレーム分。
	struct FrameTiming
	{
		float frameDeltaSeconds = 0.0f;
		// ゲームが止まっている間は 0。
		float gameplayDeltaSeconds = 0.0f;
		// 時間操作の倍率を掛けたエフェクト用の経過時間。
		float effectDeltaSeconds = 0.0f;
		bool runGameSimulation = false;
	};
	bool RunFrame();
	bool PumpInputAndCheckExit();
	void ApplyPerFrameSettings();
	FrameTiming AdvanceFrameTiming();
	void UpdateWindowTitle();
	void UpdateEnvironmentResources(float gameplayDeltaSeconds);
	bool UpdateScene();
	void RenderAndPresent(const FrameTiming& timing);
	void RecordCpuFrameProfile();

	HWND        m_hWnd = nullptr;
	uint32_t    m_width = 0;
	uint32_t    m_height = 0;
	bool        m_windowFullScreen = false;
	bool        m_pendingWindowSizeChange = false;
	// renderScale 変更で内部解像度の RT だけ作り直す要求。ウィンドウサイズが同じでも適用する。
	uint32_t    m_pendingWindowWidth = 0;
	uint32_t    m_pendingWindowHeight = 0;
	bool        m_pendingWindowFullScreen = false;

	FramePacingMode        m_framePacingMode = FramePacingMode::Fixed60;
	uint64_t               m_appliedUserSettingsSerial = 0;
	bool                   m_userSettingsFileLoaded = false;
	bool                   m_userSettingsDefaultUseFSR3 = false;
	DxgiFrameLatencyPreset m_dxgiFrameLatencyPreset = DxgiFrameLatencyPreset::Balanced;
	double                 m_appliedFrameLimiterTargetFps = -1.0;
	CpuFrameProfile m_currentCpuFrameProfile{};
	CpuFrameProfile m_lastCpuFrameProfile{};

	// 自動ベンチマーク（PROJECT1_BENCH=1）。AppBenchmark クラス。
	std::shared_ptr<AppBenchmark> m_bench;
	double m_startupTotalMs = 0.0;
	// CPU Scope Profiler を有効にしてからのフレーム数（UI の ms/frame 表示用）。
	uint32_t m_cpuScopeProfilerFrames = 0;

	// 固定FPS系のフレームペーシングで待つ。
	FrameLimiter m_frameLimiter{ 60.0 };
	// 起動設定（Data/LaunchSettings.json）。startInGameMode=true なら、起動後に実行（ゲーム）モードへ入る。
	void LoadLaunchSettings();
	// 起動モードからセーブ暗号化・デバッグ操作の可否を決める（配布ビルドでは常に実行モード）。
	void ApplyLaunchSecurityPolicy();
	void ApplyPendingGameModeStart();
	bool m_launchInGameMode = false;
	bool m_launchAllowEditorHotkey = true;
	bool m_pendingGameModeStart = false;
	// プレイヤーの PC でゲームデータの署名確認に失敗した（起動を中止する）。
	bool m_contentVerificationFailed = false;
	uint32_t m_gameModeStartWaitFrames = 0;

	// 起動時の白画面・空シーン対策。ウィンドウは非表示で作り、起動シーンが描画できる状態
	// （実行モードなら Play 開始後）になったフレームを描いてから表示する。
	void UpdateStartupWindowReveal(bool force = false);
	bool     m_startupWindowRevealed = false;
	uint32_t m_startupWindowStableFrames = 0;
	uint32_t m_startupWindowReadyFrames = 0;
	double   m_startupWindowRevealDeadlineMs = 0.0;
	double   m_startupWindowRevealHardDeadlineMs = 0.0;
	double   m_startupInitCompleteMs = 0.0;
	// 読み込みが終わった後、Ready にならないまま待つ上限 / 何があってもウィンドウを出す最終上限。
	static constexpr double kStartupRevealIdleTimeoutMs = 10000.0;
	static constexpr double kStartupRevealHardTimeoutMs = 180000.0;
	// メインウィンドウを表示するまでの間だけ出すローディング画面（別スレッド）。
	StartupSplash m_startupSplash;

	// Edit/Play の切り替えを検出するための前フレームのモード。
	bool                m_hasPreviousSimulationMode = false;
	bool                m_previousSimulationMode = false;
};
