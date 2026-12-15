#pragma once

#include "Editor/BaseEditor/BaseEditor.h"

class BaseScene;

class HotReloadEditor : public BaseEditor
{
public:
	HotReloadEditor() = default;
	~HotReloadEditor() override = default;

	void Init() override;
	void DrawUI() override;
	// ホットリロードウィンドウの各区画。scene はウィンドウ描画開始時の Scene (途中の再読込で変わっても同じものを使う)。
	void DrawBuildSection(BaseScene* scene);
	void DrawLoadSection(BaseScene* scene);
	void DrawPluginCommandSection(BaseScene* scene);
	void DrawTemplateSection(BaseScene* scene);
	void DrawGeneratedSourcesSection(BaseScene* scene);

	static void RuntimeUpdate(BaseScene* scene, float dt);

	static void SetAutoReloadEnabled(bool enabled);
	static bool GetAutoReloadEnabled();
	static void SetRuntimeCheckIntervalSeconds(float seconds);
	static float GetRuntimeCheckIntervalSeconds();
};
