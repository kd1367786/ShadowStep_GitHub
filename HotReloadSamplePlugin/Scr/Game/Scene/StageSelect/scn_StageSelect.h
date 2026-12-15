#pragma once
#include "Framework/Scene/BaseScene.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

#include <memory>

class SoundInstance;

class scn_StageSelect final : public BaseScene
{
public:
	scn_StageSelect() = default;
	~scn_StageSelect() override = default;
	static constexpr SceneId StaticSceneId() noexcept { return SceneId::scn_StageSelect; }

	bool Init() override;
	void Event() override;
	void Term() override;
	void SaveData(Json& json) override;
	void LoadData(Json& json) override;

private:
	int m_debugCounter = 0;
	// ステージセレクトのBGM。シーンにSoundEmitterを置いていないので、シーンが自分で鳴らす。
	std::shared_ptr<SoundInstance> m_bgm;
	// 読み込みに失敗した時に毎フレーム読み直さないよう、試すのは1回だけ。
	bool m_bgmRequested = false;
};

void Register_scn_StageSelect(HotReload::HostContext& host, HotReload::SceneContext& scene);
