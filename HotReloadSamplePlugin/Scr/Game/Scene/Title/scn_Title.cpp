#include "Pch.h"
#include "scn_Title.h"


NODEGRAPH_DEFINE_SIGNAL_KEY(TitleStartSignal, "Title.Start", "タイトル開始", "Title", "タイトルシーン開始直後に1回だけ発火します。BGMなどの開始Cue用です。")

namespace HRGen_scn_Title
{
	static constexpr const char* kSceneKey = "scn_Title";
	static constexpr const char* kSceneLabel = "scn_Title";
	static constexpr const char* kCategory = "HotReload";
	static constexpr SceneId kSceneId = scn_Title::StaticSceneId();

	static BaseScene* CreateRaw() { return new scn_Title(); }
	static void DestroyRaw(BaseScene* p) { delete static_cast<scn_Title*>(p); }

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

bool scn_Title::Init()
{
	m_titleStartSignalSent = false;
	m_saveLoad.SetFilename("Data/Scene/scn_Title.json");
	LoadJson();
	return true;
}

void scn_Title::Event()
{
	if (m_titleStartSignalSent) return;

	// Title BGMはSoundEmitterのCueをNodeGraphから再生する。
	// SceneStage.Startはステージ専用なので、タイトルでは専用Signalを1回だけ送る。
	for (auto& object : GetECSGameObjects())
	{
		if (!object.IsAlive() || object.GetName() != "Ecs制御") continue;

		Debug::NodeGraph::EmitProgramSignal(
			GetECS(),
			object.Handle(),
			TitleStartSignal,
			__FILE__,
			__LINE__);
		m_titleStartSignalSent = true;
		break;
	}
}

void scn_Title::SaveData(Json& json)
{
	json["debugCounter"] = m_debugCounter;
}

void scn_Title::LoadData(Json& json)
{
	if (!json.is_object()) return;
	const auto it = json.find("debugCounter");
	if (it != json.end() && it->is_number_integer())
	{
		m_debugCounter = it->get<int>();
	}
}

void Register_scn_Title(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const bool registered = HOTRELOAD_REGISTER_SCENE_ID_AUTO(
		host,
		scn_Title,
		HRGen_scn_Title::kSceneId,
		HRGen_scn_Title::kSceneKey,
		HRGen_scn_Title::kSceneLabel,
		HRGen_scn_Title::kCategory,
		&HRGen_scn_Title::CreateRaw,
		&HRGen_scn_Title::DestroyRaw);

	HotReload::RegisterSceneChangeCommand(host, HRGen_scn_Title::kSceneLabel, &HRGen_scn_Title::Cmd_ChangeScene);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered generated scene: ", HRGen_scn_Title::kSceneKey)
			: HotReload::MakePrefixedLabel("Register SceneId unavailable or failed: ", HRGen_scn_Title::kSceneKey);
		host.Log(message.c_str());
	}
}
