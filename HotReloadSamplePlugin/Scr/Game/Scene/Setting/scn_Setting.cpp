#include "Pch.h"
#include "scn_Setting.h"

namespace HRGen_scn_Setting
{
	static constexpr const char* kSceneKey = "scn_Setting";
	static constexpr const char* kSceneLabel = "scn_Setting";
	static constexpr const char* kCategory = "HotReload";
	static constexpr SceneId kSceneId = scn_Setting::StaticSceneId();

	static BaseScene* CreateRaw() { return new scn_Setting(); }
	static void DestroyRaw(BaseScene* p) { delete static_cast<scn_Setting*>(p); }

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

bool scn_Setting::Init()
{
	m_saveLoad.SetFilename("Data/Scene/scn_Setting.json");
	LoadJson();
	return true;
}

void scn_Setting::Event()
{
	// TODO: 入力、シーン遷移、更新処理をここに追加する。
}

void scn_Setting::SaveData(Json& json)
{
	json["debugCounter"] = m_debugCounter;
}

void scn_Setting::LoadData(Json& json)
{
	if (!json.is_object()) return;
	const auto it = json.find("debugCounter");
	if (it != json.end() && it->is_number_integer())
	{
		m_debugCounter = it->get<int>();
	}
}

void Register_scn_Setting(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const bool registered = HOTRELOAD_REGISTER_SCENE_ID_AUTO(
		host,
		scn_Setting,
		HRGen_scn_Setting::kSceneId,
		HRGen_scn_Setting::kSceneKey,
		HRGen_scn_Setting::kSceneLabel,
		HRGen_scn_Setting::kCategory,
		&HRGen_scn_Setting::CreateRaw,
		&HRGen_scn_Setting::DestroyRaw);

	HotReload::RegisterSceneChangeCommand(host, HRGen_scn_Setting::kSceneLabel, &HRGen_scn_Setting::Cmd_ChangeScene);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered generated scene: ", HRGen_scn_Setting::kSceneKey)
			: HotReload::MakePrefixedLabel("Register SceneId unavailable or failed: ", HRGen_scn_Setting::kSceneKey);
		host.Log(message.c_str());
	}
}
