#pragma once

#include "Editor/BaseEditor/BaseEditor.h"

class InspectorEditor : public BaseEditor
{
public:
	InspectorEditor() = default;
	~InspectorEditor() override = default;

	void Init() override;
	void DrawUI() override;

private:
	void DrawGameObjectInspector();
	void DrawEcsInspector();
};
