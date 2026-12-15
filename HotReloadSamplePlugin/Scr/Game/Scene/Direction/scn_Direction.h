#pragma once
#include "Framework/Scene/BaseScene.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

class scn_Direction final : public BaseScene
{
public:
	scn_Direction() = default;
	~scn_Direction() override = default;
	static constexpr SceneId StaticSceneId() noexcept { return SceneId::scn_Direction; }

	bool Init() override;
	void Event() override;
	void SaveData(Json& json) override;
	void LoadData(Json& json) override;

private:
	int m_debugCounter = 0;
};

void Register_scn_Direction(HotReload::HostContext& host, HotReload::SceneContext& scene);
