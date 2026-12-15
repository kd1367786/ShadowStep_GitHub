#include "Pch.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNightDanger.h"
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
#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"
#include "Scr/Game/TimeControl/Detail/TimeControlDial.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNodeFunctions.h"

namespace TimeControlRuntime
{
	namespace
	{
	void PublishNightShadowTransition(
		const ECS::cmp_TimeController& controller,
		const ECS::NightDangerEvaluation& night)
	{
		const float dangerElevationDegrees = std::clamp(
			std::isfinite(controller.nightDangerSunElevationDegrees)
				? controller.nightDangerSunElevationDegrees
				: 0.0f,
			-89.0f, 89.0f);
		constexpr float kDegreesToRadians = 0.017453292519943295f;
		const float dangerStartSunHeight = std::sin(dangerElevationDegrees * kDegreesToRadians);
		GamePauseState::SetNightShadowTransition(
			night.valid, dangerStartSunHeight, night.danger, night.shadowVisibility);
	}
	}

	void RestoreNightShadowVisibility()
	{
		GamePauseState::ClearNightShadowTransition();
	}
	void UpdateNightDangerSignals(ECS::World& world, ECS::Entity controllerEntity, ECS::cmp_TimeController& controller, float dt, bool gameplayEnabled)
	{
		// GameOverをNodeへ渡した後は死亡演出中もUI状態を維持する。
		// 判定式はPlayerと白い影表示でも同じEvaluateNightDangerを使用する。
		const bool evaluateNight = gameplayEnabled || controller.runtimeNightGameOverFired;
		ECS::NightDangerEvaluation night = ECS::EvaluateNightDanger(controller, evaluateNight);

		// 「夜が近づいている」Warningは太陽高度の位置だけでなく進行方向も見る。
		// 高度だけで判定すると、朝に太陽が昇ってDangerを抜けた直後も同じ角度帯を通るため、
		// 夜接近UIが再表示される。Dangerは朝でも安全高度へ戻るまで継続し、Warningだけを
		// 日没方向へ限定することで、見た目と実際の危険条件を食い違わせない。
		constexpr float kSunDirectionDeadZoneDegrees = 0.001f;
		if (!controller.runtimeNightSunDirectionInitialized)
		{
			controller.runtimeNightPreviousSunElevationDegrees = night.sunElevationDegrees;
			controller.runtimeNightSunDirectionInitialized = true;
			controller.runtimeNightSunDescending = false;
		}
		else
		{
			const float elevationDelta = night.sunElevationDegrees - controller.runtimeNightPreviousSunElevationDegrees;
			if (elevationDelta < -kSunDirectionDeadZoneDegrees)
				controller.runtimeNightSunDescending = true;
			else if (elevationDelta > kSunDirectionDeadZoneDegrees)
				controller.runtimeNightSunDescending = false;
			controller.runtimeNightPreviousSunElevationDegrees = night.sunElevationDegrees;
		}

		if (controller.nightWarningOnlyWhenApproaching
			&& night.warning
			&& !night.danger
			&& !controller.runtimeNightSunDescending)
		{
			night.warning = false;
			night.warningProgress = 0.0f;
		}
		const bool warningNow = night.warning;
		const bool dangerNow = night.danger;

		// Danger成立フレームで影可視率とPlayer damageを同時に切り替える。
		// runtimeNightShadowFadeは旧データ/Inspector互換のため0/1だけ保持する。
		controller.runtimeNightShadowFade = dangerNow ? 1.0f : 0.0f;

		// sys_TimeControl(order -1000)で一度だけ確定し、同じ値を見た目とPlayerへ公開する。
		controller.runtimeNightFactor = night.nightFactor;
		controller.runtimeNightWarningProgress = night.warningProgress;
		controller.runtimeNightShadowVisibility = night.shadowVisibility;
		controller.runtimeNightDamagePerSecond = night.damagePerSecond;
		controller.runtimeNightEvaluationValid = true;

		// 同じフレームの描画とPlayer判定が、同一のDanger境界・影可視率を使う。
		PublishNightShadowTransition(controller, night);

		const bool warningBefore = controller.runtimeNightWarning;
		const bool dangerBefore = controller.runtimeNightDanger;

		// 下降時はDanger Exit -> Warning Exitの順にする。
		// 危険域から一気に昼へ戻った場合、UIノードの最終状態が確実にStopになる。
		if (dangerBefore && !dangerNow)
			Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Night.Danger.Exit", __FILE__, __LINE__);
		if (warningBefore && !warningNow)
			Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Night.Warning.Exit", __FILE__, __LINE__);
		if (!warningBefore && warningNow)
			Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Night.Warning.Enter", __FILE__, __LINE__);
		if (!dangerBefore && dangerNow)
			Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Night.Danger.Enter", __FILE__, __LINE__);

		controller.runtimeNightWarning = warningNow;
		controller.runtimeNightDanger = dangerNow;

		if (!dangerNow)
		{
			controller.runtimeNightExposure = 0.0f;
			controller.runtimeNightGameOverFired = false;
			return;
		}

		if (!gameplayEnabled) return;

		if (std::isfinite(dt) && dt > 0.0f)
		{
			controller.runtimeNightExposure += dt * night.damagePerSecond;
			controller.runtimeNightExposure = std::clamp(controller.runtimeNightExposure, 0.0f, 1.0f);
		}

		if (controller.runtimeNightExposure >= 1.0f && !controller.runtimeNightGameOverFired)
		{
			controller.runtimeNightGameOverFired = true;
			Debug::NodeGraph::EmitProgramSignal(world, controllerEntity, "Time.Night.GameOver", __FILE__, __LINE__);
		}
	}
}
