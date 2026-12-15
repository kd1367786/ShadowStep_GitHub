#pragma once

#include <algorithm>
#include <cstdio>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
struct cmp_MouseCursor final : public ECS::IComponent
{
	enum class Command : int
	{
		Show = 0,
		Hide = 1,
		Lock = 2,
		Unlock = 3,
		HideAndLock = 4,
		ShowAndUnlock = 5,
	};

	struct Cue
	{
		std::string name = "NewCue";
		bool enabled = true;
		Command command = Command::Show;
	};

	bool enabled = true;

	// Desired state. NodeGraphのCueはここを書き換えるだけで、TPS/FPSカメラには依存しない。
	bool visible = true;
	bool locked = false;
	bool hideCursorWhileLocked = true;
	bool lockOnlyInPlay = true;

	std::vector<Cue> cues;

	// Runtime only. 保存しない。
	std::vector<Command> requestCommands;
	Command lastRequestedCommand = Command::Show;
	bool hasLastRequestedCommand = false;

	// Runtime debug status. sys_MouseCursorが毎フレーム書き込む。保存しない。
	bool runtimeManagerActive = false;
	bool runtimeAppliedVisible = true;
	bool runtimeAppliedLocked = false;
	bool runtimeOsVisible = true;
	bool runtimeOsClipActive = false;
	bool runtimePlayMode = false;
	bool runtimeLockAllowed = true;
	int runtimePendingRequests = 0;
	std::string runtimeStatus = "Not applied yet";

	static const char* BoolLabel(bool value)
	{
		return value ? "ON" : "OFF";
	}

	static const char* VisibleLabel(bool value)
	{
		return value ? "Visible" : "Hidden";
	}

	static const char* LockedLabel(bool value)
	{
		return value ? "Locked" : "Unlocked";
	}

	static const char* CommandLabel(Command command)
	{
		switch (command)
		{
		case Command::Show: return "Show";
		case Command::Hide: return "Hide";
		case Command::Lock: return "Lock";
		case Command::Unlock: return "Unlock";
		case Command::HideAndLock: return "Hide + Lock";
		case Command::ShowAndUnlock: return "Show + Unlock";
		default: return "Show";
		}
	}

	static const char* CommandDescription(Command command)
	{
		switch (command)
		{
		case Command::Show: return "カーソルを表示します。固定状態は変更しません。";
		case Command::Hide: return "カーソルを非表示にします。固定状態は変更しません。";
		case Command::Lock: return "カーソルをウィンドウ内へ固定し、中央へ戻し続けます。";
		case Command::Unlock: return "カーソル固定を解除します。表示状態は変更しません。";
		case Command::HideAndLock: return "TPS/FPS向け。カーソルを非表示にして、ウィンドウ中央へ固定します。";
		case Command::ShowAndUnlock: return "UI操作向け。固定を解除してカーソルを表示します。";
		default: return "カーソル状態を変更します。";
		}
	}

	static Command CommandFromInt(int value)
	{
		switch (value)
		{
		case 0: return Command::Show;
		case 1: return Command::Hide;
		case 2: return Command::Lock;
		case 3: return Command::Unlock;
		case 4: return Command::HideAndLock;
		case 5: return Command::ShowAndUnlock;
		default: return Command::Show;
		}
	}

	static Command CommandFromString(std::string_view value)
	{
		if (value == "Show") return Command::Show;
		if (value == "Hide") return Command::Hide;
		if (value == "Lock") return Command::Lock;
		if (value == "Unlock") return Command::Unlock;
		if (value == "HideAndLock" || value == "Hide + Lock") return Command::HideAndLock;
		if (value == "ShowAndUnlock" || value == "Show + Unlock") return Command::ShowAndUnlock;
		return Command::Show;
	}

	static std::string CommandSaveName(Command command)
	{
		switch (command)
		{
		case Command::Show: return "Show";
		case Command::Hide: return "Hide";
		case Command::Lock: return "Lock";
		case Command::Unlock: return "Unlock";
		case Command::HideAndLock: return "HideAndLock";
		case Command::ShowAndUnlock: return "ShowAndUnlock";
		default: return "Show";
		}
	}

	Cue* FindCue(std::string_view name)
	{
		for (auto& cue : cues)
		{
			if (cue.name == name) return &cue;
		}
		return nullptr;
	}

	const Cue* FindCue(std::string_view name) const
	{
		for (const auto& cue : cues)
		{
			if (cue.name == name) return &cue;
		}
		return nullptr;
	}

	std::string MakeUniqueCueName(std::string_view baseName = "NewCue") const
	{
		const std::string base = baseName.empty() ? std::string("NewCue") : std::string(baseName);
		if (!FindCue(base)) return base;

		for (int i = 2; i < 1000; ++i)
		{
			char buffer[64]{};
			std::snprintf(buffer, sizeof(buffer), "%s_%d", base.c_str(), i);
			if (!FindCue(buffer)) return buffer;
		}
		return base + "_Copy";
	}

	Cue& AddCue(std::string_view baseName = "NewCue", Command command = Command::Show)
	{
		Cue cue;
		cue.name = MakeUniqueCueName(baseName);
		cue.command = command;
		cues.push_back(std::move(cue));
		return cues.back();
	}

	Cue& EnsureCue(std::string_view name, Command command = Command::Show)
	{
		const std::string resolvedName = name.empty() ? MakeUniqueCueName("NewCue") : std::string(name);
		if (Cue* cue = FindCue(resolvedName)) return *cue;

		Cue cue;
		cue.name = resolvedName;
		cue.command = command;
		cues.push_back(std::move(cue));
		return cues.back();
	}

	void EnsureDefaultCues()
	{
		EnsureCue("Show", Command::Show);
		EnsureCue("Hide", Command::Hide);
		EnsureCue("Lock", Command::Lock);
		EnsureCue("Unlock", Command::Unlock);
		EnsureCue("HideAndLock", Command::HideAndLock);
		EnsureCue("ShowAndUnlock", Command::ShowAndUnlock);
	}

	void RequestCommand(Command command)
	{
		// エディターのボタン操作・NodeGraph実行後すぐに状態が見える/保存されるよう、
		// 希望状態は即時更新する。requestCommandsは「このフレームに要求があった」表示用。
		ApplyCommandToState(*this, command);
		lastRequestedCommand = command;
		hasLastRequestedCommand = true;
		requestCommands.push_back(command);
	}

	bool RequestCue(std::string_view cueName)
	{
		if (cueName.empty()) return false;

		const Cue* cue = FindCue(cueName);
		if (!cue || !cue->enabled) return false;

		RequestCommand(cue->command);
		return true;
	}

	static void ApplyCommandToState(cmp_MouseCursor& component, Command command)
	{
		switch (command)
		{
		case Command::Show:
			component.visible = true;
			break;
		case Command::Hide:
			component.visible = false;
			break;
		case Command::Lock:
			component.locked = true;
			break;
		case Command::Unlock:
			component.locked = false;
			break;
		case Command::HideAndLock:
			component.visible = false;
			component.locked = true;
			break;
		case Command::ShowAndUnlock:
			component.locked = false;
			component.visible = true;
			break;
		default:
			break;
		}
	}

	void FlushRequestsToState()
	{
		runtimePendingRequests = static_cast<int>(requestCommands.size());
		requestCommands.clear();
	}

	void ClearRuntime()
	{
		requestCommands.clear();
		runtimePendingRequests = 0;
		runtimeManagerActive = false;
		runtimeStatus = "Not applied yet";
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void SetRuntimeStatus(bool managerActive, bool appliedVisible, bool appliedLocked, bool osVisible, bool osClipActive, bool playMode, bool lockAllowed, std::string status)
	{
		runtimeManagerActive = managerActive;
		runtimeAppliedVisible = appliedVisible;
		runtimeAppliedLocked = appliedLocked;
		runtimeOsVisible = osVisible;
		runtimeOsClipActive = osClipActive;
		runtimePlayMode = playMode;
		runtimeLockAllowed = lockAllowed;
		runtimeStatus = std::move(status);
	}

	void ExposeToEditor() override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_MouseCursor = ECS::cmp_MouseCursor;

void Register_cmp_MouseCursor(HotReload::HostContext& host, HotReload::SceneContext& scene);
