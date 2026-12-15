#include "Key.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
	constexpr int kKeyCount = 256;
	constexpr int kMaxPad = 4;

	// つながっていないパッドへの XInputGetState は重い（数 ms かかる環境がある）ので、間引いて調べる。
	constexpr ULONGLONG kDisconnectedProbeIntervalMs = 1000;

	// トリガーをボタン扱いする時のしきい値（押す / 離す でずらして、境目でばたつかないようにする）。
	constexpr BYTE kTriggerPressThreshold = 70;
	constexpr BYTE kTriggerReleaseThreshold = 40;

	// 機器切り替えの判定に使うスティックの倒し具合（デッドゾーン処理後の長さ）。
	constexpr float kStickActivityThreshold = 0.45f;

	struct ControllerState
	{
		XINPUT_STATE now{};
		XINPUT_STATE prev{};
		DWORD nowButtons = 0;   // wButtons + トリガーの仮想ビット
		DWORD prevButtons = 0;
		bool connected = false;
		ULONGLONG nextProbeTick = 0;
		float prevLeftMag = 0.0f;
		float prevRightMag = 0.0f;
	};

	std::array<bool, kKeyCount> g_prevKeyState{};
	std::array<bool, kKeyCount> g_nowKeyState{};
	std::array<bool, kKeyCount> g_pressedSinceLastUpdate{};
	std::array<bool, kKeyCount> g_injectedKeyState{};
	std::array<ControllerState, kMaxPad> g_padState{};

	bool g_anyButtonPressed = false;
	InputDevice g_lastDevice = InputDevice::KeyboardMouse;
	int g_activePad = -1;
	std::uint32_t g_deviceSerial = 0;

	void SetDevice(InputDevice device, int padIndex)
	{
		if (device == InputDevice::Gamepad) g_activePad = padIndex;
		if (g_lastDevice == device) return;
		g_lastDevice = device;
		++g_deviceSerial;
	}

	// マウスのボタンと、パッドが出すことのある仮想キー（VK_GAMEPAD_*）はキーボード操作に数えない。
	bool IsKeyboardActivityKey(int key)
	{
		if (key < 0x08) return false;                // VK_LBUTTON..VK_XBUTTON2
		if (key >= 0xC3 && key <= 0xDA) return false; // VK_GAMEPAD_A..VK_GAMEPAD_RIGHT_THUMBSTICK_LEFT
		return true;
	}

	int ResolvePad(int padNo)
	{
		if (padNo >= 0) return padNo < kMaxPad ? padNo : -1;
		if (g_activePad >= 0 && g_activePad < kMaxPad && g_padState[g_activePad].connected) return g_activePad;
		for (int i = 0; i < kMaxPad; ++i)
			if (g_padState[i].connected) return i;
		return -1;
	}

	const ControllerState* PadOrNull(int padNo)
	{
		const int pad = ResolvePad(padNo);
		if (pad < 0 || !g_padState[pad].connected) return nullptr;
		return &g_padState[pad];
	}

	// 円形デッドゾーン。デッドゾーンの縁で 0、端で 1 になるよう伸ばす。
	void NormalizeStick(SHORT rawX, SHORT rawY, float deadZone, float& outX, float& outY)
	{
		const float x = (std::max)(-1.0f, static_cast<float>(rawX) / 32767.0f);
		const float y = (std::max)(-1.0f, static_cast<float>(rawY) / 32767.0f);
		const float mag = std::sqrt(x * x + y * y);
		const float dz = deadZone / 32767.0f;
		if (mag <= dz || mag <= 0.0f)
		{
			outX = 0.0f;
			outY = 0.0f;
			return;
		}
		const float scaled = (std::min)((mag - dz) / (1.0f - dz), 1.0f);
		outX = x / mag * scaled;
		outY = y / mag * scaled;
	}

	float StickMagnitude(SHORT rawX, SHORT rawY, float deadZone)
	{
		float x = 0.0f, y = 0.0f;
		NormalizeStick(rawX, rawY, deadZone, x, y);
		return std::sqrt(x * x + y * y);
	}

	DWORD ComposeButtons(const XINPUT_STATE& state, DWORD prevButtons)
	{
		DWORD buttons = state.Gamepad.wButtons;
		const auto triggerBit = [&](BYTE value, DWORD bit)
		{
			const bool wasDown = (prevButtons & bit) != 0;
			const BYTE threshold = wasDown ? kTriggerReleaseThreshold : kTriggerPressThreshold;
			if (value >= threshold) buttons |= bit;
		};
		triggerBit(state.Gamepad.bLeftTrigger, static_cast<DWORD>(C_Key::PadLeftTrigger));
		triggerBit(state.Gamepad.bRightTrigger, static_cast<DWORD>(C_Key::PadRightTrigger));
		return buttons;
	}
}

C_Key& C_Key::GetInstance()
{
	static C_Key instance;
	return instance;
}

void C_Key::Update()
{
	bool keyboardActivity = false;
	bool anyKeyOrMouseButton = false;
	for (int key = 0; key < kKeyCount; ++key)
	{
		g_prevKeyState[key] = g_nowKeyState[key];
		const SHORT state = ::GetAsyncKeyState(key);
		const bool physicalDown = (state & 0x8000) != 0;
		g_nowKeyState[key] = physicalDown || g_injectedKeyState[key];
		// 押して離すまでが描画1フレームより短い入力もButtonOneで拾う。
		g_pressedSinceLastUpdate[key] = (state & 0x0001) != 0;
		// 自動テストの注入キーは「人が触った」に数えない。
		if (physicalDown && !g_prevKeyState[key] && IsKeyboardActivityKey(key)) keyboardActivity = true;
		// マウスのボタン（VK_LBUTTON..VK_XBUTTON2、0x03 の Cancel は除く）も「何か押した」に数える。
		const bool mouseButtonKey = key == VK_LBUTTON || key == VK_RBUTTON || key == VK_MBUTTON || key == VK_XBUTTON1 || key == VK_XBUTTON2;
		if (physicalDown && !g_prevKeyState[key] && (IsKeyboardActivityKey(key) || mouseButtonKey)) anyKeyOrMouseButton = true;
	}

	const ULONGLONG tick = ::GetTickCount64();
	int padActivity = -1;
	bool padButtonPressed = false;
	for (int padIndex = 0; padIndex < kMaxPad; ++padIndex)
	{
		auto& pad = g_padState[padIndex];
		pad.prev = pad.now;
		pad.prevButtons = pad.nowButtons;

		if (!pad.connected && tick < pad.nextProbeTick)
		{
			continue;
		}

		const DWORD result = ::XInputGetState(static_cast<DWORD>(padIndex), &pad.now);
		const bool wasConnected = pad.connected;
		pad.connected = (result == ERROR_SUCCESS);
		if (!pad.connected)
		{
			pad.now = XINPUT_STATE{};
			pad.prev = XINPUT_STATE{};
			pad.nowButtons = 0;
			pad.prevButtons = 0;
			pad.prevLeftMag = 0.0f;
			pad.prevRightMag = 0.0f;
			pad.nextProbeTick = tick + kDisconnectedProbeIntervalMs;
			continue;
		}
		if (!wasConnected)
		{
			// つないだ瞬間に押されているボタンを「押した」と数えない。
			pad.prev = pad.now;
			pad.nowButtons = ComposeButtons(pad.now, 0);
			pad.prevButtons = pad.nowButtons;
			pad.prevLeftMag = StickMagnitude(pad.now.Gamepad.sThumbLX, pad.now.Gamepad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
			pad.prevRightMag = StickMagnitude(pad.now.Gamepad.sThumbRX, pad.now.Gamepad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
			continue;
		}

		pad.nowButtons = ComposeButtons(pad.now, pad.prevButtons);

		// 新しく押されたボタン / トリガー、またはスティックを倒した（倒したまま動かした）らパッド操作。
		// 傾いたまま止まっているスティック（ドリフト）では切り替えない。
		const float leftMag = StickMagnitude(pad.now.Gamepad.sThumbLX, pad.now.Gamepad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
		const float rightMag = StickMagnitude(pad.now.Gamepad.sThumbRX, pad.now.Gamepad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
		const auto stickActive = [](float now, float prev)
		{
			return now > kStickActivityThreshold && (prev <= kStickActivityThreshold || std::fabs(now - prev) > 0.04f);
		};
		const bool newButton = (pad.nowButtons & ~pad.prevButtons) != 0;
		if (newButton) padButtonPressed = true;
		if (newButton || stickActive(leftMag, pad.prevLeftMag) || stickActive(rightMag, pad.prevRightMag))
		{
			padActivity = padIndex;
		}
		pad.prevLeftMag = leftMag;
		pad.prevRightMag = rightMag;
	}

	g_anyButtonPressed = anyKeyOrMouseButton || padButtonPressed;

	// 同じフレームに両方あったらパッドを優先する（キーボードはキーリピートで押し続けが起きやすい）。
	if (padActivity >= 0)
	{
		SetDevice(InputDevice::Gamepad, padActivity);
	}
	else if (keyboardActivity)
	{
		SetDevice(InputDevice::KeyboardMouse, -1);
	}

	// 使っていたパッドが抜けたら、キーボード/マウスの表示へ戻す。
	if (g_lastDevice == InputDevice::Gamepad && ResolvePad(-1) < 0)
	{
		SetDevice(InputDevice::KeyboardMouse, -1);
	}
}

void C_Key::NotifyKeyboardMouseActivity()
{
	SetDevice(InputDevice::KeyboardMouse, -1);
}

bool C_Key::AnyButtonOne() const
{
	return g_anyButtonPressed;
}

InputDevice C_Key::GetLastInputDevice() const
{
	return g_lastDevice;
}

bool C_Key::IsGamepadActive() const
{
	return g_lastDevice == InputDevice::Gamepad;
}

bool C_Key::IsAnyGamepadConnected() const
{
	return ResolvePad(-1) >= 0;
}

int C_Key::GetActivePadIndex() const
{
	return ResolvePad(-1);
}

std::uint32_t C_Key::GetInputDeviceSerial() const
{
	return g_deviceSerial;
}

void C_Key::SetInjectedKey(int key, bool down)
{
	if (key < 0 || key >= kKeyCount) return;
	g_injectedKeyState[key] = down;
}

void C_Key::ClearInjectedKeys()
{
	g_injectedKeyState.fill(false);
}

bool C_Key::ButtonOne(int key) const
{
	if (key < 0 || key >= kKeyCount)
	{
		return false;
	}
	return g_pressedSinceLastUpdate[key] || (g_nowKeyState[key] && !g_prevKeyState[key]);
}

bool C_Key::ButtonPush(int key) const
{
	if (key < 0 || key >= kKeyCount)
	{
		return false;
	}
	return g_nowKeyState[key];
}

bool C_Key::ButtonUp(int key) const
{
	if (key < 0 || key >= kKeyCount)
	{
		return false;
	}
	return !g_nowKeyState[key] && g_prevKeyState[key];
}

bool C_Key::ControllerButtonOne(int button, int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return false;
	const DWORD mask = static_cast<DWORD>(button);
	return (pad->nowButtons & mask) != 0 && (pad->prevButtons & mask) == 0;
}

bool C_Key::ControllerButtonPush(int button, int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return false;
	return (pad->nowButtons & static_cast<DWORD>(button)) != 0;
}

bool C_Key::ControllerButtonUp(int button, int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return false;
	const DWORD mask = static_cast<DWORD>(button);
	return (pad->nowButtons & mask) == 0 && (pad->prevButtons & mask) != 0;
}

short C_Key::GetLeftStickX(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	return pad ? pad->now.Gamepad.sThumbLX : 0;
}

short C_Key::GetLeftStickY(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	return pad ? pad->now.Gamepad.sThumbLY : 0;
}

short C_Key::GetRightStickX(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	return pad ? pad->now.Gamepad.sThumbRX : 0;
}

short C_Key::GetRightStickY(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	return pad ? pad->now.Gamepad.sThumbRY : 0;
}

BYTE C_Key::GetLeftTrigger(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	return pad ? pad->now.Gamepad.bLeftTrigger : 0;
}

BYTE C_Key::GetRightTrigger(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	return pad ? pad->now.Gamepad.bRightTrigger : 0;
}

void C_Key::GetLeftStick(float& outX, float& outY, int padNo) const
{
	outX = 0.0f;
	outY = 0.0f;
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return;
	NormalizeStick(pad->now.Gamepad.sThumbLX, pad->now.Gamepad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, outX, outY);
}

void C_Key::GetRightStick(float& outX, float& outY, int padNo) const
{
	outX = 0.0f;
	outY = 0.0f;
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return;
	NormalizeStick(pad->now.Gamepad.sThumbRX, pad->now.Gamepad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE, outX, outY);
}

float C_Key::GetLeftTriggerValue(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return 0.0f;
	const float t = static_cast<float>(pad->now.Gamepad.bLeftTrigger);
	const float dz = static_cast<float>(XINPUT_GAMEPAD_TRIGGER_THRESHOLD);
	return t <= dz ? 0.0f : (std::min)((t - dz) / (255.0f - dz), 1.0f);
}

float C_Key::GetRightTriggerValue(int padNo) const
{
	const ControllerState* pad = PadOrNull(padNo);
	if (!pad) return 0.0f;
	const float t = static_cast<float>(pad->now.Gamepad.bRightTrigger);
	const float dz = static_cast<float>(XINPUT_GAMEPAD_TRIGGER_THRESHOLD);
	return t <= dz ? 0.0f : (std::min)((t - dz) / (255.0f - dz), 1.0f);
}
