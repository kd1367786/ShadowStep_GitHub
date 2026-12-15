#include "Pch.h"

#include "Scr/Common/Move/cmp_FaceCamera.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace HRGen_fn_FaceCameraSettings
{
	static constexpr const char* kTypeKey = "fn_FaceCameraSettings";
	static constexpr const char* kFaceCameraComponent = "cmp_FaceCamera";

	static ECS::cmp_FaceCamera* FindFaceCamera(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_FaceCamera>(context.entity);
	}

	static void ConfigureFaceCameraSettings(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Face Camera Settings";
		node.cooldownSeconds = 0.0f;
		if (!node.params.is_object()) node.params = Json::object();
		if (!node.params.contains("enabledMode")) node.params["enabledMode"] = 1;     // 0=Keep,1=Enable,2=Disable,3=Toggle
		if (!node.params.contains("axisMode")) node.params["axisMode"] = 1;           // 0=Keep,1=YawOnly,2=XYZ,3=Custom
		if (!node.params.contains("affectX")) node.params["affectX"] = false;
		if (!node.params.contains("affectY")) node.params["affectY"] = true;
		if (!node.params.contains("affectZ")) node.params["affectZ"] = false;
		if (!node.params.contains("setForwardAxis")) node.params["setForwardAxis"] = false;
		if (!node.params.contains("forwardAxis")) node.params["forwardAxis"] = 0;
	}

	static void DrawFaceCameraSettings(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("1つのSettingsノードでcmp_FaceCameraの有効化、回転対象軸、モデル正面軸をまとめて変更します。");

		if (context.node)
		{
			Debug::NodeGraph::NodeGraphNode& node = *context.node;
			if (!node.params.is_object()) node.params = Json::object();

			int enabledMode = node.GetParam<int>("enabledMode", 1);
			enabledMode = std::clamp(enabledMode, 0, 3);
			const char* enabledItems[] = { "変更しない", "有効化", "無効化", "切り替え" };
			if (ImGui::Combo("有効操作###Enabled Action", &enabledMode, enabledItems, IM_ARRAYSIZE(enabledItems)))
			{
				node.SetParam("enabledMode", enabledMode);
			}

			int axisMode = node.GetParam<int>("axisMode", 1);
			axisMode = std::clamp(axisMode, 0, 3);
			const char* axisItems[] = { "変更しない", "ヨー角のみ（Y）", "XYZ", "カスタム" };
			if (ImGui::Combo("Affect 回転###Affect Rotation", &axisMode, axisItems, IM_ARRAYSIZE(axisItems)))
			{
				node.SetParam("axisMode", axisMode);
			}

			if (axisMode == 3)
			{
				bool affectX = node.GetParam<bool>("affectX", false);
				bool affectY = node.GetParam<bool>("affectY", true);
				bool affectZ = node.GetParam<bool>("affectZ", false);
				if (ImGui::Checkbox("X軸に反映###Affect X", &affectX)) node.SetParam("affectX", affectX);
				ImGui::SameLine();
				if (ImGui::Checkbox("Y軸に反映###Affect Y", &affectY)) node.SetParam("affectY", affectY);
				ImGui::SameLine();
				if (ImGui::Checkbox("Z軸に反映###Affect Z", &affectZ)) node.SetParam("affectZ", affectZ);
			}

			bool setForwardAxis = node.GetParam<bool>("setForwardAxis", false);
			if (ImGui::Checkbox("設定モデル前方軸###Set Model Forward Axis", &setForwardAxis))
			{
				node.SetParam("setForwardAxis", setForwardAxis);
			}
			if (setForwardAxis)
			{
				int forwardAxis = node.GetParam<int>("forwardAxis", 0);
				forwardAxis = std::clamp(forwardAxis, 0, 3);
				const char* forwardItems[] = { "+Z", "-Z", "+X", "-X" };
				if (ImGui::Combo("モデル前方軸###Model Forward Axis", &forwardAxis, forwardItems, IM_ARRAYSIZE(forwardItems)))
				{
					node.SetParam("forwardAxis", forwardAxis);
				}
			}

			ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		}

		ECS::cmp_FaceCamera* face = FindFaceCamera(context);
		if (!face)
		{
			ImGui::SeparatorText("cmp_FaceCamera");
			ImGui::TextWrapped("このECSオブジェクトにはcmp_FaceCameraがありません。Inspectorで追加してから使ってください。");
			return;
		}

		ImGui::SeparatorText("現在 cmp_FaceCamera");
		ImGui::Text("有効: %s", face->enabled ? "On" : "Off");
		ImGui::Text("X/Y/Zへの影響: %s / %s / %s", face->affectRotationX ? "On" : "Off", face->affectRotationY ? "On" : "Off", face->affectRotationZ ? "On" : "Off");
		ImGui::Text("前方軸: %d / 最小距離: %.3f", face->forwardAxis, face->minDistance);
	}

	static void ExecuteFaceCameraSettings(Debug::NodeGraph::FunctionContext& context)
	{
		auto* face = FindFaceCamera(context);
		if (!face)
		{
			Debug::Logger::Instance().Info("NodeGraph", "FaceCamera.Settings failed: cmp_FaceCamera is missing.");
			return;
		}

		const Debug::NodeGraph::NodeGraphNode* node = context.node;
		const int enabledMode = node ? std::clamp(node->GetParam<int>("enabledMode", 1), 0, 3) : 1;
		switch (enabledMode)
		{
		case 1: face->enabled = true; break;
		case 2: face->enabled = false; break;
		case 3: face->enabled = !face->enabled; break;
		case 0:
		default: break;
		}

		const int axisMode = node ? std::clamp(node->GetParam<int>("axisMode", 1), 0, 3) : 1;
		switch (axisMode)
		{
		case 1:
			face->SetYawOnlyMode();
			break;
		case 2:
			face->SetXYZMode();
			break;
		case 3:
			face->yawOnly = false;
			face->affectRotationX = node ? node->GetParam<bool>("affectX", false) : face->affectRotationX;
			face->affectRotationY = node ? node->GetParam<bool>("affectY", true) : face->affectRotationY;
			face->affectRotationZ = node ? node->GetParam<bool>("affectZ", false) : face->affectRotationZ;
			face->SyncLegacyYawOnly();
			break;
		case 0:
		default:
			break;
		}

		if (node && node->GetParam<bool>("setForwardAxis", false))
		{
			face->forwardAxis = std::clamp(node->GetParam<int>("forwardAxis", face->forwardAxis), 0, 3);
		}
	}

	static void RegisterFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"FaceCamera.Settings",
			"Face Camera Settings",
			"Transform",
			"cmp_FaceCameraの有効化、Y軸だけ/XYZ/カスタム軸、モデル正面軸を1つのSettingsノードでまとめて設定します。",
			40,
			ownerId,
			&ConfigureFaceCameraSettings,
			&DrawFaceCameraSettings,
			&ExecuteFaceCameraSettings,
			nullptr,
			kFaceCameraComponent);

		if (host.Log)
		{
			host.Log("Registered NodeGraph FaceCamera settings node.");
		}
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
}

void Register_fn_FaceCameraSettings(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_fn_FaceCameraSettings::RegisterFunctions(ownerId, host);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, fn_FaceCameraSettings, &HRGen_fn_FaceCameraSettings::Cmd_Rebuild);
	(void)scene;
}
