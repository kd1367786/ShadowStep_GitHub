#include "Pch.h"
#include "Framework/Platform/Win32AppWindow.h"

namespace
{
	Win32AppWindow::MessageHandler g_messageHandler = nullptr;

	LRESULT CALLBACK AppWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		if (g_messageHandler && g_messageHandler(hWnd, msg, wParam, lParam))
			return 1;

		switch (msg)
		{
		case WM_ERASEBKGND:
			// 画面は D3D12 の SwapChain だけで描く。GDI の背景塗り（以前は白）を挟むと、
			// 表示直後やサイズ変更時に一瞬白く光るので塗らない。
			return 1;

		case WM_DESTROY:
			::PostQuitMessage(0);
			return 0;

		default:
			break;
		}

		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	}
}

namespace Win32AppWindow
{
	RECT GetPrimaryMonitorRect()
	{
		POINT point{ 0, 0 };
		HMONITOR monitor = ::MonitorFromPoint(point, MONITOR_DEFAULTTOPRIMARY);

		MONITORINFO info{};
		info.cbSize = sizeof(info);
		if (monitor && ::GetMonitorInfoW(monitor, &info))
			return info.rcMonitor;

		RECT rect{};
		rect.left = 0;
		rect.top = 0;
		rect.right = ::GetSystemMetrics(SM_CXSCREEN);
		rect.bottom = ::GetSystemMetrics(SM_CYSCREEN);
		return rect;
	}

	namespace
	{
		HWND g_mainWindow = nullptr;
	}

	HWND GetMainWindow()
	{
		return g_mainWindow;
	}

	void SetMainWindow(HWND hWnd)
	{
		g_mainWindow = hWnd;
	}

	HWND Create(const CreateDesc& desc)
	{
		if (!desc.instance || desc.width == 0 || desc.height == 0)
			return nullptr;

		g_messageHandler = desc.messageHandler;

		WNDCLASSEXW wc{};
		wc.cbSize = sizeof(WNDCLASSEXW);
		wc.style = CS_HREDRAW | CS_VREDRAW;
		wc.lpfnWndProc = AppWndProc;
		wc.hInstance = desc.instance;
		wc.hCursor = ::LoadCursor(nullptr, IDC_ARROW);
		wc.hIcon = ::LoadIcon(nullptr, IDI_APPLICATION);
		// 万一 GDI で塗られる場合も白ではなく黒にする（起動時の白飛び対策）。
		wc.hbrBackground = static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH));
		wc.lpszClassName = desc.className;

		if (!::RegisterClassExW(&wc))
		{
			const DWORD error = ::GetLastError();
			if (error != ERROR_CLASS_ALREADY_EXISTS)
				return nullptr;
		}

		const DWORD style = desc.fullScreen
			? WS_POPUP
			: (desc.allowResize
				? WS_OVERLAPPEDWINDOW
				: (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX));
		constexpr DWORD exStyle = 0;

		RECT rect{ 0, 0, static_cast<LONG>(desc.width), static_cast<LONG>(desc.height) };
		if (!desc.fullScreen)
			::AdjustWindowRect(&rect, style, FALSE);

		HWND hWnd = ::CreateWindowExW(
			exStyle,
			desc.className,
			desc.title,
			style,
			desc.fullScreen ? 0 : CW_USEDEFAULT,
			desc.fullScreen ? 0 : CW_USEDEFAULT,
			desc.fullScreen ? static_cast<int>(desc.width) : static_cast<int>(rect.right - rect.left),
			desc.fullScreen ? static_cast<int>(desc.height) : static_cast<int>(rect.bottom - rect.top),
			nullptr,
			nullptr,
			desc.instance,
			nullptr);

		if (!hWnd) return nullptr;

		if (desc.fullScreen)
		{
			SetBorderlessFullscreen(hWnd, desc.showOnCreate);
		}

		if (desc.showOnCreate)
		{
			::ShowWindow(hWnd, SW_SHOW);
			::UpdateWindow(hWnd);
		}
		if (!GetMainWindow()) SetMainWindow(hWnd);
		return hWnd;
	}
	bool SetWindowedClientSize(HWND hWnd, uint32_t width, uint32_t height, bool allowResize, bool show)
	{
		if (!hWnd || width == 0 || height == 0)
			return false;

		const DWORD style = allowResize
			? WS_OVERLAPPEDWINDOW
			: (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX);
		constexpr DWORD exStyle = 0;

		RECT rect{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
		::AdjustWindowRectEx(&rect, style, FALSE, exStyle);

		::SetWindowLongPtrW(hWnd, GWL_STYLE, static_cast<LONG_PTR>(style));
		::SetWindowLongPtrW(hWnd, GWL_EXSTYLE, static_cast<LONG_PTR>(exStyle));

		const int windowW = static_cast<int>(rect.right - rect.left);
		const int windowH = static_cast<int>(rect.bottom - rect.top);

		RECT monitor = GetPrimaryMonitorRect();
		const int monW = static_cast<int>(monitor.right - monitor.left);
		const int monH = static_cast<int>(monitor.bottom - monitor.top);
		const int x = monitor.left + (std::max)(0, (monW - windowW) / 2);
		const int y = monitor.top + (std::max)(0, (monH - windowH) / 2);

		if (show) ::ShowWindow(hWnd, SW_RESTORE);
		return ::SetWindowPos(
			hWnd,
			HWND_NOTOPMOST,
			x,
			y,
			windowW,
			windowH,
			SWP_FRAMECHANGED | (show ? SWP_SHOWWINDOW : SWP_NOACTIVATE)) != FALSE;
	}

	bool SetBorderlessFullscreen(HWND hWnd, bool show)
	{
		if (!hWnd)
			return false;

		const RECT monitor = GetPrimaryMonitorRect();
		::SetWindowLongPtrW(hWnd, GWL_STYLE, static_cast<LONG_PTR>(WS_POPUP));
		::SetWindowLongPtrW(hWnd, GWL_EXSTYLE, 0);
		if (show) ::ShowWindow(hWnd, SW_RESTORE);
		return ::SetWindowPos(
			hWnd,
			HWND_TOP,
			monitor.left,
			monitor.top,
			static_cast<int>(monitor.right - monitor.left),
			static_cast<int>(monitor.bottom - monitor.top),
			SWP_FRAMECHANGED | (show ? SWP_SHOWWINDOW : SWP_NOACTIVATE)) != FALSE;
	}

	void ShowMainWindow(HWND hWnd)
	{
		if (!hWnd || ::IsWindowVisible(hWnd))
			return;

		::ShowWindow(hWnd, SW_SHOWNORMAL);
		::SetForegroundWindow(hWnd);
		::SetFocus(hWnd);
	}
}
