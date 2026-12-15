#pragma once

// プレイヤーの行動ステート（Wait / Walk / Jump）の判定と遷移。
// 遷移時に Player.State.*.Enter シグナルを発火し、モーション再生はノードグラフ側で行う。

#include "Scr/Game/Player/PlayerCommon.h"

namespace PlayerRuntime
{
	void EmitPlayerActionStateSignal(ECS::World& world, ECS::Entity entity, PlayerActionState state);

	void SetPlayerActionState(ECS::World& world, ECS::Entity entity, cmp_Player& player, PlayerActionState nextState);

	PlayerActionState ResolvePlayerActionState(const cmp_Player& player, bool hasMoveInput, bool jumpedThisFrame);
}
