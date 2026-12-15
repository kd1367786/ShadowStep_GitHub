#pragma once

// Entity / Scene の更新停止・再開ノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	enum class EntityUpdateControlTarget : int
	{
		ThisEntity = 0,
		NamedEntity = 1,
	};

	ECS::SystemPhaseMask ResolveUpdateControlPhaseMask(const Debug::NodeGraph::NodeGraphNode& node);

	ECS::Entity ResolveUpdateControlTargetEntity(
		ECS::World* expectedWorld,
		const Debug::NodeGraph::NodeGraphNode& node,
		bool* outDuplicate = nullptr);

	ECS::Entity ResolveEntityUpdateControlTarget(Debug::NodeGraph::FunctionContext& context);

	void DrawUpdateControlPhaseSelector(Debug::NodeGraph::NodeGraphNode& node);

	void DrawUpdateControlTargetSelector(Debug::NodeGraph::FunctionContext& context);

	class UpdateControlNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
	};
}
