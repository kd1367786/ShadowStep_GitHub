#include "Pch.h"
#include "scn_Direction.h"

namespace HRGen_scn_Direction
{
	static constexpr const char* kSceneKey = "scn_Direction";
	static constexpr const char* kSceneLabel = "scn_Direction";
	static constexpr const char* kCategory = "HotReload";
	static constexpr SceneId kSceneId = scn_Direction::StaticSceneId();

	static BaseScene* CreateRaw() { return new scn_Direction(); }
	static void DestroyRaw(BaseScene* p) { delete static_cast<scn_Direction*>(p); }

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

bool scn_Direction::Init()
{
	m_saveLoad.SetFilename("Data/Scene/scn_Direction.json");
	LoadJson();
	return true;
}

void scn_Direction::Event()
{
	// TODO: 入力、シーン遷移、更新処理をここに追加する。
}

void scn_Direction::SaveData(Json& json)
{
	json["debugCounter"] = m_debugCounter;
}

void scn_Direction::LoadData(Json& json)
{
	if (!json.is_object()) return;
	const auto it = json.find("debugCounter");
	if (it != json.end() && it->is_number_integer())
	{
		m_debugCounter = it->get<int>();
	}
}

void Register_scn_Direction(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const bool registered = HOTRELOAD_REGISTER_SCENE_ID_AUTO(
		host,
		scn_Direction,
		HRGen_scn_Direction::kSceneId,
		HRGen_scn_Direction::kSceneKey,
		HRGen_scn_Direction::kSceneLabel,
		HRGen_scn_Direction::kCategory,
		&HRGen_scn_Direction::CreateRaw,
		&HRGen_scn_Direction::DestroyRaw);

	HotReload::RegisterSceneChangeCommand(host, HRGen_scn_Direction::kSceneLabel, &HRGen_scn_Direction::Cmd_ChangeScene);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered generated scene: ", HRGen_scn_Direction::kSceneKey)
			: HotReload::MakePrefixedLabel("Register SceneId unavailable or failed: ", HRGen_scn_Direction::kSceneKey);
		host.Log(message.c_str());
	}
}
