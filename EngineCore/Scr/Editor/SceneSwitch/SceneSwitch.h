#pragma once

class SceneSwitch : public BaseEditor
{
public:
	SceneSwitch() = default;
	~SceneSwitch() override = default;

	void Init() override;
	void DrawUI() override;

};
