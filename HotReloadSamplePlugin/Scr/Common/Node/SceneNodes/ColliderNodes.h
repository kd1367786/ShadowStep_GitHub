#pragma once

// Collider の有効・無効切り替えノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace SceneNodes
{
	class ColliderNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
	};
}
