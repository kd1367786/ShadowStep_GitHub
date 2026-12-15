#pragma once
#include "Framework/Scene/BaseScene.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

class scn_Game final : public BaseScene
{
public:
	scn_Game() = default;
	~scn_Game() override = default;
	static constexpr SceneId StaticSceneId() noexcept { return SceneId::scn_Game; }

	bool Init() override;
	void Event() override;
	void SaveData(Json& json) override;
	void LoadData(Json& json) override;

private:
	int m_debugCounter = 0;
};

void Register_scn_Game(HotReload::HostContext& host, HotReload::SceneContext& scene);
