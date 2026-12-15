#pragma once

// カメラ切り替え・ブレンドノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSWorld.h"

namespace SceneNodes
{
	class CameraControlNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
		static void UpdateCameraBlendNodeWaitRuntime(ECS::World& world);
	};
}
