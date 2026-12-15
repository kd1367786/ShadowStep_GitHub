#pragma once

// ステージクリア演出ノード (ゲーム固有)。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"

namespace SceneNodes
{
	class StageClearNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
		static void UpdateTransformMoveRuntime(ECS::World& world, float dt);
	};
}
