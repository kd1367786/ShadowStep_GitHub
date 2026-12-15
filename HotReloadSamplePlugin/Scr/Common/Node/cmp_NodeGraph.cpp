#include "Pch.h"
#include "cmp_NodeGraph.h"

#include "Framework/NodeGraph/NodeGraphTargetRegistry.h"
#include "Framework/Scene/BaseScene.h"
#include "Framework/Scene/SceneManager.h"

#include <vector>


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_NodeGraph::ExposeToEditor()
{
	ImGui::TextDisabled("ノードグラフ本体 / 処理のつなぎだけを保存します");
	ImGui::TextWrapped("音・エフェクト・当たり判定などの実体設定は各Component側に分けています。NodeGraphはそれらのCue名を呼ぶだけです。");
	ImGui::TextWrapped("ノードなしでも動く通常Componentと、NodeGraphから呼ぶCue用ComponentはInspectorのカテゴリで分けています。");
	ImGui::Text("ノード数: %d", static_cast<int>(graph.nodes.size()));
	ImGui::Checkbox("グラフ有効###Graph Enabled", &graph.enabled);
}

void ECS::cmp_NodeGraph::SaveData(Json& json) const
{
	graph.SaveData(json);
}

void ECS::cmp_NodeGraph::LoadData(const Json& json)
{
	graph.LoadData(json);
}

namespace HRGen_cmp_NodeGraph
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_NodeGraph);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 100;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Node;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_NodeGraph>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<cmp_NodeGraph>(entity))
		{
			world.Emplace<cmp_NodeGraph>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_NodeGraph>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_NodeGraph>(entity))
		{
			component->ExposeToEditor();
		}
	}

	static Debug::NodeGraph::NodeGraphData* GetGraph(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_NodeGraph>(entity))
		{
			return &component->graph;
		}
		return nullptr;
	}
}

void Register_cmp_NodeGraph(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_NodeGraph,
		HRGen_cmp_NodeGraph::kCategory,
		HRGen_cmp_NodeGraph::kOrder,
		&HRGen_cmp_NodeGraph::Has,
		&HRGen_cmp_NodeGraph::Add,
		&HRGen_cmp_NodeGraph::Remove,
		&HRGen_cmp_NodeGraph::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_NodeGraph, HRGen_cmp_NodeGraph::kOrder, ownerId);

	Debug::NodeGraph::NodeGraphTargetRegistry::Instance().RegisterRaw(
		HRGen_cmp_NodeGraph::kDisplayName,
		HRGen_cmp_NodeGraph::kOrder,
		ownerId,
		&HRGen_cmp_NodeGraph::Has,
		&HRGen_cmp_NodeGraph::Add,
		&HRGen_cmp_NodeGraph::Remove,
		&HRGen_cmp_NodeGraph::GetGraph);

	if (host.Log)
	{
		host.Log(editorRegistered
			? "Registered ECS NodeGraph component and EngineCore NodeGraph editor target."
			: "Registered ECS NodeGraph component; inspector callback unavailable or failed.");
	}
	(void)scene;
}

namespace NodeGraphSignalRouting
{
	size_t Broadcast(ECS::World& world, const Debug::NodeGraph::ProgramSignalHandle& signal)
	{
		if (!signal.key || !*signal.key) return 0;
		// 止まっている Entity にも送る（音・エフェクトだけのノードは止まっていても実行される）。
		std::vector<ECS::Entity> receivers;
		world.ViewAll<cmp_NodeGraph>([&](ECS::Entity entity, cmp_NodeGraph& component)
			{
				if (!component.graph.enabled) return;
				for (const auto& node : component.graph.nodes)
				{
					if (node.enabled && node.kind == Debug::NodeGraph::NodeKind::ProgramSignal && node.signalKey == signal.key)
					{
						receivers.push_back(entity);
						return;
					}
				}
			});
		for (const ECS::Entity entity : receivers)
		{
			Debug::NodeGraph::EmitProgramSignal(world, entity, signal, signal.file, signal.line);
		}
		return receivers.size();
	}

	size_t BroadcastToCurrentScene(const Debug::NodeGraph::ProgramSignalHandle& signal)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene ? Broadcast(scene->GetECS(), signal) : 0;
	}
}
