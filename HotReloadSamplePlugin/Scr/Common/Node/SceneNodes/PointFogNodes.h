#pragma once

// ポイントフォグ制御ノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"

namespace SceneNodes
{
	class PointFogNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
		static void UpdatePointFogTransitionNodeWaitRuntime(ECS::World& world);
	};
}
