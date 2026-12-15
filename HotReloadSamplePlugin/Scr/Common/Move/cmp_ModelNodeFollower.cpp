#include "Pch.h"
#include "Scr/Common/Move/cmp_ModelNodeFollower.h"
#include "Scr/Common/Move/sys_ModelNodeFollower.h"

#include <imgui_stdlib.h>

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace
{
	float SafeFloat(const Json& value, float fallback)
	{
		if (!value.is_number()) return fallback;
		const float result = value.get<float>();
		return std::isfinite(result) ? result : fallback;
	}

	void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		out.x = SafeFloat(json[key][0], out.x);
		out.y = SafeFloat(json[key][1], out.y);
		out.z = SafeFloat(json[key][2], out.z);
	}

	std::shared_ptr<ModelData> ResolveParentModelData(
		ECS::World& world,
		ECS::Entity entity,
		ECS::Entity* outParent = nullptr,
		ECS::cmp_ModelRenderer** outRenderer = nullptr)
	{
		auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform || !transform->hasParent || !transform->parent.IsValid() || transform->parent == entity)
		{
			return {};
		}
		if (!world.IsAlive(transform->parent)) return {};

		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(transform->parent);
		if (!renderer) return {};

		if (outParent) *outParent = transform->parent;
		if (outRenderer) *outRenderer = renderer;

		const std::shared_ptr<ModelWork> work = renderer->GetModelWorkShared();
		return work ? work->GetData() : renderer->GetModelDataShared();
	}

	int FindModelNodeIndex(const ModelData& data, const std::string& nodeName)
	{
		if (nodeName.empty()) return -1;
		const auto& nodes = data.GetNodes();
		for (size_t i = 0; i < nodes.size(); ++i)
		{
			if (nodes[i].name == nodeName) return static_cast<int>(i);
		}
		return -1;
	}

	bool DrawModelNodeCombo(
		const char* label,
		const ModelData& data,
		std::string& nodeName)
	{
		const auto& nodes = data.GetNodes();
		int selected = FindModelNodeIndex(data, nodeName);
		std::string preview = selected >= 0
			? nodes[static_cast<size_t>(selected)].name
			: (nodeName.empty() ? std::string("未選択") : nodeName + "  [未検出]");

		bool changed = false;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			for (size_t i = 0; i < nodes.size(); ++i)
			{
				const auto& modelNode = nodes[i];
				if (modelNode.name.empty()) continue;

				const bool isSelected = static_cast<int>(i) == selected;
				const std::string itemLabel = modelNode.name + "##ModelNodeFollower" + std::to_string(i);
				if (ImGui::Selectable(itemLabel.c_str(), isSelected))
				{
					nodeName = modelNode.name;
					selected = static_cast<int>(i);
					changed = true;
				}
				if (isSelected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		return changed;
	}

	float ResolveEditorAdjustSpeed(float baseSpeed)
	{
		const ImGuiIO& io = ImGui::GetIO();
		if (io.KeyShift && !io.KeyCtrl) return baseSpeed * 10.0f;
		if (io.KeyCtrl && !io.KeyShift) return baseSpeed * 0.1f;
		return baseSpeed;
	}

	bool DrawFollowAxisEditor(ECS::cmp_ModelNodeFollower& follower)
	{
		bool changed = false;
		changed |= ImGui::Checkbox("位置###Position", &follower.followPosition);
		ImGui::SameLine();
		changed |= ImGui::Checkbox("回転###Rotation", &follower.followRotation);
		ImGui::SameLine();
		changed |= ImGui::Checkbox("拡大率###Scale", &follower.followScale);

		ImGui::TextDisabled("Effect用途の既定値はPositionのみです。Model nodeのRotation/Scaleが必要なEntityだけONにしてください。");
		ImGui::TextDisabled("Ctrl: x0.1 微調整 / Shift: x10 粗調整 / Ctrl+クリック: 数値入力");

		changed |= ImGui::DragFloat3("位置オフセット###Position Offset", &follower.positionOffset.x,
			ResolveEditorAdjustSpeed(0.01f), 0.0f, 0.0f, "%.5f");
		changed |= ImGui::DragFloat3("回転オフセット (度)###Rotation Offset (deg)", &follower.rotationOffsetDegrees.x,
			ResolveEditorAdjustSpeed(0.1f), 0.0f, 0.0f, "%.3f");
		changed |= ImGui::DragFloat3("拡大率オフセット###Scale Offset", &follower.scaleOffset.x,
			ResolveEditorAdjustSpeed(0.01f), 0.0f, 0.0f, "%.5f");
		return changed;
	}
}

void ECS::cmp_ModelNodeFollower::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["modelNodeName"] = modelNodeName;
	json["followPosition"] = followPosition;
	json["followRotation"] = followRotation;
	json["followScale"] = followScale;
	json["positionOffset"] = Json::array({ positionOffset.x, positionOffset.y, positionOffset.z });
	json["rotationOffsetDegrees"] = Json::array({ rotationOffsetDegrees.x, rotationOffsetDegrees.y, rotationOffsetDegrees.z });
	json["scaleOffset"] = Json::array({ scaleOffset.x, scaleOffset.y, scaleOffset.z });
}

void ECS::cmp_ModelNodeFollower::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	modelNodeName = json.value("modelNodeName", modelNodeName);
	followPosition = json.value("followPosition", followPosition);
	followRotation = json.value("followRotation", followRotation);
	followScale = json.value("followScale", followScale);
	LoadVec3(json, "positionOffset", positionOffset);
	LoadVec3(json, "rotationOffsetDegrees", rotationOffsetDegrees);
	LoadVec3(json, "scaleOffset", scaleOffset);

	requestSnap = false;
	runtimeStatus = "Waiting for parent model node";
	InvalidateRuntimeCache();
}

void ECS::cmp_ModelNodeFollower::ExposeToEditor()
{
	if (ImGui::Checkbox("有効###Enabled", &enabled))
	{
		if (enabled) requestSnap = true;
	}

	if (ImGui::InputText("モデルノード名前###Model Node Name", &modelNodeName))
	{
		InvalidateRuntimeCache();
		requestSnap = true;
	}

	DrawFollowAxisEditor(*this);

	if (ImGui::Button("今すぐスナップ###Snap Now")) requestSnap = true;
	ImGui::SeparatorText("実行時の状態");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("親Entityのcmp_ModelRendererにある指定Model nodeを参照します。");
}

void ECS::cmp_ModelNodeFollower::ExposeToEditorWithContext(World& world, Entity entity)
{
	bool changed = false;
	if (ImGui::Checkbox("有効###Enabled", &enabled))
	{
		if (enabled) requestSnap = true;
		changed = true;
	}

	Entity parent{};
	const std::shared_ptr<ModelData> data = ResolveParentModelData(world, entity, &parent);

	if (parent.IsValid())
	{
		ImGui::Text("入力元 Parent Entity: (%u, %u)", parent.index, parent.generation);
	}

	if (data && !data->GetNodes().empty())
	{
		if (DrawModelNodeCombo("Model Node", *data, modelNodeName))
		{
			InvalidateRuntimeCache();
			requestSnap = true;
			changed = true;
		}
	}
	else
	{
		ImGui::TextDisabled("親Entityに読み込み済みcmp_ModelRenderer / Model nodeがありません。");
	}

	if (ImGui::InputText("ノード名###Node Name", &modelNodeName))
	{
		InvalidateRuntimeCache();
		requestSnap = true;
		changed = true;
	}

	if (DrawFollowAxisEditor(*this))
	{
		requestSnap = true;
		changed = true;
	}

	if (ImGui::Button("今すぐスナップ###Snap Now"))
	{
		requestSnap = true;
		changed = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Offsetをリセット###Reset Offset"))
	{
		positionOffset = { 0.0f, 0.0f, 0.0f };
		rotationOffsetDegrees = { 0.0f, 0.0f, 0.0f };
		scaleOffset = { 1.0f, 1.0f, 1.0f };
		requestSnap = true;
		changed = true;
	}

	// F3停止中はPostUpdateが動かないため、Inspector変更をその場でworldへ反映する。
	if (changed)
	{
		ECS::sys_ModelNodeFollower::ApplyEntityNow(world, entity);
	}

	ImGui::SeparatorText("実行時の状態");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextWrapped("このEntity自身のTransformを、親Entityのモデルノード位置へ追従させます。EffectEmitterには依存しません。");
}

namespace HRGen_cmp_ModelNodeFollower
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ModelNodeFollower);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = -75;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Transform;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<ECS::cmp_ModelNodeFollower>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}
		if (!world.Has<ECS::cmp_ModelNodeFollower>(entity))
		{
			world.Emplace<ECS::cmp_ModelNodeFollower>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<ECS::cmp_ModelNodeFollower>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<ECS::cmp_ModelNodeFollower>(entity))
		{
			component->ExposeToEditorWithContext(world, entity);
		}
	}
}

namespace HRGen_cmp_ModelNodeFollowerNodeGraph
{
	enum class Action : int
	{
		Enable = 0,
		Disable = 1,
		Toggle = 2,
		SetNodeAndEnable = 3,
		SnapNow = 4,
	};

	static ECS::cmp_ModelNodeFollower* FindFollower(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_ModelNodeFollower>(context.entity);
	}

	static void ConfigureSettings(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Model Node Follow Settings";
		node.ClearParams();
		node.SetParam("action", static_cast<int>(Action::Enable));
		node.SetParam("modelNodeName", std::string{});
		node.cooldownSeconds = 0.0f;
	}

	static void DrawSettingsInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		int action = std::clamp(node.GetParam<int>("action", 0), 0, 4);
		const char* actions[] =
		{
			"有効化",
			"無効化",
			"切り替え",
			"ノード指定＋有効化",
			"今すぐ反映"
		};
		if (ImGui::Combo("操作###Action", &action, actions, IM_ARRAYSIZE(actions)))
		{
			node.SetParam("action", action);
		}

		std::string nodeName = node.GetParam<std::string>("modelNodeName", std::string{});
		const bool editsNode = action == static_cast<int>(Action::SetNodeAndEnable);
		if (editsNode)
		{
			if (context.world && context.entity.IsValid())
			{
				const std::shared_ptr<ModelData> data = ResolveParentModelData(*context.world, context.entity);
				if (data && !data->GetNodes().empty())
				{
					if (DrawModelNodeCombo("Model Node", *data, nodeName))
					{
						node.SetParam("modelNodeName", nodeName);
					}
				}
				else
				{
					ImGui::TextDisabled("親EntityのModel node一覧を取得できません。");
				}
			}

			if (ImGui::InputText("ノード名###Node Name", &nodeName))
			{
				node.SetParam("modelNodeName", nodeName);
			}
		}

		ImGui::DragFloat("ノードクールダウン###Node Cooldown", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f sec");

		if (auto* follower = FindFollower(context))
		{
			ImGui::SeparatorText("cmp_ModelNodeFollower");
			ImGui::Text("有効: %s", follower->enabled ? "On" : "Off");
			ImGui::Text("現在 Node: %s", follower->modelNodeName.empty() ? "(none)" : follower->modelNodeName.c_str());
			ImGui::TextWrapped("状態: %s", follower->runtimeStatus.c_str());
		}
		else
		{
			ImGui::TextDisabled("このEntityにはcmp_ModelNodeFollowerがありません。");
		}

		ImGui::TextWrapped("同じEntityのcmp_ModelNodeFollowerを制御します。追従先はTransformの親Entityが持つcmp_ModelRendererです。");
	}

	static void ExecuteSettings(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* follower = FindFollower(context);
		if (!follower)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Model Node Follow Settings failed: cmp_ModelNodeFollower is missing.");
			return;
		}

		const Action action = static_cast<Action>(std::clamp(context.node->GetParam<int>("action", 0), 0, 4));
		switch (action)
		{
		case Action::Enable:
			follower->enabled = true;
			follower->requestSnap = true;
			break;
		case Action::Disable:
			follower->enabled = false;
			follower->requestSnap = false;
			break;
		case Action::Toggle:
			follower->enabled = !follower->enabled;
			if (follower->enabled) follower->requestSnap = true;
			break;
		case Action::SetNodeAndEnable:
		{
			const std::string nodeName = context.node->GetParam<std::string>("modelNodeName", std::string{});
			if (nodeName.empty())
			{
				Debug::Logger::Instance().Info("NodeGraph", "Model Node Follow Settings failed: Model node is not selected.");
				return;
			}
			follower->modelNodeName = nodeName;
			follower->InvalidateRuntimeCache();
			follower->enabled = true;
			follower->requestSnap = true;
			break;
		}
		case Action::SnapNow:
			follower->requestSnap = true;
			break;
		default:
			break;
		}
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw(
			"Transform.ModelNodeFollowSettings",
			"Model Node Follow Settings",
			"Transform",
			"cmp_ModelNodeFollowerを有効/無効化し、親EntityのModel node追従先変更や1回スナップを行います。",
			45,
			ownerId,
			&ConfigureSettings,
			&DrawSettingsInspector,
			&ExecuteSettings,
			nullptr,
			HRGen_cmp_ModelNodeFollower::kTypeKey);

		if (host.Log)
		{
			host.Log("Registered cmp_ModelNodeFollower NodeGraph node.");
		}
	}
}

void Register_cmp_ModelNodeFollower(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_ModelNodeFollower,
		HRGen_cmp_ModelNodeFollower::kCategory,
		HRGen_cmp_ModelNodeFollower::kOrder,
		&HRGen_cmp_ModelNodeFollower::Has,
		&HRGen_cmp_ModelNodeFollower::Add,
		&HRGen_cmp_ModelNodeFollower::Remove,
		&HRGen_cmp_ModelNodeFollower::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_ModelNodeFollower, HRGen_cmp_ModelNodeFollower::kOrder, ownerId);
	HRGen_cmp_ModelNodeFollowerNodeGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ModelNodeFollower::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ModelNodeFollower::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
