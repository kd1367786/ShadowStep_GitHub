#include "Application/Application.h"
#include "Framework/Debug/Win32DebugExceptionFilter.h"
#include "Framework/Runtime/UserSettings.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/ContentIntegrity.h"

#include <avrt.h>

// DirectX 12 Agility SDK export.
// 既定値は ApplicationConfig.h で定義する。Mesh Shader を確実に検証しやすいよう、現在は既定で有効。
// 無効化したい場合は、プロジェクトのプリプロセッサ定義で PROJECT1_USE_D3D12_AGILITY_SDK=0 を指定する。
#ifndef PROJECT1_USE_D3D12_AGILITY_SDK
#define PROJECT1_USE_D3D12_AGILITY_SDK 1
#endif

#if PROJECT1_USE_D3D12_AGILITY_SDK
extern "C"
{
	__declspec(dllexport) extern const UINT D3D12SDKVersion = 619;
	__declspec(dllexport) extern const char* D3D12SDKPath = ".\\D3D12\\";
}
#endif

extern "C"
{
	// ハイブリッド GPU 環境では外部 GPU を優先する。
	__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
	__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace
{
	// ゲーム実行スレッドをWindowsの通常バックグラウンド処理より少し優先し、
	// ブラウザ・ダウンロード・Visual Studioが同時に動く時のスケジューリング揺れを抑える。
	// REALTIME_PRIORITY_CLASSは使わず、OSやオーディオを飢えさせない範囲に留める。
	class ScopedApplicationExecutionQos
	{
	public:
		ScopedApplicationExecutionQos()
		{
			const DWORD processPriority = ::GetPriorityClass(::GetCurrentProcess());
			if (processPriority == IDLE_PRIORITY_CLASS ||
				processPriority == BELOW_NORMAL_PRIORITY_CLASS ||
				processPriority == NORMAL_PRIORITY_CLASS)
			{
				::SetPriorityClass(::GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
			}

			const int threadPriority = ::GetThreadPriority(::GetCurrentThread());
			if (threadPriority != THREAD_PRIORITY_ERROR_RETURN && threadPriority < THREAD_PRIORITY_ABOVE_NORMAL)
			{
				::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
			}

#if defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION) && defined(PROCESS_POWER_THROTTLING_EXECUTION_SPEED)
			PROCESS_POWER_THROTTLING_STATE processPower{};
			processPower.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
			processPower.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
			processPower.StateMask = 0;
			::SetProcessInformation(
				::GetCurrentProcess(),
				ProcessPowerThrottling,
				&processPower,
				sizeof(processPower));
#endif

#if defined(THREAD_POWER_THROTTLING_CURRENT_VERSION) && defined(THREAD_POWER_THROTTLING_EXECUTION_SPEED)
			THREAD_POWER_THROTTLING_STATE threadPower{};
			threadPower.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
			threadPower.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
			threadPower.StateMask = 0;
			::SetThreadInformation(
				::GetCurrentThread(),
				ThreadPowerThrottling,
				&threadPower,
				sizeof(threadPower));
#endif

			// MMCSSのGamesプロファイルを動的に使う。avrt.libへの新しいリンク依存は増やさない。
			m_avrtModule = ::LoadLibraryW(L"avrt.dll");
			if (m_avrtModule)
			{
				using SetCharacteristicsFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
				using SetPriorityFn = BOOL(WINAPI*)(HANDLE, int);

				auto setCharacteristics = reinterpret_cast<SetCharacteristicsFn>(
					::GetProcAddress(m_avrtModule, "AvSetMmThreadCharacteristicsW"));
				auto setPriority = reinterpret_cast<SetPriorityFn>(
					::GetProcAddress(m_avrtModule, "AvSetMmThreadPriority"));

				if (setCharacteristics)
				{
					DWORD taskIndex = 0;
					m_mmcssHandle = setCharacteristics(L"Games", &taskIndex);
					if (m_mmcssHandle && setPriority)
					{
						// AVRT_PRIORITY_HIGH == 1
						setPriority(m_mmcssHandle, 1);
					}
				}
			}
		}

		~ScopedApplicationExecutionQos()
		{
			if (m_mmcssHandle && m_avrtModule)
			{
				using RevertCharacteristicsFn = BOOL(WINAPI*)(HANDLE);
				auto revertCharacteristics = reinterpret_cast<RevertCharacteristicsFn>(
					::GetProcAddress(m_avrtModule, "AvRevertMmThreadCharacteristics"));
				if (revertCharacteristics)
				{
					revertCharacteristics(m_mmcssHandle);
				}
			}

			if (m_avrtModule)
			{
				::FreeLibrary(m_avrtModule);
				m_avrtModule = nullptr;
			}
		}

		ScopedApplicationExecutionQos(const ScopedApplicationExecutionQos&) = delete;
		ScopedApplicationExecutionQos& operator=(const ScopedApplicationExecutionQos&) = delete;

	private:
		HMODULE m_avrtModule = nullptr;
		HANDLE m_mmcssHandle = nullptr;
	};
}

// アプリ全体を大きめのスタックを持つワーカースレッドで実行する。
// 循環参照や深い再帰が起きても、原因調査に必要なコールスタックを残しやすくする。
struct AppThreadArgs
{
	HINSTANCE hInst{};
	HINSTANCE hPrevInst{};
	LPWSTR cmdLine{};
	int nShow{};
};

// 署名ツール用のコマンドライン（ウィンドウやデバイスは作らずに終了する）。
//   --create-signing-key : 署名鍵を作る（初回だけ。作った後は EngineCore をビルドし直す）
//   --sign-content       : Data/ を署名する（制作者の PC は起動・終了時に自動で行うので普段は不要）
// 戻り値: 処理した場合は終了コード、該当しない場合は -1000。
static int RunSecurityCommand(LPWSTR cmdLine)
{
	const std::wstring args = cmdLine ? cmdLine : L"";
	const bool createKey = args.find(L"--create-signing-key") != std::wstring::npos;
	const bool signContent = args.find(L"--sign-content") != std::wstring::npos;
	if (!createKey && !signContent) return -1000;

	const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
	if (!projectRoot.empty()) ::SetCurrentDirectoryW(projectRoot.wstring().c_str());

	std::string message;
	const bool ok = createKey
		? Security::ContentIntegrity::CreateSigningKey(message)
		: Security::ContentIntegrity::SignContent(message);
	const std::wstring text = Win32PathUtils::Utf8ToWidePath(message.c_str());
	if (args.find(L"--quiet") == std::wstring::npos)
	{
		::MessageBoxW(nullptr, text.c_str(), createKey ? L"署名鍵の作成" : L"ゲームデータの署名",
			MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONERROR));
	}
	return ok ? 0 : 1;
}

static int AppMain(HINSTANCE hInst, HINSTANCE hPrevInst, LPWSTR cmdLine, int nShow)
{
	UNREFERENCED_PARAMETER(hPrevInst);
	UNREFERENCED_PARAMETER(nShow);

	if (const int securityResult = RunSecurityCommand(cmdLine); securityResult != -1000)
		return securityResult;

#if defined(_DEBUG)
	Win32DebugExceptionFilter::InstallIgnoreD3D12BreakOnSeverity();
#endif
	if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
		return -1;

	bool useFullscreen = false;

	uint32_t startupW = ApplicationConfig::kDefaultWindowWidth;
	uint32_t startupH = ApplicationConfig::kDefaultWindowHeight;
	{
		// 高 DPI（拡大率 125% / 150% など）の画面でも、今までと同じ見た目の大きさで開く。
		// 以前は DPI 非対応で、1280x720 で描いた画面を Windows が引き伸ばしてぼやけていた。
		// 今は実ピクセルで描くので、ウィンドウの大きさも実ピクセルで決める（作業領域に収まる 16:9）。
		// 保存された表示モード・ウィンドウサイズで最初から開く（起動直後に大きさが変わらないように）。
		// 計測（PROJECT1_BENCH=1）は毎回同じ条件にしたいので「自動」の大きさを使う。
		wchar_t bench[16] = {};
		const bool measuring = ::GetEnvironmentVariableW(L"PROJECT1_BENCH", bench, 16) > 0 && std::wstring(bench) != L"load";
		const UserSettings::Data& saved = UserSettings::Get();
		const UserSettings::WindowSize size = measuring ? UserSettings::AutoWindowSize() : UserSettings::ResolveWindowSize(saved);
		startupW = size.width;
		startupH = size.height;
		useFullscreen = !measuring && saved.windowMode == UserSettings::WindowMode_Fullscreen;
	}

	Application app;
	if (!app.Init(hInst, startupW, startupH, useFullscreen))
	{
		CoUninitialize();
		return -1;
	}

	app.Execute();

#if defined(_DEBUG)
	Win32DebugExceptionFilter::UninstallIgnoreD3D12BreakOnSeverity();
#endif

	CoUninitialize();
	return 0;
}

static DWORD WINAPI AppThreadProc(LPVOID p)
{
	ScopedApplicationExecutionQos executionQos;
	auto* a = reinterpret_cast<AppThreadArgs*>(p);
	const int r = AppMain(a->hInst, a->hPrevInst, a->cmdLine, a->nShow);
	return static_cast<DWORD>(r);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrevInst, LPWSTR cmdLine, int nShow)
{
	// 実ピクセルで描く（Windows に拡大させない）。ウィンドウを作る前に宣言する必要がある。
	if (!::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
		::SetProcessDPIAware();

	AppThreadArgs args{};
	args.hInst = hInst;
	args.hPrevInst = hPrevInst;
	args.cmdLine = cmdLine;
	args.nShow = nShow;

	// 64MB スタック
	constexpr SIZE_T kStackSize = ApplicationConfig::kWorkerThreadStackSizeBytes;
	HANDLE hThread = CreateThread(nullptr, kStackSize, AppThreadProc, &args, 0, nullptr);
	if (!hThread)
		return -1;

	WaitForSingleObject(hThread, INFINITE);
	DWORD exitCode = 0;
	GetExitCodeThread(hThread, &exitCode);
	CloseHandle(hThread);
	return static_cast<int>(exitCode);
}
