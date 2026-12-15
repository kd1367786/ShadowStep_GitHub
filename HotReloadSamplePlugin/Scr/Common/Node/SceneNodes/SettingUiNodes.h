#pragma once

// 設定 UI (CheckBox / Slider / List) 制御ノード。
#include <cstdint>
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace SceneNodes
{
	class SettingUiNodes final
	{
	public:
		// NodeGraph の関数レジストリへ、このノード群を登録する。
		static void Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId);
	};
}
