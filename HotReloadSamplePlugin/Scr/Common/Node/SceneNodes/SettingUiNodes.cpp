#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/SettingUiNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	enum class SettingUiTargetMode : int
	{
		ThisEntity = 0,
		NamedEntity = 1,
		AllWidgets = 2,
	};

	static const char* SettingUiTargetModeLabel(SettingUiTargetMode mode)
	{
		switch (mode)
		{
		case SettingUiTargetMode::NamedEntity: return "Named Entity";
		case SettingUiTargetMode::AllWidgets:  return "All Widgets In Scene";
		default:                               return "This Entity";
		}
	}

	template <class TComponent>
	static ECS::Entity ResolveNamedSettingUiEntity(ECS::World* expectedWorld, const std::string& targetName)
	{
		const std::string name = TrimSpacesAndQuotes(targetName);
		if (name.empty()) return {};

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || (expectedWorld && &scene->GetECS() != expectedWorld)) return {};

		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsAlive() || obj.GetName() != name) continue;
			const ECS::Entity e = obj.Handle();
			if (expectedWorld && expectedWorld->Get<TComponent>(e)) return e;
		}
		return {};
	}

	template <class TComponent>
	static std::vector<ECS::Entity> CollectSettingUiTargets(Debug::NodeGraph::FunctionContext& context)
	{
		std::vector<ECS::Entity> targets;
		if (!context.world || !context.node) return targets;

		auto& world = *context.world;
		const int targetMode = std::clamp(context.node->GetParam<int>("targetMode", 0), 0, 2);
		const auto mode = static_cast<SettingUiTargetMode>(targetMode);
		switch (mode)
		{
		case SettingUiTargetMode::NamedEntity:
		{
			const ECS::Entity e = ResolveNamedSettingUiEntity<TComponent>(&world, context.node->updateControlTargetName);
			if (e.IsValid() && world.IsAlive(e)) targets.push_back(e);
			break;
		}
		case SettingUiTargetMode::AllWidgets:
			world.ViewAll<TComponent>([&](ECS::Entity e, TComponent&)
				{
					if (e.IsValid() && world.IsAlive(e)) targets.push_back(e);
				});
			break;
		default:
			if (context.entity.IsValid() && world.IsAlive(context.entity) && world.Get<TComponent>(context.entity))
			{
				targets.push_back(context.entity);
			}
			break;
		}
		return targets;
	}

	template <class TComponent>
	static void DrawSettingUiTargetSelector(Debug::NodeGraph::FunctionContext& context, const char* componentLabel)
	{
		if (!context.node) return;
		auto& node = *context.node;
		int mode = node.GetParam<int>("targetMode", 0);
		mode = std::clamp(mode, 0, 2);
		static const char* kTargetModes[] = { "このEntity", "名前で指定したEntity", "シーン内の全ウィジェット" };
		if (ImGui::Combo("対象###Target", &mode, kTargetModes, IM_ARRAYSIZE(kTargetModes)))
		{
			node.SetParam("targetMode", mode);
		}

		if (static_cast<SettingUiTargetMode>(mode) == SettingUiTargetMode::NamedEntity)
		{
			ImGui::InputText("ECS Object名", &node.updateControlTargetName);

			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			const std::string targetName = TrimSpacesAndQuotes(node.updateControlTargetName);
			const std::string preview = targetName.empty() ? std::string("未設定") : targetName;
			if (scene && context.world && &scene->GetECS() == context.world && ImGui::BeginCombo("対象を一覧から選択", preview.c_str()))
			{
				for (auto& obj : scene->GetECSGameObjects())
				{
					if (!obj.IsAlive() || obj.GetName().empty()) continue;
					const ECS::Entity e = obj.Handle();
					if (!context.world->Get<TComponent>(e)) continue;
					const std::string label = obj.GetName() + " [" + std::to_string(e.index) + ":" + std::to_string(e.generation) + "]";
					const bool selected = obj.GetName() == targetName;
					if (ImGui::Selectable(label.c_str(), selected)) node.updateControlTargetName = obj.GetName();
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}

		if (!context.world)
		{
			ImGui::TextDisabled("World未設定です。");
			return;
		}

		const std::vector<ECS::Entity> targets = CollectSettingUiTargets<TComponent>(context);
		ImGui::TextDisabled("%s 対象数: %d / TargetMode: %s", componentLabel, static_cast<int>(targets.size()), SettingUiTargetModeLabel(static_cast<SettingUiTargetMode>(mode)));
	}

	static void WriteCheckBoxVariable(ECS::World& world, const ECS::cmp_SettingCheckBox2D& checkbox, const std::string& overrideVariable)
	{
		const bool hasOverride = !overrideVariable.empty();
		const std::string variableName = hasOverride ? overrideVariable : checkbox.variableName;
		if (variableName.empty()) return;

		const bool createIfMissing = hasOverride ? true : checkbox.createVariableIfMissing;
		const bool applyToAll = hasOverride ? true : checkbox.applyToAllNodeGraphs;
		bool wrote = false;
		world.ViewAll<cmp_NodeGraph>([&](ECS::Entity, cmp_NodeGraph& graphComponent)
			{
				if (!applyToAll && wrote) return;
				auto* variable = graphComponent.graph.FindVariable(variableName);
				if (!variable && createIfMissing) variable = &graphComponent.graph.GetOrAddVariable(variableName);
				if (!variable) return;

				variable->boolValue = checkbox.value;
				variable->intValue = checkbox.value ? 1 : 0;
				variable->floatValue = checkbox.value ? 1.0f : 0.0f;
				variable->stringValue = checkbox.value ? "true" : "false";
				wrote = true;
			});
	}

	static void WriteSliderVariable(ECS::World& world, const ECS::cmp_SettingSlider2D& slider, const std::string& overrideVariable)
	{
		const bool hasOverride = !overrideVariable.empty();
		const std::string variableName = hasOverride ? overrideVariable : slider.variableName;
		if (variableName.empty()) return;

		const bool createIfMissing = hasOverride ? true : slider.createVariableIfMissing;
		const bool applyToAll = hasOverride ? true : slider.applyToAllNodeGraphs;
		bool wrote = false;
		const float lo = std::min(slider.minValue, slider.maxValue);
		world.ViewAll<cmp_NodeGraph>([&](ECS::Entity, cmp_NodeGraph& graphComponent)
			{
				if (!applyToAll && wrote) return;
				auto* variable = graphComponent.graph.FindVariable(variableName);
				if (!variable && createIfMissing) variable = &graphComponent.graph.GetOrAddVariable(variableName);
				if (!variable) return;

				variable->boolValue = slider.value > lo;
				variable->intValue = slider.intValue;
				variable->floatValue = slider.value;
				variable->stringValue = std::to_string(slider.value);
				wrote = true;
			});
	}

	static void WriteListVariable(ECS::World& world, const ECS::cmp_SettingList2D& list, const std::string& overrideVariable)
	{
		const bool hasOverride = !overrideVariable.empty();
		const std::string variableName = hasOverride ? overrideVariable : list.variableName;
		if (variableName.empty()) return;

		const bool createIfMissing = hasOverride ? true : list.createVariableIfMissing;
		const bool applyToAll = hasOverride ? true : list.applyToAllNodeGraphs;
		const int selectionCount = list.SelectionCount();
		const std::string selectedNames = list.SelectedNamesCsv();

		bool wrote = false;
		world.ViewAll<cmp_NodeGraph>([&](ECS::Entity, cmp_NodeGraph& graphComponent)
			{
				if (!applyToAll && wrote) return;
				auto* variable = graphComponent.graph.FindVariable(variableName);
				if (!variable && createIfMissing) variable = &graphComponent.graph.GetOrAddVariable(variableName);
				if (!variable) return;

				if (list.multiSelect)
				{
					variable->intValue = list.SelectedMask();
					variable->floatValue = static_cast<float>(selectionCount);
				}
				else
				{
					variable->intValue = list.selectedIndex;
					variable->floatValue = static_cast<float>(list.selectedIndex);
				}
				variable->boolValue = selectionCount > 0;
				variable->stringValue = selectedNames;
				wrote = true;
			});
	}

	enum class SettingCheckBoxAction : int
	{
		SetOn = 0,
		SetOff = 1,
		Toggle = 2,
		SetEnabled = 3,
		SetInteractable = 4,
		CopyStateToVariable = 5,
	};

	static const char* SettingCheckBoxActionLabel(SettingCheckBoxAction action)
	{
		switch (action)
		{
		case SettingCheckBoxAction::SetOff:              return "Set OFF";
		case SettingCheckBoxAction::Toggle:              return "Toggle";
		case SettingCheckBoxAction::SetEnabled:          return "Set Enabled";
		case SettingCheckBoxAction::SetInteractable:     return "Set Interactable";
		case SettingCheckBoxAction::CopyStateToVariable: return "Copy State To Variable";
		default:                                         return "Set ON";
		}
	}

	static void RefreshSettingCheckBoxControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<SettingCheckBoxAction>(std::clamp(node.updateControlAction, 0, 5));
		node.title = std::string("CheckBox ") + SettingCheckBoxActionLabel(action);
	}

	static void ConfigureSettingCheckBoxControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(SettingCheckBoxAction::Toggle);
		node.updateControlTarget = 0;
		node.updateControlTargetName.clear();
		node.sceneUseTransition = true;
		node.SetParam("targetMode", 0);
		node.SetParam("variableName", std::string());
		node.cooldownSeconds = 0.0f;
		RefreshSettingCheckBoxControlTitle(node);
	}

	static void DrawSettingCheckBoxControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 5);

		static const char* kActions[] = { "ONにする", "OFFにする", "切り替え", "有効状態を設定", "操作可能状態を設定", "状態を変数へコピー" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 5);
		}

		DrawSettingUiTargetSelector<ECS::cmp_SettingCheckBox2D>(context, "CheckBox2D");

		const auto action = static_cast<SettingCheckBoxAction>(node.updateControlAction);
		if (action == SettingCheckBoxAction::SetEnabled || action == SettingCheckBoxAction::SetInteractable)
		{
			ImGui::Checkbox("ONにする", &node.sceneUseTransition);
		}

		std::string variableName = node.GetParam<std::string>("variableName", std::string());
		if (ImGui::InputText("出力先NodeGraph変数(空ならComponent設定)", &variableName))
		{
			node.SetParam("variableName", variableName);
		}

		RefreshSettingCheckBoxControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("チェックボックスの値をノードからON/OFF/Toggleできます。変数名を空にするとComponent側のvariableNameへ反映します。");
	}

	static void ExecuteSettingCheckBoxControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		auto& world = *context.world;
		auto& node = *context.node;
		const auto action = static_cast<SettingCheckBoxAction>(std::clamp(node.updateControlAction, 0, 5));
		const std::string variableName = node.GetParam<std::string>("variableName", std::string());
		const auto targets = CollectSettingUiTargets<ECS::cmp_SettingCheckBox2D>(context);

		for (const ECS::Entity e : targets)
		{
			auto* checkbox = world.Get<ECS::cmp_SettingCheckBox2D>(e);
			if (!checkbox) continue;

			const bool oldValue = checkbox->value;
			switch (action)
			{
			case SettingCheckBoxAction::SetOff:
				checkbox->value = false;
				break;
			case SettingCheckBoxAction::Toggle:
				checkbox->value = !checkbox->value;
				break;
			case SettingCheckBoxAction::SetEnabled:
				checkbox->enabled = node.sceneUseTransition;
				break;
			case SettingCheckBoxAction::SetInteractable:
				checkbox->runtimeGroupInteractable = node.sceneUseTransition;
				break;
			case SettingCheckBoxAction::CopyStateToVariable:
				break;
			default:
				checkbox->value = true;
				break;
			}

			checkbox->runtimeChanged = checkbox->runtimeChanged || (checkbox->value != oldValue);
			if (checkbox->runtimeChanged) checkbox->runtimeStatus = checkbox->value ? "ノードでONにしました" : "ノードでOFFにしました";
			WriteCheckBoxVariable(world, *checkbox, variableName);
		}
	}

	enum class SettingSliderAction : int
	{
		SetValue = 0,
		SetNormalized = 1,
		AddValue = 2,
		AddNormalized = 3,
		SetEnabled = 4,
		SetInteractable = 5,
		CopyStateToVariable = 6,
	};

	static const char* SettingSliderActionLabel(SettingSliderAction action)
	{
		switch (action)
		{
		case SettingSliderAction::SetNormalized:        return "Set Normalized";
		case SettingSliderAction::AddValue:             return "Add Value";
		case SettingSliderAction::AddNormalized:        return "Add Normalized";
		case SettingSliderAction::SetEnabled:           return "Set Enabled";
		case SettingSliderAction::SetInteractable:      return "Set Interactable";
		case SettingSliderAction::CopyStateToVariable:  return "Copy State To Variable";
		default:                                        return "Set Value";
		}
	}

	static void RefreshSettingSliderControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<SettingSliderAction>(std::clamp(node.updateControlAction, 0, 6));
		node.title = std::string("Slider ") + SettingSliderActionLabel(action);
	}

	static void ConfigureSettingSliderControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(SettingSliderAction::SetValue);
		node.updateControlTarget = 0;
		node.updateControlTargetName.clear();
		node.conditionFloat = 1.0f;
		node.sceneUseTransition = true;
		node.SetParam("targetMode", 0);
		node.SetParam("variableName", std::string());
		node.cooldownSeconds = 0.0f;
		RefreshSettingSliderControlTitle(node);
	}

	static void DrawSettingSliderControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 6);

		static const char* kActions[] = { "値を設定", "正規化値0～1を設定", "値を加算", "正規化値を加算", "有効状態を設定", "操作可能状態を設定", "状態を変数へコピー" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 6);
		}

		DrawSettingUiTargetSelector<ECS::cmp_SettingSlider2D>(context, "Slider2D");

		const auto action = static_cast<SettingSliderAction>(node.updateControlAction);
		if (action == SettingSliderAction::SetValue || action == SettingSliderAction::SetNormalized ||
			action == SettingSliderAction::AddValue || action == SettingSliderAction::AddNormalized)
		{
			ImGui::DragFloat("値 / 量###Value / Amount", &node.conditionFloat, 0.01f);
			if (action == SettingSliderAction::SetNormalized || action == SettingSliderAction::AddNormalized)
			{
				ImGui::TextDisabled("Normalizedは0.0〜1.0の割合です。Add Normalizedは現在割合へ加算します。");
			}
		}
		else if (action == SettingSliderAction::SetEnabled || action == SettingSliderAction::SetInteractable)
		{
			ImGui::Checkbox("ONにする", &node.sceneUseTransition);
		}

		std::string variableName = node.GetParam<std::string>("variableName", std::string());
		if (ImGui::InputText("出力先NodeGraph変数(空ならComponent設定)", &variableName))
		{
			node.SetParam("variableName", variableName);
		}

		RefreshSettingSliderControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("スライダーの値をノードから直接変更できます。値変更後はfloat/int/bool/stringをNodeGraph変数へ反映します。");
	}

	static void ExecuteSettingSliderControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		auto& world = *context.world;
		auto& node = *context.node;
		const auto action = static_cast<SettingSliderAction>(std::clamp(node.updateControlAction, 0, 6));
		const std::string variableName = node.GetParam<std::string>("variableName", std::string());
		const auto targets = CollectSettingUiTargets<ECS::cmp_SettingSlider2D>(context);

		for (const ECS::Entity e : targets)
		{
			auto* slider = world.Get<ECS::cmp_SettingSlider2D>(e);
			if (!slider) continue;

			const float oldValue = slider->value;
			const int oldInt = slider->intValue;
			switch (action)
			{
			case SettingSliderAction::SetNormalized:
				slider->SetNormalizedValue(node.conditionFloat);
				break;
			case SettingSliderAction::AddValue:
				slider->SetValueClamped(slider->value + node.conditionFloat);
				break;
			case SettingSliderAction::AddNormalized:
				slider->SetNormalizedValue(slider->NormalizedValue() + node.conditionFloat);
				break;
			case SettingSliderAction::SetEnabled:
				slider->enabled = node.sceneUseTransition;
				break;
			case SettingSliderAction::SetInteractable:
				slider->runtimeGroupInteractable = node.sceneUseTransition;
				break;
			case SettingSliderAction::CopyStateToVariable:
				break;
			default:
				slider->SetValueClamped(node.conditionFloat);
				break;
			}

			slider->runtimeChanged = slider->runtimeChanged ||
				(std::fabs(slider->value - oldValue) > 0.0001f) ||
				(slider->intValue != oldInt);
			if (slider->runtimeChanged) slider->runtimeStatus = "ノードで値を変更しました";
			WriteSliderVariable(world, *slider, variableName);
		}
	}

	enum class SettingListAction : int
	{
		SelectIndex = 0,
		SelectName = 1,
		Next = 2,
		Previous = 3,
		OpenDropdown = 4,
		CloseDropdown = 5,
		ToggleDropdown = 6,
		SetEnabled = 7,
		SetInteractable = 8,
		CopyStateToVariable = 9,
	};

	static const char* SettingListActionLabel(SettingListAction action)
	{
		switch (action)
		{
		case SettingListAction::SelectName:          return "Select Name";
		case SettingListAction::Next:                return "Next";
		case SettingListAction::Previous:            return "Previous";
		case SettingListAction::OpenDropdown:        return "Open Dropdown";
		case SettingListAction::CloseDropdown:       return "Close Dropdown";
		case SettingListAction::ToggleDropdown:      return "Toggle Dropdown";
		case SettingListAction::SetEnabled:          return "Set Enabled";
		case SettingListAction::SetInteractable:     return "Set Interactable";
		case SettingListAction::CopyStateToVariable: return "Copy State To Variable";
		default:                                     return "Select Index";
		}
	}

	static void RefreshSettingListControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<SettingListAction>(std::clamp(node.updateControlAction, 0, 9));
		node.title = std::string("List ") + SettingListActionLabel(action);
	}

	static void ConfigureSettingListControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(SettingListAction::SelectIndex);
		node.updateControlTarget = 0;
		node.updateControlTargetName.clear();
		node.conditionFloat = 0.0f;
		node.message.clear();
		node.sceneUseTransition = true;
		node.SetParam("targetMode", 0);
		node.SetParam("variableName", std::string());
		node.cooldownSeconds = 0.0f;
		RefreshSettingListControlTitle(node);
	}

	static void DrawSettingListItemNameCombo(Debug::NodeGraph::FunctionContext& context, std::string& itemName)
	{
		if (!context.world || !context.node)
		{
			ImGui::InputText("項目名###Item Name", &itemName);
			return;
		}

		const auto targets = CollectSettingUiTargets<ECS::cmp_SettingList2D>(context);
		if (!targets.empty())
		{
			const std::string preview = itemName.empty() ? std::string("未設定") : itemName;
			if (ImGui::BeginCombo("項目名###Item Name", preview.c_str()))
			{
				std::unordered_set<std::string> unique;
				for (const ECS::Entity e : targets)
				{
					if (const auto* list = context.world->Get<ECS::cmp_SettingList2D>(e))
					{
						for (const auto& item : list->items)
						{
							if (item.name.empty() || !unique.insert(item.name).second) continue;
							const bool selected = item.name == itemName;
							if (ImGui::Selectable(item.name.c_str(), selected)) itemName = item.name;
							if (selected) ImGui::SetItemDefaultFocus();
						}
					}
				}
				ImGui::EndCombo();
			}
		}
		ImGui::InputText("Item Name直接入力", &itemName);
	}

	static void DrawSettingListControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 9);

		static const char* kActions[] = { "インデックスを選択", "名前を選択", "次へ", "前へ", "ドロップダウンを開く", "ドロップダウンを閉じる", "ドロップダウンを切り替える", "有効状態を設定", "操作可能状態を設定", "状態を変数へコピー" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 9);
		}

		DrawSettingUiTargetSelector<ECS::cmp_SettingList2D>(context, "List2D");

		const auto action = static_cast<SettingListAction>(node.updateControlAction);
		if (action == SettingListAction::SelectIndex)
		{
			ImGui::DragFloat("インデックス###Index", &node.conditionFloat, 1.0f, -1.0f, 10000.0f, "%.0f");
		}
		else if (action == SettingListAction::SelectName)
		{
			DrawSettingListItemNameCombo(context, node.message);
		}
		else if (action == SettingListAction::SetEnabled || action == SettingListAction::SetInteractable)
		{
			ImGui::Checkbox("ONにする", &node.sceneUseTransition);
		}

		std::string variableName = node.GetParam<std::string>("variableName", std::string());
		if (ImGui::InputText("出力先NodeGraph変数(空ならComponent設定)", &variableName))
		{
			node.SetParam("variableName", variableName);
		}

		RefreshSettingListControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("リストの選択、Dropdownの開閉、状態の変数反映をNodeGraphから制御します。Select NameはItemのnameを使います。");
	}

	static int FindSettingListItemIndexByName(const ECS::cmp_SettingList2D& list, const std::string& itemName)
	{
		for (int i = 0; i < static_cast<int>(list.items.size()); ++i)
		{
			if (list.items[static_cast<size_t>(i)].name == itemName) return i;
		}
		return -1;
	}

	static void ExecuteSettingListControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		auto& world = *context.world;
		auto& node = *context.node;
		const auto action = static_cast<SettingListAction>(std::clamp(node.updateControlAction, 0, 9));
		const std::string variableName = node.GetParam<std::string>("variableName", std::string());
		const auto targets = CollectSettingUiTargets<ECS::cmp_SettingList2D>(context);

		for (const ECS::Entity e : targets)
		{
			auto* list = world.Get<ECS::cmp_SettingList2D>(e);
			if (!list) continue;

			const int oldIndex = list->selectedIndex;
			const int oldMask = list->SelectedMask();
			switch (action)
			{
			case SettingListAction::SelectName:
				list->SelectIndex(FindSettingListItemIndexByName(*list, node.message));
				break;
			case SettingListAction::Next:
				if (!list->items.empty()) list->SelectIndex(std::clamp(list->selectedIndex + 1, 0, static_cast<int>(list->items.size()) - 1));
				break;
			case SettingListAction::Previous:
				if (!list->items.empty()) list->SelectIndex(std::clamp(list->selectedIndex - 1, 0, static_cast<int>(list->items.size()) - 1));
				break;
			case SettingListAction::OpenDropdown:
				list->runtimeDropdownOpen = true;
				break;
			case SettingListAction::CloseDropdown:
				list->runtimeDropdownOpen = false;
				break;
			case SettingListAction::ToggleDropdown:
				list->runtimeDropdownOpen = !list->runtimeDropdownOpen;
				break;
			case SettingListAction::SetEnabled:
				list->enabled = node.sceneUseTransition;
				break;
			case SettingListAction::SetInteractable:
				list->runtimeGroupInteractable = node.sceneUseTransition;
				break;
			case SettingListAction::CopyStateToVariable:
				break;
			default:
				list->SelectIndex(static_cast<int>(std::lround(node.conditionFloat)));
				break;
			}

			list->runtimeChanged = list->runtimeChanged || oldIndex != list->selectedIndex || oldMask != list->SelectedMask();
			list->runtimeSelectionCount = list->SelectionCount();
			list->runtimeSelectedNames = list->SelectedNamesCsv();
			if (list->runtimeChanged) list->runtimeStatus = "ノードで選択を変更しました";
			WriteListVariable(world, *list, variableName);
		}
	}

	void SettingUiNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"UI.SettingCheckBox2D",
			"CheckBox2D Control",
			"Setting UI",
			"cmp_SettingCheckBox2DをNodeGraphからON/OFF/Toggleし、値をNodeGraph変数へ反映します。",
			81,
			ownerId,
			&ConfigureSettingCheckBoxControl,
			&DrawSettingCheckBoxControlInspector,
			&ExecuteSettingCheckBoxControl,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"UI.SettingSlider2D",
			"Slider2D Control",
			"Setting UI",
			"cmp_SettingSlider2Dの値/割合をNodeGraphから変更し、値をNodeGraph変数へ反映します。",
			82,
			ownerId,
			&ConfigureSettingSliderControl,
			&DrawSettingSliderControlInspector,
			&ExecuteSettingSliderControl,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"UI.SettingList2D",
			"List2D Control",
			"Setting UI",
			"cmp_SettingList2Dの選択・Dropdown開閉をNodeGraphから制御し、選択状態をNodeGraph変数へ反映します。",
			83,
			ownerId,
			&ConfigureSettingListControl,
			&DrawSettingListControlInspector,
			&ExecuteSettingListControl,
			nullptr,
			std::string_view{});
	}
}
