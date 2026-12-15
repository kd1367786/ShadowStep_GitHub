#pragma once

#include "Editor/BaseEditor/BaseEditor.h"

namespace Debug::NodeGraph
{
	class NodeGraphEditor final : public BaseEditor
	{
	public:
		void DrawUI() override;
	};
}
