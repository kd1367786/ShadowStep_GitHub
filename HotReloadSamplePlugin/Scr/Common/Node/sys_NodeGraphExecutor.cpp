#include "Pch.h"
#include <algorithm>
#include "sys_NodeGraphExecutor.h"
#include "Scr/Common/Node/sys_SceneNodeGraph.h"
#include "Scr/Common/Node/SceneNodes/SceneChangeNodes.h"
#include "Scr/Common/Node/SceneNodes/RuntimeFlushNodes.h"
#include "Scr/Common/Node/SceneNodes/CameraControlNodes.h"
#include "Scr/Common/Node/SceneNodes/PointFogNodes.h"
#include "Scr/Common/Node/NodeGraphExtensionHooks.h"

#include <imgui_stdlib.h>
#include <cstdlib>
#include <cerrno>
#include <charconv>

#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Audio/cmp_SoundEmitter.h"
#include "Scr/Common/Physics/cmp_CollisionNode.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Ui/cmp_SettingList2D.h"
#include "Scr/Common/Ui/sys_UiGroup.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace HRGen_sys_NodeGraphExecutor
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_NodeGraphExecutor);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_NodeGraphExecutor>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}

	static bool IsKeyNodeTriggered(const Debug::NodeGraph::NodeGraphNode& node)
	{
		switch (node.keyMode)
		{
		case Debug::NodeGraph::KeyMode::Pressed:
			return KEY.ButtonOne(node.keyCode);
		case Debug::NodeGraph::KeyMode::Down:
			return KEY.ButtonPush(node.keyCode);
		case Debug::NodeGraph::KeyMode::Released:
			return KEY.ButtonUp(node.keyCode);
		default:
			return false;
		}
	}

	static constexpr int kNoNextOverride = -2;

	struct PendingSceneReloadContinuation
	{
		uint64_t sourceSceneSerial = 0;
		SceneId targetSceneId{};
		std::string targetSceneJsonPath;
		std::string sourceEntityName;
		size_t sourceObjectIndex = (std::numeric_limits<size_t>::max)();
		int sourceNodeId = -1;
		int nextNodeId = -1;
		int resolveAttempts = 0;
	};

	static std::vector<PendingSceneReloadContinuation>& PendingSceneReloadContinuations()
	{
		static std::vector<PendingSceneReloadContinuation> pending;
		return pending;
	}

	static std::string NormalizeSceneJsonPathForContinuation(std::string path)
	{
		std::replace(path.begin(), path.end(), '\\', '/');
		while (!path.empty() && (path.front() == ' ' || path.front() == '\t' || path.front() == '"')) path.erase(path.begin());
		while (!path.empty() && (path.back() == ' ' || path.back() == '\t' || path.back() == '"')) path.pop_back();
		std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});
		return path;
	}

	static std::string ResolveCurrentSceneJsonPathForContinuation(SceneManager& manager)
	{
		std::string path = manager.GetCurrentSceneJsonPath();
		if (path.empty())
		{
			path = manager.GetDefaultSceneJsonPath(manager.GetCurrentSceneId());
		}
		return NormalizeSceneJsonPathForContinuation(std::move(path));
	}

	enum class BranchConditionMode : int
	{
		Bool = 0,
		TargetExists = 1,
		TargetHasComponent = 2,
		Distance = 3,
		PositionCompare = 4,
		RandomPercent = 5,
		VariableBool = 6,
		VariableIntCompare = 7,
		VariableFloatCompare = 8,
		VariableStringCompare = 9,
		CollisionCueOverlapping = 10,
		UiGroupVisible = 11,
		TargetEntityRunning = 12,
	};

	static const char* BranchConditionModeLabel(int mode)
	{
		switch (static_cast<BranchConditionMode>(mode))
		{
		case BranchConditionMode::Bool: return "手動 bool";
		case BranchConditionMode::TargetExists: return "対象Entityが存在";
		case BranchConditionMode::TargetHasComponent: return "対象EntityがComponentを持つ";
		case BranchConditionMode::Distance: return "対象Entityとの距離";
		case BranchConditionMode::PositionCompare: return "対象Entityとの座標比較";
		case BranchConditionMode::RandomPercent: return "ランダム確率";
		case BranchConditionMode::VariableBool: return "変数 bool";
		case BranchConditionMode::VariableIntCompare: return "変数 int 比較";
		case BranchConditionMode::VariableFloatCompare: return "変数 float 比較";
		case BranchConditionMode::VariableStringCompare: return "変数 string 比較";
		case BranchConditionMode::CollisionCueOverlapping: return "Collision Cueが当たっている";
		case BranchConditionMode::UiGroupVisible: return "UI Groupが表示中";
		case BranchConditionMode::TargetEntityRunning: return "対象Entityが動作中";
		default: return "手動 bool";
		}
	}

	static const char* BranchCompareLabel(int compare)
	{
		switch (compare)
		{
		case 0: return "<=";
		case 1: return ">=";
		case 2: return "<";
		case 3: return ">";
		case 4: return "==";
		case 5: return "!=";
		default: return "<=";
		}
	}

	static const char* BranchAxisLabel(int axis)
	{
		switch (axis)
		{
		case 0: return "X";
		case 1: return "Y";
		case 2: return "Z";
		default: return "X";
		}
	}

	static float AxisValue(const Math::Vector3& v, int axis)
	{
		switch (axis)
		{
		case 0: return v.x;
		case 1: return v.y;
		case 2: return v.z;
		default: return v.x;
		}
	}

	static bool CompareFloat(float lhs, float rhs, int compare)
	{
		switch (compare)
		{
		case 0: return lhs <= rhs;
		case 1: return lhs >= rhs;
		case 2: return lhs < rhs;
		case 3: return lhs > rhs;
		case 4: return std::abs(lhs - rhs) <= 0.0001f;
		case 5: return std::abs(lhs - rhs) > 0.0001f;
		default: return lhs <= rhs;
		}
	}

	static bool CompareInt(int lhs, int rhs, int compare)
	{
		switch (compare)
		{
		case 0: return lhs <= rhs;
		case 1: return lhs >= rhs;
		case 2: return lhs < rhs;
		case 3: return lhs > rhs;
		case 4: return lhs == rhs;
		case 5: return lhs != rhs;
		default: return lhs <= rhs;
		}
	}

	static bool CompareString(const std::string& lhs, const std::string& rhs, int compare)
	{
		switch (compare)
		{
		case 4: return lhs == rhs;
		case 5: return lhs != rhs;
		default: return lhs == rhs;
		}
	}

	static int ParseIntOrDefault(const std::string& text, int fallback = 0)
	{
		int value = fallback;
		const char* first = text.data();
		const char* last = text.data() + text.size();
		std::from_chars(first, last, value);
		return value;
	}

	static int GetOutputId(const Debug::NodeGraph::NodeGraphNode& node, int outputIndex)
	{
		if (outputIndex == 0) return node.nextId;
		if (outputIndex == 1) return node.falseNextId;
		const int extraIndex = outputIndex - 2;
		if (extraIndex >= 0 && extraIndex < static_cast<int>(node.extraNextIds.size()))
		{
			return node.extraNextIds[static_cast<size_t>(extraIndex)];
		}
		return -1;
	}

	static void SetOutputId(Debug::NodeGraph::NodeGraphNode& node, int outputIndex, int targetId)
	{
		if (outputIndex == 0) { node.nextId = targetId; return; }
		if (outputIndex == 1) { node.falseNextId = targetId; return; }
		const int extraIndex = outputIndex - 2;
		if (extraIndex < 0) return;
		if (static_cast<int>(node.extraNextIds.size()) <= extraIndex)
		{
			node.extraNextIds.resize(static_cast<size_t>(extraIndex + 1), -1);
		}
		node.extraNextIds[static_cast<size_t>(extraIndex)] = targetId;
	}

	static BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	static constexpr ECS::SystemPhaseMask kNodeGraphUpdatePhases =
		ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
		ECS::PhaseBit(ECS::SystemPhase::Update) |
		ECS::PhaseBit(ECS::SystemPhase::PostUpdate);

	static ECS::SystemPhaseMask ResolveNodeGraphPhaseMask(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return static_cast<ECS::SystemPhaseMask>(node.updateControlPhaseMask) & kNodeGraphUpdatePhases;
	}

	static void StoreNodeGraphPhaseMask(Debug::NodeGraph::NodeGraphNode& node, ECS::SystemPhaseMask mask)
	{
		node.updateControlPhaseMask = static_cast<uint32_t>(mask & kNodeGraphUpdatePhases);
	}

	static bool ShouldEntityRunInSelectedPhases(ECS::World& world, ECS::Entity entity, ECS::SystemPhaseMask mask)
	{
		if (!entity.IsValid() || !world.IsAlive(entity) || mask == ECS::SystemPhaseMask_None) return false;

		bool checked = false;
		if ((mask & ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) != 0)
		{
			checked = true;
			if (!world.ShouldRunEntity(entity, ECS::SystemPhase::PreUpdate)) return false;
		}
		if ((mask & ECS::PhaseBit(ECS::SystemPhase::Update)) != 0)
		{
			checked = true;
			if (!world.ShouldRunEntity(entity, ECS::SystemPhase::Update)) return false;
		}
		if ((mask & ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) != 0)
		{
			checked = true;
			if (!world.ShouldRunEntity(entity, ECS::SystemPhase::PostUpdate)) return false;
		}
		return checked;
	}

	static const char* NodeGraphPhaseMaskLabel(ECS::SystemPhaseMask mask)
	{
		if (mask == kNodeGraphUpdatePhases) return "All 3: PreUpdate + Update + PostUpdate";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) return "PreUpdate only";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) return "Update only";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) return "PostUpdate only";
		if (mask == ECS::SystemPhaseMask_None) return "None";
		return "Custom phase selection";
	}

	static void DrawNodeGraphPhaseMaskSelector(Debug::NodeGraph::NodeGraphNode& node, const char* label = "判定フェーズ")
	{
		ECS::SystemPhaseMask mask = ResolveNodeGraphPhaseMask(node);

		int preset = 4;
		if (mask == kNodeGraphUpdatePhases) preset = 0;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) preset = 1;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) preset = 2;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) preset = 3;

		static const char* kPresets[] =
		{
			"3フェーズすべて: PreUpdate＋Update＋PostUpdate",
			"PreUpdateのみ",
			"Updateのみ",
			"PostUpdateのみ",
			"フェーズを個別に指定",
		};

		if (ImGui::Combo(label, &preset, kPresets, IM_ARRAYSIZE(kPresets)))
		{
			switch (preset)
			{
			case 0: mask = kNodeGraphUpdatePhases; break;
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

		StoreNodeGraphPhaseMask(node, mask);
		ImGui::TextDisabled("対象: %s", NodeGraphPhaseMaskLabel(mask));
	}

	static ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name)
	{
		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			return self;
		}

		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				const ECS::Entity e = obj.Handle();
				if (!world.IsAlive(e)) continue;
				if (obj.GetName() == name) return e;
			}
		}
		return {};
	}

	static std::vector<ECS::Entity> ResolveTargetEntities(ECS::World& world, ECS::Entity self, const std::string& name, bool allMatching)
	{
		std::vector<ECS::Entity> result;
		if (!allMatching)
		{
			const ECS::Entity e = ResolveNamedEntity(world, self, name);
			if (e.IsValid() && world.IsAlive(e)) result.push_back(e);
			return result;
		}

		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			if (self.IsValid() && world.IsAlive(self)) result.push_back(self);
			return result;
		}

		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				const ECS::Entity e = obj.Handle();
				if (!world.IsAlive(e)) continue;
				if (obj.GetName() == name) result.push_back(e);
			}
		}
		return result;
	}

	static bool HasComponentByKey(ECS::World& world, ECS::Entity entity, std::string_view componentKey)
	{
		while (!componentKey.empty() && (componentKey.front() == ' ' || componentKey.front() == '\t')) componentKey.remove_prefix(1);
		while (!componentKey.empty() && (componentKey.back() == ' ' || componentKey.back() == '\t')) componentKey.remove_suffix(1);
		if (componentKey.empty() || !entity.IsValid() || !world.IsAlive(entity)) return false;

		ECS::ECSComponentFactory::Entry entry;
		if (!ECS::ECSComponentFactory::Instance().TryGet(componentKey, entry)) return false;
		return entry.has && entry.has(world, entity);
	}


	static void DrawEntityNameSelector(Debug::NodeGraph::FunctionContext& context, std::string& value, const char* label)
	{
		ImGui::PushID(label);
		const std::string preview = value.empty() ? std::string("self / this") : value;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			const bool selfSelected = value.empty() || value == "self" || value == "this";
			if (ImGui::Selectable("自分自身###self / this", selfSelected)) value.clear();
			if (context.world)
			{
				if (BaseScene* scene = CurrentSceneForWorld(*context.world))
				{
					for (auto& obj : scene->GetECSGameObjects())
					{
						if (!obj.IsValid()) continue;
						const ECS::Entity e = obj.Handle();
						if (!context.world->IsAlive(e)) continue;

						const std::string& objectName = obj.GetName();
						char itemLabel[256]{};
						if (objectName.empty())
						{
							std::snprintf(itemLabel, sizeof(itemLabel), "(名前なし Entity #%u) ※名前を付けると指定可能", e.index);
							ImGui::TextDisabled("%s", itemLabel);
						}
						else
						{
							std::snprintf(itemLabel, sizeof(itemLabel), "%s  #%u", objectName.c_str(), e.index);
							const bool selected = (value == objectName);
							if (ImGui::Selectable(itemLabel, selected)) value = objectName;
							if (selected) ImGui::SetItemDefaultFocus();
						}
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::InputText("直接入力", &value);
		ImGui::PopID();
	}

	static void DrawVariableNameSelector(Debug::NodeGraph::FunctionContext& context, std::string& value, const char* label)
	{
		ImGui::PushID(label);
		const std::string preview = value.empty() ? std::string("未設定") : value;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			if (context.graph && !context.graph->variables.empty())
			{
				for (const auto& variable : context.graph->variables)
				{
					if (variable.name.empty()) continue;
					const bool selected = (value == variable.name);
					if (ImGui::Selectable(variable.name.c_str(), selected)) value = variable.name;
					if (selected) ImGui::SetItemDefaultFocus();
				}
			}
			else
			{
				ImGui::TextDisabled("変数リストは空です");
			}
			ImGui::EndCombo();
		}
		ImGui::InputText("直接入力", &value);
		if (context.graph && !value.empty() && !context.graph->FindVariable(value))
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("変数リストへ追加"))
			{
				context.graph->GetOrAddVariable(value);
			}
		}
		ImGui::PopID();
	}

	enum class SwitchStringSourceMode : int
	{
		Variable = 0,
		SettingList2D = 1,
	};

	static int GetSwitchStringSourceMode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		const int mode = node.GetParam<int>("switchStringSourceMode", static_cast<int>(SwitchStringSourceMode::Variable));
		return std::clamp(mode, static_cast<int>(SwitchStringSourceMode::Variable), static_cast<int>(SwitchStringSourceMode::SettingList2D));
	}

	static void SetSwitchStringSourceMode(Debug::NodeGraph::NodeGraphNode& node, int mode)
	{
		node.SetParam("switchStringSourceMode", std::clamp(mode, static_cast<int>(SwitchStringSourceMode::Variable), static_cast<int>(SwitchStringSourceMode::SettingList2D)));
	}

	static const char* SwitchStringSourceModeLabel(int mode)
	{
		switch (static_cast<SwitchStringSourceMode>(mode))
		{
		case SwitchStringSourceMode::SettingList2D: return "SettingList2D の選択名";
		case SwitchStringSourceMode::Variable:
		default:
			return "NodeGraph変数 string";
		}
	}

	static const ECS::cmp_SettingList2D* ResolveSettingList2D(Debug::NodeGraph::FunctionContext& context, const std::string& entityName)
	{
		if (!context.world) return nullptr;
		const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, entityName);
		if (!target.IsValid() || !context.world->IsAlive(target)) return nullptr;
		return context.world->Get<ECS::cmp_SettingList2D>(target);
	}

	static std::vector<std::string> CollectSelectedListItemNames(const ECS::cmp_SettingList2D& list)
	{
		std::vector<std::string> out;
		if (list.multiSelect)
		{
			for (const auto& item : list.items)
			{
				if (item.selected) out.push_back(item.name);
			}
		}
		else if (list.selectedIndex >= 0 && list.selectedIndex < static_cast<int>(list.items.size()))
		{
			out.push_back(list.items[static_cast<size_t>(list.selectedIndex)].name);
		}
		return out;
	}

	static void SyncSwitchStringCasesFromList(Debug::NodeGraph::NodeGraphNode& node, const ECS::cmp_SettingList2D& list)
	{
		node.switchCaseValues.clear();
		const int count = std::min(static_cast<int>(list.items.size()), 7);
		if (count <= 0)
		{
			node.switchCaseValues.push_back("Option");
		}
		else
		{
			node.switchCaseValues.reserve(static_cast<size_t>(count));
			for (int i = 0; i < count; ++i)
			{
				node.switchCaseValues.push_back(list.items[static_cast<size_t>(i)].name);
			}
		}
		node.flowOutputCount = static_cast<int>(node.switchCaseValues.size()) + 1;
		if (static_cast<int>(node.extraNextIds.size()) < node.flowOutputCount - 2)
		{
			node.extraNextIds.resize(static_cast<size_t>(node.flowOutputCount - 2), -1);
		}
	}


	static void DrawCollisionCueSelector(Debug::NodeGraph::FunctionContext& context, std::string& value, const char* label)
	{
		ImGui::PushID(label);
		const std::string preview = value.empty() ? std::string("いずれかのCue") : value;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			if (ImGui::Selectable("いずれかのCue", value.empty())) value.clear();
			if (context.world && context.entity.IsValid())
			{
				if (auto* collisionNode = context.world->Get<ECS::cmp_CollisionNode>(context.entity))
				{
					for (const auto& cue : collisionNode->cues)
					{
						if (cue.name.empty()) continue;
						const bool selected = value == cue.name;
						std::string item = cue.name;
						if (cue.runtimeOverlapping) item += "  [当たり中]";
						if (ImGui::Selectable(item.c_str(), selected)) value = cue.name;
						if (selected) ImGui::SetItemDefaultFocus();
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::InputText("Cue名", &value);
		ImGui::TextDisabled("空ならこのEntityのどれか1つのCollision Cueが当たっているかを見ます。");
		ImGui::PopID();
	}

	static bool IsCollisionCueOverlapping(ECS::World& world, ECS::Entity entity, const std::string& cueName)
	{
		const auto* collisionNode = world.Get<ECS::cmp_CollisionNode>(entity);
		if (!collisionNode || !collisionNode->enabled) return false;

		if (cueName.empty())
		{
			for (const auto& cue : collisionNode->cues)
			{
				if (cue.enabled && cue.active && cue.runtimeOverlapping) return true;
			}
			return false;
		}

		const auto* cue = collisionNode->FindCue(cueName);
		return cue && cue->enabled && cue->active && cue->runtimeOverlapping;
	}

	static bool HasRegisteredEventKey(const Debug::NodeGraph::NodeGraphData& graph, const std::string& signalKey)
	{
		if (signalKey.empty()) return false;
		for (const auto& node : graph.nodes)
		{
			if (node.kind == Debug::NodeGraph::NodeKind::ProgramSignal && node.signalKey == signalKey)
			{
				return true;
			}
		}
		return false;
	}

	static std::string MakeUniqueRegisteredEventKey(const Debug::NodeGraph::NodeGraphData& graph)
	{
		for (int i = 1; i < 10000; ++i)
		{
			char buffer[64]{};
			std::snprintf(buffer, sizeof(buffer), "Event%03d", i);
			if (!HasRegisteredEventKey(graph, buffer)) return std::string(buffer);
		}
		return "Event";
	}

	static void AddReceiverProgramSignalNode(Debug::NodeGraph::NodeGraphData& graph, const std::string& signalKey)
	{
		if (signalKey.empty()) return;
		if (HasRegisteredEventKey(graph, signalKey)) return;

		const float y = 80.0f + static_cast<float>(graph.nodes.size() % 16) * 36.0f;
		auto& receiver = graph.AddNode(Debug::NodeGraph::NodeKind::ProgramSignal, 40.0f, y);
		receiver.signalKey = signalKey;
		receiver.title = std::string("Register / Receive: ") + signalKey;
		graph.selectedNodeId = receiver.id;
	}

	static bool EvaluateBranchCondition(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return false;

		auto& world = *context.world;
		const auto& node = *context.node;
		bool result = false;

		switch (static_cast<BranchConditionMode>(node.conditionMode))
		{
		case BranchConditionMode::Bool:
			result = node.conditionBoolValue;
			break;
		case BranchConditionMode::TargetExists:
		{
			const ECS::Entity target = ResolveNamedEntity(world, context.entity, node.conditionTargetName);
			result = target.IsValid() && world.IsAlive(target);
			break;
		}
		case BranchConditionMode::TargetHasComponent:
		{
			const ECS::Entity target = ResolveNamedEntity(world, context.entity, node.conditionTargetName);
			result = HasComponentByKey(world, target, node.conditionComponentKey);
			break;
		}
		case BranchConditionMode::TargetEntityRunning:
		{
			const ECS::Entity target = ResolveNamedEntity(world, context.entity, node.conditionTargetName);
			result = ShouldEntityRunInSelectedPhases(world, target, ResolveNodeGraphPhaseMask(node));
			break;
		}
		case BranchConditionMode::Distance:
		{
			const ECS::Entity target = ResolveNamedEntity(world, context.entity, node.conditionTargetName);
			const auto* a = world.Get<ECS::TransformComponent>(context.entity);
			const auto* b = world.Get<ECS::TransformComponent>(target);
			if (a && b)
			{
				const float distance = (a->transform.position - b->transform.position).Length();
				result = CompareFloat(distance, std::max(0.0f, node.conditionFloat), node.conditionCompare);
			}
			break;
		}
		case BranchConditionMode::PositionCompare:
		{
			const ECS::Entity target = ResolveNamedEntity(world, context.entity, node.conditionTargetName);
			const auto* a = world.Get<ECS::TransformComponent>(context.entity);
			const auto* b = world.Get<ECS::TransformComponent>(target);
			if (a && b)
			{
				const float lhs = AxisValue(a->transform.position, node.conditionAxis);
				const float rhs = AxisValue(b->transform.position, node.conditionAxis) + node.conditionFloat;
				result = CompareFloat(lhs, rhs, node.conditionCompare);
			}
			break;
		}
		case BranchConditionMode::RandomPercent:
		{
			const float percent = std::clamp(node.conditionFloat, 0.0f, 100.0f);
			const float r = static_cast<float>(std::rand()) * (100.0f / static_cast<float>(RAND_MAX));
			result = r <= percent;
			break;
		}
		case BranchConditionMode::VariableBool:
		{
			const auto* variable = context.graph ? context.graph->FindVariable(node.message) : nullptr;
			result = variable ? (variable->boolValue == node.conditionBoolValue) : false;
			break;
		}
		case BranchConditionMode::VariableIntCompare:
		{
			const auto* variable = context.graph ? context.graph->FindVariable(node.message) : nullptr;
			result = variable ? CompareInt(variable->intValue, node.loopCount, node.conditionCompare) : false;
			break;
		}
		case BranchConditionMode::VariableFloatCompare:
		{
			const auto* variable = context.graph ? context.graph->FindVariable(node.message) : nullptr;
			result = variable ? CompareFloat(variable->floatValue, node.conditionFloat, node.conditionCompare) : false;
			break;
		}
		case BranchConditionMode::VariableStringCompare:
		{
			const auto* variable = context.graph ? context.graph->FindVariable(node.message) : nullptr;
			result = variable ? CompareString(variable->stringValue, node.sceneKey, node.conditionCompare) : false;
			break;
		}
		case BranchConditionMode::CollisionCueOverlapping:
			result = IsCollisionCueOverlapping(world, context.entity, node.collisionCueName);
			break;
		case BranchConditionMode::UiGroupVisible:
			result = ECS::UiGroup::IsVisible(world, node.message);
			break;
		default:
			result = node.conditionBoolValue;
			break;
		}

		return node.conditionInvert ? !result : result;
	}

	static bool IsBranchNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.Branch";
	}

	static bool IsForLoopNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.ForLoop";
	}

	static bool IsWhileLoopNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.WhileLoop";
	}

	static bool IsSequence2Node(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.Sequence2";
	}

	static bool IsSequenceNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.Sequence";
	}

	static bool IsSwitchIntNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.SwitchInt";
	}

	static bool IsSwitchStringNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.SwitchString";
	}

	static bool IsSwitchNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return IsSwitchIntNode(node) || IsSwitchStringNode(node);
	}

	static bool IsMultiFlowNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return IsBranchNode(node) || IsForLoopNode(node) || IsWhileLoopNode(node) || IsSequence2Node(node) || IsSequenceNode(node) || IsSwitchNode(node);
	}

	static constexpr float kDoOnceConsumedMarker = -1.0f;

	static bool IsDoOnceNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.DoOnce";
	}

	static bool IsDoOnceConsumed(const Debug::NodeGraph::NodeGraphNode& node)
	{
		// NodeGraphNode のABIを変えずに、Do Once専用の実行時状態として
		// 通常は0以上だけを使う runtimeCooldown の負値を利用する。
		return IsDoOnceNode(node) && node.runtimeCooldown < 0.0f;
	}

	static bool ConsumeCooldown(Debug::NodeGraph::NodeGraphNode& node)
	{
		// Do Once は runtimeCooldown を実行済みフラグとして使うため、
		// 汎用クールダウン処理で値を上書きしない。
		if (IsDoOnceNode(node)) return true;
		if (node.cooldownSeconds <= 0.0f) return true;
		if (node.runtimeCooldown > 0.0f) return false;
		node.runtimeCooldown = node.cooldownSeconds;
		return true;
	}

	static bool IsWaitNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Flow.WaitSeconds";
	}

	static bool IsMotionPlayNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::Function && node.functionKey == "Motion.PlayCue";
	}

	static bool IsEventStartNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.kind == Debug::NodeGraph::NodeKind::KeyInput
			|| node.kind == Debug::NodeGraph::NodeKind::ProgramSignal;
	}

	static float ResolveMotionFinishSeconds(ECS::World& world, ECS::Entity entity, const Debug::NodeGraph::NodeGraphNode& node)
	{
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		if (!renderer) return 0.0f;

		std::string cueName = node.motionCueName.empty() ? node.motionName : node.motionCueName;
		if (cueName.empty()) return 0.0f;

		const auto* cue = renderer->FindMotionCue(cueName);
		if (!cue || cue->loop) return 0.0f;

		auto data = renderer->GetModelDataShared();
		if (!data) return 0.0f;
		const int animationIndex = renderer->ResolveMotionCueAnimationIndex(*cue);
		const auto& animations = data->GetAnimations();
		if (animationIndex < 0 || animationIndex >= static_cast<int>(animations.size())) return 0.0f;

		const float duration = std::max(0.0f, animations[static_cast<size_t>(animationIndex)].duration - std::max(0.0f, cue->startTime));
		const float speed = std::clamp(cue->speed, 0.001f, 8.0f);
		return duration / speed;
	}

	static void ConfigureDoOnce(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Do Once";
		node.cooldownSeconds = 0.0f;
		node.runtimeCooldown = 0.0f;
	}

	static void DrawDoOnceInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("最初の入力だけOUTへ通し、2回目以降の入力を止めます。このノードより後ろへ接続した一連の処理を1回だけ実行したい場合に使います。");
		ImGui::Text("実行時 state: %s", IsDoOnceConsumed(*context.node) ? "Consumed" : "Ready");
		if (ImGui::Button("このDo Onceをリセット"))
		{
			context.node->runtimeCooldown = 0.0f;
		}
	}

	static void ExecuteDoOnce(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node)
		{
			context.continueExecution = false;
			return;
		}

		if (IsDoOnceConsumed(*context.node))
		{
			context.continueExecution = false;
			return;
		}

		context.node->runtimeCooldown = kDoOnceConsumedMarker;
	}

	static void ConfigureResetAllDoOnce(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Reset All Do Once";
		node.cooldownSeconds = 0.0f;
		node.runtimeCooldown = 0.0f;
	}

	static void DrawResetAllDoOnceInspector(Debug::NodeGraph::FunctionContext&)
	{
		ImGui::TextWrapped("このECSオブジェクトのNodeGraphにある全てのDo OnceをReady状態へ戻し、再び実行できるようにします。");
	}

	static void ExecuteResetAllDoOnce(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return;

		auto* component = context.world->Get<cmp_NodeGraph>(context.entity);
		if (!component) return;

		for (auto& node : component->graph.nodes)
		{
			if (IsDoOnceNode(node))
			{
				node.runtimeCooldown = 0.0f;
			}
		}
	}

	static void ConfigureWaitSeconds(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Wait Seconds";
		node.waitSeconds = 1.0f;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawWaitSecondsInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("入力されると指定秒数だけ待ち、時間経過後にOUTへ進みます。");
		ImGui::DragFloat("待ち時間", &context.node->waitSeconds, 0.01f, 0.0f, 60.0f, "%.2f 秒");
		if (context.node->runtimeWaitActive)
		{
			ImGui::Text("実行時 remaining: %.2f", context.node->runtimeWaitRemaining);
		}
	}

	static void ExecuteWaitSeconds(Debug::NodeGraph::FunctionContext&)
	{
		// 実際の待機制御はsys_NodeGraphExecutor::ExecuteChain/Updateで行う。
	}

	static void ConfigureForLoop(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "For Loop";
		node.loopCount = 3;
		node.loopMaxIterations = 256;
		node.runtimeLoopIndex = -1;
		node.loopIndexVariableName = "i";
		node.cooldownSeconds = 0.0f;
		node.falseNextId = -1;
	}

	static void DrawForLoopInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("指定回数だけLoop OUTへ流し、全て終わったあとCompleted OUTへ進みます。大量ループで固まらないよう、1回の入力で回す上限も設定できます。");
		ImGui::DragInt("回数", &node.loopCount, 1, 0, 4096);
		ImGui::DragInt("最大反復数 / 1入力", &node.loopMaxIterations, 1, 1, 4096);
		DrawVariableNameSelector(context, node.loopIndexVariableName, "Loop index変数名");
		ImGui::TextDisabled("空にするとLoop index変数は作りません。");
		if (node.loopCount > node.loopMaxIterations)
		{
			ImGui::TextDisabled("実行時は最大反復数で止めます。回数を増やす時は最大反復数も上げてください。");
		}
		ImGui::Text("実行時 index: %d", node.runtimeLoopIndex);
		ImGui::TextDisabled("nextIdはループOUT、falseNextIdは完了OUTに接続します。");
	}

	static void ExecuteForLoop(Debug::NodeGraph::FunctionContext&)
	{
		// 実際のループ制御はsys_NodeGraphExecutor::ExecuteChainで行う。
	}

	static void ConfigureWhileLoop(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "While Loop";
		node.loopMaxIterations = 64;
		node.runtimeLoopIndex = -1;
		node.loopIndexVariableName = "i";
		node.cooldownSeconds = 0.0f;
		node.conditionMode = 0;
		node.conditionCompare = 0;
		node.conditionAxis = 0;
		node.conditionBoolValue = true;
		node.conditionInvert = false;
		node.conditionFloat = 1.0f;
		node.falseNextId = -1;
	}

	// 0..count-1 の番号を、labelOf(番号) の表示名で選ぶ Combo。
	template <class LabelOf>
	static void DrawIndexCombo(const char* label, int& value, int count, LabelOf&& labelOf)
	{
		if (!ImGui::BeginCombo(label, labelOf(value))) return;
		for (int i = 0; i < count; ++i)
		{
			const bool selected = value == i;
			if (ImGui::Selectable(labelOf(i), selected)) value = i;
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}

	static void DrawCompareCombo(Debug::NodeGraph::NodeGraphNode& node)
	{
		DrawIndexCombo("比較", node.conditionCompare, 6, BranchCompareLabel);
	}

	// UI Group の表示状態を見る条件。Scene 内の Group 名から選べ、直接入力もできる。
	static void DrawUiGroupConditionInspector(Debug::NodeGraph::FunctionContext& context, Debug::NodeGraph::NodeGraphNode& node)
	{
		if (!context.world)
		{
			ImGui::InputText("UI Group名", &node.message);
			return;
		}
		const std::vector<std::string> groups = ECS::UiGroup::CollectGroupNames(*context.world);
		if (!groups.empty())
		{
			const std::string preview = node.message.empty() ? std::string("<未設定>") : node.message;
			if (ImGui::BeginCombo("UI Group名", preview.c_str()))
			{
				for (const std::string& group : groups)
				{
					const bool selected = group == node.message;
					if (ImGui::Selectable(group.c_str(), selected)) node.message = group;
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			ImGui::InputText("Group名を直接編集", &node.message);
		}
		else
		{
			ImGui::InputText("UI Group名", &node.message);
			ImGui::TextDisabled("Scene内に cmp_UiGroupMember がまだありません。直接Group名を入力できます。");
		}
		const int count = ECS::UiGroup::CountMembers(*context.world, node.message);
		const bool visible = ECS::UiGroup::IsVisible(*context.world, node.message);
		ImGui::TextDisabled("対象Member数: %d / 現在: %s", count, visible ? "表示" : "非表示");
	}

	static void DrawConditionInspectorBody(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		DrawIndexCombo("条件", node.conditionMode, 13, BranchConditionModeLabel);

		switch (static_cast<BranchConditionMode>(node.conditionMode))
		{
		case BranchConditionMode::Bool:
			ImGui::Checkbox("値", &node.conditionBoolValue);
			break;
		case BranchConditionMode::TargetExists:
			DrawEntityNameSelector(context, node.conditionTargetName, "対象Entity名");
			ImGui::TextDisabled("空 / self / this は自分自身です。");
			break;
		case BranchConditionMode::TargetHasComponent:
			DrawEntityNameSelector(context, node.conditionTargetName, "対象Entity名");
			ImGui::InputText("Component キー###Component key", &node.conditionComponentKey);
			ImGui::TextDisabled("例: cmp_NodeGraph / cmp_ModelRenderer など");
			break;
		case BranchConditionMode::TargetEntityRunning:
			DrawEntityNameSelector(context, node.conditionTargetName, "対象Entity名");
			DrawNodeGraphPhaseMaskSelector(node);
			if (context.world)
			{
				const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, node.conditionTargetName);
				const bool running = ShouldEntityRunInSelectedPhases(*context.world, target, ResolveNodeGraphPhaseMask(node));
				ImGui::TextDisabled("現在: %s", running ? "動作中" : "停止中 / 対象なし");
			}
			ImGui::TextDisabled("Stop Entity / Stop All / Run Only / Allow During Stop を含めて、実際にUpdate系フェーズが通るかを見ます。");
			break;
		case BranchConditionMode::Distance:
			DrawEntityNameSelector(context, node.conditionTargetName, "対象Entity名");
			DrawCompareCombo(node);
			ImGui::DragFloat("距離", &node.conditionFloat, 0.05f, 0.0f, 100000.0f, "%.3f");
			break;
		case BranchConditionMode::PositionCompare:
			DrawEntityNameSelector(context, node.conditionTargetName, "対象Entity名");
			DrawIndexCombo("軸", node.conditionAxis, 3, BranchAxisLabel);
			DrawCompareCombo(node);
			ImGui::DragFloat("対象座標への加算値", &node.conditionFloat, 0.05f, -100000.0f, 100000.0f, "%.3f");
			ImGui::TextDisabled("自分の軸座標 と 対象の軸座標 + 加算値 を比較します。");
			break;
		case BranchConditionMode::RandomPercent:
			ImGui::DragFloat("True確率", &node.conditionFloat, 0.1f, 0.0f, 100.0f, "%.1f %%");
			break;
		case BranchConditionMode::VariableBool:
			DrawVariableNameSelector(context, node.message, "変数名");
			ImGui::Checkbox("期待値", &node.conditionBoolValue);
			break;
		case BranchConditionMode::VariableIntCompare:
			DrawVariableNameSelector(context, node.message, "変数名");
			DrawCompareCombo(node);
			ImGui::DragInt("比較値", &node.loopCount, 1, -1000000, 1000000);
			break;
		case BranchConditionMode::VariableFloatCompare:
			DrawVariableNameSelector(context, node.message, "変数名");
			DrawCompareCombo(node);
			ImGui::DragFloat("比較値", &node.conditionFloat, 0.05f, -1000000.0f, 1000000.0f, "%.3f");
			break;
		case BranchConditionMode::VariableStringCompare:
			// 文字列は == (4) と != (5) だけ。
			DrawVariableNameSelector(context, node.message, "変数名");
			node.conditionCompare = (node.conditionCompare == 5) ? 5 : 4;
			if (ImGui::BeginCombo("比較", node.conditionCompare == 5 ? "!=" : "=="))
			{
				if (ImGui::Selectable("==", node.conditionCompare == 4)) node.conditionCompare = 4;
				if (ImGui::Selectable("!=", node.conditionCompare == 5)) node.conditionCompare = 5;
				ImGui::EndCombo();
			}
			ImGui::InputText("比較文字列", &node.sceneKey);
			break;
		case BranchConditionMode::CollisionCueOverlapping:
			DrawCollisionCueSelector(context, node.collisionCueName, "Collision Cue");
			ImGui::TextDisabled("StartActiveまたはCollision.StartCueでCueを有効にしたあと、Cue同士またはプログラム側Colliderに当たっている間TRUEになります。");
			break;
		case BranchConditionMode::UiGroupVisible:
			DrawUiGroupConditionInspector(context, node);
			ImGui::TextDisabled("cmp_UiGroupMemberのvisible状態を見ます。表示中ならTRUEです。");
			break;
		default:
			break;
		}

		ImGui::Checkbox("結果を反転", &node.conditionInvert);
	}

	static void DrawWhileLoopInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("条件がTrueの間だけLoop OUTを繰り返し、FalseになったらCompleted OUTへ進みます。無限ループで固まらないよう最大反復数で必ず止めます。");
		DrawConditionInspectorBody(context);
		ImGui::DragInt("最大反復数 / 1入力", &node.loopMaxIterations, 1, 1, 4096);
		DrawVariableNameSelector(context, node.loopIndexVariableName, "Loop index変数名");
		ImGui::TextDisabled("空にするとLoop index変数は作りません。");
		ImGui::Text("実行時 index: %d", node.runtimeLoopIndex);
		ImGui::TextDisabled("nextIdはループOUT、falseNextIdは完了OUTに接続します。");
	}

	static void ExecuteWhileLoop(Debug::NodeGraph::FunctionContext&)
	{
		// 実際のループ制御はsys_NodeGraphExecutor::ExecuteChainで行う。
	}

	static void ConfigureSequence2(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Sequence 2";
		node.cooldownSeconds = 0.0f;
		node.falseNextId = -1;
	}

	static void DrawSequence2Inspector(Debug::NodeGraph::FunctionContext&)
	{
		ImGui::TextWrapped("入力されたら A OUT を実行し、その後 B OUT を実行します。2つの処理を順番に分けたい時に使います。");
		ImGui::TextDisabled("nextIdはA OUT、falseNextIdはB OUTに接続します。");
	}

	static void ExecuteSequence2(Debug::NodeGraph::FunctionContext&)
	{
		// 実際の2出力制御はsys_NodeGraphExecutor::ExecuteChainで行う。
	}

	static void ConfigureStopFlow(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Flow";
		node.cooldownSeconds = 0.0f;
		node.nextId = -1;
		node.falseNextId = -1;
	}

	static void DrawStopFlowInspector(Debug::NodeGraph::FunctionContext&)
	{
		ImGui::TextWrapped("ここで処理の流れを止めます。条件分岐の片側だけ止めたい時に使います。");
	}

	static void ExecuteStopFlow(Debug::NodeGraph::FunctionContext& context)
	{
		context.continueExecution = false;
		context.nextOverrideId = -1;
	}

	static void RefreshRequireEntityRunningTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string target = node.conditionTargetName.empty() ? std::string("This Entity") : node.conditionTargetName;
		node.title = std::string("If Entity Running: ") + target;
	}

	static void ConfigureRequireEntityRunning(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.conditionTargetName.clear();
		node.conditionInvert = false;
		node.cooldownSeconds = 0.0f;
		StoreNodeGraphPhaseMask(node, kNodeGraphUpdatePhases);
		RefreshRequireEntityRunningTitle(node);
	}

	static void DrawRequireEntityRunningInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("対象Entityが動作中の時だけOUTへ通します。停止中ならここで処理の流れを止めます。");
		DrawEntityNameSelector(context, node.conditionTargetName, "対象Entity名");
		DrawNodeGraphPhaseMaskSelector(node);
		ImGui::Checkbox("停止中なら通す", &node.conditionInvert);
		if (context.world)
		{
			const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, node.conditionTargetName);
			const bool running = ShouldEntityRunInSelectedPhases(*context.world, target, ResolveNodeGraphPhaseMask(node));
			const bool pass = node.conditionInvert ? !running : running;
			ImGui::TextDisabled("現在: %s / OUT: %s", running ? "動作中" : "停止中 / 対象なし", pass ? "通す" : "止める");
		}
		RefreshRequireEntityRunningTitle(node);
	}

	static void ExecuteRequireEntityRunning(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node)
		{
			context.continueExecution = false;
			context.nextOverrideId = -1;
			return;
		}

		const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, context.node->conditionTargetName);
		bool running = ShouldEntityRunInSelectedPhases(*context.world, target, ResolveNodeGraphPhaseMask(*context.node));
		if (context.node->conditionInvert) running = !running;
		if (!running)
		{
			context.continueExecution = false;
			context.nextOverrideId = -1;
		}
	}

	static void ConfigureBranch(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "If / Branch";
		node.cooldownSeconds = 0.0f;
		node.conditionMode = 0;
		node.conditionCompare = 0;
		node.conditionAxis = 0;
		node.conditionBoolValue = true;
		node.conditionInvert = false;
		node.conditionFloat = 1.0f;
		StoreNodeGraphPhaseMask(node, kNodeGraphUpdatePhases);
		node.falseNextId = -1;
	}

	static void DrawBranchInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("条件を判定し、TrueならTRUE OUT、FalseならFALSE OUTへ進みます。False先は選択ノードの出力設定で接続できます。");
		DrawConditionInspectorBody(context);
	}

	static void ExecuteBranch(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node)
		{
			context.continueExecution = false;
			return;
		}

		const bool result = EvaluateBranchCondition(context);
		context.nextOverrideId = result ? context.node->nextId : context.node->falseNextId;
		if (context.nextOverrideId < 0)
		{
			context.continueExecution = false;
		}
	}

	static void ConfigureCallRegisteredEvent(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Call Registered Event";
		node.callTargetName.clear();
		node.callSignalKey.clear();
		node.callAllMatchingTargets = false;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawCallRegisteredEventInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("呼び出し専用ノードです。対象Entityの Register / Receive Event ノードを選び、その登録名だけを発火します。");
		DrawEntityNameSelector(context, node.callTargetName, "対象Entity名");
		ImGui::Checkbox("同名Entityすべてへ送る", &node.callAllMatchingTargets);
		ImGui::TextDisabled("空 / self / this は自分自身です。");

		if (!context.world)
		{
			ImGui::InputText("呼び出す登録名", &node.callSignalKey);
			return;
		}

		if (node.callAllMatchingTargets)
		{
			ImGui::InputText("呼び出す登録名", &node.callSignalKey);
			ImGui::TextDisabled("同名Entityすべてへ送る場合は、各対象に同じ登録名の Register / Receive Event を置いてください。");
			return;
		}

		ImGui::Separator();
		const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, node.callTargetName);
		if (!target.IsValid() || !context.world->IsAlive(target))
		{
			ImGui::InputText("呼び出す登録名", &node.callSignalKey);
			ImGui::TextDisabled("対象Entityが見つかりません。上のリストから選ぶか、ECS Object名を確認してください。");
			return;
		}

		if (!context.world->Has<cmp_NodeGraph>(target))
		{
			ImGui::TextDisabled("対象Entityには cmp_NodeGraph がありません。");
			if (ImGui::Button("対象に cmp_NodeGraph を追加"))
			{
				context.world->Emplace<cmp_NodeGraph>(target);
			}
			return;
		}

		auto* targetGraph = context.world->Get<cmp_NodeGraph>(target);
		if (!targetGraph) return;

		std::string receiverPreview = node.callSignalKey.empty() ? std::string("未設定") : node.callSignalKey;
		if (ImGui::BeginCombo("呼び出す登録ノード", receiverPreview.c_str()))
		{
			bool anyReceiver = false;
			for (const auto& receiver : targetGraph->graph.nodes)
			{
				if (receiver.kind != Debug::NodeGraph::NodeKind::ProgramSignal || receiver.signalKey.empty()) continue;
				anyReceiver = true;
				std::string label = receiver.title.empty() ? receiver.signalKey : receiver.title + "  [" + receiver.signalKey + "]";
				const bool selected = (node.callSignalKey == receiver.signalKey);
				if (ImGui::Selectable(label.c_str(), selected)) node.callSignalKey = receiver.signalKey;
				if (selected) ImGui::SetItemDefaultFocus();
			}
			if (!anyReceiver)
			{
				ImGui::TextDisabled("登録 / 受信イベントがまだありません");
			}
			ImGui::EndCombo();
		}

		ImGui::InputText("呼び出す登録名", &node.callSignalKey);
		if (node.callSignalKey.empty())
		{
			if (ImGui::Button("対象Graphに登録ノードを追加"))
			{
				node.callSignalKey = MakeUniqueRegisteredEventKey(targetGraph->graph);
				AddReceiverProgramSignalNode(targetGraph->graph, node.callSignalKey);
			}
		}
		else if (!HasRegisteredEventKey(targetGraph->graph, node.callSignalKey))
		{
			ImGui::TextDisabled("対象Graphには、この登録名の Register / Receive Event がありません。");
			if (ImGui::Button("この登録名で対象Graphに登録ノードを追加"))
			{
				AddReceiverProgramSignalNode(targetGraph->graph, node.callSignalKey);
			}
		}
		else
		{
			ImGui::TextDisabled("対象Graphに同じ登録名の受け口があります。");
		}
	}

	static void ExecuteCallRegisteredEvent(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node || context.node->callSignalKey.empty()) return;

		const std::vector<ECS::Entity> targets = ResolveTargetEntities(*context.world,
			context.entity,
			context.node->callTargetName,
			context.node->callAllMatchingTargets);

		if (targets.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Call Registered Event failed: target is not found: %s", context.node->callTargetName.c_str());
			return;
		}

		for (const ECS::Entity target : targets)
		{
			if (!target.IsValid() || !context.world->IsAlive(target)) continue;
			Debug::NodeGraph::EmitProgramSignal(*context.world,
				target,
				context.node->callSignalKey,
				"Call Registered Event",
				"Graph",
				"NodeGraphの登録ノード呼び出し",
				std::string_view{},
				__FILE__,
				__LINE__);
		}
	}

	static constexpr ECS::SystemPhaseMask kCallWhileStoppedAllPhases =
		ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
		ECS::PhaseBit(ECS::SystemPhase::Update) |
		ECS::PhaseBit(ECS::SystemPhase::PostUpdate);

	static ECS::SystemPhaseMask ResolveCallWhileStoppedPhaseMask(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return static_cast<ECS::SystemPhaseMask>(node.updateControlPhaseMask) & kCallWhileStoppedAllPhases;
	}

	static void StoreCallWhileStoppedPhaseMask(Debug::NodeGraph::NodeGraphNode& node, ECS::SystemPhaseMask mask)
	{
		node.updateControlPhaseMask = static_cast<uint32_t>(mask & kCallWhileStoppedAllPhases);
	}

	static const char* CallWhileStoppedPhaseSuffix(ECS::SystemPhaseMask mask)
	{
		if (mask == kCallWhileStoppedAllPhases) return " [All]";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) return " [PreUpdate]";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) return " [Update]";
		if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) return " [PostUpdate]";
		if (mask == ECS::SystemPhaseMask_None) return " [None]";
		return " [Custom]";
	}

	static void RefreshCallRegisteredEventWhileStoppedTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = std::string("Call Event To Target While Stopped") + CallWhileStoppedPhaseSuffix(ResolveCallWhileStoppedPhaseMask(node));
	}

	static void ConfigureCallRegisteredEventWhileStopped(Debug::NodeGraph::NodeGraphNode& node)
	{
		ConfigureCallRegisteredEvent(node);
		StoreCallWhileStoppedPhaseMask(node, kCallWhileStoppedAllPhases);
		RefreshCallRegisteredEventWhileStoppedTitle(node);
	}

	static void DrawCallWhileStoppedPhaseSelector(Debug::NodeGraph::NodeGraphNode& node)
	{
		ECS::SystemPhaseMask mask = ResolveCallWhileStoppedPhaseMask(node);
		ImGui::SeparatorText("許可対象中停止");

		int preset = 4;
		if (mask == kCallWhileStoppedAllPhases) preset = 0;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::PreUpdate)) preset = 1;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::Update)) preset = 2;
		else if (mask == ECS::PhaseBit(ECS::SystemPhase::PostUpdate)) preset = 3;

		static const char* kPresets[] =
		{
			"3フェーズすべて: PreUpdate＋Update＋PostUpdate",
			"PreUpdateのみ",
			"Updateのみ",
			"PostUpdateのみ",
			"フェーズを個別に指定",
		};
		if (ImGui::Combo("フェーズのプリセット###Phase Preset", &preset, kPresets, IM_ARRAYSIZE(kPresets)))
		{
			switch (preset)
			{
			case 0: mask = kCallWhileStoppedAllPhases; break;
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

		StoreCallWhileStoppedPhaseMask(node, mask);
		RefreshCallRegisteredEventWhileStoppedTitle(node);
		if (mask == ECS::SystemPhaseMask_None)
		{
			ImGui::TextDisabled("フェーズが選択されていないため、Signalだけ送ります。停止中の対象Entityは受け取れない可能性があります。");
		}
		else
		{
			ImGui::TextWrapped("Signalを送る直前に、対象Entityを一括停止中の実行例外へ追加します。停止中のEntityへRegister / Receive Eventを確実に届けたい時に使います。");
		}
	}

	static void DrawCallRegisteredEventWhileStoppedInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("停止中の対象Entityを先に Allow During Stop してから、Register / Receive Event を呼び出します。全体停止中の開始モーションやアイリス演出との並行実行に使います。");
		DrawCallRegisteredEventInspector(context);
		DrawCallWhileStoppedPhaseSelector(*context.node);
	}

	static void ExecuteCallRegisteredEventWhileStopped(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node || context.node->callSignalKey.empty()) return;

		const std::vector<ECS::Entity> targets = ResolveTargetEntities(*context.world,
			context.entity,
			context.node->callTargetName,
			context.node->callAllMatchingTargets);

		if (targets.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Call Event To Target While Stopped failed: target is not found: %s", context.node->callTargetName.c_str());
			return;
		}

		const ECS::SystemPhaseMask phases = ResolveCallWhileStoppedPhaseMask(*context.node);
		for (const ECS::Entity target : targets)
		{
			if (!target.IsValid() || !context.world->IsAlive(target)) continue;

			if (phases != ECS::SystemPhaseMask_None)
			{
				SceneManager::Instance().RuntimeAllowEntityDuringGlobalStop(target, phases);
			}

			Debug::NodeGraph::EmitProgramSignal(*context.world,
				target,
				context.node->callSignalKey,
				"Call Event To Target While Stopped",
				"Graph",
				"停止中の対象Entityを先に動作例外にしてからNodeGraph登録ノードを呼び出す",
				std::string_view{},
				__FILE__,
				__LINE__);
		}
	}

	static void ConfigureSequenceN(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Sequence";
		node.cooldownSeconds = 0.0f;
		node.flowOutputCount = 3;
		node.extraNextIds.assign(1, -1);
	}

	static void DrawSequenceNInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("入力されたら Out0, Out1, Out2... を順番に実行します。処理を横に分けて、グラフのごちゃつきを減らす時に使います。");
		ImGui::DragInt("出力数", &node.flowOutputCount, 1, 2, 8);
		node.flowOutputCount = std::clamp(node.flowOutputCount, 2, 8);
		if (static_cast<int>(node.extraNextIds.size()) < node.flowOutputCount - 2)
		{
			node.extraNextIds.resize(static_cast<size_t>(node.flowOutputCount - 2), -1);
		}
	}

	static void ExecuteSequenceN(Debug::NodeGraph::FunctionContext&)
	{
		// 実際の複数出力制御はsys_NodeGraphExecutor::ExecuteChainで行う。
	}

	static void ConfigureSwitchInt(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Switch Int";
		node.cooldownSeconds = 0.0f;
		node.message = "state";
		node.switchCaseValues = { "0", "1", "2" };
		node.switchDefaultLabel = "Default";
		node.flowOutputCount = 4;
		node.extraNextIds.assign(2, -1);
	}

	static void ConfigureSwitchString(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Switch String";
		node.cooldownSeconds = 0.0f;
		node.message = "state";
		node.switchCaseValues = { "Idle", "Move", "GameOver" };
		node.switchDefaultLabel = "Default";
		node.flowOutputCount = 4;
		node.extraNextIds.assign(2, -1);
	}

	static void DrawSwitchInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		const bool stringMode = node.functionKey == "Flow.SwitchString";
		ImGui::TextWrapped(stringMode
			? "string値で分岐します。Switch StringはNodeGraph変数のstringValue、またはSettingList2Dの選択Item.nameを入力元にできます。最後のOUTはDefaultです。"
			: "int変数の値で分岐します。最後のOUTはDefaultです。ifを大量に並べる代わりに使います。");

		if (stringMode)
		{
			int sourceMode = GetSwitchStringSourceMode(node);
			if (ImGui::BeginCombo("入力元", SwitchStringSourceModeLabel(sourceMode)))
			{
				for (int i = static_cast<int>(SwitchStringSourceMode::Variable); i <= static_cast<int>(SwitchStringSourceMode::SettingList2D); ++i)
				{
					const bool selected = sourceMode == i;
					if (ImGui::Selectable(SwitchStringSourceModeLabel(i), selected))
					{
						sourceMode = i;
						SetSwitchStringSourceMode(node, sourceMode);
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			if (sourceMode == static_cast<int>(SwitchStringSourceMode::SettingList2D))
			{
				DrawEntityNameSelector(context, node.conditionTargetName, "リストEntity");
				ImGui::TextDisabled("Caseの比較値は、表示文字ではなく cmp_SettingList2D::項目.name を使います。");

				const ECS::cmp_SettingList2D* list = ResolveSettingList2D(context, node.conditionTargetName);
				if (list)
				{
					const std::string selectedNames = list->SelectedNamesCsv();
					ImGui::Text("現在の選択名: %s", selectedNames.empty() ? "(未選択)" : selectedNames.c_str());
					if (ImGui::Button("CaseをリストのItem.nameから同期"))
					{
						SyncSwitchStringCasesFromList(node, *list);
					}
					ImGui::SameLine();
					ImGui::TextDisabled("最大7項目までOUT化します");
				}
				else
				{
					ImGui::TextDisabled("対象Entityに cmp_SettingList2D が見つかりません。空欄なら自分自身を対象にします。");
				}
			}
			else
			{
				DrawVariableNameSelector(context, node.message, "変数名");
			}
		}
		else
		{
			DrawVariableNameSelector(context, node.message, "変数名");
		}

		int caseCount = static_cast<int>(node.switchCaseValues.size());
		ImGui::DragInt("Case数", &caseCount, 1, 1, 7);
		caseCount = std::clamp(caseCount, 1, 7);
		if (static_cast<int>(node.switchCaseValues.size()) != caseCount)
		{
			const size_t oldSize = node.switchCaseValues.size();
			node.switchCaseValues.resize(static_cast<size_t>(caseCount));
			for (size_t i = oldSize; i < node.switchCaseValues.size(); ++i)
			{
				node.switchCaseValues[i] = stringMode ? ("Case" + std::to_string(static_cast<int>(i))) : std::to_string(static_cast<int>(i));
			}
		}
		node.flowOutputCount = caseCount + 1;
		if (static_cast<int>(node.extraNextIds.size()) < node.flowOutputCount - 2)
		{
			node.extraNextIds.resize(static_cast<size_t>(node.flowOutputCount - 2), -1);
		}
		for (int i = 0; i < caseCount; ++i)
		{
			std::string label = "Case " + std::to_string(i);
			ImGui::InputText(label.c_str(), &node.switchCaseValues[static_cast<size_t>(i)]);
		}
		ImGui::InputText("Default表示名", &node.switchDefaultLabel);
	}

	static void ExecuteSwitch(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.graph)
		{
			context.continueExecution = false;
			return;
		}
		auto& node = *context.node;
		int outputIndex = static_cast<int>(node.switchCaseValues.size()); // Default

		if (node.functionKey == "Flow.SwitchInt")
		{
			const auto* variable = context.graph->FindVariable(node.message);
			if (variable)
			{
				for (int i = 0; i < static_cast<int>(node.switchCaseValues.size()); ++i)
				{
					if (variable->intValue == ParseIntOrDefault(node.switchCaseValues[static_cast<size_t>(i)]))
					{
						outputIndex = i;
						break;
					}
				}
			}
		}
		else if (node.functionKey == "Flow.SwitchString")
		{
			const int sourceMode = GetSwitchStringSourceMode(node);
			if (sourceMode == static_cast<int>(SwitchStringSourceMode::SettingList2D))
			{
				const ECS::cmp_SettingList2D* list = ResolveSettingList2D(context, node.conditionTargetName);
				if (list)
				{
					const std::vector<std::string> selectedNames = CollectSelectedListItemNames(*list);
					for (int i = 0; i < static_cast<int>(node.switchCaseValues.size()); ++i)
					{
						const std::string& caseName = node.switchCaseValues[static_cast<size_t>(i)];
						if (std::find(selectedNames.begin(), selectedNames.end(), caseName) != selectedNames.end())
						{
							outputIndex = i;
							break;
						}
					}
				}
			}
			else
			{
				const auto* variable = context.graph->FindVariable(node.message);
				if (variable)
				{
					for (int i = 0; i < static_cast<int>(node.switchCaseValues.size()); ++i)
					{
						if (variable->stringValue == node.switchCaseValues[static_cast<size_t>(i)])
						{
							outputIndex = i;
							break;
						}
					}
				}
			}
		}

		context.nextOverrideId = GetOutputId(node, outputIndex);
		if (context.nextOverrideId < 0) context.continueExecution = false;
	}

	static void ConfigureVariableBool(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Bool Variable";
		node.message = "flag";
		node.conditionBoolValue = true;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawVariableBoolInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		DrawVariableNameSelector(context, context.node->message, "変数名");
		ImGui::Checkbox("値", &context.node->conditionBoolValue);
	}

	static void ExecuteSetBoolVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.boolValue = context.node->conditionBoolValue;
	}

	static void ConfigureToggleBoolVariable(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Toggle Bool Variable";
		node.message = "flag";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawToggleBoolVariableInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		DrawVariableNameSelector(context, context.node->message, "変数名");
		ImGui::TextWrapped("実行されるたびに bool 値を true / false で反転します。");
	}

	static void ExecuteToggleBoolVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.boolValue = !variable.boolValue;
	}

	static void ConfigureVariableInt(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Int Variable";
		node.message = "count";
		node.loopCount = 0;
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureAddIntVariable(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Add Int Variable";
		node.message = "count";
		node.loopCount = 1;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawVariableIntInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		DrawVariableNameSelector(context, context.node->message, "変数名");
		ImGui::DragInt("値 / 加算値", &context.node->loopCount, 1, -1000000, 1000000);
	}

	static void ExecuteSetIntVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.intValue = context.node->loopCount;
	}

	static void ExecuteAddIntVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.intValue += context.node->loopCount;
	}

	static void ConfigureVariableFloat(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Float Variable";
		node.message = "value";
		node.conditionFloat = 0.0f;
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureAddFloatVariable(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Add Float Variable";
		node.message = "value";
		node.conditionFloat = 1.0f;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawVariableFloatInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		DrawVariableNameSelector(context, context.node->message, "変数名");
		ImGui::DragFloat("値 / 加算値", &context.node->conditionFloat, 0.05f, -1000000.0f, 1000000.0f, "%.3f");
	}

	static void ExecuteSetFloatVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.floatValue = context.node->conditionFloat;
	}

	static void ExecuteAddFloatVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.floatValue += context.node->conditionFloat;
	}

	static void ConfigureVariableString(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set String Variable";
		node.message = "state";
		node.sceneKey = "Idle";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawVariableStringInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		DrawVariableNameSelector(context, context.node->message, "変数名");
		ImGui::InputText("値", &context.node->sceneKey);
	}

	static void ExecuteSetStringVariable(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.graph || !context.node || context.node->message.empty()) return;
		auto& variable = context.graph->GetOrAddVariable(context.node->message);
		variable.stringValue = context.node->sceneKey;
	}

	static void RegisterFlowFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		using Registry = Debug::NodeGraph::NodeGraphFunctionRegistry;
		struct FlowNodeDef
		{
			const char* key;
			const char* displayName;
			const char* category;
			const char* description;
			int order;
			Registry::ConfigureNodeFn configure;
			Registry::DrawInspectorFn drawInspector;
			Registry::ExecuteFn execute;
		};
		static const FlowNodeDef kFlowNodes[] = {
			{ "Flow.DoOnce", "Do Once", "Flow",
				"最初の入力だけOUTへ通し、以降の入力を止めます。",
				0, &ConfigureDoOnce, &DrawDoOnceInspector, &ExecuteDoOnce },
			{ "Flow.ResetAllDoOnce", "Reset All Do Once", "Flow",
				"このECSオブジェクトの全Do Onceを再実行可能にします。",
				5, &ConfigureResetAllDoOnce, &DrawResetAllDoOnceInspector, &ExecuteResetAllDoOnce },
			{ "Flow.WaitSeconds", "Wait Seconds", "Flow",
				"指定秒数待ってからOUTへ進みます。",
				10, &ConfigureWaitSeconds, &DrawWaitSecondsInspector, &ExecuteWaitSeconds },
			{ "Flow.Branch", "If / Branch", "Flow",
				"条件を判定し、True OUT / False OUTへ分岐します。",
				20, &ConfigureBranch, &DrawBranchInspector, &ExecuteBranch },
			{ "Flow.RequireEntityRunning", "If Entity Running", "Flow",
				"対象Entityが動作中の時だけOUTへ通します。停止中なら流れを止めます。",
				21, &ConfigureRequireEntityRunning, &DrawRequireEntityRunningInspector, &ExecuteRequireEntityRunning },
			{ "Flow.ForLoop", "For Loop", "Flow",
				"指定回数だけLoop OUTを実行してからCompleted OUTへ進みます。",
				25, &ConfigureForLoop, &DrawForLoopInspector, &ExecuteForLoop },
			{ "Flow.WhileLoop", "While Loop", "Flow",
				"条件がTrueの間Loop OUTを繰り返し、FalseでCompleted OUTへ進みます。",
				26, &ConfigureWhileLoop, &DrawWhileLoopInspector, &ExecuteWhileLoop },
			{ "Flow.Sequence2", "Sequence 2", "Flow",
				"A OUTの後にB OUTを順番に実行します。",
				27, &ConfigureSequence2, &DrawSequence2Inspector, &ExecuteSequence2 },
			{ "Flow.Sequence", "Sequence", "Flow",
				"複数のOUTを上から順番に実行します。",
				28, &ConfigureSequenceN, &DrawSequenceNInspector, &ExecuteSequenceN },
			{ "Flow.SwitchInt", "Switch Int", "Flow",
				"int変数の値でCase OUT / Default OUTへ分岐します。",
				29, &ConfigureSwitchInt, &DrawSwitchInspector, &ExecuteSwitch },
			{ "Flow.SwitchString", "Switch String", "Flow",
				"string変数またはSettingList2Dの選択Item.nameでCase OUT / Default OUTへ分岐します。",
				30, &ConfigureSwitchString, &DrawSwitchInspector, &ExecuteSwitch },
			{ "Flow.Stop", "Stop Flow", "Flow",
				"この位置で処理の流れを止めます。",
				31, &ConfigureStopFlow, &DrawStopFlowInspector, &ExecuteStopFlow },
			{ "Variable.SetBool", "Set Bool Variable", "Variable",
				"NodeGraph内のbool変数を設定します。",
				0, &ConfigureVariableBool, &DrawVariableBoolInspector, &ExecuteSetBoolVariable },
			{ "Variable.ToggleBool", "Toggle Bool Variable", "Variable",
				"NodeGraph内のbool変数を反転します。",
				1, &ConfigureToggleBoolVariable, &DrawToggleBoolVariableInspector, &ExecuteToggleBoolVariable },
			{ "Variable.SetInt", "Set Int Variable", "Variable",
				"NodeGraph内のint変数を設定します。",
				10, &ConfigureVariableInt, &DrawVariableIntInspector, &ExecuteSetIntVariable },
			{ "Variable.AddInt", "Add Int Variable", "Variable",
				"NodeGraph内のint変数へ加算します。",
				11, &ConfigureAddIntVariable, &DrawVariableIntInspector, &ExecuteAddIntVariable },
			{ "Variable.SetFloat", "Set Float Variable", "Variable",
				"NodeGraph内のfloat変数を設定します。",
				20, &ConfigureVariableFloat, &DrawVariableFloatInspector, &ExecuteSetFloatVariable },
			{ "Variable.AddFloat", "Add Float Variable", "Variable",
				"NodeGraph内のfloat変数へ加算します。",
				21, &ConfigureAddFloatVariable, &DrawVariableFloatInspector, &ExecuteAddFloatVariable },
			{ "Variable.SetString", "Set String Variable", "Variable",
				"NodeGraph内のstring変数を設定します。",
				30, &ConfigureVariableString, &DrawVariableStringInspector, &ExecuteSetStringVariable },
			{ "Graph.CallRegisteredEvent", "Call Registered Event", "Graph",
				"同じEntityまたは別Entityの Register / Receive Event 登録名を呼び出します。",
				40, &ConfigureCallRegisteredEvent, &DrawCallRegisteredEventInspector, &ExecuteCallRegisteredEvent },
			{ "Graph.CallRegisteredEventWhileStopped", "Call Event To Target While Stopped", "Graph",
				"停止中の対象Entityを先にAllow During Stopしてから、Register / Receive Event登録名を呼び出します。",
				41, &ConfigureCallRegisteredEventWhileStopped, &DrawCallRegisteredEventWhileStoppedInspector, &ExecuteCallRegisteredEventWhileStopped },
		};

		Registry& registry = Registry::Get();
		for (const FlowNodeDef& def : kFlowNodes)
		{
			registry.RegisterRaw(def.key, def.displayName, def.category, def.description, def.order, ownerId,
				def.configure, def.drawInspector, def.execute, nullptr, std::string_view{});
		}

		if (host.Log) host.Log("Registered NodeGraph Flow/Graph nodes.");
	}

	static bool ExecuteAction(ECS::World& world,
		ECS::Entity entity,
		Debug::NodeGraph::NodeGraphData& graph,
		Debug::NodeGraph::NodeGraphNode& node,
		float dt,
		int& nextOverrideId)
	{
		switch (node.kind)
		{
		case Debug::NodeGraph::NodeKind::PlaySound2D:
		case Debug::NodeGraph::NodeKind::PlaySound3D:
			if (ConsumeCooldown(node))
			{
				if (auto* emitter = world.Get<cmp_SoundEmitter>(entity))
				{
					if (node.soundCueName.empty())
					{
						Debug::Logger::Instance().Info("NodeGraph", "Sound Cue node failed: Cue is not selected.");
					}
					else
					{
						emitter->RequestPlay(node.soundCueName);
					}
				}
				else
				{
					Debug::Logger::Instance().Info("NodeGraph", "Sound Cue node failed: cmp_SoundEmitter is missing.");
				}
			}
			break;

		case Debug::NodeGraph::NodeKind::StopAllSounds:
			if (auto* emitter = world.Get<cmp_SoundEmitter>(entity))
			{
				emitter->RequestStopAll();
			}
			break;

		case Debug::NodeGraph::NodeKind::MoveTransform:
			if (auto* transform = world.Get<ECS::TransformComponent>(entity))
			{
				Math::Vector3 dir(node.moveX, node.moveY, node.moveZ);
				if (dir.LengthSquared() > 0.000001f)
				{
					dir.Normalize();
					transform->transform.position += dir * node.moveSpeed * dt;
					transform->transform.matrixMode = false;
					transform->transform.MarkDirty();
					transform->dirty = true;
				}
			}
			break;

		case Debug::NodeGraph::NodeKind::Log:
			if (node.outputToLog && ConsumeCooldown(node))
			{
				Debug::Logger::Instance().Info("NodeGraph", "%s", node.message.empty() ? "NodeGraph log" : node.message.c_str());
			}
			break;

		case Debug::NodeGraph::NodeKind::Function:
			if (!node.functionKey.empty() && ConsumeCooldown(node))
			{
				Debug::NodeGraph::FunctionContext context;
				context.world = &world;
				context.entity = entity;
				context.node = &node;
				context.graph = &graph;
				context.deltaTime = dt;
				context.continueExecution = true;
				Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().Execute(node.functionKey, context);
				nextOverrideId = context.nextOverrideId;
				if (!context.continueExecution) return false;
			}
			break;

		case Debug::NodeGraph::NodeKind::ProgramSignal:
			// Register / Receive Event は開始地点。接続先から実行するため、単体では何もしない。
			break;

		default:
			break;
		}

		return true;
	}

	// 1本の Flow 実行に共通の引数。depth は入れ子の Flow (Loop 本体・Sequence の枝) の深さ。
	struct FlowRun
	{
		ECS::World& world;
		ECS::Entity entity;
		Debug::NodeGraph::NodeGraphData& graph;
		float dt;
		int depth;
	};

	// 制御ノードを処理した結果の「次に進むノード」。kStopFlow ならこの Flow を止める。
	static constexpr int kStopFlow = -1000000;

	static void ExecuteChain(ECS::World& world, ECS::Entity entity, Debug::NodeGraph::NodeGraphData& graph,
		int startId, float dt, int stopBeforeId = -1, int depth = 0);

	static void ExecuteNestedFlow(const FlowRun& run, int startId, int stopBeforeId)
	{
		ExecuteChain(run.world, run.entity, run.graph, startId, run.dt, stopBeforeId, run.depth + 1);
	}

	// Loop を抜けた後は Completed 出力へ進む。本体の実行中に Loop ノード自体が消えていたら止める。
	static int FinishLoopNode(const FlowRun& run, int loopNodeId)
	{
		Debug::NodeGraph::NodeGraphNode* liveLoopNode = run.graph.FindNode(loopNodeId);
		if (!liveLoopNode) return kStopFlow;
		liveLoopNode->runtimeLoopIndex = -1;
		return liveLoopNode->falseNextId;
	}

	// 本体を回す前に Loop の番号を記録し、変数名が指定されていればその変数へも入れる。
	static void SetLoopIndex(Debug::NodeGraph::NodeGraphData& graph, Debug::NodeGraph::NodeGraphNode& loopNode, int index)
	{
		loopNode.runtimeLoopIndex = index;
		if (!loopNode.loopIndexVariableName.empty()) graph.GetOrAddVariable(loopNode.loopIndexVariableName).intValue = index;
	}

	// 本体 (nextId) を回数分実行する。本体の中でグラフが変わり得るので、毎回 Loop ノードを引き直す。
	static int RunForLoopNode(const FlowRun& run, int loopNodeId, const Debug::NodeGraph::NodeGraphNode& node)
	{
		const int bodyId = node.nextId;
		const int completedId = node.falseNextId;
		const int count = std::min(std::max(0, node.loopCount), std::clamp(node.loopMaxIterations, 1, 4096));
		if (bodyId >= 0)
		{
			for (int i = 0; i < count; ++i)
			{
				Debug::NodeGraph::NodeGraphNode* liveLoopNode = run.graph.FindNode(loopNodeId);
				if (!liveLoopNode) break;
				SetLoopIndex(run.graph, *liveLoopNode, i);
				ExecuteNestedFlow(run, bodyId, completedId);
			}
		}
		return FinishLoopNode(run, loopNodeId);
	}

	// 条件が真の間 (上限回数まで) 本体を実行する。
	static int RunWhileLoopNode(const FlowRun& run, int loopNodeId, const Debug::NodeGraph::NodeGraphNode& node)
	{
		const int bodyId = node.nextId;
		const int completedId = node.falseNextId;
		const int safeLimit = std::clamp(node.loopMaxIterations, 1, 4096);
		for (int iterations = 0; iterations < safeLimit; ++iterations)
		{
			Debug::NodeGraph::NodeGraphNode* liveLoopNode = run.graph.FindNode(loopNodeId);
			if (!liveLoopNode) break;

			Debug::NodeGraph::FunctionContext branchContext;
			branchContext.world = &run.world;
			branchContext.entity = run.entity;
			branchContext.node = liveLoopNode;
			branchContext.graph = &run.graph;
			branchContext.deltaTime = run.dt;
			if (!EvaluateBranchCondition(branchContext)) break;

			SetLoopIndex(run.graph, *liveLoopNode, iterations);
			if (bodyId >= 0) ExecuteNestedFlow(run, bodyId, completedId);
		}
		return FinishLoopNode(run, loopNodeId);
	}

	// Sequence は出力を順に実行し、最後の出力の先へ進む。各枝は次の枝の開始ノードの手前で止める。
	static int RunSequenceNode(const FlowRun& run, const Debug::NodeGraph::NodeGraphNode& node)
	{
		if (IsSequence2Node(node))
		{
			if (node.nextId >= 0) ExecuteNestedFlow(run, node.nextId, node.falseNextId);
			return node.falseNextId;
		}
		const int outputCount = std::clamp(node.flowOutputCount, 2, 8);
		for (int outputIndex = 0; outputIndex < outputCount - 1; ++outputIndex)
		{
			const int start = GetOutputId(node, outputIndex);
			if (start >= 0) ExecuteNestedFlow(run, start, GetOutputId(node, outputIndex + 1));
		}
		return GetOutputId(node, outputCount - 1);
	}

	// Motion.PlayCue の Finished OUT は非同期。モーションの長さだけ待ってから ExecuteExpiredAsyncNodes が続きを実行する。
	static void BeginMotionFinishWait(ECS::World& world, ECS::Entity entity, Debug::NodeGraph::NodeGraphNode& node)
	{
		if (node.runtimeMotionWaitActive) return;
		float waitSeconds = ResolveMotionFinishSeconds(world, entity, node);
		if (waitSeconds <= 0.0f)
		{
			// Asset/model binding can still be completing on the frame in which the
			// presentation graph requests the cue. Previously this left the node with
			// no async timer at all, so its Finished OUT (and therefore Resume/Unlock)
			// could never execute. waitSeconds is the graph-authored safety duration.
			waitSeconds = std::clamp(node.waitSeconds, 0.10f, 10.0f);
			Debug::Logger::Instance().Info(
				"NodeGraph",
				"Motion.PlayCue finish duration is not ready; using %.2fs safety wait for cue '%s'.",
				waitSeconds,
				node.motionCueName.empty() ? node.motionName.c_str() : node.motionCueName.c_str());
		}
		node.runtimeMotionWaitActive = true;
		node.runtimeMotionWaitRemaining = waitSeconds;
	}

	static void ExecuteChain(ECS::World& world, ECS::Entity entity, Debug::NodeGraph::NodeGraphData& graph,
		int startId, float dt, int stopBeforeId, int depth)
	{
		if (depth > 8)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Flow aborted: nested flow depth is too deep.");
			return;
		}

		const FlowRun run{ world, entity, graph, dt, depth };
		int currentId = startId;
		for (int guard = 0; guard < 128 && currentId >= 0; ++guard)
		{
			if (currentId == stopBeforeId) break;
			auto* node = graph.FindNode(currentId);
			if (!node || !node->enabled) break;

			// KeyInput / Register / Receive Event は「開始ノード」専用。
			// 途中に置くと、Hover In から MouseExit や RightClick へ素通りしてしまうため、ここで止める。
			if (IsEventStartNode(*node)) break;

			if (IsWaitNode(*node))
			{
				if (!node->runtimeWaitActive)
				{
					node->runtimeWaitActive = true;
					node->runtimeWaitRemaining = std::max(0.0f, node->waitSeconds);
				}
				if (node->runtimeWaitRemaining > 0.0f) break;
				node->runtimeWaitActive = false;
				currentId = node->nextId;
				continue;
			}

			// Loop / Sequence は入れ子の Flow を実行してから、次に進むノードを返す。
			const bool forLoop = IsForLoopNode(*node);
			const bool whileLoop = !forLoop && IsWhileLoopNode(*node);
			if (forLoop || whileLoop || IsSequenceNode(*node) || IsSequence2Node(*node))
			{
				const int nextId = forLoop ? RunForLoopNode(run, currentId, *node)
					: (whileLoop ? RunWhileLoopNode(run, currentId, *node) : RunSequenceNode(run, *node));
				if (nextId == kStopFlow) break;
				currentId = nextId;
				continue;
			}

			int nextOverrideId = kNoNextOverride;
			if (!ExecuteAction(world, entity, graph, *node, dt, nextOverrideId)) break;

			if (IsMotionPlayNode(*node) && node->motionOutputTiming == 2)
			{
				// Finished OUT is asynchronous. Even if the model asset was not ready on the
				// request frame, the safety wait guarantees that the graph cannot remain
				// permanently locked.
				BeginMotionFinishWait(world, entity, *node);
				break;
			}

			currentId = nextOverrideId != kNoNextOverride ? nextOverrideId : node->nextId;
		}
	}

	static void ExecuteExpiredAsyncNodes(ECS::World& world,
		ECS::Entity entity,
		Debug::NodeGraph::NodeGraphData& graph,
		float dt)
	{
		std::vector<int> nextStarts;
		nextStarts.reserve(8);

		for (auto& node : graph.nodes)
		{
			if (!node.enabled) continue;

			if (node.runtimeWaitActive && node.runtimeWaitRemaining <= 0.0f)
			{
				node.runtimeWaitActive = false;
				if (node.nextId >= 0) nextStarts.push_back(node.nextId);
			}

			if (node.runtimeMotionWaitActive && node.runtimeMotionWaitRemaining <= 0.0f)
			{
				node.runtimeMotionWaitActive = false;
				if (node.nextId >= 0) nextStarts.push_back(node.nextId);
			}
		}

		for (int startId : nextStarts)
		{
			ExecuteChain(world, entity, graph, startId, dt);
		}
	}

	static ECS::Entity ResolveReloadContinuationEntity(
		ECS::World& world,
		const PendingSceneReloadContinuation& continuation)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return {};

		auto isCandidate = [&](ECS::Entity entity, bool requireReloadLink)
		{
			if (!entity.IsValid() || !world.IsAlive(entity)) return false;
			auto* component = world.Get<cmp_NodeGraph>(entity);
			if (!component || !component->graph.FindNode(continuation.nextNodeId)) return false;

			if (!requireReloadLink) return true;
			const auto* sourceNode = component->graph.FindNode(continuation.sourceNodeId);
			const bool isReloadFunction = sourceNode
				&& sourceNode->kind == Debug::NodeGraph::NodeKind::Function
				&& (sourceNode->functionKey == "Scene.ReloadCurrentStage"
					|| sourceNode->functionKey == "SceneStage.ReloadCurrentStageAsRetry");
			return isReloadFunction && sourceNode->nextId == continuation.nextNodeId;
		};

		auto& objects = scene->GetECSGameObjects();
		if (continuation.sourceObjectIndex < objects.size())
		{
			auto& object = objects[continuation.sourceObjectIndex];
			if (object.IsAlive()
				&& (continuation.sourceEntityName.empty() || object.GetName() == continuation.sourceEntityName)
				&& isCandidate(object.Handle(), true))
			{
				return object.Handle();
			}
		}

		if (!continuation.sourceEntityName.empty())
		{
			for (auto& object : objects)
			{
				if (!object.IsAlive() || object.GetName() != continuation.sourceEntityName) continue;
				if (isCandidate(object.Handle(), true)) return object.Handle();
			}
			for (auto& object : objects)
			{
				if (!object.IsAlive() || object.GetName() != continuation.sourceEntityName) continue;
				if (isCandidate(object.Handle(), false)) return object.Handle();
			}
		}

		// Entity名変更や重複名があっても、ReloadノードIDとOUT接続が一致するGraphを最後の候補にする。
		for (auto& object : objects)
		{
			if (!object.IsAlive()) continue;
			if (isCandidate(object.Handle(), true)) return object.Handle();
		}

		return {};
	}

	static void ResumePendingSceneReloadContinuations(ECS::World& world, float dt)
	{
		auto& pending = PendingSceneReloadContinuations();
		if (pending.empty()) return;

		SceneManager& manager = SceneManager::Instance();
		BaseScene* scene = manager.GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return;

		const uint64_t currentSerial = manager.GetSceneChangeSerial();
		const SceneId currentSceneId = manager.GetCurrentSceneId();
		const std::string currentJsonPath = ResolveCurrentSceneJsonPathForContinuation(manager);

		struct ReadyContinuation
		{
			ECS::Entity entity{};
			int nextNodeId = -1;
		};
		std::vector<ReadyContinuation> ready;

		for (auto it = pending.begin(); it != pending.end();)
		{
			if (currentSerial == it->sourceSceneSerial)
			{
				++it;
				continue;
			}

			if (currentSceneId != it->targetSceneId || currentJsonPath != it->targetSceneJsonPath)
			{
				Debug::Logger::Instance().Info(
					"NodeGraph",
					"Reload OUT continuation cancelled: another Scene/JSON became current before resume.");
				it = pending.erase(it);
				continue;
			}

			const ECS::Entity targetEntity = ResolveReloadContinuationEntity(world, *it);
			if (!targetEntity.IsValid())
			{
				++it->resolveAttempts;
				if (it->resolveAttempts >= 8)
				{
					Debug::Logger::Instance().Info(
						"NodeGraph",
						"Reload OUT continuation failed: reloaded NodeGraph owner or next node was not found. Entity='%s' sourceNode=%d nextNode=%d",
						it->sourceEntityName.c_str(),
						it->sourceNodeId,
						it->nextNodeId);
					it = pending.erase(it);
				}
				else
				{
					++it;
				}
				continue;
			}

			ready.push_back({ targetEntity, it->nextNodeId });
			Debug::Logger::Instance().Info(
				"NodeGraph",
				"Reload OUT continuation resumed: Entity='%s' nextNode=%d",
				it->sourceEntityName.c_str(),
				it->nextNodeId);
			it = pending.erase(it);
		}

		// pendingの走査後に実行する。継続先が再びReloadを呼んでもvector走査を壊さない。
		for (const auto& continuation : ready)
		{
			auto* component = world.Get<cmp_NodeGraph>(continuation.entity);
			if (!component || !component->graph.enabled) continue;
			ExecuteChain(world, continuation.entity, component->graph, continuation.nextNodeId, dt);
		}
	}

	// 止まっている間でも動かしてよいノード（その場の音・演出を出すだけで、ゲームの状態を変えない）。
	static bool IsPresentationOnlyNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.functionKey == "Audio.PlayCue" || node.functionKey == "Effect.PlayBuiltIn";
	}

	// signalKey の受信ノードがあり、その先が全部「音・演出だけのノード」か。
	// 止まっている Entity でも、こういうイベントはその場で鳴らす（コードが直接鳴らしていた頃と同じタイミングにする）。
	static bool IsPresentationOnlySignal(const Debug::NodeGraph::NodeGraphData& graph, std::string_view signalKey)
	{
		bool hasReceiver = false;
		for (const auto& receiver : graph.nodes)
		{
			if (!receiver.enabled || receiver.kind != Debug::NodeGraph::NodeKind::ProgramSignal) continue;
			if (receiver.signalKey != signalKey) continue;
			hasReceiver = true;
			std::vector<int> stack{ receiver.nextId };
			std::vector<int> visited;
			while (!stack.empty())
			{
				const int id = stack.back();
				stack.pop_back();
				if (id < 0 || std::find(visited.begin(), visited.end(), id) != visited.end()) continue;
				visited.push_back(id);
				const Debug::NodeGraph::NodeGraphNode* node = graph.FindNode(id);
				if (!node) continue;
				if (!node->enabled) return false;
				if (node->kind != Debug::NodeGraph::NodeKind::Function || !IsPresentationOnlyNode(*node)) return false;
				stack.push_back(node->nextId);
			}
		}
		return hasReceiver;
	}

	static void ExecuteProgramSignal(ECS::World& world,
		ECS::Entity entity,
		Debug::NodeGraph::NodeGraphData& graph,
		std::string_view signalKey,
		float dt)
	{
		if (signalKey.empty()) return;

		for (auto& node : graph.nodes)
		{
			if (!node.enabled) continue;
			if (node.kind != Debug::NodeGraph::NodeKind::ProgramSignal) continue;
			if (node.signalKey != signalKey) continue;
			ExecuteChain(world, entity, graph, node.nextId, dt);
		}
	}
}

void QueueNodeGraphCurrentSceneReloadContinuation(
	ECS::World& world,
	ECS::Entity sourceEntity,
	int sourceNodeId,
	int nextNodeId)
{
	if (nextNodeId < 0) return;

	SceneManager& manager = SceneManager::Instance();
	BaseScene* scene = manager.GetCurrentScene();
	if (!scene || &scene->GetECS() != &world || !sourceEntity.IsValid() || !world.IsAlive(sourceEntity))
	{
		Debug::Logger::Instance().Info(
			"NodeGraph",
			"Reload OUT continuation was not queued: source Scene/Entity is unavailable.");
		return;
	}

	HRGen_sys_NodeGraphExecutor::PendingSceneReloadContinuation continuation{};
	continuation.sourceSceneSerial = manager.GetSceneChangeSerial();
	continuation.targetSceneId = manager.GetCurrentSceneId();
	continuation.targetSceneJsonPath = HRGen_sys_NodeGraphExecutor::ResolveCurrentSceneJsonPathForContinuation(manager);
	continuation.sourceNodeId = sourceNodeId;
	continuation.nextNodeId = nextNodeId;

	auto& objects = scene->GetECSGameObjects();
	for (size_t index = 0; index < objects.size(); ++index)
	{
		auto& object = objects[index];
		if (!object.IsAlive() || object.Handle() != sourceEntity) continue;
		continuation.sourceObjectIndex = index;
		continuation.sourceEntityName = object.GetName();
		break;
	}

	auto& pending = HRGen_sys_NodeGraphExecutor::PendingSceneReloadContinuations();
	// 1回のScene切替で有効な継続元は1系統。新しいReload要求を優先し、古い予約は残さない。
	pending.clear();
	pending.push_back(std::move(continuation));

	const auto& queued = pending.back();
	Debug::Logger::Instance().Info(
		"NodeGraph",
		"Reload OUT continuation queued: Entity='%s' sourceNode=%d nextNode=%d",
		queued.sourceEntityName.c_str(),
		queued.sourceNodeId,
		queued.nextNodeId);
}

void ECS::sys_NodeGraphExecutor::Update(ECS::World& world, float dt)
{
	// Scene JSON復元やECS Object初期化のUpdateSystems(0)では、
	// Register / Receive Event・キー入力・非同期ノードを実行しない。
	// 初期化中にRun Onlyが動くと、後続PostUpdateのCollider再生成まで停止してしまう。
	if (world.IsInitializationPass())
	{
		return;
	}

	// ゲーム固有ノードのランタイム更新（Game側が NodeGraphExtensionHooks に登録）。
	NodeGraphExtensionHooks::RunRuntimeUpdates(world, dt);
	SceneNodes::SceneChangeNodes::UpdateTransitionFadeInReadyNodeWaitRuntime(world);
	SceneNodes::CameraControlNodes::UpdateCameraBlendNodeWaitRuntime(world);
	SceneNodes::PointFogNodes::UpdatePointFogTransitionNodeWaitRuntime(world);

	// Reloadノードの通常OUTは旧Worldでは実行せず、Scene再生成後の新Graphから先に再開する。
	// FirstStart/RetryStart Signalより前なので、復帰処理を開始演出より前に完了できる。
	HRGen_sys_NodeGraphExecutor::ResumePendingSceneReloadContinuations(world, dt);
	SceneNodes::RuntimeFlushNodes::EmitPendingSceneStartSignalsIfNeeded(world);

	world.View<cmp_NodeGraph>([&](ECS::Entity entity, cmp_NodeGraph& component)
		{
			auto& graph = component.graph;
			if (!graph.enabled) return;

			graph.UpdateRuntime(dt);
			HRGen_sys_NodeGraphExecutor::ExecuteExpiredAsyncNodes(world, entity, graph, dt);

			const auto pendingSignals = Debug::NodeGraph::NodeGraphSignalRegistry::Instance().Consume(world, entity);
			for (const auto& signalKey : pendingSignals)
			{
				HRGen_sys_NodeGraphExecutor::ExecuteProgramSignal(world, entity, graph, signalKey, dt);
			}

			for (auto& node : graph.nodes)
			{
				if (!node.enabled) continue;
				if (node.kind != Debug::NodeGraph::NodeKind::KeyInput) continue;
				if (!HRGen_sys_NodeGraphExecutor::IsKeyNodeTriggered(node)) continue;

				HRGen_sys_NodeGraphExecutor::ExecuteChain(world, entity, graph, node.nextId, dt);
			}
		});

	// 止まっている Entity（Run Only・Stop など）に届いたイベントのうち、音・演出だけのものはその場で実行する。
	// それ以外のイベントは今までどおり、Entity が動き出すまで持ち越す。
	world.ViewAll<cmp_NodeGraph>([&](ECS::Entity entity, cmp_NodeGraph& component)
		{
			auto& graph = component.graph;
			if (!graph.enabled) return;
			if (world.ShouldRunEntity(entity, ECS::SystemPhase::Update)) return; // 上で実行済み
			auto& registry = Debug::NodeGraph::NodeGraphSignalRegistry::Instance();
			const auto pendingSignals = registry.Consume(world, entity);
			for (const auto& signalKey : pendingSignals)
			{
				if (HRGen_sys_NodeGraphExecutor::IsPresentationOnlySignal(graph, signalKey))
					HRGen_sys_NodeGraphExecutor::ExecuteProgramSignal(world, entity, graph, signalKey, dt);
				else
					Debug::NodeGraph::EmitProgramSignal(world, entity, std::string_view(signalKey), __FILE__, __LINE__);
			}
		});

	// NodeGraphの走査中にEntity/Componentを増やすと、cmp_NodeGraphのdense/vector再確保で
	// range-for中の参照が壊れることがある。個別セーブロードは走査後にまとめて実行する。
	SceneNodes::RuntimeFlushNodes::FlushPendingECSObjectLoads(world);
}

void Register_sys_NodeGraphExecutor(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_NodeGraphExecutor, 30000, &HRGen_sys_NodeGraphExecutor::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_NodeGraphExecutor, &HRGen_sys_NodeGraphExecutor::Cmd_Rebuild);
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_sys_NodeGraphExecutor::RegisterFlowFunctions(ownerId, host);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_NodeGraphExecutor::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_NodeGraphExecutor::kTypeKey);
		host.Log(message.c_str());
	}
}
