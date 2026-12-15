#pragma once

// Entity / GameObject の削除ノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	void FlushPendingSceneObjectDeletes(ECS::World& world);

	class DeleteObjectNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
	};
}
