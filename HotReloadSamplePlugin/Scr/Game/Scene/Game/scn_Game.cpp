#include "Pch.h"
#include "scn_Game.h"

namespace HRGen_scn_Game
{
	static constexpr const char* kSceneKey = "scn_Game";
	static constexpr const char* kSceneLabel = "scn_Game";
	static constexpr const char* kCategory = "HotReload";
	static constexpr SceneId kSceneId = scn_Game::StaticSceneId();

	static BaseScene* CreateRaw() { return new scn_Game(); }
	static void DestroyRaw(BaseScene* p) { delete static_cast<scn_Game*>(p); }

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

bool scn_Game::Init()
{
	m_saveLoad.SetFilename("Data/Scene/scn_Game.json");
	LoadJson();
	return true;
}

void scn_Game::Event()
{
	// TODO: 入力、シーン遷移、更新処理をここに追加する。
}

void scn_Game::SaveData(Json& json)
{
	json["debugCounter"] = m_debugCounter;
}

void scn_Game::LoadData(Json& json)
{
	if (!json.is_object()) return;
	const auto it = json.find("debugCounter");
	if (it != json.end() && it->is_number_integer())
	{
		m_debugCounter = it->get<int>();
	}
}

void Register_scn_Game(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const bool registered = HOTRELOAD_REGISTER_SCENE_ID_AUTO(
		host,
		scn_Game,
		HRGen_scn_Game::kSceneId,
		HRGen_scn_Game::kSceneKey,
		HRGen_scn_Game::kSceneLabel,
		HRGen_scn_Game::kCategory,
		&HRGen_scn_Game::CreateRaw,
		&HRGen_scn_Game::DestroyRaw);

	HotReload::RegisterSceneChangeCommand(host, HRGen_scn_Game::kSceneLabel, &HRGen_scn_Game::Cmd_ChangeScene);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered generated scene: ", HRGen_scn_Game::kSceneKey)
			: HotReload::MakePrefixedLabel("Register SceneId unavailable or failed: ", HRGen_scn_Game::kSceneKey);
		host.Log(message.c_str());
	}
}
