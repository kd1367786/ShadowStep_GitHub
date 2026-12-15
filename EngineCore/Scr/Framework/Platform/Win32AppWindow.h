#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <Windows.h>
#include <cstdint>

namespace Win32AppWindow
{
	// 既定のウィンドウタイトル。ゲーム名はアプリ側（CreateDesc::title）で渡す。
	inline constexpr const wchar_t* kDefaultTitle = L"DX12 Engine";

	using MessageHandler = bool (*)(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

	struct CreateDesc
	{
		HINSTANCE instance = nullptr;
		uint32_t width = 1280;
		uint32_t height = 720;
		bool fullScreen = false;
		bool allowResize = false;
		const wchar_t* title = kDefaultTitle;
		const wchar_t* className = L"DX12AppWindowClass";
		MessageHandler messageHandler = nullptr;
		// false の場合は非表示で作成する。起動時の重い初期化中に白/空の画面を見せないよう、
		// 最初の完成フレームを描いた後で ShowMainWindow() を呼んで表示する。
		bool showOnCreate = true;
	};

	ENGINECORE_API RECT GetPrimaryMonitorRect();
	// 作成に成功し、まだメインウィンドウが無ければメインウィンドウとして記録する。
	ENGINECORE_API HWND Create(const CreateDesc& desc);
	// アプリのメインウィンドウ（Runtime がカーソル固定などに使う）。エディタの有無に依存しない。
	ENGINECORE_API HWND GetMainWindow();
	ENGINECORE_API void SetMainWindow(HWND hWnd);
	// show=false の場合は位置・大きさだけ変え、非表示のウィンドウを表示しない。
	ENGINECORE_API bool SetWindowedClientSize(HWND hWnd, uint32_t width, uint32_t height, bool allowResize = false, bool show = true);
	ENGINECORE_API bool SetBorderlessFullscreen(HWND hWnd, bool show = true);
	// 非表示で作成したウィンドウを表示し、前面に出す。
	ENGINECORE_API void ShowMainWindow(HWND hWnd);
}
