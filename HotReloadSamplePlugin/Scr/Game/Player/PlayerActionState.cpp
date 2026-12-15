#include "Pch.h"
#include "Scr/Game/Player/PlayerActionState.h"
#include "Scr/Game/Player/PlayerSignals.h"

using namespace PlayerSignals;

namespace PlayerRuntime
{
	void EmitPlayerActionStateSignal(ECS::World& world, ECS::Entity entity, PlayerActionState state)
	{
		switch (state)
		{
		case PlayerActionState::Wait:
			NODEGRAPH_SIGNAL(world, entity, playerStateWait);
			break;
		case PlayerActionState::Walk:
			NODEGRAPH_SIGNAL(world, entity, playerStateWalk);
			break;
		case PlayerActionState::Jump:
			NODEGRAPH_SIGNAL(world, entity, playerStateJump);
			break;
		default:
			break;
		}
	}

	void SetPlayerActionState(ECS::World& world, ECS::Entity entity, cmp_Player& player, PlayerActionState nextState)
	{
		const bool changed = !player.m_actionStateInitialized || player.m_actionState != nextState;
		player.m_actionStateChanged = changed;
		if (!changed)
		{
			return;
		}

		player.m_lastActionState = player.m_actionState;
		player.m_actionState = nextState;
		player.m_actionStateInitialized = true;

		if (player.m_actionStateNodeSignalEnabled)
		{
			// 空中から地面へ戻った瞬間は「着地した」を先に出す（着地の光 → Walk/Wait の順でノードが動く）。
			if (player.m_lastActionState == PlayerActionState::Jump && nextState != PlayerActionState::Jump)
			{
				NODEGRAPH_SIGNAL(world, entity, playerLand);
			}
			EmitPlayerActionStateSignal(world, entity, nextState);
		}
	}

	PlayerActionState ResolvePlayerActionState(const cmp_Player& player, bool hasMoveInput, bool jumpedThisFrame)
	{
		if (jumpedThisFrame || !player.m_grounded)
		{
			return PlayerActionState::Jump;
		}

		return hasMoveInput ? PlayerActionState::Walk : PlayerActionState::Wait;
	}
}
