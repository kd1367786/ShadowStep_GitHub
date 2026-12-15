#pragma once
#include "Framework/Scene/BaseScene.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

class scn_Title final : public BaseScene
{
public:
	scn_Title() = default;
	~scn_Title() override = default;
	static constexpr SceneId StaticSceneId() noexcept { return SceneId::scn_Title; }

	bool Init() override;
	void Event() override;
	void SaveData(Json& json) override;
	void LoadData(Json& json) override;

private:
	int m_debugCounter = 0;
	bool m_titleStartSignalSent = false;
};

void Register_scn_Title(HotReload::HostContext& host, HotReload::SceneContext& scene);
