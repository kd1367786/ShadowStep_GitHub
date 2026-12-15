#include "Mouse.h"
#include "Key.h"
#include <cstdlib>

namespace
{
	constexpr int kMouseButtonCount = 5;
	std::array<bool, kMouseButtonCount> g_prevMouseState{};
	std::array<bool, kMouseButtonCount> g_nowMouseState{};
	POINT g_prevScreenPos{};
	POINT g_nowScreenPos{};
	POINT g_screenDelta{};

	// Raw InputはSetCursorPosによる中央戻しの影響を受けないため、
	// Release時の高FPSでもTPS/FPS視点が1px単位で階段状になりにくい。
	POINT g_rawAccumDelta{};
	bool g_relativeMouseMode = false;
	bool g_rawInputRegistered = false;
	HWND g_rawInputHwnd = nullptr;

	void ClearRawAccumulatedDelta()
	{
		g_rawAccumDelta = POINT{};
	}

	// 各システムが望むカーソルの表示（SetSystemCursorVisible で受け取った値）と、
	// それとは別に OS のカーソルを上から隠しているか（パッド操作中 / ゲームが自前のカーソル絵を描いている間）。
	bool g_requestedCursorVisible = true;
	bool g_osCursorOverridden = false;
	bool g_softwareCursorActive = false;

	bool OsCursorShowing()
	{
#if defined(_WIN32)
		CURSORINFO info{};
		info.cbSize = sizeof(info);
		if (::GetCursorInfo(&info)) return (info.flags & CURSOR_SHOWING) != 0;
#endif
		return true;
	}

	void ApplyOsCursorVisible(bool visible)
	{
#if defined(_WIN32)
		if (OsCursorShowing() == visible) return;
		if (visible)
		{
			for (int guard = 0; guard < 64 && ::ShowCursor(TRUE) < 0; ++guard) {}
		}
		else
		{
			for (int guard = 0; guard < 64 && ::ShowCursor(FALSE) >= 0; ++guard) {}
		}
#else
		(void)visible;
#endif
	}
}


C_MouseInput& C_MouseInput::GetInstance()
{
	static C_MouseInput instance;
	return instance;
}

int C_MouseInput::ToVirtualKey(MouseButton button)
{
	switch (button)
	{
	case MouseButton::Left:   return VK_LBUTTON;
	case MouseButton::Right:  return VK_RBUTTON;
	case MouseButton::Middle: return VK_MBUTTON;
	case MouseButton::X1:     return VK_XBUTTON1;
	case MouseButton::X2:     return VK_XBUTTON2;
	default:                  return VK_LBUTTON;
	}
}

void C_MouseInput::Update()
{
	g_prevScreenPos = g_nowScreenPos;
	::GetCursorPos(&g_nowScreenPos);

	const POINT cursorDelta{ g_nowScreenPos.x - g_prevScreenPos.x, g_nowScreenPos.y - g_prevScreenPos.y };

	if (g_relativeMouseMode && g_rawInputRegistered)
	{
		// カーソル固定中はRaw Inputを優先する。
		// ただし環境やフォーカス状態によってWM_INPUTが来ないフレームがあると、
		// 中央固定中のTPS/FPSカメラが動かなく見える。
		// その場合だけGetCursorPos差分へフォールバックする。
		if (g_rawAccumDelta.x != 0 || g_rawAccumDelta.y != 0)
		{
			g_screenDelta = g_rawAccumDelta;
		}
		else
		{
			g_screenDelta = cursorDelta;
		}
		ClearRawAccumulatedDelta();
	}
	else
	{
		g_screenDelta = cursorDelta;
	}

	bool mouseActivity = false;
	for (int i = 0; i < kMouseButtonCount; ++i)
	{
		g_prevMouseState[static_cast<size_t>(i)] = g_nowMouseState[static_cast<size_t>(i)];
		const int vk = ToVirtualKey(static_cast<MouseButton>(i));
		g_nowMouseState[static_cast<size_t>(i)] = ((::GetAsyncKeyState(vk) & 0x8000) != 0);
		if (g_nowMouseState[static_cast<size_t>(i)] && !g_prevMouseState[static_cast<size_t>(i)]) mouseActivity = true;
	}

	// 手の震え程度の小さな動きでは、パッドの操作案内をキーボード表示へ戻さない。
	if (std::abs(g_screenDelta.x) + std::abs(g_screenDelta.y) >= 4) mouseActivity = true;
	if (mouseActivity) C_Key::GetInstance().NotifyKeyboardMouseActivity();

	RefreshOsCursorOverride();
}

// パッドで操作している間と、ゲームが自前のカーソル絵（SoftwareCursor）を描いている間は OS のカーソルを消す。
// どちらでもなくなったら、各システムが望んでいた表示（g_requestedCursorVisible）へ戻す。
void C_MouseInput::RefreshOsCursorOverride()
{
	const bool hideOs = C_Key::GetInstance().IsGamepadActive() || g_softwareCursorActive;
	if (hideOs != g_osCursorOverridden)
	{
		g_osCursorOverridden = hideOs;
		ApplyOsCursorVisible(g_requestedCursorVisible && !g_osCursorOverridden);
	}
	else if (g_osCursorOverridden && OsCursorShowing())
	{
		// ShowCursor を直接呼ぶ所（エディタの視点操作の解除など）で出されても、隠している間は消したままにする。
		ApplyOsCursorVisible(false);
	}
}

void C_MouseInput::SetSoftwareCursorActive(bool active)
{
	if (g_softwareCursorActive == active) return;
	g_softwareCursorActive = active;
	RefreshOsCursorOverride();
}

bool C_MouseInput::IsSoftwareCursorActive() const
{
	return g_softwareCursorActive;
}

bool C_MouseInput::IsCursorRequestedVisible() const
{
	return g_requestedCursorVisible;
}


void C_MouseInput::HandleWindowMessage(HWND /*hWnd*/, UINT msg, WPARAM /*wParam*/, LPARAM lParam)
{
#if defined(_WIN32)
	if (msg != WM_INPUT || !g_relativeMouseMode || !g_rawInputRegistered)
	{
		return;
	}

	UINT size = 0;
	if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0)
	{
		return;
	}

	std::vector<BYTE> buffer(size);
	if (::GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size)
	{
		return;
	}

	const RAWINPUT* raw = reinterpret_cast<const RAWINPUT*>(buffer.data());
	if (!raw || raw->header.dwType != RIM_TYPEMOUSE)
	{
		return;
	}

	const RAWMOUSE& mouse = raw->data.mouse;
	if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0)
	{
		// 絶対座標デバイスはTPS/FPSの相対移動には使わない。
		return;
	}

	g_rawAccumDelta.x += mouse.lLastX;
	g_rawAccumDelta.y += mouse.lLastY;
#else
	(void)msg;
	(void)lParam;
#endif
}

bool C_MouseInput::ButtonOne(MouseButton button) const
{
	const int i = static_cast<int>(button);
	if (i < 0 || i >= kMouseButtonCount) return false;
	return g_nowMouseState[static_cast<size_t>(i)] && !g_prevMouseState[static_cast<size_t>(i)];
}

bool C_MouseInput::ButtonPush(MouseButton button) const
{
	const int i = static_cast<int>(button);
	if (i < 0 || i >= kMouseButtonCount) return false;
	return g_nowMouseState[static_cast<size_t>(i)];
}

bool C_MouseInput::ButtonUp(MouseButton button) const
{
	const int i = static_cast<int>(button);
	if (i < 0 || i >= kMouseButtonCount) return false;
	return !g_nowMouseState[static_cast<size_t>(i)] && g_prevMouseState[static_cast<size_t>(i)];
}

POINT C_MouseInput::GetScreenPosition() const
{
	return g_nowScreenPos;
}

POINT C_MouseInput::GetPreviousScreenPosition() const
{
	return g_prevScreenPos;
}

POINT C_MouseInput::GetScreenDelta() const
{
	return g_screenDelta;
}

void C_MouseInput::NotifyCursorWarpForNextFrame(POINT newScreenPosition)
{
	g_nowScreenPos = newScreenPosition;
}

void C_MouseInput::OverrideCurrentFrameDelta(int deltaX, int deltaY)
{
	g_screenDelta.x = deltaX;
	g_screenDelta.y = deltaY;
	ClearRawAccumulatedDelta();
}


bool C_MouseInput::SetRelativeMouseMode(bool enabled, HWND hwnd)
{
#if defined(_WIN32)
	if (enabled)
	{
		if (!hwnd)
		{
			return false;
		}

		if (g_relativeMouseMode && g_rawInputRegistered && g_rawInputHwnd == hwnd)
		{
			return true;
		}

		RAWINPUTDEVICE rid{};
		rid.usUsagePage = 0x01;
		rid.usUsage = 0x02;
		rid.dwFlags = 0;
		rid.hwndTarget = hwnd;

		const bool ok = (::RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE);
		g_relativeMouseMode = ok;
		g_rawInputRegistered = ok;
		g_rawInputHwnd = ok ? hwnd : nullptr;
		ClearRawAccumulatedDelta();
		return ok;
	}

	if (g_rawInputRegistered)
	{
		RAWINPUTDEVICE rid{};
		rid.usUsagePage = 0x01;
		rid.usUsage = 0x02;
		rid.dwFlags = RIDEV_REMOVE;
		rid.hwndTarget = nullptr;
		::RegisterRawInputDevices(&rid, 1, sizeof(rid));
	}

	g_relativeMouseMode = false;
	g_rawInputRegistered = false;
	g_rawInputHwnd = nullptr;
	ClearRawAccumulatedDelta();
	return true;
#else
	(void)enabled;
	(void)hwnd;
	return false;
#endif
}

bool C_MouseInput::IsRelativeMouseMode() const
{
	return g_relativeMouseMode && g_rawInputRegistered;
}

void C_MouseInput::ClearRelativeMouseDelta()
{
	ClearRawAccumulatedDelta();
	g_screenDelta = POINT{};
}

bool C_MouseInput::IsSystemCursorVisible() const
{
	// パッド操作中に隠しているだけの時は、各システムが望んだ表示を返す（判定がぶれないように）。
	if (g_osCursorOverridden) return g_requestedCursorVisible;
#if defined(_WIN32)
	CURSORINFO info{};
	info.cbSize = sizeof(info);
	if (::GetCursorInfo(&info))
	{
		return (info.flags & CURSOR_SHOWING) != 0;
	}
#endif
	return true;
}

bool C_MouseInput::IsCursorClipActive() const
{
#if defined(_WIN32)
	RECT clip{};
	if (!::GetClipCursor(&clip)) return false;

	RECT virtualScreen{};
	virtualScreen.left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
	virtualScreen.top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
	virtualScreen.right = virtualScreen.left + ::GetSystemMetrics(SM_CXVIRTUALSCREEN);
	virtualScreen.bottom = virtualScreen.top + ::GetSystemMetrics(SM_CYVIRTUALSCREEN);

	return !::EqualRect(&clip, &virtualScreen);
#else
	return false;
#endif
}

void C_MouseInput::SetSystemCursorVisible(bool visible)
{
	g_requestedCursorVisible = visible;
	ApplyOsCursorVisible(visible && !g_osCursorOverridden);
}

void C_MouseInput::ForceReleaseCursorCapture(bool showCursor)
{
	SetRelativeMouseMode(false, nullptr);
	ClearButtonStates();
#if defined(_WIN32)
	::ClipCursor(nullptr);
	if (showCursor)
	{
		SetSystemCursorVisible(true);
	}
#endif

	POINT current{};
#if defined(_WIN32)
	::GetCursorPos(&current);
#endif
	g_prevScreenPos = current;
	g_nowScreenPos = current;
	g_screenDelta = POINT{};
}

void C_MouseInput::ClearButtonStates()
{
	for (int i = 0; i < kMouseButtonCount; ++i)
	{
		g_prevMouseState[static_cast<size_t>(i)] = false;
		g_nowMouseState[static_cast<size_t>(i)] = false;
	}
}

int C_MouseInput::GetScreenX() const
{
	return g_nowScreenPos.x;
}

int C_MouseInput::GetScreenY() const
{
	return g_nowScreenPos.y;
}

int C_MouseInput::GetDeltaX() const
{
	return g_screenDelta.x;
}

int C_MouseInput::GetDeltaY() const
{
	return g_screenDelta.y;
}
