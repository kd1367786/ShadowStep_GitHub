#include "Pch.h"
#include "Scr/Common/Input/sys_MouseCursor.h"

#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Platform/Win32AppWindow.h"

namespace MouseCursorRuntime
{
	struct DesiredState
	{
		bool hasManager = false;
		bool multipleManagers = false;
		bool blockedByPlayMode = false;
		bool visible = true;
		bool locked = false;
		bool hideWhileLocked = false;
		bool playMode = false;
	};

	bool g_runtimeLocked = false;
	bool g_runtimeCursorHidden = false;
	POINT g_lastLockCenter{};

	bool IsPlayMode()
	{
		try
		{
			return EditorRuntimeState::IsPlayMode();
		}
		catch (...)
		{
			return true;
		}
	}

	HWND ResolveWindowHandle()
	{
		try
		{
			return Win32AppWindow::GetMainWindow();
		}
		catch (...)
		{
			return nullptr;
		}
	}

	bool IsForegroundWindow(HWND hwnd)
	{
		return hwnd && (::GetForegroundWindow() == hwnd);
	}

	bool ResolveClientScreenRect(HWND hwnd, RECT& outRect, POINT& outCenter)
	{
		if (!hwnd) return false;

		RECT client{};
		if (!::GetClientRect(hwnd, &client)) return false;

		POINT topLeft{ client.left, client.top };
		POINT bottomRight{ client.right, client.bottom };
		if (!::ClientToScreen(hwnd, &topLeft)) return false;
		if (!::ClientToScreen(hwnd, &bottomRight)) return false;

		outRect.left = topLeft.x;
		outRect.top = topLeft.y;
		outRect.right = bottomRight.x;
		outRect.bottom = bottomRight.y;
		outCenter.x = (outRect.left + outRect.right) / 2;
		outCenter.y = (outRect.top + outRect.bottom) / 2;
		return outRect.right > outRect.left && outRect.bottom > outRect.top;
	}

	bool SamePoint(const POINT& a, const POINT& b)
	{
		return a.x == b.x && a.y == b.y;
	}

	void PublishStatus(ECS::World& world, const DesiredState& desired, bool appliedVisible, bool appliedLocked, const char* status)
	{
		const bool osVisible = MOUSE.IsSystemCursorVisible();
		const bool osClipActive = MOUSE.IsCursorClipActive();
		const std::string statusText = status ? status : "";

		world.View<cmp_MouseCursor>([&](ECS::Entity, cmp_MouseCursor& component)
			{
				const bool lockAllowed = !component.lockOnlyInPlay || desired.playMode;
				component.SetRuntimeStatus(
					desired.hasManager && component.enabled,
					appliedVisible,
					appliedLocked,
					osVisible,
					osClipActive,
					desired.playMode,
					lockAllowed,
					statusText);
			});
	}

	void ApplyUnlockedState(bool visible)
	{
		MOUSE.SetRelativeMouseMode(false, nullptr);
		if (g_runtimeLocked)
		{
			::ClipCursor(nullptr);
			g_runtimeLocked = false;
		}

		g_runtimeCursorHidden = !visible;
		MOUSE.SetSystemCursorVisible(visible);
		MOUSE.ClearRelativeMouseDelta();
	}

	bool ApplyLockedState(HWND hwnd, bool visible, bool hideWhileLocked)
	{
		if (!IsForegroundWindow(hwnd))
		{
			// Alt+Tabや非アクティブ時にカーソルを閉じ込め続けない。
			ApplyUnlockedState(true);
			return false;
		}

		RECT clipRect{};
		POINT center{};
		if (!ResolveClientScreenRect(hwnd, clipRect, center))
		{
			ApplyUnlockedState(visible);
			return false;
		}

		const bool firstLockFrame = !g_runtimeLocked;
		const bool centerChanged = g_runtimeLocked && !SamePoint(center, g_lastLockCenter);

		// 固定中のTPS/FPS視点はRaw Inputの相対移動量を使う。
		// GetCursorPos差分 + 毎フレームSetCursorPos(center)はReleaseの高FPSでカクつきやすい。
		const bool rawRelativeReady = MOUSE.SetRelativeMouseMode(true, hwnd);
		(void)rawRelativeReady;
		if (firstLockFrame || centerChanged)
		{
			// ロック開始時やウィンドウ移動時は、大きな初回デルタをTPS/FPSへ渡さない。
			MOUSE.OverrideCurrentFrameDelta(0, 0);
			MOUSE.ClearRelativeMouseDelta();
		}

		::ClipCursor(&clipRect);
		::SetCursorPos(center.x, center.y);
		MOUSE.NotifyCursorWarpForNextFrame(center);

		g_runtimeLocked = true;
		g_lastLockCenter = center;

		const bool finalVisible = hideWhileLocked ? false : visible;
		g_runtimeCursorHidden = !finalVisible;
		MOUSE.SetSystemCursorVisible(finalVisible);
		return true;
	}

	DesiredState CollectDesiredState(ECS::World& world)
	{
		DesiredState desired{};
		desired.playMode = IsPlayMode();

		world.View<cmp_MouseCursor>([&](ECS::Entity, cmp_MouseCursor& component)
			{
				component.FlushRequestsToState();
				if (!component.enabled) return;

				// カーソルはOSに対して1つしかないため、同時に複数の管理Entityがあると
				// 「最後に走査されたEntityが勝つ」状態になりやすい。
				// ここでは最初の有効なcmp_MouseCursorを管理者として扱い、複数ある場合は警告状態にする。
				if (desired.hasManager)
				{
					desired.multipleManagers = true;
					return;
				}

				desired.hasManager = true;

				const bool canLock = !component.lockOnlyInPlay || desired.playMode;
				if (component.locked && !canLock)
				{
					// HideAndLockを保存しているTPS/FPS用EntityがEdit中にロードされても、
					// エディタ操作用カーソルまで消えないようにする。
					desired.visible = true;
					desired.locked = false;
					desired.hideWhileLocked = false;
					desired.blockedByPlayMode = true;
					return;
				}

				desired.visible = component.visible;
				if (component.locked)
				{
					desired.locked = true;
					desired.hideWhileLocked = component.hideCursorWhileLocked;
				}
			});

		return desired;
	}

	void ApplyDesiredState(ECS::World& world)
	{
		DesiredState desired = CollectDesiredState(world);

		// 管理ECSが存在しない/無効なら、MouseCursorが行った固定/非表示だけを元に戻す。
		// 他の仕組みがカーソルを触っている場合は余計に上書きしない。
		if (!desired.hasManager)
		{
			if (g_runtimeLocked || g_runtimeCursorHidden)
			{
				MOUSE.ForceReleaseCursorCapture(true);
				g_runtimeLocked = false;
				g_runtimeCursorHidden = false;
				PublishStatus(world, desired, true, false, "No enabled cmp_MouseCursor. Cursor capture released.");
			}
			else
			{
				PublishStatus(world, desired, MOUSE.IsSystemCursorVisible(), MOUSE.IsCursorClipActive(), "No enabled cmp_MouseCursor.");
			}
			return;
		}

		if (desired.locked)
		{
			const bool lockSucceeded = ApplyLockedState(ResolveWindowHandle(), desired.visible, desired.hideWhileLocked);
			PublishStatus(
				world,
				desired,
				desired.hideWhileLocked ? false : desired.visible,
				lockSucceeded,
				lockSucceeded
					? (desired.multipleManagers ? "Locked to client area. Warning: multiple cmp_MouseCursor managers exist; first enabled manager is used." : "Locked to client area.")
					: "Lock failed or window is not foreground. Cursor was unlocked.");
		}
		else
		{
			ApplyUnlockedState(desired.visible);
			const char* status = desired.blockedByPlayMode
				? "Waiting for PlayMode. LockOnlyInPlay is ON, so cursor is visible and unlocked in Edit mode."
				: (desired.visible ? "Visible and unlocked." : "Hidden and unlocked.");
			if (desired.multipleManagers)
			{
				status = desired.blockedByPlayMode
					? "Waiting for PlayMode. Warning: multiple cmp_MouseCursor managers exist; first enabled manager is used."
					: "Warning: multiple cmp_MouseCursor managers exist; first enabled manager is used.";
			}
			PublishStatus(world, desired, desired.visible, false, status);
		}
	}
}

void ECS::sys_MouseCursor::Update(World& world, float /*dt*/)
{
	if (world.IsInitializationPass())
	{
		return;
	}

	if (SceneManager::Instance().ShouldBlockInputForWorld(&world))
	{
		return;
	}

	// 時間つまみUIは左ドラッグを専有する。NodeGraphの通常Mouse Signalへ流すと、
	// UI操作とゲーム内クリックが同じフレームに二重発火するため遮断する。
	if (GamePauseState::IsAnyGameplayInputCaptured())
	{
		return;
	}

	// ProgramSignalはsys_NodeGraphExecutorのUpdate前に発火させる。
	EmitMouseSignals(world, MouseButton::Left, "Left", "Left");
	EmitMouseSignals(world, MouseButton::Right, "Right", "Right");
	EmitMouseSignals(world, MouseButton::Middle, "Middle", "Middle");
}

void ECS::sys_MouseCursor::PostUpdate(World& world, float /*dt*/)
{
	if (world.IsInitializationPass())
	{
		return;
	}

	if (SceneManager::Instance().ShouldBlockInputForWorld(&world))
	{
		MOUSE.ForceReleaseCursorCapture(true);
		return;
	}

	// 時間操作UI中はcmp_MouseCursorのlocked/hidden設定よりUIを優先する。
	// ForceReleaseCursorCapture() はマウスボタン状態まで消すため、ドラッグ中は使用しない。
	// ボタン状態を維持したまま相対入力/Clipだけ解除し、FastForward中も絶対座標操作を続ける。
	if (GamePauseState::IsAnyGameplayInputCaptured())
	{
		MOUSE.SetRelativeMouseMode(false, nullptr);
		::ClipCursor(nullptr);
		MOUSE.SetSystemCursorVisible(true);
		MouseCursorRuntime::g_runtimeLocked = false;
		MouseCursorRuntime::g_runtimeCursorHidden = false;
		MouseCursorRuntime::g_lastLockCenter = POINT{};
		MOUSE.OverrideCurrentFrameDelta(0, 0);
		MOUSE.ClearRelativeMouseDelta();
		return;
	}

	// NodeGraphから積まれたCue要求を同じフレームの最後にOSカーソルへ反映する。
	MouseCursorRuntime::ApplyDesiredState(world);
}

namespace HRGen_sys_MouseCursor
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_MouseCursor);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_MouseCursor>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}

	static void RegisterMouseSignals(uint64_t ownerId)
	{
		auto& signalRegistry = Debug::NodeGraph::NodeGraphSignalRegistry::Instance();
		signalRegistry.RegisterRaw("Mouse.Left.Pressed", "Mouse Left Pressed", "Mouse", "マウス左ボタンが押された瞬間に発火します。", "cmp_NodeGraph", 10, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Left.Down", "Mouse Left Down", "Mouse", "マウス左ボタンが押されている間発火します。", "cmp_NodeGraph", 11, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Left.Released", "Mouse Left Released", "Mouse", "マウス左ボタンが離された瞬間に発火します。", "cmp_NodeGraph", 12, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Right.Pressed", "Mouse Right Pressed", "Mouse", "マウス右ボタンが押された瞬間に発火します。", "cmp_NodeGraph", 20, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Right.Down", "Mouse Right Down", "Mouse", "マウス右ボタンが押されている間発火します。", "cmp_NodeGraph", 21, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Right.Released", "Mouse Right Released", "Mouse", "マウス右ボタンが離された瞬間に発火します。", "cmp_NodeGraph", 22, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Middle.Pressed", "Mouse Middle Pressed", "Mouse", "マウス中ボタンが押された瞬間に発火します。", "cmp_NodeGraph", 30, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Middle.Down", "Mouse Middle Down", "Mouse", "マウス中ボタンが押されている間発火します。", "cmp_NodeGraph", 31, ownerId, __FILE__, __LINE__);
		signalRegistry.RegisterRaw("Mouse.Middle.Released", "Mouse Middle Released", "Mouse", "マウス中ボタンが離された瞬間に発火します。", "cmp_NodeGraph", 32, ownerId, __FILE__, __LINE__);
	}
}

void Register_sys_MouseCursor(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_MouseCursor, 120, &HRGen_sys_MouseCursor::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_MouseCursor, &HRGen_sys_MouseCursor::Cmd_Rebuild);

	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_sys_MouseCursor::RegisterMouseSignals(ownerId);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_MouseCursor::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_MouseCursor::kTypeKey);
		host.Log(message.c_str());
	}
}
