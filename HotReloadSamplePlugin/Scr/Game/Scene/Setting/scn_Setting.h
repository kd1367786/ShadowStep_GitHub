#pragma once
#include "Framework/Scene/BaseScene.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

class scn_Setting final : public BaseScene
{
public:
	scn_Setting() = default;
	~scn_Setting() override = default;
	static constexpr SceneId StaticSceneId() noexcept { return SceneId::scn_Setting; }

	bool Init() override;
	void Event() override;
	void SaveData(Json& json) override;
	void LoadData(Json& json) override;

private:
	int m_debugCounter = 0;
};

void Register_scn_Setting(HotReload::HostContext& host, HotReload::SceneContext& scene);
