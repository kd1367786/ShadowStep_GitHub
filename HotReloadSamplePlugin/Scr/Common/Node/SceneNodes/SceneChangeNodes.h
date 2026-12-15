#pragma once

// Scene 切り替え・ステージ再ロードノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	std::string ResolveNodeSceneKey(const Debug::NodeGraph::NodeGraphNode& node);

	std::string ResolveSceneJsonOverridePath(const Debug::NodeGraph::NodeGraphNode& node);

	void ConfigureSceneTransitionDefaults(Debug::NodeGraph::NodeGraphNode& node);

	void DrawSceneSelector(Debug::NodeGraph::FunctionContext& context);

	SceneTransitionDesc BuildSceneTransitionDescFromNode(const Debug::NodeGraph::NodeGraphNode& node);

	class SceneChangeNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
		static void UpdateTransitionFadeInReadyNodeWaitRuntime(ECS::World& world);
	};
}
