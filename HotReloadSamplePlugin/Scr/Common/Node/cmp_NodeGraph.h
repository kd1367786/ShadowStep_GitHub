#pragma once

#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/NodeGraph/NodeGraphTypes.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
struct cmp_NodeGraph final : public ECS::IComponent
{
	Debug::NodeGraph::NodeGraphData graph;

	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_NodeGraph = ECS::cmp_NodeGraph;

void Register_cmp_NodeGraph(HotReload::HostContext& host, HotReload::SceneContext& scene);

// 特定のEntityに属さないイベント（メニュー・チェックポイントなど）を送る窓口。
// world の中で、このイベントの受信ノードを持つ全Entityへ送る。音・演出はそのノード（Audio.PlayCue など）が出す。
namespace NodeGraphSignalRouting
{
	// 送った先（受信ノードを持つEntity）の数を返す。
	size_t Broadcast(ECS::World& world, const Debug::NodeGraph::ProgramSignalHandle& signal);

	// 今のシーンの World へ Broadcast する。送った先の数を返す（シーンが無ければ 0）。
	size_t BroadcastToCurrentScene(const Debug::NodeGraph::ProgramSignalHandle& signal);
}
