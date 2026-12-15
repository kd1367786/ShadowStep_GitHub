#pragma once

#include "Framework/HotReload/HotReloadPluginGameObject.h"

class obj_Camera final : public GameObject
{
public:
	obj_Camera() = default;
	~obj_Camera() override { Release(); }

	void Init() override;
	void Update() override;
	void PreDraw() override;
	void Release() override;

	Camera& GetCamera() { return m_camera; }
	const Camera& GetCamera() const { return m_camera; }

private:
	Camera m_camera;
	bool m_isMove = false;
};

void Register_obj_Camera(HotReload::HostContext& host, HotReload::SceneContext& scene);
