#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <Xinput.h>
#include <cstdint>

#include "Framework/Core/EngineCoreAPI.h"

#pragma comment(lib, "xinput.lib")

#ifdef KEY
#undef KEY
#endif
#define KEY C_Key::GetInstance()

// 最後に触られた入力機器。UI の操作案内（キーキャップ / ボタン）の切り替えに使う。
enum class InputDevice : int
{
	KeyboardMouse = 0,
	Gamepad = 1,
};

class ENGINECORE_API C_Key
{
public:
	C_Key() = default;
	~C_Key() = default;

	// トリガー（LT/RT）を「ボタン」として扱うための仮想ビット。XINPUT_GAMEPAD_* と OR して
	// ControllerButtonOne / Push / Up に渡せる（wButtons は 16bit なので重ならない）。
	static constexpr int PadLeftTrigger = 0x10000;
	static constexpr int PadRightTrigger = 0x20000;

	// 毎フレーム1回だけ呼ぶ。キー/パッドの現在状態と前フレーム状態を更新する。
	void Update();

	// 押された瞬間だけ true になる。
	bool ButtonOne(int key) const;

	// 押されている間 true になる。
	bool ButtonPush(int key) const;

	// 離された瞬間だけ true になる。
	bool ButtonUp(int key) const;

	// padNo = -1 は「最後に触られたパッド」（未操作なら最初につながっているパッド）。

	// コントローラーのボタンが押された瞬間だけ true になる。
	bool ControllerButtonOne(int button, int padNo = -1) const;

	// コントローラーのボタンが押されている間 true になる。
	bool ControllerButtonPush(int button, int padNo = -1) const;

	// コントローラーのボタンが離された瞬間だけ true になる。
	bool ControllerButtonUp(int button, int padNo = -1) const;

	short GetLeftStickX(int padNo = -1) const;
	short GetLeftStickY(int padNo = -1) const;
	short GetRightStickX(int padNo = -1) const;
	short GetRightStickY(int padNo = -1) const;
	BYTE GetLeftTrigger(int padNo = -1) const;
	BYTE GetRightTrigger(int padNo = -1) const;

	// デッドゾーン処理済みのスティック（-1..1、上と右が +）。デッドゾーンの外側から 0 で始まり、
	// 斜めでも長さは 1 を超えない（円形デッドゾーン）。
	void GetLeftStick(float& outX, float& outY, int padNo = -1) const;
	void GetRightStick(float& outX, float& outY, int padNo = -1) const;
	// 0..1（小さな遊びを除いたもの）。
	float GetLeftTriggerValue(int padNo = -1) const;
	float GetRightTriggerValue(int padNo = -1) const;

	// ---- 入力機器の切り替え ----
	// キーボード/マウスとパッドのどちらが最後に操作されたか。
	InputDevice GetLastInputDevice() const;
	bool IsGamepadActive() const;
	bool IsAnyGamepadConnected() const;
	int GetActivePadIndex() const;
	// このフレームに、キーボード / マウスのボタン / パッドのボタン・トリガーのどれかが新しく押されたか
	// （「ボタンを押してください」の画面用）。自動テストの注入キーは数えない。
	bool AnyButtonOne() const;
	// 入力機器が切り替わるたびに 1 増える（UI の作り直しの判定用）。
	std::uint32_t GetInputDeviceSerial() const;
	// マウスが動いた / クリックされた時に C_MouseInput から呼ばれる。
	void NotifyKeyboardMouseActivity();

	// 自動テスト（ベンチマークの巡回モード）用。押しているのと同じ扱いにする。OS へは送らない。
	void SetInjectedKey(int key, bool down);
	void ClearInjectedKeys();

	static C_Key& GetInstance();
};
