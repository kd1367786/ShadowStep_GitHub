#pragma once

// ECS Object セーブ JSON のロードノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	void MoveLoadedRootToCallerPosition(ECS::World& world, ECS::Entity caller, ECS::Entity loadedRoot);

	class ECSObjectLoadNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
	};
}
