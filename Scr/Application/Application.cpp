#include "Application/Application.h"
#include "Framework/Input/SoftwareCursor.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Scr/ProjectConfig/ProjectSettings.h"
#include "Framework/Core/CpuTimer.h"
#include "Application/Benchmark/AppBenchmark.h"
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include "Framework/Core/AppMath.h"
#include "Framework/Core/FrameLimiter.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Debug/Win32DebugExceptionFilter.h"
#include "Framework/Graphics/Upscaling/TemporalJitter.h"
#include "Framework/HotReload/HotReloadPluginLocator.h"
#include "Framework/Platform/Win32AppWindow.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/SecureStorage.h"
#include "Framework/Security/ContentIntegrity.h"
#include "Framework/Environment/SolarPosition.h"
#include "Framework/Environment/WeatherProfile.h"
#include "Framework/Shader/DeferredLightingShader/DeferredLightingFullscreenPass.h"
#include "Framework/Shader/SSRShader/ScreenSpaceReflectionFullscreenPass.h"
#include <exception>
#include "Framework/HotReload/HotReloadDllManager.h"
#include "Editor/ImGuiManager.h"
#include "Editor/FreeCamera/FreeCamera.h"
#include <json.hpp>
#include <fstream>
#include "Framework/Graphics/RayTracing/DxrReflection.h"



using Microsoft::WRL::ComPtr;

namespace
{

	// 起動時の最初のScene。変更したい場合はここだけを書き換える。
	constexpr SceneId kStartupSceneId = kDefaultSceneId;


	double GetFramePacingTargetFps(FramePacingMode mode)
	{
		switch (mode)
		{
		case FramePacingMode::Fixed30:  return 30.0;
		case FramePacingMode::Fixed60:  return 60.0;
		case FramePacingMode::Fixed120: return 120.0;
		case FramePacingMode::Fixed144: return 144.0;
		default: return 0.0;
		}
	}

	bool IsVSyncFramePacing(FramePacingMode mode)
	{
		return mode == FramePacingMode::VSync;
	}

	UINT GetDxgiLatencyFromPreset(DxgiFrameLatencyPreset preset)
	{
		switch (preset)
		{
		case DxgiFrameLatencyPreset::LowLatency:  return 1u;
		case DxgiFrameLatencyPreset::Performance: return 3u;
		case DxgiFrameLatencyPreset::Balanced:
		default: return 2u;
		}
	}

	UINT GetDxgiLatencyForFramePacing(FramePacingMode mode, DxgiFrameLatencyPreset preset)
	{
		// LowLatencyは入力遅延優先なので1固定。
		if (mode == FramePacingMode::LowLatency)
			return 1u;

		// VSyncはPresentが主な待機点になるため、DXGI側はBalancedにして揺れを減らす。
		if (mode == FramePacingMode::VSync)
			return 2u;

		return GetDxgiLatencyFromPreset(preset);
	}

	bool ShouldUseDxgiFrameLatencyWait(FramePacingMode mode)
	{
		// 待機方式を1つに寄せる。
		// Fixed系: FrameLimiterを主役にするのでDXGI waitは切る。
		// VSync: Present/VSyncを主役にするのでDXGI waitは切る。
		// LowLatency: DXGI waitを主役にする。
		return mode == FramePacingMode::LowLatency;
	}


	bool NearlyEqualFps(double a, double b)
	{
		return std::abs(a - b) < 0.001;
	}


}



namespace
{
	FramePacingMode ToApplicationFramePacingMode(RuntimeDisplaySettings::FramePacingMode mode)
	{
		switch (mode)
		{
		case RuntimeDisplaySettings::FramePacingMode::Unlimited:  return FramePacingMode::Unlimited;
		case RuntimeDisplaySettings::FramePacingMode::Fixed30:    return FramePacingMode::Fixed30;
		case RuntimeDisplaySettings::FramePacingMode::Fixed120:   return FramePacingMode::Fixed120;
		case RuntimeDisplaySettings::FramePacingMode::Fixed144:   return FramePacingMode::Fixed144;
		case RuntimeDisplaySettings::FramePacingMode::VSync:      return FramePacingMode::VSync;
		case RuntimeDisplaySettings::FramePacingMode::LowLatency: return FramePacingMode::LowLatency;
		case RuntimeDisplaySettings::FramePacingMode::Fixed60:
		default:
			return FramePacingMode::Fixed60;
		}
	}

	DxgiFrameLatencyPreset ToApplicationLatencyPreset(RuntimeDisplaySettings::DxgiLatencyPreset preset)
	{
		switch (preset)
		{
		case RuntimeDisplaySettings::DxgiLatencyPreset::LowLatency:  return DxgiFrameLatencyPreset::LowLatency;
		case RuntimeDisplaySettings::DxgiLatencyPreset::Performance: return DxgiFrameLatencyPreset::Performance;
		case RuntimeDisplaySettings::DxgiLatencyPreset::Balanced:
		default:
			return DxgiFrameLatencyPreset::Balanced;
		}
	}
}


// Raw Input と ImGui へウィンドウメッセージを渡す。
namespace
{
	// 起動モードの設定ファイル（プロジェクトルート相対）。無ければ従来どおりエディタで起動する。
	constexpr const char* kLaunchSettingsPath = "Data/LaunchSettings.json";
}

// Data/LaunchSettings.json を読む。
//   "startInGameMode"   : false = エディタで起動（既定） / true = 実行（ゲーム）モードで起動
//   "allowEditorHotkey" : true  = 実行モード中に Ctrl+Shift+F1 でエディタへ切り替えられる（既定）
void Application::LoadLaunchSettings()
{
	m_launchInGameMode = false;
	m_launchAllowEditorHotkey = true;

	std::ifstream in(kLaunchSettingsPath, std::ios::binary);
	if (!in)
	{
		Debug::Logger::Instance().Info("Launch", "%s not found. Starting in editor mode.", kLaunchSettingsPath);
		ApplyLaunchSecurityPolicy();
		return;
	}
	try
	{
		nlohmann::json j;
		in >> j;
		if (j.contains("startInGameMode") && j["startInGameMode"].is_boolean())
			m_launchInGameMode = j["startInGameMode"].get<bool>();
		if (j.contains("allowEditorHotkey") && j["allowEditorHotkey"].is_boolean())
			m_launchAllowEditorHotkey = j["allowEditorHotkey"].get<bool>();
	}
	catch (...)
	{
		Debug::Logger::Instance().Warn("Launch", "Failed to parse %s. Starting in editor mode.", kLaunchSettingsPath);
		m_launchInGameMode = false;
		m_launchAllowEditorHotkey = true;
		ApplyLaunchSecurityPolicy();
		return;
	}
	ApplyLaunchSecurityPolicy();
}

// 起動モードとチート対策の方針を決める。どの CSV・シーンも読む前に呼ぶこと。
//   制作者の PC（署名の秘密鍵がある）:
//     LaunchSettings.json どおり。エディタ起動なら平文CSV、実行モード起動なら暗号化セーブ。
//     起動時に Data/ を自動で署名し直す（編集した内容が配布物に反映される）。
//   プレイヤーの PC（秘密鍵が無い）・配布ビルド:
//     LaunchSettings.json を無視して常に実行モード。エディタ・デバッグ操作なし。
//     Data/ の署名を確認し、改ざんされていれば起動しない。
void Application::ApplyLaunchSecurityPolicy()
{
	const bool lockedDown = Security::SecureStorage::IsLockedDown();
	if (lockedDown)
	{
		m_launchInGameMode = true;
		m_launchAllowEditorHotkey = false;
	}
	Security::SecureStorage::SetPlayerMode(m_launchInGameMode);
	Security::SecureStorage::SetDebugCheatsAllowed(!m_launchInGameMode || m_launchAllowEditorHotkey);

	std::string message;
	if (!lockedDown)
	{
		const bool signedOk = Security::ContentIntegrity::SignContent(message);
		if (signedOk) Debug::Logger::Instance().Info("Security", "%s", message.c_str());
		else Debug::Logger::Instance().Warn("Security", "Content signing skipped: %s", message.c_str());
	}
	else if (!Security::ContentIntegrity::VerifyAllAndEnforce(message))
	{
		m_contentVerificationFailed = true;
		Debug::Logger::Instance().Error("Security", "Content verification failed: %s", message.c_str());
		const std::wstring text =
			Win32PathUtils::Utf8ToWidePath(message.c_str()) +
			L"\n\nゲームデータが破損しているか、変更されています。\nゲームを入れ直してください。";
		::MessageBoxW(nullptr, text.c_str(), L"ゲームデータエラー", MB_OK | MB_ICONERROR);
	}
	else
	{
		Debug::Logger::Instance().Info("Security", "%s", message.c_str());
	}

	{
		// プレイヤーPC判定の根拠（署名鍵の場所と有無）。エディタへ戻れない時の切り分け用。
		const std::wstring keyPath = Security::ContentIntegrity::GetSigningKeyPath();
		const DWORD attr = ::GetFileAttributesW(keyPath.c_str());
		Debug::Logger::Instance().Info("Launch", "Signing key: %s (%s), developerMachine=%d, shippingBuild=%d",
			Win32PathUtils::WideToUtf8Path(keyPath).c_str(),
			attr != INVALID_FILE_ATTRIBUTES ? "found" : "NOT FOUND",
			(int)Security::ContentIntegrity::IsDeveloperMachine(), (int)Security::SecureStorage::IsShippingBuild());
	}
	Debug::Logger::Instance().Info("Launch", "Launch mode: %s (editor hotkey %s, debug cheats %s) [%s]",
		m_launchInGameMode ? "game" : "editor", m_launchAllowEditorHotkey ? "ON" : "OFF",
		Security::SecureStorage::AreDebugCheatsAllowed() ? "ON" : "OFF",
		lockedDown ? "PLAYER PC" : "DEVELOPER PC");
}

// 起動シーンの読み込み（遷移）が落ち着いた最初のフレームで実行モードへ入る。
void Application::ApplyPendingGameModeStart()
{
	if (!m_pendingGameModeStart) return;
	// 起動直後は現在シーンの生成・遷移が数フレーム続くので、揃うまで待ってから Play を始める。
	// 長く待っても入れない場合はエディタのまま続ける（約10秒）。
	constexpr uint32_t kMinWaitFrames = 2;
	// プレイヤーの PC ではエディタのまま続けることはしない（入れるまで待ち続ける）。
	const uint32_t kMaxWaitFrames = Security::SecureStorage::IsLockedDown() ? UINT32_MAX : 600u;
	++m_gameModeStartWaitFrames;
	SceneManager& sceneManager = SceneManager::Instance();
	const bool sceneReady = sceneManager.GetCurrentScene() && !sceneManager.IsSwitching();
	if (m_gameModeStartWaitFrames < kMinWaitFrames || !sceneReady)
	{
		if (m_gameModeStartWaitFrames >= kMaxWaitFrames)
		{
			m_pendingGameModeStart = false;
			Debug::Logger::Instance().Warn("Launch", "Startup scene was not ready. Continuing in editor mode.");
		}
		return;
	}
	if (ImGuiManager::Instance().EnterGameMode(m_launchAllowEditorHotkey))
	{
		m_pendingGameModeStart = false;
		return;
	}
	if (m_gameModeStartWaitFrames >= kMaxWaitFrames)
	{
		m_pendingGameModeStart = false;
		Debug::Logger::Instance().Warn("Launch", "Could not enter game mode. Continuing in editor mode.");
	}
}

static bool HandleAppWindowMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	// TPS/FPS用のRaw InputはImGuiより先に拾う。
	// ImGuiがPlay中にhandled=falseを返しても、WM_INPUT自体はここで必ず蓄積する。
	MOUSE.HandleWindowMessage(hWnd, msg, wParam, lParam);
	return ImGuiManager::Instance().WndProcHandler(hWnd, msg, wParam, lParam);
}

bool Application::Init(HINSTANCE hInst, uint32_t width, uint32_t height, bool fullScreen)
{
	const double startupBeginMs = CpuTimer::NowMs();
	double startupPhaseMs = startupBeginMs;
	auto LogStartupPhase = [&](const char* name)
	{
		const double nowMs = CpuTimer::NowMs();
		Debug::Logger::Instance().Info("StartupPerf", "%s: %.2f ms (total %.2f ms)",
			name ? name : "phase", nowMs - startupPhaseMs, nowMs - startupBeginMs);
		startupPhaseMs = nowMs;
	};

	// Scene / ECS の初期化より前にワーカーを立てておく。
	JobSystem::Instance().Init();

	if (fullScreen)
	{
		const RECT mon = Win32AppWindow::GetPrimaryMonitorRect();
		width = static_cast<uint32_t>((std::max)(LONG(1), mon.right - mon.left));
		height = static_cast<uint32_t>((std::max)(LONG(1), mon.bottom - mon.top));
	}

	m_width = width;
	m_height = height;
	m_windowFullScreen = fullScreen;
	m_renderer.SetDisplayMode(m_width, m_height, m_windowFullScreen);

	Win32AppWindow::CreateDesc windowDesc{};
	windowDesc.instance = hInst;
	windowDesc.width = width;
	windowDesc.height = height;
	windowDesc.fullScreen = fullScreen;
	windowDesc.messageHandler = HandleAppWindowMessage;
	windowDesc.title = PROJECT_WINDOW_TITLE;
	// 初期化（D3D12・シェーダー・シーン読み込み）の間は応答できないので、ここでは表示しない。
	// 表示すると白いウィンドウや組み立て途中の空シーンが見えてしまう。UpdateStartupWindowReveal() で表示する。
	windowDesc.showOnCreate = false;
	m_hWnd = Win32AppWindow::Create(windowDesc);
	if (!m_hWnd)
		return false;
	if (!fullScreen)
	{
		// 非表示のまま画面中央へ置いておく。ローディング画面と同じ場所に出すため。
		Win32AppWindow::SetWindowedClientSize(m_hWnd, width, height, false, false);
	}
	LogStartupPhase("Window creation");

	// Visual StudioでProject1だけをビルド/実行した時や、コピー環境から起動した時に、
	// カレントディレクトリが x64/Debug や別プロジェクト側へずれることがある。
	// その状態で相対パスの Data/Scene / Asset / HotReloadSamplePlugin.dll を読みに行くと、
	// SceneFactory が空になったり別コピーのPluginを拾ったりして、起動直後の黒画面につながる。
	// 起動直後に一度だけ、この実行ファイルから辿れるプロジェクトルートへ作業フォルダを固定する。
	try
	{
		const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
		if (!projectRoot.empty())
		{
			::SetCurrentDirectoryW(projectRoot.wstring().c_str());
		}
	}
	catch (...) { Debug::LogCaughtExceptionNoThrow("Application", "作業ディレクトリ設定"); }

	// 起動モード（エディタ / 実行）を設定ファイルから決める。作業フォルダ確定後に読む。
	LoadLaunchSettings();
	// プレイヤーの PC でゲームデータの改ざんを検知した場合は起動しない（メッセージは表示済み）。
	if (m_contentVerificationFailed) return false;

	{
		// 初期化の間（初回起動やシェーダー再生成時は数十秒かかる）も画面が出ているよう、
		// メインウィンドウと同じ位置にスプラッシュ（ゲームの一枚絵）を出しておく。
		// 一枚絵は作業フォルダ相対で読むので、作業フォルダを確定した後に出す。
		RECT splashRect{};
		if (::GetWindowRect(m_hWnd, &splashRect))
			m_startupSplash.Show(hInst, splashRect, PROJECT_WINDOW_TITLE);
	}

	// Reuse the previous process' most recently loaded Scene asset manifest. This worker only
	// reads source files into the OS cache and overlaps with D3D12/shader startup. It is especially
	// useful for Visual Studio Stop Debugging -> F5 -> reopen the same heavy Stage.
	SceneManager::Instance().StartColdStartupAssetWarmup();

	if (!CreateDevice()) { return false; }
	LogStartupPhase("D3D12 + shaders + startup GPU resources");
	// 物理ワールド
	if (!Physics::PhysicsWorld::Instance().Init())
		return false;
	LogStartupPhase("Physics world init");

	// scene LoadJson() より前に HotReload DLL を読み込む必要がある。読み込みが遅れると、DLL側ECSの
	// cmp_Camera などのコンポーネントをJSONから復元できない。
	HotReload::TryAutoLoadDefaultPluginBeforeSceneLoad();
	LogStartupPhase("HotReload plugin load");

	// シーン JSON の保存/読み込みに、Application 側の環境状態も同梱する。
	m_renderer.Environment().RegisterSceneEnvironmentJsonHooks();

	// Audio must be ready before SceneManager::Init().
	// SceneStage.Start can fire while the startup scene is being initialized.
	// If the audio engine is initialized afterwards, a startup BGM PlayCue request is
	// consumed while MyAudio has no engine and the title BGM never starts.
	MyAudio::Instance().Init();
	// 起動時のロードが終わってウィンドウを出すまで（スプラッシュ表示中）は音を出さない。
	// 起動シーンの BGM はこの後の SceneManager::Init() や実行モード開始で再生要求されるが、
	// 出力を止めておけば、UpdateStartupWindowReveal() で再開した瞬間に頭から鳴り始める。
	MyAudio::Instance().SetOutputHold(MyAudio::OutputHold::Startup, true);
	LogStartupPhase("Audio init");

	// シーン
	SceneManager::Instance().SetStartupSceneId(kStartupSceneId);
	if (!SceneManager::Instance().Init())
		return false;
	LogStartupPhase("Startup scene create/load");
	// Plugin/scene startup can create additional PSOs after CreateDevice(). Persist them now too so
	// Visual Studio Stop Debugging still leaves a complete cache for the next F5 process.
	FlushGraphicsPipelineStateDiskCache();
	m_startupTotalMs = CpuTimer::NowMs() - startupBeginMs;
	Debug::Logger::Instance().Info("StartupPerf", "Application::Init complete: %.2f ms", m_startupTotalMs);

	// 自動ベンチマークは Play/UI やセーブを操作するので、プレイヤーの PC では使えないようにする。
	if (!Security::SecureStorage::IsLockedDown()) m_bench = AppBenchmark::CreateFromEnvironment();
	// 自動ベンチマークは自分で Play / UI 表示を切り替えるので、実行モードの起動は行わない。
	m_pendingGameModeStart = m_launchInGameMode && !m_bench;
	// 何かの理由で準備完了にならなくても、ウィンドウが出ないままにはしない保険。
	// 読み込み中は UpdateStartupWindowReveal() が打ち切りを先へ延ばす。最終上限は延ばさない。
	m_startupInitCompleteMs = CpuTimer::NowMs();
	m_startupWindowRevealDeadlineMs = m_startupInitCompleteMs + kStartupRevealIdleTimeoutMs;
	m_startupWindowRevealHardDeadlineMs = m_startupInitCompleteMs + kStartupRevealHardTimeoutMs;
	return true;
}

// 起動直後、最初に見せる画面が「完成したエディタ / ゲーム画面」になるようにウィンドウを表示する。
void Application::UpdateStartupWindowReveal(bool force)
{
	if (m_startupWindowRevealed) return;

	// Present した画面がウィンドウに出るまで1フレーム遅れるので、準備完了フレームを2回描いてから出す。
	constexpr uint32_t kRequiredReadyFrames = 2;
	// Terrain の Ready 通知が来ないシーン（エディタ表示中など）は、シーンが落ち着いてから少し待って出す。
	constexpr uint32_t kSceneStableFallbackFrames = 20;

	// 「準備がまだ」と分かっている間（シーンの読み込み・切り替え中、実行モードへの移行待ち）は
	// 時間切れで出さない。初回起動（AssetCache が空・PSO キャッシュ無し）はここに数十秒かかることがあり、
	// 以前は 10 秒で打ち切っていたため、実行モードに入る前のエディタ視点（空だけの画面）が見えていた。
	// その間もスプラッシュの一枚絵が出ているので、待ち続けても画面は止まって見えない。
	// 待っていない状態（準備完了の判定待ち）の打ち切りと、何があっても出す最終上限は別に持つ。
	SceneManager& sceneManager = SceneManager::Instance();
	BaseScene* scene = sceneManager.GetCurrentScene();
	const bool stillLoading = m_pendingGameModeStart || !scene || sceneManager.IsSwitching();
	const double nowMs = CpuTimer::NowMs();
	if (stillLoading)
		m_startupWindowRevealDeadlineMs = (std::max)(m_startupWindowRevealDeadlineMs, nowMs + kStartupRevealIdleTimeoutMs);

	bool reveal = force || m_bench != nullptr;
	if (!reveal && (nowMs >= m_startupWindowRevealDeadlineMs || nowMs >= m_startupWindowRevealHardDeadlineMs))
	{
		reveal = true;
		Debug::Logger::Instance().Warn("Launch", "Startup scene was not presentation-ready in time. Showing the window anyway.");
	}
	if (!reveal && !stillLoading)
	{
		++m_startupWindowStableFrames;
		const bool presentationReady = sceneManager.IsCurrentScenePresentationReady(&scene->GetECS());
		// Ready 通知が来ないシーン向けの「落ち着いたら出す」はエディタ起動の時だけ使う。
		// 実行モード起動ではゲーム画面が完成するまで（Ready になるまで）一枚絵のまま待つ。
		const bool allowStableFallback = !m_launchInGameMode;
		if (presentationReady || (allowStableFallback && m_startupWindowStableFrames >= kSceneStableFallbackFrames))
			++m_startupWindowReadyFrames;
		else
			m_startupWindowReadyFrames = 0;
		reveal = m_startupWindowReadyFrames >= kRequiredReadyFrames;
	}
	else if (stillLoading)
	{
		m_startupWindowStableFrames = 0;
		m_startupWindowReadyFrames = 0;
	}
	if (!reveal) return;

	m_startupWindowRevealed = true;
	const bool playSplashFadeOut = !force && m_bench == nullptr;
	if (playSplashFadeOut)
	{
		// 一枚絵をゆっくり暗転させ、真っ黒になってから本編へ切り替える。
		m_startupSplash.FadeOutAndWait();
	}
	// 先にメインウィンドウを出してからスプラッシュを消す（間にデスクトップが見えないように）。
	Win32AppWindow::ShowMainWindow(m_hWnd);
	m_startupSplash.Close();
	// ロード完了。止めていた音の出力を再開する（起動シーンの BGM はここから頭で鳴る）。
	MyAudio::Instance().SetOutputHold(MyAudio::OutputHold::Startup, false);
	if (playSplashFadeOut)
	{
		// 暗転を待っていた時間で、次フレームの経過時間が跳ねないようにする。
		FpsCounter::Instance().ResetTiming();
		m_frameLimiter.Reset();
	}
	Debug::Logger::Instance().Info("StartupPerf", "Window shown: %.2f ms after Init complete",
		CpuTimer::NowMs() - m_startupInitCompleteMs);
}

void Application::Release()
{
	m_startupSplash.Close();
	m_renderer.Environment().SaveWeatherHdriSettings();

	// 制作者の PC: このセッションで編集した Data/ を署名し直す（次回起動時にも再確認される）。
	if (!Security::SecureStorage::IsLockedDown())
	{
		std::string signMessage;
		const bool signedOk = Security::ContentIntegrity::SignContent(signMessage);
		Debug::Logger::Instance().Info("Security", "%s%s", signedOk ? "" : "Content signing skipped: ", signMessage.c_str());
	}

	// 最後に投入したフレームがまだ GPU 上で実行中の可能性がある。
	// すぐに破棄を始めると終了時クラッシュにつながるため、先に同期する。
	Dx12Device::Instance().WaitForGpu();

	// バックグラウンドジョブ（シーン先読み・コライダー構築・HDRI読み込み）は物理やアセットキャッシュを使う。
	// それらを破棄する前に、未着手のジョブを捨てて実行中のジョブの完了を待つ。
	JobSystem::Instance().StopBackground();
	ShaderHotReload::Instance().Shutdown();

	// SRVディスクリプタやGPUリソースを解放するものは、デバイス破棄前に停止する。

	// Effekseer管理
	EffekseerManagerDX12::Instance().Term();

	// UI / シーン
	ImGuiManager::Instance().SetRenderTechUiCallback(std::function<void()>{});
	BaseScene::ClearSceneJsonHooks();
	if (auto weatherHdriEditor = ImGuiManager::Instance().GetEditor<WeatherHdriEditor>())
	{
		weatherHdriEditor->ClearContext();
	}
	ImGuiManager::Instance().Shutdown();
	SceneManager::Instance().Term();

	// 描画パイプラインの GPU リソース (SRV アロケータを使う) を、デバイス破棄前に解放する。
	m_renderer.ReleaseGpuResources();

	// 物理
	Physics::PhysicsWorld::Instance().Term();

	// シェーダー / オーディオ / デバイス
	ShaderManager::Instance().Term();
	MyAudio::Instance().Release();
	Dx12Device::Instance().Term();

	// フレームジョブは ParallelFor / Wait で同期完了済み、バックグラウンドジョブは冒頭で停止済みなので、
	// ここでは空のワーカーを止めるだけ。
	JobSystem::Instance().Term();
}

void Application::Execute()
{
	// 初期化直後にタイマー基準をリセットし、初回フレームのdtが極端に大きくならないようにする。
	FpsCounter::Instance().ResetTiming();
	while (RunFrame())
	{
	}
	Release();
}

// 1フレーム分の更新と描画。アプリを終了する時は false。
bool Application::RunFrame()
{
	if (!PumpInputAndCheckExit()) return false;

	m_currentCpuFrameProfile = {};
	if (Debug::CpuScopeProfiler::IsEnabled() && !m_bench)
	{
		++m_cpuScopeProfilerFrames;
	}
	if (m_bench && m_bench->Update(*this)) return false;

	ApplyPerFrameSettings();

	// 最小化中に通常の描画ループを回すと次の問題が起きる。
	// - Present が DXGI_STATUS_OCCLUDED を返し、高速ループでFPSが跳ねる。
	// - 環境によってはフレームレイテンシ待ちが止まり続ける。
	// 最小化中は待機して描画をスキップする。
	if (::IsIconic(m_hWnd))
	{
		m_frameLimiter.Reset();
		FpsCounter::Instance().ResetTiming();
		::Sleep(16);
		return true;
	}

	// ImGui で要求されたウィンドウ/解像度変更は、DX12フレーム開始前の安全な境界で反映する。
	if (!ApplyPendingWindowSizeChange()) return false;

	// FPS Limit が Off / VSync / LowLatency の場合は、ここではSleepしない。
	// 固定FPS系だけ FrameLimiter で待たせ、待ち時間はImGuiで見えるようにする。
	if (GetFramePacingTargetFps(m_framePacingMode) > 0.0)
	{
		m_currentCpuFrameProfile.limiterWaitMs = m_frameLimiter.Wait();
	}
	else
	{
		m_frameLimiter.Reset();
		m_currentCpuFrameProfile.limiterWaitMs = 0.0;
	}

	const FrameTiming timing = AdvanceFrameTiming();
	UpdateEnvironmentResources(timing.gameplayDeltaSeconds);

	// HotReload のDLL再読込は Scene 保存/破棄や FreeLibrary/LoadLibrary を伴う。
	// DX12 の BeginFrame 後に実行すると、開いたコマンドリストや描画中リソースを
	// 抱えたまま Scene/DLL を差し替えて固まる原因になるため、フレーム開始前に処理する。
	ApplyPendingGameModeStart();
	{ Debug::CpuScope _cpuScope("App/ImGuiManager::Update"); ImGuiManager::Instance().Update(); }

	if (!UpdateScene()) return false;

	// FSR3 の遅延初期化と Frame Generation の ON/OFF（SwapChain 差し替え）は、コマンドリストを開く前に適用する。
	{ Debug::CpuScope _cpuScope("App/ApplyFsr3RuntimeRequests"); m_renderer.ApplyFsr3RuntimeRequests(); }

	// 保存された .hlsl の検知と PSO の作り直し。作り直しは GPU を待つので、コマンドリストを開く前に行う。
	// DLL 再読込（ImGuiManager::Update）や Scene 更新でシェーダーが作られた後に呼ぶ。
	{ Debug::CpuScope _cpuScope("App/ShaderHotReload"); ShaderHotReload::Instance().Update(); }

	{
		const std::array<float, 4> clearColor{ 0.1f, 0.1f, 0.15f, 1.0f };
		const double beginFrameStartMs = CpuTimer::NowMs();
		Dx12Device::Instance().BeginFrame(clearColor.data());
		m_currentCpuFrameProfile.beginFrameMs = CpuTimer::NowMs() - beginFrameStartMs;
	}
	if (Dx12Device::Instance().IsDeviceLost())
	{
		static bool s_shown = false;
		if (!s_shown)
		{
			s_shown = true;
			UpdateStartupWindowReveal(true);
			MessageBoxW(m_hWnd, L"GPU device lost or hung. Rendering has been stopped.\n\nPlease close the application.", L"DX12", MB_OK | MB_ICONERROR);
		}
		::Sleep(16);
		return true;
	}

	RenderAndPresent(timing);
	RecordCpuFrameProfile();
	UpdateStartupWindowReveal();
	return true;
}

// ウィンドウメッセージと入力を処理する。終了が要求されたら false。
bool Application::PumpInputAndCheckExit()
{
	bool exitRequested = false;
	MSG msg = {};
	while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
	{
		if (msg.message == WM_QUIT) exitRequested = true;
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}

	KEY.Update();
	MOUSE.Update();
	SoftwareCursor::Update();
	if (RuntimeDisplaySettings::IsEscExitEnabled() && KEY.ButtonPush(VK_ESCAPE)) exitRequested = true;
	if (RuntimeDisplaySettings::ConsumeApplicationExitRequest()) exitRequested = true;

	// Play 中だけ有効なゲームプレイ確認用キー (ワールド移動・全クリア・無敵・太陽停止)。
	m_gameplayDebugHotkeys.Update();
	return !exitRequested;
}

// 設定画面・ImGui からの変更と、フレームペーシングの設定を反映する。
void Application::ApplyPerFrameSettings()
{
	{ Debug::CpuScope _cpuScope("App/ApplyUserSettings"); ApplyUserSettings(false); }
	ApplyRuntimeDisplaySettingRequests();
	m_renderer.ApplyRuntimePlainFogSettingRequests();

	auto& dev = Dx12Device::Instance();
	// CPU を GPU より1フレーム以上先行させない（Dx12Device::SetWaitPreviousFrame）。
	// GPU に数フレーム分の描画が積まれると、その間にフレームごとの資源が書き換わって GPU が止まる
	// （垂直同期 ON で毎回 DXGI_ERROR_DEVICE_HUNG になっていた）。GPU が重い設定・環境では
	// 固定フレームレートでも同じ積み上がりが起きるので、どのモードでも1フレームに抑える。
	// CPU の更新処理と前フレームの GPU 描画は、これまでどおり並行して進む。
	dev.SetWaitPreviousFrame(true);
	// 前フレームの GPU 描画と今フレームの CPU 記録を重ねる（待つのは2つ前のフレームまで。先行は1フレームに収まる）。
	// 直列のままだと GPU 10ms・CPU 7ms 程度でも 17ms/フレームになり、60fps 設定で 55fps 前後、
	// 上限なしでも GPU と CPU の合計で頭打ちになり、120fps 上限より遅くなっていた。
	// LowLatency は入力遅延を最優先にする設定なので、従来どおり直前フレームの完了まで待つ。
	dev.SetAllowOneFrameGpuOverlap(m_framePacingMode != FramePacingMode::LowLatency);
	dev.SetVSyncEnabled(IsVSyncFramePacing(m_framePacingMode));
	dev.SetFrameLatencyWaitEnabled(ShouldUseDxgiFrameLatencyWait(m_framePacingMode));
	const UINT desiredLatency = GetDxgiLatencyForFramePacing(m_framePacingMode, m_dxgiFrameLatencyPreset);
	if (dev.GetMaximumFrameLatency() != desiredLatency)
	{
		dev.SetMaximumFrameLatency(desiredLatency);
	}

	const double targetFps = GetFramePacingTargetFps(m_framePacingMode);
	if (!NearlyEqualFps(m_appliedFrameLimiterTargetFps, targetFps))
	{
		m_frameLimiter.SetTargetFps(targetFps);
		m_appliedFrameLimiterTargetFps = targetFps;
	}
}

// フレーム時間を進め、ゲーム・エフェクト・時刻それぞれの経過時間を決める。
Application::FrameTiming Application::AdvanceFrameTiming()
{
	const bool avgUpdated = FpsCounter::Instance().Tick();
	m_currentCpuFrameProfile.frameRawMs = FpsCounter::Instance().GetRawDeltaSeconds() * 1000.0;

	FrameTiming timing{};
	timing.frameDeltaSeconds = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds());
	timing.runGameSimulation = ImGuiManager::Instance().ShouldRunGameSimulation();

	// Edit/Play切替時は、前モードの局所ライトとテンポラル照明履歴を持ち越さない。
	// Play開始で正常に戻るように見えていたのは、Camera切替による履歴リセットが偶然効いていたため。
	if (!m_hasPreviousSimulationMode || m_previousSimulationMode != timing.runGameSimulation)
	{
		m_hasPreviousSimulationMode = true;
		m_previousSimulationMode = timing.runGameSimulation;
		auto& standard = ShaderManager::Instance().Standard();
		standard.ClearAdditionalLights();
		standard.ClearLocalEnvironmentZones();
		m_renderer.ResetTemporalState();
	}

	const bool editorPlayPaused = GamePauseState::IsEditorPlayPaused();
	// F4「時間だけ流れる」モード。ゲーム更新・物理は止めたまま、Time of Dayだけ進める。
	const bool editorTimeOnly = GamePauseState::IsEditorTimeOnly();
	const bool gameplayPaused = SceneManager::Instance().AreGameUpdatesStopped() || editorPlayPaused || editorTimeOnly;
	timing.gameplayDeltaSeconds = (timing.runGameSimulation && gameplayPaused) ? 0.0f : timing.frameDeltaSeconds;
	// エフェクトもゲーム内時間で流す。ECS/物理と同じ倍率を掛けることで、
	// 時間操作の加速中は破壊・炎などの演出も同じだけ早送りされる。
	// 巻き戻し中は0にして凍結する（Effekseerは逆再生を持たないため、
	// 進み続けて見た目だけ未来へ行くよりは止める方が破綻しない）。
	// Edit中はScaleGameplayDeltaを通さず、従来どおりプレビューを流す。
	timing.effectDeltaSeconds = timing.runGameSimulation
		? GamePauseState::ScaleGameplayDelta(timing.gameplayDeltaSeconds)
		: timing.gameplayDeltaSeconds;

	// AutoTime はゲーム実行中だけ進める。Edit中は手動調整の値を保持する。
	// ただし、つまみ式時間操作UI中はPause/Rewindでも太陽を独立更新する。
	// これにより停止中の現在太陽方向をPlayerの日向判定へ渡せる。
	// F4の時間だけ流れるモード中も、ゲームは止めたままTime of Dayを進める。
	// Sceneの切り替え中（読み込み・フェード）は時刻を止める。リトライの読み込み直しは
	// ゲームを止めずに切り替わるため、ここで進めると操作できるようになる前に
	// 時計と成長する木だけが先に進み、初回（ステージセレクトから入る時は止まっている）と食い違っていた。
	const bool explicitTimeManipulation = GamePauseState::IsTimeOfDayOverrideActive();
	const bool sceneSwitching = SceneManager::Instance().IsSwitching();
	if (timing.runGameSimulation && !sceneSwitching &&
		(!gameplayPaused || editorTimeOnly || (explicitTimeManipulation && !editorPlayPaused)))
	{
		m_renderer.Environment().UpdateTimeOfDayAuto(timing.frameDeltaSeconds);
	}

	if (avgUpdated) UpdateWindowTitle();
	return timing;
}

void Application::UpdateWindowTitle()
{
	// ウィンドウタイトルは文字化け防止のためASCII/UTF-16だけで構成する。形式: <title> | FPS <value>
	std::wostringstream woss;
	woss << PROJECT_WINDOW_TITLE << L" | FPS " << std::fixed << std::setprecision(1) << FpsCounter::Instance().GetSmoothFps();
	SetWindowTextW(m_hWnd, woss.str().c_str());
}

// HDRI / IBL の読み込みと切り替えを進める。
void Application::UpdateEnvironmentResources(float gameplayDeltaSeconds)
{
	Debug::CpuScope _cpuEnvScope("App/Environment (HDRI / IBL)");
	{ Debug::CpuScope _cpuScope("App/Environment/UpdateHdriEnvironmentAsync"); ShaderManager::Instance().Standard().UpdateHdriEnvironmentAsync(); }

	// セレクタ評価の前にカバー/クロスフェードを進める。これにより、
	// スムーズなHDRI切り替えがTime of Day境界から1フレーム遅れるのを防ぐ。
	m_renderer.Environment().UpdateWeatherHdriVisualTransition(gameplayDeltaSeconds);

	// リソース選択/再構築の前に最新の太陽/空定数を反映する。
	// 描画パスでも後から反映するが、HDRI起動・手続き型フォールバック・
	// 手動IBL再構築を現在時刻と同期させるためにここでも行う。
	m_renderer.Environment().ApplyTimeOfDayToLighting();
	{ Debug::CpuScope _cpuScope("App/Environment/ApplyWeatherHdriSelection"); m_renderer.Environment().ApplyWeatherHdriSelection(false); }

	m_renderer.ApplyPendingSkyRequests();
}

// Scene切替・Scene生成・GPUアップロードは、メイン描画コマンドリストを開く前に進める。
// 以前はMain3D描画中に SceneManager::Update() を呼んでいたため、
// Scene Init のアップロードコマンドと現在フレームの描画記録が同じDirect Queue上で重なり、
// 起動初期の灰色画面や、ロード95%付近で止まる原因になっていた。終了が要求されたら false。
bool Application::UpdateScene()
{
	const double sceneUpdateStartMs = CpuTimer::NowMs();

	// 地面投影インジケーターの収集を始める。
	// この後の ECS Update で視界コーン / 攻撃予告が Push し、
	// ライティング後のインジケーターパスが読む。順番を崩さないこと。
	RuntimeGroundIndicators::BeginFrame();

	// 日向判定。ECS Update が判定点を Push する前に、
	// 前フレームまでに GPU が書き終わった結果を配っておく。
	// こうすると ECS はこのフレームの Update 中に最新の結果を読める。
	RuntimeShadowQuery::AdvanceFrame();
	m_renderer.PublishShadowQueryResults();
	RuntimeShadowQuery::BeginFrame();

	{ Debug::CpuScope _cpuScope("App/SceneManager::Update"); SceneManager::Instance().Update(); }

	// DirectXTK AudioEngine requires a regular per-frame update.
	// Keep it after scene/system updates so sounds requested by ECS/NodeGraph
	// are serviced continuously during gameplay and UI operation.
	{ Debug::CpuScope _cpuScope("App/MyAudio::Update"); MyAudio::Instance().Update(); }

	m_currentCpuFrameProfile.sceneUpdateMs = CpuTimer::NowMs() - sceneUpdateStartMs;
	m_currentCpuFrameProfile.physicsStepMs = SceneManager::Instance().GetLastCpuProfile().physicsStepMs;

	const bool exitRequested = RuntimeDisplaySettings::ConsumeApplicationExitRequest();

	// Sceneが切り替わったフレームでは、TAA / FSR3 / SSGI / GTAO / Depth履歴を必ず破棄する。
	// これをしないと、前Sceneの深度・カラー履歴が新Sceneへ再投影され、
	// 「切り替え後のSceneに前のオブジェクトが薄く残る」ように見える。
	m_renderer.NotifySceneSerial(SceneManager::Instance().GetSceneChangeSerial());
	return !exitRequested;
}

void Application::RenderAndPresent(const FrameTiming& timing)
{
	ID3D12GraphicsCommandList* cmd = Dx12Device::Instance().GetCmdList();
	auto& gpuProfiler = Dx12Device::Instance().GetGpuProfiler();
	const uint32_t frameRenderGpuSectionId = gpuProfiler.Begin(cmd, "FrameRender");
	// アクティブカメラは1フレームに1回だけ取得してキャッシュする (FrameRenderer::RenderScene)。
	// 同じフレーム中に再取得すると、エディタ/ゲームカメラ切替でテンポラル再構築が揺れる。
	FrameRenderer::FrameContext frame{};
	frame.cmd = cmd;
	frame.runGameSimulation = timing.runGameSimulation;
	frame.effectDeltaSeconds = timing.effectDeltaSeconds;
	m_renderer.RenderFrame(frame);
	m_currentCpuFrameProfile.sceneDrawMs = frame.sceneDrawMs;
	m_currentCpuFrameProfile.motionVectorMs = frame.motionVectorMs;
	gpuProfiler.End(cmd, frameRenderGpuSectionId);

	{
		GpuScopedSection _gpuPresentCopy(gpuProfiler, cmd, "PresentCopy");
		Debug::CpuScope _gpuPresentCopyCpu("App/PresentCopy");
		m_renderer.DrawToBackBuffer();
	}

	// FSR3 Frame Generation: SwapChain へ中間フレームの生成を要求する。
	m_renderer.SubmitFrameGeneration(ImGuiManager::Instance().GetEditorUiVisible());

	// ReleaseでもImGui/エディタを描画する。
	// この環境はReleaseでもホットリロード、ノード、GameScreenを使う前提。
	{ Debug::CpuScope _cpuScope("App/ImGuiManager::Editor_Draw"); ImGuiManager::Instance().Editor_Draw(cmd); }
	{ Debug::CpuScope _cpuScope("App/Dx12Device::EndFrame"); Dx12Device::Instance().EndFrame(); }
}

// CPU 待ち時間・DXR・GPU 合計時間をこのフレームのプロファイルへ入れ、表示用に確定する。
void Application::RecordCpuFrameProfile()
{
	const auto& waits = Dx12Device::Instance().GetLastCpuWaitStats();
	m_currentCpuFrameProfile.dxgiFrameLatencyWaitMs = waits.dxgiFrameLatencyWaitMs;
	m_currentCpuFrameProfile.fenceWaitMs = waits.fenceWaitMs;
	m_currentCpuFrameProfile.presentMs = waits.presentMs;

	const auto& dxrCpu = DxrReflection::InstanceRef().GetLastCpuProfile();
	m_currentCpuFrameProfile.dxrBuildMs = dxrCpu.buildTlasMs;
	m_currentCpuFrameProfile.dxrDispatchMs = dxrCpu.dispatchRecordMs;
	m_currentCpuFrameProfile.dxrCompositeMs = dxrCpu.compositeRecordMs;

	double gpuTotalMs = 0.0;
	for (const auto& section : Dx12Device::Instance().GetGpuProfiler().GetLastResults())
	{
		if (section.name == "FrameRender")
		{
			gpuTotalMs = section.ms;
			break;
		}
	}
	m_currentCpuFrameProfile.gpuTotalMs = gpuTotalMs;
	m_lastCpuFrameProfile = m_currentCpuFrameProfile;
}








void Application::QueueWindowSizeChange(uint32_t width, uint32_t height, bool fullScreen)
{
	if (fullScreen)
	{
		const RECT monitor = Win32AppWindow::GetPrimaryMonitorRect();
		width = static_cast<uint32_t>((std::max)(LONG(1), monitor.right - monitor.left));
		height = static_cast<uint32_t>((std::max)(LONG(1), monitor.bottom - monitor.top));
	}

	width = (std::max)(uint32_t(320), width);
	height = (std::max)(uint32_t(240), height);

	if (!fullScreen)
	{
		// ウィンドウはタイトルバーを含めて作業領域に収まる大きさまで（大きい時は 16:9 のまま縮める）。
		RECT work{};
		::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
		const float maxW = static_cast<float>((std::max)(LONG(640), work.right - work.left));
		const float maxH = static_cast<float>((std::max)(LONG(360), work.bottom - work.top - 40));
		const float fit = (std::min)({ 1.0f, maxW / static_cast<float>(width), maxH / static_cast<float>(height) });
		width = static_cast<uint32_t>(static_cast<float>(width) * fit) & ~1u;
		height = static_cast<uint32_t>(static_cast<float>(height) * fit) & ~1u;
	}

	m_pendingWindowWidth = width;
	m_pendingWindowHeight = height;
	m_pendingWindowFullScreen = fullScreen;
	m_pendingWindowSizeChange = true;
}

void Application::ApplyRuntimeDisplaySettingRequests()
{
	RuntimeDisplaySettings::WindowSizeRequest windowRequest{};
	if (RuntimeDisplaySettings::ConsumeWindowSizeRequest(windowRequest))
	{
		QueueWindowSizeChange(windowRequest.width, windowRequest.height, windowRequest.fullScreen);
	}

	RuntimeDisplaySettings::FramePacingRequest pacingRequest{};
	if (RuntimeDisplaySettings::ConsumeFramePacingRequest(pacingRequest))
	{
		m_framePacingMode = ToApplicationFramePacingMode(pacingRequest.mode);
		m_dxgiFrameLatencyPreset = ToApplicationLatencyPreset(pacingRequest.latencyPreset);
		m_appliedFrameLimiterTargetFps = -1.0;
	}
}

bool Application::ApplyPendingWindowSizeChange()
{
	// 解像度倍率（アップスケーリング）の変更による内部 RT の作り直しは、ウィンドウ変更の要求とは別に毎フレーム見る。
	// （以前は FrameRenderer が「今の大きさ」でウィンドウ変更を要求して代用していたため、
	//   同じフレームに出た新しい解像度の要求を上書きして、解像度が反映されないことがあった）
	const bool renderScaleRecreate = m_renderer.ConsumeRenderScaleRecreateRequest();

	if (!m_pendingWindowSizeChange)
	{
		if (!renderScaleRecreate)
			return true;
		Dx12Device::Instance().WaitForGpu();
		if (!m_renderer.RecreateSizeDependentResources(m_width, m_height))
		{
			Debug::Logger::Instance().Error("Window", "Render target recreate failed for render scale %.2f", m_renderer.GetRenderScale());
			return false;
		}
		FpsCounter::Instance().ResetTiming();
		return true;
	}

	uint32_t width = m_pendingWindowWidth;
	uint32_t height = m_pendingWindowHeight;
	const bool fullScreen = m_pendingWindowFullScreen;
	m_pendingWindowSizeChange = false;

	// 「今と同じ」の判定は、覚えている大きさ（m_width/m_height）に加えて実際のクライアント領域でも確かめる。
	RECT currentClient{};
	const bool clientMatches = ::GetClientRect(m_hWnd, &currentClient) &&
		static_cast<uint32_t>(currentClient.right - currentClient.left) == width &&
		static_cast<uint32_t>(currentClient.bottom - currentClient.top) == height;

	if (width == m_width && height == m_height && fullScreen == m_windowFullScreen && clientMatches)
	{
		// ウィンドウサイズが同じでも、renderScale が変わったなら内部解像度の RT を作り直す。
		// 以前はここで return していたため、renderScale の変更が反映されなかった。
		if (!renderScaleRecreate)
			return true;
		Dx12Device::Instance().WaitForGpu();
		if (!m_renderer.RecreateSizeDependentResources(m_width, m_height))
		{
			Debug::Logger::Instance().Error("Window", "Render target recreate failed for render scale %.2f", m_renderer.GetRenderScale());
			return false;
		}
		FpsCounter::Instance().ResetTiming();
		return true;
	}

	Dx12Device::Instance().WaitForGpu();

	bool windowOk = false;
	if (fullScreen)
	{
		windowOk = Win32AppWindow::SetBorderlessFullscreen(m_hWnd);
	}
	else
	{
		windowOk = Win32AppWindow::SetWindowedClientSize(m_hWnd, width, height, false);
	}
	if (!windowOk)
	{
		Debug::Logger::Instance().Warn("Window", "Failed to apply window placement. Continuing with DXGI resize.");
	}

	// Windows はウィンドウの大きさを最大トラックサイズなどで丸めることがある。
	// 要求した値ではなく実際のクライアント領域に SwapChain と RT を合わせ、絵が伸び縮みしないようにする。
	RECT appliedClient{};
	if (::GetClientRect(m_hWnd, &appliedClient))
	{
		const LONG cw = appliedClient.right - appliedClient.left;
		const LONG ch = appliedClient.bottom - appliedClient.top;
		if (cw > 0 && ch > 0 && (static_cast<uint32_t>(cw) != width || static_cast<uint32_t>(ch) != height))
		{
			Debug::Logger::Instance().Warn("Window", "Requested client %ux%u, actual %ldx%ld. Using actual size.",
				width, height, cw, ch);
			width = static_cast<uint32_t>(cw);
			height = static_cast<uint32_t>(ch);
		}
	}

	// 今の表示サイズを覚えておく。以前はここを更新していなかったため、
	// 「起動時と同じ解像度へ戻す」変更が「変化なし」と判定されて反映されなかった。
	m_width = width;
	m_height = height;
	m_windowFullScreen = fullScreen;
	m_renderer.SetDisplayMode(m_width, m_height, m_windowFullScreen);
	if (!Dx12Device::Instance().Resize(width, height))
	{
		Debug::Logger::Instance().Error("Window", "Dx12Device resize failed: %ux%u", width, height);
		return false;
	}

	if (!m_renderer.RecreateSizeDependentResources(width, height))
	{
		Debug::Logger::Instance().Error("Window", "Render target recreate failed: %ux%u", width, height);
		return false;
	}

	FpsCounter::Instance().ResetTiming();
	return true;
}

bool Application::CreateDevice()
{
	// HDR10 出力は任意。非対応環境では Dx12Device 側で SDR にフォールバックする。
	Dx12Device::Instance().SetHDR10OutputRequested(m_renderer.PrefersHdr10Output());

	// デバイス初期化
	if (!Dx12Device::Instance().Init(m_hWnd, m_width, m_height))
	{
		MessageBoxA(m_hWnd, "Dx12Device::Init failed. See Visual Studio Output for D3D12 errors.", "D3D12 Init Error", MB_OK | MB_ICONERROR);
		return false;
	}
	if (!ShaderManager::Instance().Init())
		return false;
	// 保存済みの時刻・天候を反映し、起動時の空 (HDRI / 手続き型 IBL) を用意する。
	m_renderer.Environment().LoadStartupSky(m_hWnd);

	// 内部解像度の RT・画面空間エフェクト・FSR3 など、描画パイプラインの GPU リソースを作る。
	if (!m_renderer.Initialize())
		return false;

	// UI
	if (!ImGuiManager::Instance().Init(m_hWnd, Dx12Device::Instance().GetDevice()))
	{
		Debug::Logger::Instance().Error("ImGui", "ImGuiManager initialization failed.");
		return false;
	}
	ImGuiManager::Instance().SetRenderTechUiCallback([this]()
		{
			m_renderSettingsWindow.DrawRenderTechnologyWindow(m_renderer, MakeRenderSettingsHost());
		});

	if (auto weatherHdriEditor = ImGuiManager::Instance().GetEditor<WeatherHdriEditor>())
	{
		weatherHdriEditor->BindEnvironment(m_renderer.Environment(), m_hWnd);
	}
	// 描画パイプラインの決まった位置でエディタの処理を呼んでもらう (基盤はエディタを直接知らない)。
	FrameRenderer::EditorHooks editorHooks;
	editorHooks.preDrawFreeCamera = []()
		{
			if (auto freeCamera = ImGuiManager::Instance().GetEditor<FreeCameraEditor>())
				freeCamera->PreDraw();
		};
	editorHooks.preDrawEditor = []() { ImGuiManager::Instance().PreDraw(); };
	editorHooks.isFreeCameraActive = []()
		{
			auto freeCamera = ImGuiManager::Instance().GetEditor<FreeCameraEditor>();
			return freeCamera && freeCamera->IsActiveCameraForFrame();
		};
	// Game ビューには HDR の PostRT ではなく、トーンマップ済み LDR プレビューを表示する。
	editorHooks.setGameViewTexture = [](Texture* texture, uint32_t width, uint32_t height)
		{
			if (auto gameScreen = ImGuiManager::Instance().GetEditor<GameScreen>())
				gameScreen->SetViewTexture(texture, width, height);
		};
	editorHooks.setGameViewTexture(&m_renderer.GetEditorPreviewTexture(), m_width, m_height);
	m_renderer.SetEditorHooks(std::move(editorHooks));


	// Effekseer管理（DX12）
	EffekseerManagerDX12::Instance().Init(
		(int)m_renderer.GetInternalWidth(),
		(int)m_renderer.GetInternalHeight(),
		FrameRenderer::kSceneColorFormat,
		DXGI_FORMAT_D32_FLOAT);

	m_renderer.ApplyStartupQuality();

	// 設定画面で保存した設定を読み込み、起動時の描画設定の上に重ねる。
	InitUserSettings();

	// Persist all graphics PSOs created during cold startup before Visual Studio can terminate the process.
	// This makes Stop Debugging -> F5 reuse the D3D12 pipeline library on the next process.
	FlushGraphicsPipelineStateDiskCache();

	return true;
}




















// =====================================================================
// 設定画面（UserSettings）の反映
// =====================================================================
void Application::InitUserSettings()
{
	uint32_t caps = UserSettings::Cap_FrameGeneration;
	// ボリュームフォグは TAA/Temporal の履歴を使わないので、Release direct-run でも有効にできる。
	// （以前は Cap_AdvancedEffects に含まれていたため、Release x64 では設定を ON にしても常に無効だった）
	caps |= UserSettings::Cap_VolumetricFog;
#if !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
	// Release direct-run は起動安定性のため重いポスト処理と DXR を使わない構成にしている。
	caps |= UserSettings::Cap_AdvancedEffects;
	if (DxrReflection::InstanceRef().IsSupported())
		caps |= UserSettings::Cap_RayTracing;
#endif
	UserSettings::SetCapabilities(caps);

	m_userSettingsDefaultUseFSR3 = m_renderer.IsFsr3Enabled();
	m_userSettingsFileLoaded = UserSettings::Load();

	// ベンチマークは自分で描画設定を切り替えるので、保存された設定を重ねない。
	// （PROJECT1_BENCH=load は演出確認用なので、保存された設定をそのまま使う）
	wchar_t bench[16] = {};
	wchar_t useSettings[8] = {};
	const bool benchUsesSettings = GetEnvironmentVariableW(L"PROJECT1_BENCH_USE_SETTINGS", useSettings, 8) > 0 && useSettings[0] != L'0';
	if (!benchUsesSettings && GetEnvironmentVariableW(L"PROJECT1_BENCH", bench, 16) > 0 && std::wstring(bench) != L"load")
	{
		m_appliedUserSettingsSerial = UserSettings::Serial();
		Debug::Logger::Instance().Info("UserSettings", "Benchmark mode: saved user settings are not applied.");
		return;
	}
	ApplyUserSettings(true);
}

void Application::ApplyUserSettings(bool startup)
{
	const uint64_t serial = UserSettings::Serial();
	if (!startup && serial == m_appliedUserSettingsSerial)
		return;

	const bool first = m_appliedUserSettingsSerial == 0;
	static UserSettings::Data s_applied{};
	const UserSettings::Data d = UserSettings::Get();
	const UserSettings::Data& prev = s_applied;
	m_appliedUserSettingsSerial = serial;

	// ---- 画面 ----
	// 保存ファイルが無い最初の起動では、今までのウィンドウ・フレームレートのまま始める。
	const bool applyDisplay = !startup || m_userSettingsFileLoaded;
	if (applyDisplay && (first || d.windowMode != prev.windowMode || d.windowWidth != prev.windowWidth || d.windowHeight != prev.windowHeight))
	{
		if (d.windowMode == UserSettings::WindowMode_Fullscreen)
		{
			RuntimeDisplaySettings::RequestWindowSize(0, 0, true);
		}
		else
		{
			const UserSettings::WindowSize size = UserSettings::ResolveWindowSize(d);
			RuntimeDisplaySettings::RequestWindowSize(size.width, size.height, false);
		}
	}
	if (applyDisplay && (first || d.frameRateLimit != prev.frameRateLimit || d.vsync != prev.vsync))
	{
		FramePacingMode mode = FramePacingMode::Fixed60;
		if (d.vsync)
		{
			mode = FramePacingMode::VSync;
		}
		else
		{
			switch (d.frameRateLimit)
			{
			case UserSettings::FrameRate_30:        mode = FramePacingMode::Fixed30; break;
			case UserSettings::FrameRate_120:       mode = FramePacingMode::Fixed120; break;
			case UserSettings::FrameRate_144:       mode = FramePacingMode::Fixed144; break;
			case UserSettings::FrameRate_Unlimited: mode = FramePacingMode::Unlimited; break;
			case UserSettings::FrameRate_60:
			default:                                mode = FramePacingMode::Fixed60; break;
			}
		}
		m_framePacingMode = mode;
		m_appliedFrameLimiterTargetFps = -1.0;
	}

	// ---- グラフィック ----
	m_renderer.ApplyUserGraphicsSettings(d, prev, first, m_userSettingsDefaultUseFSR3);

	s_applied = d;
	if (!first)
	{
		Debug::Logger::Instance().Info("UserSettings",
			"Applied: windowMode=%d size=%ux%u fps=%d vsync=%d bright=%.2f upscale=%d fg=%d shadow=%d ao=%d gi=%d fog=%d rt=%d",
			d.windowMode, d.windowWidth, d.windowHeight, d.frameRateLimit, d.vsync ? 1 : 0, d.brightness, d.upscaling, d.frameGeneration ? 1 : 0,
			d.shadowQuality, d.ambientOcclusion ? 1 : 0, d.indirectLighting ? 1 : 0, d.volumetricFog ? 1 : 0,
			d.rayTracedReflections ? 1 : 0);
	}
}

RenderSettingsWindow::Host Application::MakeRenderSettingsHost()
{
	RenderSettingsWindow::Host host{};
	host.hwnd = m_hWnd;
	host.width = m_width;
	host.height = m_height;
	host.windowFullScreen = m_windowFullScreen;
	host.pendingWindowSizeChange = m_pendingWindowSizeChange;
	host.pendingWindowWidth = m_pendingWindowWidth;
	host.pendingWindowHeight = m_pendingWindowHeight;
	host.pendingWindowFullScreen = m_pendingWindowFullScreen;
	host.framePacingMode = &m_framePacingMode;
	host.dxgiFrameLatencyPreset = &m_dxgiFrameLatencyPreset;
	host.lastCpuFrameProfile = &m_lastCpuFrameProfile;
	host.cpuScopeProfilerFrames = &m_cpuScopeProfilerFrames;
	return host;
}
