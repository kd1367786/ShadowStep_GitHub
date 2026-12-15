#pragma once

// 夜の危険度に応じた影の表示切替とシグナル発火。

#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"

namespace TimeControlRuntime
{

	void RestoreNightShadowVisibility();


	void UpdateNightDangerSignals(ECS::World& world, ECS::Entity controllerEntity, ECS::cmp_TimeController& controller, float dt, bool gameplayEnabled);

}
