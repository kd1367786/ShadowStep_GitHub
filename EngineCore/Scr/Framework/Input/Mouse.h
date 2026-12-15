#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include "Framework/Core/EngineCoreAPI.h"

#ifdef MOUSE
#undef MOUSE
#endif
#define MOUSE C_MouseInput::GetInstance()

enum class MouseButton : int
{
	Left = 0,
	Right = 1,
	Middle = 2,
	X1 = 3,
	X2 = 4,
};

class ENGINECORE_API C_MouseInput
{
public:
	C_MouseInput() = default;
	~C_MouseInput() = default;

	// 毎フレーム1回だけ呼ぶ。Keyとは別にマウスボタンとスクリーン座標を更新する。
	void Update();

	// Win32メッセージからRaw Inputを拾う。TPS/FPS用のカーソル固定中だけ相対移動量として使う。
	void HandleWindowMessage(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

	bool ButtonOne(MouseButton button) const;
	bool ButtonPush(MouseButton button) const;
	bool ButtonUp(MouseButton button) const;

	POINT GetScreenPosition() const;
	POINT GetPreviousScreenPosition() const;
	POINT GetScreenDelta() const;

	// カーソル固定ECSなどがSetCursorPosでワープさせた時に、
	// 次フレームの差分がワープ分で反転しないよう内部座標だけ同期する。
	void NotifyCursorWarpForNextFrame(POINT newScreenPosition);
	// ロック開始直後など、大きな初回差分をTPS/FPSへ渡したくない時に使う。
	void OverrideCurrentFrameDelta(int deltaX, int deltaY);

	// TPS/FPS用の相対マウス入力。固定中はGetCursorPosの整数座標差分ではなくRaw Inputの相対移動量を使う。
	bool SetRelativeMouseMode(bool enabled, HWND hwnd = nullptr);
	bool IsRelativeMouseMode() const;
	void ClearRelativeMouseDelta();

	// OSカーソル状態。Play終了・シーン切替時に、MouseCursor ECS由来の非表示/固定を確実に戻す。
	bool IsSystemCursorVisible() const;
	bool IsCursorClipActive() const;
	void SetSystemCursorVisible(bool visible);

	// 各システムが SetSystemCursorVisible で望んだ表示（パッド操作中・自前カーソル中に OS を隠していても変わらない）。
	bool IsCursorRequestedVisible() const;
	// ゲームが自前のカーソル絵（SoftwareCursor）を描いている間は true にして、OS のカーソルを隠す。
	void SetSoftwareCursorActive(bool active);
	bool IsSoftwareCursorActive() const;
	// パッド操作中 / 自前カーソル中の OS カーソルの隠し方を今の状態に合わせ直す（Update からも毎フレーム呼ぶ）。
	void RefreshOsCursorOverride();
	void ForceReleaseCursorCapture(bool showCursor = true);
	// シーン遷移などで、押しっぱなし/離した瞬間の入力が次シーンへ持ち越されないようにする。
	void ClearButtonStates();

	int GetScreenX() const;
	int GetScreenY() const;
	int GetDeltaX() const;
	int GetDeltaY() const;

	static C_MouseInput& GetInstance();

private:
	static int ToVirtualKey(MouseButton button);
};
