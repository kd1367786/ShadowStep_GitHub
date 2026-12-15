#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	// Update Controlは、ノード種類を増やさず次の2種類に統一する。
	//   Entity Update Control : This / Named Entityを Stop / Resume / RunOnly
	//   Scene Update Control  : StopAll / RestorePrevious / ResumeAll
	// PreUpdate / Update / PostUpdate は共通のフェーズマスクで選択する。
	enum class EntityUpdateControlAction : int
	{
		Stop = 0,
		Resume = 1,
		RunOnly = 2,
		AllowDuringStop = 3,
	};

	enum class SceneUpdateControlAction : int
	{
		StopAll = 0,
		RestorePrevious = 1,
		ResumeAll = 2,
	};

	static constexpr ECS::SystemPhaseMask kUpdateControlAllPhases =
		ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
		ECS::PhaseBit(ECS::SystemPhase::Update) |
		ECS::PhaseBit(ECS::SystemPhase::PostUpdate);

	ECS::SystemPhaseMask ResolveUpdateControlPhaseMask(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return static_cast<ECS::SystemPhaseMask>(node.updateControlPhaseMask) & kUpdateControlAllPhases;
	}

	static void StoreUpdateControlPhaseMask(Debug::NodeGraph::NodeGraphNode& node, ECS::SystemPhaseMask mask)
	{
		node.updateControlPhaseMask = static_cast<uint32_t>(mask & kUpdateControlAllPhases);
	}

	static std::string ResolveUpdateControlTargetName(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return TrimSpacesAndQuotes(node.updateControlTargetName);
	}

	ECS::Entity ResolveUpdateControlTargetEntity(
		ECS::World* expectedWorld,
		const Debug::NodeGraph::NodeGraphNode& node,
		bool* outDuplicate)
	{
		if (outDuplicate) *outDuplicate = false;
		const std::string targetName = ResolveUpdateControlTargetName(node);
		if (targetName.empty()) return {};

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || (expectedWorld && &scene->GetECS() != expectedWorld)) return {};

		ECS::Entity found{};
		int matchCount = 0;
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsAlive() || obj.GetName() != targetName) continue;
			if (matchCount == 0) found = obj.Handle();
			++matchCount;
		}

		if (outDuplicate) *outDuplicate = matchCount > 1;
		return found;
	}

	ECS::Entity ResolveEntityUpdateControlTarget(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return {};
		const auto target = static_cast<EntityUpdateControlTarget>(context.node->updateControlTarget);
		if (target == EntityUpdateControlTarget::ThisEntity)
		{
			if (!context.world || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return {};
			return context.entity;
		}
		return ResolveUpdateControlTargetEntity(context.world, *context.node);
	}

	static const char* UpdatePhaseTitleSuffix(ECS::SystemPhaseMask mask)
	{
		if (mask == kUpdateControlAllPhases) return " [All]";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) return " [PreUpdate]";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) return " [Update]";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) return " [PostUpdate]";
		if (mask == ECS::SystemPhaseMask_None) return " [None]";
		return " [Custom]";
	}

	static void RefreshEntityUpdateControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<EntityUpdateControlAction>(node.updateControlAction);
		const auto target = static_cast<EntityUpdateControlTarget>(node.updateControlTarget);
		const char* targetText = target == EntityUpdateControlTarget::NamedEntity ? "Target Entity" : "This Entity";
		switch (action)
		{
		case EntityUpdateControlAction::Resume:          node.title = std::string("Resume ") + targetText; break;
		case EntityUpdateControlAction::RunOnly:         node.title = std::string("Run Only ") + targetText; break;
		case EntityUpdateControlAction::AllowDuringStop: node.title = std::string("Allow During Stop ") + targetText; break;
		default:                                         node.title = std::string("Stop ") + targetText; break;
		}
		node.title += UpdatePhaseTitleSuffix(ResolveUpdateControlPhaseMask(node));
	}

	static void RefreshSceneUpdateControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<SceneUpdateControlAction>(node.updateControlAction);
		switch (action)
		{
		case SceneUpdateControlAction::RestorePrevious: node.title = "Restore Previous"; break;
		case SceneUpdateControlAction::ResumeAll:       node.title = "Resume All"; break;
		default:                                        node.title = "Stop All"; break;
		}
		node.title += UpdatePhaseTitleSuffix(ResolveUpdateControlPhaseMask(node));
	}

	static void ConfigureEntityUpdateControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlAction = static_cast<int>(EntityUpdateControlAction::Stop);
		node.updateControlTarget = static_cast<int>(EntityUpdateControlTarget::ThisEntity);
		StoreUpdateControlPhaseMask(node, kUpdateControlAllPhases);
		RefreshEntityUpdateControlTitle(node);
	}

	static void ConfigureSceneUpdateControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlAction = static_cast<int>(SceneUpdateControlAction::StopAll);
		StoreUpdateControlPhaseMask(node, kUpdateControlAllPhases);
		RefreshSceneUpdateControlTitle(node);
	}

	static const char* UpdatePhaseMaskLabel(ECS::SystemPhaseMask mask)
	{
		if (mask == kUpdateControlAllPhases) return "All 3: PreUpdate + Update + PostUpdate";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) return "PreUpdate only";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) return "Update only";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) return "PostUpdate only";
		if (mask == ECS::SystemPhaseMask_None) return "None";
		return "Custom phase selection";
	}

	void DrawUpdateControlPhaseSelector(Debug::NodeGraph::NodeGraphNode& node)
	{
		ECS::SystemPhaseMask mask = ResolveUpdateControlPhaseMask(node);
		ImGui::SeparatorText("更新 Phases");

		// 小さいInspectorでも見やすいよう、よく使う指定は1つのPresetへまとめる。
		// 複数フェーズの任意組み合わせだけCustomで設定する。
		int preset = 4;
		if (mask == kUpdateControlAllPhases) preset = 0;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) preset = 1;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) preset = 2;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) preset = 3;

		static const char* kPhasePresets[] =
		{
			"3フェーズすべて: PreUpdate＋Update＋PostUpdate",
			"PreUpdateのみ",
			"Updateのみ",
			"PostUpdateのみ",
			"フェーズを個別に指定",
		};
		if (ImGui::Combo("フェーズのプリセット###Phase Preset", &preset, kPhasePresets, IM_ARRAYSIZE(kPhasePresets)))
		{
			switch (preset)
			{
			case 0: mask = kUpdateControlAllPhases; break;
			case 1: mask = ECS::PhaseBit(ECS::SystemPhase::PreUpdate); break;
			case 2: mask = ECS::PhaseBit(ECS::SystemPhase::Update); break;
			case 3: mask = ECS::PhaseBit(ECS::SystemPhase::PostUpdate); break;
			default: break;
			}
		}

		if (preset == 4)
		{
			bool pre = (mask & ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) != 0;
			bool upd = (mask & ECS::PhaseBit(ECS::SystemPhase::Update)) != 0;
			bool post = (mask & ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) != 0;
			if (ImGui::Checkbox("事前更新###PreUpdate", &pre))
			{
				if (pre) mask |= ECS::PhaseBit(ECS::SystemPhase::PreUpdate);
				else     mask &= ~ECS::PhaseBit(ECS::SystemPhase::PreUpdate);
			}
			ImGui::SameLine();
			if (ImGui::Checkbox("更新###Update", &upd))
			{
				if (upd) mask |= ECS::PhaseBit(ECS::SystemPhase::Update);
				else     mask &= ~ECS::PhaseBit(ECS::SystemPhase::Update);
			}
			ImGui::SameLine();
			if (ImGui::Checkbox("事後更新###PostUpdate", &post))
			{
				if (post) mask |= ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
				else      mask &= ~ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
			}
		}

		StoreUpdateControlPhaseMask(node, mask);
		ImGui::TextDisabled("対象: %s", UpdatePhaseMaskLabel(mask));
		if (mask == ECS::SystemPhaseMask_None)
		{
			ImGui::TextDisabled("フェーズが選択されていないため、このノードは何もしません。");
		}
	}

	void DrawUpdateControlTargetSelector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::SeparatorText("対象 ECS Entity");
		ImGui::InputText("ECS Object名", &node.updateControlTargetName);

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		const std::string targetName = ResolveUpdateControlTargetName(node);
		const std::string preview = targetName.empty() ? std::string("未設定") : targetName;
		if (scene && ImGui::BeginCombo("対象を一覧から選択", preview.c_str()))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsAlive() || obj.GetName().empty()) continue;
				const ECS::Entity handle = obj.Handle();
				const std::string label = obj.GetName() + " [" + std::to_string(handle.index) + ":" + std::to_string(handle.generation) + "]";
				const bool selected = obj.GetName() == targetName;
				if (ImGui::Selectable(label.c_str(), selected))
				{
					node.updateControlTargetName = obj.GetName();
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		bool duplicate = false;
		const ECS::Entity target = ResolveUpdateControlTargetEntity(context.world, node, &duplicate);
		if (targetName.empty())
		{
			ImGui::TextDisabled("対象ECS Object名を設定してください。");
		}
		else if (!target.IsValid())
		{
			ImGui::TextDisabled("現在のSceneに一致するECS Objectがありません。");
		}
		else if (duplicate)
		{
			ImGui::TextDisabled("同名ECS Objectが複数あります。最初に見つかったEntityを操作します。");
		}
		else
		{
			ImGui::TextDisabled("対象: Entity %u:%u", target.index, target.generation);
		}
	}


	static void DrawEntityUpdateControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		static const char* kActions[] = { "停止", "再開", "この処理だけ実行", "停止中も許可" };
		static const char* kTargets[] = { "このEntity", "名前で指定したEntity" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			if (node.updateControlAction < 0 || node.updateControlAction > 3) node.updateControlAction = 0;
		}
		if (ImGui::Combo("対象###Target", &node.updateControlTarget, kTargets, IM_ARRAYSIZE(kTargets)))
		{
			if (node.updateControlTarget < 0 || node.updateControlTarget > 1) node.updateControlTarget = 0;
		}

		RefreshEntityUpdateControlTitle(node);
		if (static_cast<EntityUpdateControlTarget>(node.updateControlTarget) == EntityUpdateControlTarget::NamedEntity)
		{
			DrawUpdateControlTargetSelector(context);
		}

		DrawUpdateControlPhaseSelector(node);
		RefreshEntityUpdateControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		const auto action = static_cast<EntityUpdateControlAction>(node.updateControlAction);
		const auto target = static_cast<EntityUpdateControlTarget>(node.updateControlTarget);
		if (action == EntityUpdateControlAction::RunOnly)
		{
			ImGui::TextWrapped("Scene内を一括停止し、対象Entityを実行例外にします。複数のRun Onlyが重なっても、既存の実行例外は消されません。");
		}
		else if (action == EntityUpdateControlAction::AllowDuringStop)
		{
			ImGui::TextWrapped("すでにScene Update Control / Run Onlyで一括停止中のとき、対象Entityを追加で動作させます。新しい一括停止要求は増やしません。");
		}
		else
		{
			ImGui::TextWrapped("Stop / ResumeはPlay中だけ有効です。シーン保存用のupdateMaskは変更されず、次回Playでは元の状態に戻ります。");
			if (action == EntityUpdateControlAction::Resume && target == EntityUpdateControlTarget::ThisEntity)
			{
				ImGui::TextWrapped("停止済みEntity自身は次フレーム以降NodeGraphを実行できません。別の動作中EntityからNamed EntityをResumeするか、停止と同じ実行チェーン内で使用してください。Resumeは一括停止中の実行例外にもなります。");
			}
		}
	}

	static void DrawSceneUpdateControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		static const char* kActions[] = { "すべて停止", "直前の状態に戻す", "すべて再開" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			if (node.updateControlAction < 0 || node.updateControlAction > 2) node.updateControlAction = 0;
		}
		RefreshSceneUpdateControlTitle(node);
		DrawUpdateControlPhaseSelector(node);
		RefreshSceneUpdateControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		const auto action = static_cast<SceneUpdateControlAction>(node.updateControlAction);
		if (action == SceneUpdateControlAction::StopAll)
		{
			ImGui::TextWrapped("Scene内のGameObjectとECS Entityを実行中だけ一括停止します。シーン保存用の個別設定は保持します。このノードを実行したEntity自身も停止します。");
		}
		else if (action == SceneUpdateControlAction::RestorePrevious)
		{
			ImGui::TextWrapped("重なっている一括停止要求を1つだけ戻します。ほかのRun Only / Stop Allが残っている間はScene全体停止を維持します。");
		}
		else
		{
			ImGui::TextWrapped("重なっている一括停止要求と、ノードで付けた実行時の個別停止をすべて解除します。シーン保存用の個別updateMaskは変更しません。");
		}
	}

	static void ExecuteEntityUpdateControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const ECS::SystemPhaseMask phases = ResolveUpdateControlPhaseMask(*context.node);
		if (phases == ECS::SystemPhaseMask_None) return;

		const ECS::Entity target = ResolveEntityUpdateControlTarget(context);
		if (!target.IsValid()) return;

		const auto action = static_cast<EntityUpdateControlAction>(context.node->updateControlAction);
		switch (action)
		{
		case EntityUpdateControlAction::Resume:
			SceneManager::Instance().RuntimeResumeEntity(target, phases);
			break;
		case EntityUpdateControlAction::RunOnly:
			SceneManager::Instance().RuntimeRunOnlyEntity(target, phases);
			break;
		case EntityUpdateControlAction::AllowDuringStop:
			SceneManager::Instance().RuntimeAllowEntityDuringGlobalStop(target, phases);
			break;
		default:
			SceneManager::Instance().RuntimeStopEntity(target, phases);
			break;
		}
	}

	static void ExecuteSceneUpdateControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const ECS::SystemPhaseMask phases = ResolveUpdateControlPhaseMask(*context.node);
		if (phases == ECS::SystemPhaseMask_None) return;

		const auto action = static_cast<SceneUpdateControlAction>(context.node->updateControlAction);
		switch (action)
		{
		case SceneUpdateControlAction::RestorePrevious:
			SceneManager::Instance().RuntimeRestorePreviousGameUpdates(phases);
			break;
		case SceneUpdateControlAction::ResumeAll:
			SceneManager::Instance().RuntimeResumeAllGameUpdates(phases);
			break;
		default:
			SceneManager::Instance().RuntimeStopAllGameUpdates(phases);
			break;
		}
	}

	void UpdateControlNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"Update.EntityControl",
			"Entity Update Control",
			"Update Control",
			"対象ECS EntityをPlay中だけStop / Resume / Run Only / Allow During Stopで制御します。複数Run Onlyの重複に対応し、PreUpdate / Update / PostUpdateを選択できます。",
			100,
			ownerId,
			&ConfigureEntityUpdateControl,
			&DrawEntityUpdateControlInspector,
			&ExecuteEntityUpdateControl,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Update.SceneControl",
			"Scene Update Control",
			"Update Control",
			"Scene内のGameObjectとECS EntityをPlay中だけStop All / Restore Previous / Resume Allで一括制御します。Restore Previousは重なった一括停止を1つ戻し、Resume Allはすべて解除します。",
			110,
			ownerId,
			&ConfigureSceneUpdateControl,
			&DrawSceneUpdateControlInspector,
			&ExecuteSceneUpdateControl,
			nullptr,
			std::string_view{});
	}
}
