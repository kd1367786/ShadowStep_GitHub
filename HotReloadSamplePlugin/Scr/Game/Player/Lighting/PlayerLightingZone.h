#pragma once

// 影/光ゾーン判定と夜間危険度によるプレイヤー状態更新。

#include "Scr/Game/Player/PlayerCommon.h"

namespace PlayerRuntime
{

	ECS::NightDangerEvaluation ResolveNightDangerEvaluation(ECS::World& world);


	void UpdatePlayerShadow(ECS::World& world, ECS::Entity entity, cmp_Player& player, bool physicsAlreadySynchronized,
		const ECS::NightDangerEvaluation& nightDanger);

}
