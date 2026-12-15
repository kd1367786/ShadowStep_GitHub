#include "Pch.h"
#include "scn_StageSelect.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"

#include "Framework/Runtime/UserSettings.h"

namespace
{
}

namespace HRGen_scn_StageSelect
{
	static constexpr const char* kSceneKey = "scn_StageSelect";
	static constexpr const char* kSceneLabel = "scn_StageSelect";
	static constexpr const char* kCategory = "HotReload";
	static constexpr SceneId kSceneId = scn_StageSelect::StaticSceneId();

	static BaseScene* CreateRaw() { return new scn_StageSelect(); }
	static void DestroyRaw(BaseScene* p) { delete static_cast<scn_StageSelect*>(p); }

	static void Cmd_ChangeScene(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		(void)scene;
		const bool ok = host.RequestChangeScene ? host.RequestChangeScene(kSceneId) : false;
		if (host.Log)
		{
			const std::string message = ok
				? HotReload::MakePrefixedLabel("Requested scene change: ", kSceneKey)
				: HotReload::MakePrefixedLabel("RequestChangeScene(SceneId) unavailable or failed: ", kSceneKey);
			host.Log(message.c_str());
		}
	}
}

bool scn_StageSelect::Init()
{
	m_saveLoad.SetFilename("Data/Scene/scn_StageSelect.json");
	LoadJson();
	return true;
}

void scn_StageSelect::Event()
{
	// Event は Play 中だけ呼ばれるので、編集中には鳴らない。
	// シーン切り替えのフェードは MyAudio がすべての音へ掛けるので、入る時・出る時の音量はここで扱わなくてよい。
	// BGM はシーンのノード（SceneStage.Start → Audio.PlayCue のループの Cue）が鳴らす。
	m_bgmRequested = true;
}

void scn_StageSelect::Term()
{
	if (m_bgm)
	{
		m_bgm->Stop();
		m_bgm.reset();
	}
	m_bgmRequested = false;
	BaseScene::Term();
}

void scn_StageSelect::SaveData(Json& json)
{
	json["debugCounter"] = m_debugCounter;
}

void scn_StageSelect::LoadData(Json& json)
{
	if (!json.is_object()) return;
	const auto it = json.find("debugCounter");
	if (it != json.end() && it->is_number_integer())
	{
		m_debugCounter = it->get<int>();
	}
}

void Register_scn_StageSelect(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const bool registered = HOTRELOAD_REGISTER_SCENE_ID_AUTO(
		host,
		scn_StageSelect,
		HRGen_scn_StageSelect::kSceneId,
		HRGen_scn_StageSelect::kSceneKey,
		HRGen_scn_StageSelect::kSceneLabel,
		HRGen_scn_StageSelect::kCategory,
		&HRGen_scn_StageSelect::CreateRaw,
		&HRGen_scn_StageSelect::DestroyRaw);

	HotReload::RegisterSceneChangeCommand(host, HRGen_scn_StageSelect::kSceneLabel, &HRGen_scn_StageSelect::Cmd_ChangeScene);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered generated scene: ", HRGen_scn_StageSelect::kSceneKey)
			: HotReload::MakePrefixedLabel("Register SceneId unavailable or failed: ", HRGen_scn_StageSelect::kSceneKey);
		host.Log(message.c_str());
	}
}
