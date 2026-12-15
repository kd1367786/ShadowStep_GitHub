#include "Pch.h"
#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlayShader.h"
#include "Scr/Game/Ui/GameHudTimeUi.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Runtime/UserSettings.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/TimeControl/Detail/TimeControlDial.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNodeFunctions.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNightDanger.h"

namespace TimeControlRuntime
{
	const char* TimeModeName(TimeMode mode)
	{
		switch (mode)
		{
		case TimeMode::Paused: return "Paused";
		case TimeMode::FastForward: return "FastForward";
		case TimeMode::Rewind: return "Rewind";
		case TimeMode::Normal:
		default: return "Normal";
		}
	}
	AutomaticShortcutState PollAutomaticShortcut(int virtualKey, int numpadKey, bool& wasDown, int padButtons)
	{
		const bool hasNumpadAlias = numpadKey > 0 && virtualKey != numpadKey;
		const bool mainDown = KEY.ButtonPush(virtualKey);
		const bool numpadDown = hasNumpadAlias && KEY.ButtonPush(numpadKey);
		const bool padDown = padButtons != 0 && KEY.ControllerButtonPush(padButtons);
		AutomaticShortcutState state{};
		state.down = mainDown || numpadDown || padDown;
		state.pressed = KEY.ButtonOne(virtualKey)
			|| (hasNumpadAlias && KEY.ButtonOne(numpadKey))
			|| (padButtons != 0 && KEY.ControllerButtonOne(padButtons))
			|| (state.down && !wasDown);
		wasDown = state.down;
		return state;
	}
	float AutomaticBurstScale(const ECS::cmp_TimeController& controller, float progress)
	{
		const float peak = std::max(controller.automaticChargeBurstPeak, 1.0f);
		const float power = std::clamp(controller.automaticChargeBurstDecayPower, 0.20f, 4.0f);
		const float p = std::clamp(progress, 0.0f, 1.0f);
		return 1.0f + (peak - 1.0f) * std::pow(1.0f - p, power);
	}
	float AutomaticDrainRate(const ECS::cmp_TimeController& controller, int automaticMode)
	{
		if (automaticMode == kAutomaticModeRewind)
			return std::max(0.0f, controller.automaticRewindDrainPerSecond);
		if (automaticMode == kAutomaticModeFastForward)
			return std::max(0.0f, controller.automaticFastForwardDrainPerSecond);
		return 0.0f;
	}
	bool AutomaticModeCanStart(const ECS::cmp_TimeController& controller, int automaticMode)
	{
		// 消費0ならゲージが0でも使用可能。ImGuiで「消費なし」にした設定を正しく反映する。
		if (controller.IsGaugeUseLocked())
			return false;
		return AutomaticDrainRate(controller, automaticMode) <= 0.0001f
			|| controller.runtimeGauge > 0.0001f
			|| !controller.autoReturnToNormalWhenEmpty;
	}
	float AutomaticPlaybackScale(const ECS::cmp_TimeController& controller, int automaticMode)
	{
		if (automaticMode == kAutomaticModeRewind)
			return std::max(0.0f, controller.automaticRewindPlaybackSpeed);
		if (automaticMode == kAutomaticModeFastForward)
			return std::max(1.0f, controller.automaticFastForwardScale);
		return 1.0f;
	}
	float AutomaticSunRate(const ECS::cmp_TimeController& controller, int automaticMode)
	{
		const float direction = automaticMode == kAutomaticModeRewind ? -1.0f : 1.0f;
		if (controller.automaticSyncSunToPlaybackSpeed)
		{
			const float baseRate = std::fabs(GamePauseState::GetTimeOfDayBaseAutoRate());
			return direction * baseRate * AutomaticPlaybackScale(controller, automaticMode);
		}
		return direction * std::max(0.0f, controller.automaticTimeHoursPerSecond);
	}
}
