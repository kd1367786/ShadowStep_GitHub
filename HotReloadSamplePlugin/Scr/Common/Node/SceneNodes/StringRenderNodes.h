#pragma once

// StringRender の表示・位置制御ノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace SceneNodes
{
	class StringRenderNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
	};
}
