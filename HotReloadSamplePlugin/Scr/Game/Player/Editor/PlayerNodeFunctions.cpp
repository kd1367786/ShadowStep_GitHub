#include "Pch.h"
#include "Scr/Game/Player/Editor/PlayerNodeFunctions.h"
#include "Scr/Game/Player/PlayerSignals.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

using namespace PlayerSignals;

namespace PlayerNodeFunctions
{
	namespace
	{
		void ConfigureTriggerGameOver(Debug::NodeGraph::NodeGraphNode& node)
		{
			node.title = "Trigger Player GameOver";
		}

		void ExecuteTriggerGameOver(Debug::NodeGraph::FunctionContext& context)
		{
			if (!context.world)
			{
				context.continueExecution = false;
				return;
			}

			auto* player = context.world->Get<cmp_Player>(context.entity);
			if (!player)
			{
				context.continueExecution = false;
				return;
			}

			if (GameSharedState::IsDebugPlayerInvincible())
			{
				player->m_disappearanceGauge = 0.0f;
				player->m_gameOver = false;
				return;
			}

			if (!player->m_gameOver)
			{
				if (Debug::CpuScopeProfiler::IsEnabled())
				{
					// どのノード列から呼ばれたか（罠 / 夜など）を後から追えるよう、高さと時刻を添える。
					float y = 0.0f;
					if (const auto* tr = context.world->Get<ECS::TransformComponent>(context.entity)) y = tr->world.Translation().y;
					char from[160];
					std::snprintf(from, sizeof(from), "y=%.2f hour=%.2f nightDanger=%d",
						y, GamePauseState::GetTimeOfDayHour(), GamePauseState::IsNightShadowPhaseActive() ? 1 : 0);
					Debug::CpuScopeProfiler::Record("Event/Player GameOver: node trigger", 1.0, from);
				}
				player->m_disappearanceGauge = 1.0f;
				player->m_gameOver = true;
			}

			// 日向GameOverと同じ既存入口へ合流する。死亡演出やReloadをここへ複製しない。
			NODEGRAPH_SIGNAL(*context.world, context.entity, GameOver);
		}
	}

	void RegisterNodeFunctions(uint64_t ownerId)
	{
		Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
			"Player.GameOver.Trigger",
			"Trigger Player GameOver",
			"Player / Game Result",
			"cmp_PlayerをGameOverへし、既存Player State.Over.Enter Signalへ合流します。夜やギミック側はこのノードを接続してください。",
			100,
			ownerId,
			&ConfigureTriggerGameOver,
			nullptr,
			&ExecuteTriggerGameOver,
			nullptr,
			"cmp_Player");
	}
}
