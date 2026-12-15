#pragma once

// フレーム境界で保留処理を反映するノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"

namespace SceneNodes
{
	class RuntimeFlushNodes final
	{
	public:
		static void EmitPendingSceneStartSignalsIfNeeded(ECS::World& world);
		static void FlushPendingECSObjectLoads(ECS::World& world);
	};
}
