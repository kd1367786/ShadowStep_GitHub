#include "Pch.h"
#include "Scr/Common/Node/sys_SceneNodeGraph.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"
#include "Scr/Common/Node/SceneNodes/ECSObjectLoadNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneChangeNodes.h"
#include "Scr/Common/Node/SceneNodes/DeleteObjectNodes.h"
#include "Scr/Common/Node/SceneNodes/RuntimeFlushNodes.h"
#include "Scr/Common/Node/SceneNodes/CameraControlNodes.h"
#include "Scr/Common/Node/SceneNodes/StringRenderNodes.h"
#include "Scr/Common/Node/SceneNodes/UiGroupNodes.h"
#include "Scr/Common/Node/SceneNodes/SettingUiNodes.h"
#include "Scr/Common/Node/SceneNodes/RuntimeDisplayNodes.h"
#include "Scr/Common/Node/SceneNodes/PlainFogNodes.h"
#include "Scr/Common/Node/SceneNodes/PointFogNodes.h"
#include "Scr/Common/Node/SceneNodes/ColliderNodes.h"

NODEGRAPH_DEFINE_SIGNAL_KEY(SettingCheckBox2DChangedSignal, "UI.SettingCheckBox2D.Changed", "CheckBox2D Changed", "Setting UI", "cmp_SettingCheckBox2Dの値がクリック等で実際に変わった瞬間だけ発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(SettingSlider2DChangedSignal, "UI.SettingSlider2D.Changed", "Slider2D Changed", "Setting UI", "cmp_SettingSlider2Dの値がドラッグ等で実際に変わった瞬間だけ発火します。軽い設定向けです。")
NODEGRAPH_DEFINE_SIGNAL_KEY(SettingSlider2DReleasedSignal, "UI.SettingSlider2D.Released", "Slider2D Released", "Setting UI", "cmp_SettingSlider2Dのドラッグを離した瞬間だけ発火します。解像度倍率や描画品質など重い反映向けです。")
NODEGRAPH_DEFINE_SIGNAL_KEY(SettingList2DChangedSignal, "UI.SettingList2D.Changed", "List2D Changed", "Setting UI", "cmp_SettingList2Dの選択Index/選択Maskが実際に変わった瞬間だけ発火します。スクロールや開閉だけでは発火しません。")

namespace HRGen_sys_SceneNodeGraph
{
	static void RegisterSceneFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		SceneNodes::UpdateControlNodes::Register(registry, ownerId);
		SceneNodes::ECSObjectLoadNodes::Register(registry, ownerId);
		SceneNodes::SceneChangeNodes::Register(registry, ownerId);
		SceneNodes::DeleteObjectNodes::Register(registry, ownerId);
		SceneNodes::CameraControlNodes::Register(registry, ownerId);
		SceneNodes::StringRenderNodes::Register(registry, ownerId);
		SceneNodes::UiGroupNodes::Register(registry, ownerId);
		SceneNodes::SettingUiNodes::Register(registry, ownerId);
		SceneNodes::RuntimeDisplayNodes::Register(registry, ownerId);
		SceneNodes::PlainFogNodes::Register(registry, ownerId);
		SceneNodes::PointFogNodes::Register(registry, ownerId);
		SceneNodes::ColliderNodes::Register(registry, ownerId);
		// ゲーム固有ノード（StageClear 等）は GameCommonIntegration::Install で Game 側が登録する。

		if (host.Log)
		{
			host.Log("Registered NodeGraph Scene / SceneTransition / ECS Object / StringRender / UI Setting / UI-Entity Group / Camera Control / Display / Graphics / Physics / Update Control nodes.");
		}
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(SceneNodes::kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_SceneNodeGraph(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_sys_SceneNodeGraph::RegisterSceneFunctions(ownerId, host);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SceneNodeGraph, &HRGen_sys_SceneNodeGraph::Cmd_Rebuild);
	(void)scene;
}
