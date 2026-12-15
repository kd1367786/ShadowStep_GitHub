#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/UiGroupNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"

namespace SceneNodes
{
	enum class UiGroupAction : int
	{
		Hide = 0,
		Show = 1,
		Toggle = 2,
		HidePrefix = 3,
		Switch = 4,
		SetInteractable = 5,
		HideAll = 6,
		ShowAll = 7,
		SwitchAll = 8,
		SetEntityActive = 9,
		SetAllEntityActive = 10,
	};

	static const char* UiGroupActionLabel(int action)
	{
		switch (static_cast<UiGroupAction>(action))
		{
		case UiGroupAction::Show: return "Show";
		case UiGroupAction::Toggle: return "Toggle";
		case UiGroupAction::HidePrefix: return "Hide Prefix";
		case UiGroupAction::Switch: return "Switch";
		case UiGroupAction::SetInteractable: return "Set Interactable";
		case UiGroupAction::HideAll: return "Hide All";
		case UiGroupAction::ShowAll: return "Show All";
		case UiGroupAction::SwitchAll: return "Switch All";
		case UiGroupAction::SetEntityActive: return "Set Entity Active";
		case UiGroupAction::SetAllEntityActive: return "Set All Entity Active";
		default: return "Hide";
		}
	}

	static std::string UiGroupDefaultSwitchPrefix(const std::string& groupName)
	{
		const size_t dot = groupName.find_last_of('.');
		if (dot == std::string::npos) return std::string();
		return groupName.substr(0, dot + 1);
	}

	static void RefreshUiGroupControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const char* action = UiGroupActionLabel(node.updateControlAction);
		const auto uiAction = static_cast<UiGroupAction>(node.updateControlAction);
		const bool allAction = uiAction == UiGroupAction::HideAll || uiAction == UiGroupAction::ShowAll || uiAction == UiGroupAction::SetAllEntityActive;
		const std::string group = allAction ? std::string("All Groups") : (node.message.empty() ? std::string("Group") : node.message);
		node.title = std::string(action) + " " + group;
	}

	static void ConfigureUiGroupControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(UiGroupAction::Show);
		node.message = "Options.Root";
		node.sceneKey.clear();
		node.sceneUseTransition = true; // Set Interactable用: true=クリック可 false=クリック不可
		node.cooldownSeconds = 0.0f;
		RefreshUiGroupControlTitle(node);
	}

	static void DrawUiGroupNameCombo(ECS::World* world, std::string& value, const char* label)
	{
		if (!world)
		{
			ImGui::InputText(label, &value);
			return;
		}

		const std::vector<std::string> groups = ECS::UiGroup::CollectGroupNames(*world);
		if (groups.empty())
		{
			ImGui::InputText(label, &value);
			ImGui::TextDisabled("Scene内に cmp_UiGroupMember がまだありません。直接Group名を入力できます。");
			return;
		}

		const std::string preview = value.empty() ? std::string("<未設定>") : value;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			for (const std::string& group : groups)
			{
				const bool selected = group == value;
				if (ImGui::Selectable(group.c_str(), selected)) value = group;
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		ImGui::InputText("Group名を直接編集", &value);
	}

	static std::vector<std::string> CollectUiGroupPrefixes(ECS::World* world)
	{
		std::vector<std::string> prefixes;
		if (!world) return prefixes;

		std::unordered_set<std::string> unique;
		for (const std::string& group : ECS::UiGroup::CollectGroupNames(*world))
		{
			for (size_t pos = group.find('.'); pos != std::string::npos; pos = group.find('.', pos + 1))
			{
				unique.insert(group.substr(0, pos + 1));
			}
		}
		prefixes.assign(unique.begin(), unique.end());
		std::sort(prefixes.begin(), prefixes.end());
		return prefixes;
	}

	static void DrawUiGroupPrefixCombo(ECS::World* world, std::string& value, const char* label)
	{
		const std::vector<std::string> prefixes = CollectUiGroupPrefixes(world);
		if (!prefixes.empty())
		{
			const std::string preview = value.empty() ? std::string("<未設定>") : value;
			if (ImGui::BeginCombo(label, preview.c_str()))
			{
				for (const std::string& prefix : prefixes)
				{
					const bool selected = prefix == value;
					if (ImGui::Selectable(prefix.c_str(), selected)) value = prefix;
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}
		ImGui::InputText("Prefixを直接編集", &value);
	}

	static bool IsUiGroupAllAction(UiGroupAction action)
	{
		return action == UiGroupAction::HideAll || action == UiGroupAction::ShowAll || action == UiGroupAction::SetAllEntityActive;
	}

	static void DrawUiGroupControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		static const char* kActions[] = {
			"非表示",
			"表示",
			"切り替え",
			"接頭辞に一致するものを隠す",
			"接頭辞に一致するものを切り替える",
			"操作可能状態を設定",
			"すべて隠す",
			"すべて表示",
			"すべて切り替える",
			"Entityの有効状態を設定",
			"Set All Entity Active"
		};
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			if (node.updateControlAction < 0 || node.updateControlAction >= IM_ARRAYSIZE(kActions)) node.updateControlAction = 0;
		}

		const auto action = static_cast<UiGroupAction>(node.updateControlAction);
		if (action == UiGroupAction::HidePrefix)
		{
			DrawUiGroupPrefixCombo(context.world, node.sceneKey, "Group Prefix");
			ImGui::TextDisabled("例: Options. と入れると Options.Root / Options.Tab.Sound などをまとめて非表示にします。");
		}
		else if (!IsUiGroupAllAction(action))
		{
			DrawUiGroupNameCombo(context.world, node.message, "Group");
		}

		if (action == UiGroupAction::Switch)
		{
			if (node.sceneKey.empty()) node.sceneKey = UiGroupDefaultSwitchPrefix(node.message);
			DrawUiGroupPrefixCombo(context.world, node.sceneKey, "Switch Prefix");
			ImGui::TextDisabled("同じPrefixのGroupを一度非表示にし、Groupだけ表示します。例: Group=Options.Tab.Sound / Prefix=Options.Tab.");
		}
		else if (action == UiGroupAction::SwitchAll)
		{
			ImGui::TextDisabled("全Groupを一度非表示にし、Groupだけ表示します。一括非表示→1Group表示を1ノードで行えます。");
		}
		else if (action == UiGroupAction::SetInteractable)
		{
			ImGui::Checkbox("クリック/判定を有効にする", &node.sceneUseTransition);
			ImGui::TextDisabled("表示はそのままで、CollisionNode2D / Collider2D だけをON/OFFします。");
		}
		else if (action == UiGroupAction::SetEntityActive || action == UiGroupAction::SetAllEntityActive)
		{
			ImGui::Checkbox("Entityを動作させる", &node.sceneUseTransition);
			DrawUpdateControlPhaseSelector(node);
			ImGui::TextDisabled("対象のcmp_UiGroupMemberで『Entity Updateも制御する』をONにしたEntityだけStop/Resumeします。");
		}

		if (context.world)
		{
			if (IsUiGroupAllAction(action))
			{
				ImGui::TextDisabled("全Member数: %d", ECS::UiGroup::CountAllMembers(*context.world));
			}
			else if (action == UiGroupAction::HidePrefix)
			{
				int count = 0;
				for (const std::string& group : ECS::UiGroup::CollectGroupNames(*context.world))
				{
					const std::string& target = node.sceneKey;
					if (!target.empty() && group.size() >= target.size() && group.compare(0, target.size(), target) == 0)
					{
						count += ECS::UiGroup::CountMembers(*context.world, group);
					}
				}
				ImGui::TextDisabled("対象Member数: %d", count);
			}
			else
			{
				const int count = ECS::UiGroup::CountMembers(*context.world, node.message);
				const bool visible = ECS::UiGroup::IsVisible(*context.world, node.message);
				const bool active = ECS::UiGroup::IsActive(*context.world, node.message);
				ImGui::TextDisabled("対象Member数: %d / 表示: %s / 動作: %s", count, visible ? "表示" : "非表示", active ? "動作" : "停止");
			}
		}

		RefreshUiGroupControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("cmp_UiGroupMemberのGroup名が一致するUI/Entityをまとめて制御します。管理用Entity自身にcmp_UiGroupMemberは不要です。");
	}

	static void ExecuteUiGroupControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		auto& world = *context.world;
		const auto& node = *context.node;
		const auto action = static_cast<UiGroupAction>(node.updateControlAction);

		ECS::UiGroup::ApplyResult result{};
		switch (action)
		{
		case UiGroupAction::Show:
			result = ECS::UiGroup::SetVisible(world, node.message, true);
			break;
		case UiGroupAction::Toggle:
			result = ECS::UiGroup::ToggleVisible(world, node.message);
			break;
		case UiGroupAction::HidePrefix:
			result = ECS::UiGroup::HidePrefix(world, node.sceneKey);
			break;
		case UiGroupAction::Switch:
			result = ECS::UiGroup::SwitchVisible(world, node.message, node.sceneKey);
			break;
		case UiGroupAction::SetInteractable:
			result = ECS::UiGroup::SetInteractable(world, node.message, node.sceneUseTransition);
			break;
		case UiGroupAction::HideAll:
			result = ECS::UiGroup::SetAllVisible(world, false);
			break;
		case UiGroupAction::ShowAll:
			result = ECS::UiGroup::SetAllVisible(world, true);
			break;
		case UiGroupAction::SwitchAll:
			result = ECS::UiGroup::SwitchVisibleAll(world, node.message);
			break;
		case UiGroupAction::SetEntityActive:
			result = ECS::UiGroup::SetActive(world, node.message, node.sceneUseTransition, ResolveUpdateControlPhaseMask(node));
			break;
		case UiGroupAction::SetAllEntityActive:
			result = ECS::UiGroup::SetAllActive(world, node.sceneUseTransition, ResolveUpdateControlPhaseMask(node));
			break;
		default:
			result = ECS::UiGroup::SetVisible(world, node.message, false);
			break;
		}

		if (result.matched == 0)
		{
			Debug::Logger::Instance().Info("NodeGraph", "UI Group Control: matching cmp_UiGroupMember was not found.");
		}
	}

	void UiGroupNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"UI.GroupControl",
			"UI / Entity Group Control",
			"UI Group",
			"cmp_UiGroupMemberのGroup名に一致するUI/Entityをまとめて表示/非表示/切替/動作停止します。管理用Entity自身にcmp_UiGroupMemberは不要です。",
			80,
			ownerId,
			&ConfigureUiGroupControl,
			&DrawUiGroupControlInspector,
			&ExecuteUiGroupControl,
			nullptr,
			std::string_view{});
	}
}
