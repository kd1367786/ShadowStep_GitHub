#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/ColliderNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"

namespace SceneNodes
{
	enum class ColliderNodeAction : int
	{
		Enable = 0,
		Disable = 1,
		Toggle = 2,
	};

	static void RefreshColliderControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<ColliderNodeAction>(std::clamp(node.updateControlAction, 0, 2));
		const auto target = static_cast<EntityUpdateControlTarget>(std::clamp(node.updateControlTarget, 0, 1));
		const char* targetText = target == EntityUpdateControlTarget::NamedEntity ? "Target" : "This";

		switch (action)
		{
		case ColliderNodeAction::Disable:
			node.title = std::string("Collider Disable ") + targetText;
			break;
		case ColliderNodeAction::Toggle:
			node.title = std::string("Collider Toggle ") + targetText;
			break;
		case ColliderNodeAction::Enable:
		default:
			node.title = std::string("Collider Enable ") + targetText;
			break;
		}
	}

	static void ConfigureColliderControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlAction = static_cast<int>(ColliderNodeAction::Enable);
		node.updateControlTarget = static_cast<int>(EntityUpdateControlTarget::ThisEntity);
		node.updateControlTargetName.clear();
		RefreshColliderControlTitle(node);
	}

	static void DrawColliderControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		node.updateControlAction = std::clamp(node.updateControlAction, 0, 2);
		node.updateControlTarget = std::clamp(node.updateControlTarget, 0, 1);

		static const char* kActions[] = {
			"Enable / 有効",
			"Disable / 無効",
			"Toggle / 切替",
		};
		static const char* kTargets[] = {
			"This Entity / このEntity",
			"Named Entity / 名前指定",
		};

		ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions));
		ImGui::Combo("対象###Target", &node.updateControlTarget, kTargets, IM_ARRAYSIZE(kTargets));

		if (static_cast<EntityUpdateControlTarget>(node.updateControlTarget) == EntityUpdateControlTarget::NamedEntity)
		{
			DrawUpdateControlTargetSelector(context);
		}

		RefreshColliderControlTitle(node);
		ImGui::TextDisabled("対象Entityに既に付いているcmp_Colliderだけを操作します。自動追加はしません。");
		ImGui::TextDisabled("霧・花・ライトなどの演出とはNodeGraphで明示的につなぎます。");
	}

	static void ExecuteColliderControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return;

		ECS::Entity target = ResolveEntityUpdateControlTarget(context);
		if (!target.IsValid() || !context.world->IsAlive(target)) return;

		auto* collider = context.world->Get<ECS::cmp_Collider>(target);
		if (!collider)
		{
			Debug::Logger::Instance().Warn(
				"NodeGraph",
				"Physics.Collider target has no cmp_Collider. Entity=%u:%u",
				target.index,
				target.generation);
			return;
		}

		const auto action = static_cast<ColliderNodeAction>(std::clamp(context.node->updateControlAction, 0, 2));
		bool nextEnabled = collider->enabled;
		switch (action)
		{
		case ColliderNodeAction::Disable:
			nextEnabled = false;
			break;
		case ColliderNodeAction::Toggle:
			nextEnabled = !collider->enabled;
			break;
		case ColliderNodeAction::Enable:
		default:
			nextEnabled = true;
			break;
		}

		if (collider->enabled == nextEnabled) return;

		collider->enabled = nextEnabled;
		++collider->version;
		collider->runtimeStatus = nextEnabled
			? "NodeGraph: Collider有効化待ち"
			: "NodeGraph: Collider無効化待ち";
	}

	void ColliderNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"Physics.Collider",
			"Collider Control",
			"Physics",
			"対象Entityに明示的に付けたcmp_ColliderをEnable / Disable / Toggleします。コンポーネントは自動追加せず、演出との接続はNodeGraph上で明示します。",
			107,
			ownerId,
			&ConfigureColliderControl,
			&DrawColliderControlInspector,
			&ExecuteColliderControl,
			nullptr,
			std::string_view{});
	}
}
