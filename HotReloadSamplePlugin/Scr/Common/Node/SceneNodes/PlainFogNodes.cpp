#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/PlainFogNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	enum class PlainFogNodeAction : int
	{
		ApplySettings = 0,
		Enable = 1,
		Disable = 2,
		Toggle = 3,
		SetDensityOnly = 4,
	};

	static float PlainFogGetFloatParam(const Debug::NodeGraph::NodeGraphNode& node, const char* key, float fallback)
	{
		if (!node.params.is_object()) return fallback;
		return node.params.value(key, fallback);
	}

	static bool PlainFogGetBoolParam(const Debug::NodeGraph::NodeGraphNode& node, const char* key, bool fallback)
	{
		if (!node.params.is_object()) return fallback;
		return node.params.value(key, fallback);
	}

	static DirectX::XMFLOAT3 PlainFogGetColorParam(const Debug::NodeGraph::NodeGraphNode& node)
	{
		DirectX::XMFLOAT3 color{ 0.66f, 0.74f, 0.82f };
		if (node.params.is_object() && node.params.contains("color") && node.params["color"].is_array() && node.params["color"].size() >= 3)
		{
			color.x = node.params["color"][0].get<float>();
			color.y = node.params["color"][1].get<float>();
			color.z = node.params["color"][2].get<float>();
		}
		return color;
	}

	static void PlainFogSetColorParam(Debug::NodeGraph::NodeGraphNode& node, const DirectX::XMFLOAT3& color)
	{
		node.SetParam("color", Json::array({ color.x, color.y, color.z }));
	}

	static RuntimePlainFogSettings::Settings PlainFogBuildSettingsFromNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		RuntimePlainFogSettings::Settings settings{};
		settings.enable = PlainFogGetBoolParam(node, "enable", true);
		settings.density = PlainFogGetFloatParam(node, "density", 0.018f);
		settings.startDistance = PlainFogGetFloatParam(node, "startDistance", 8.0f);
		settings.endDistance = PlainFogGetFloatParam(node, "endDistance", 180.0f);
		settings.maxOpacity = PlainFogGetFloatParam(node, "maxOpacity", 0.82f);
		settings.skyFogAmount = PlainFogGetFloatParam(node, "skyFogAmount", 0.08f);
		settings.color = PlainFogGetColorParam(node);
		settings.heightFogEnabled = PlainFogGetBoolParam(node, "heightFogEnabled", false);
		settings.baseHeight = PlainFogGetFloatParam(node, "baseHeight", 0.0f);
		settings.heightFalloff = PlainFogGetFloatParam(node, "heightFalloff", 0.035f);
		settings.heightStrength = PlainFogGetFloatParam(node, "heightStrength", 0.35f);
		return RuntimePlainFogSettings::Sanitize(settings);
	}

	static void RefreshPlainFogTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<PlainFogNodeAction>(std::clamp(node.updateControlAction, 0, 4));
		switch (action)
		{
		case PlainFogNodeAction::Enable:
			node.title = "Plain Fog Enable";
			break;
		case PlainFogNodeAction::Disable:
			node.title = "Plain Fog Disable";
			break;
		case PlainFogNodeAction::Toggle:
			node.title = "Plain Fog Toggle";
			break;
		case PlainFogNodeAction::SetDensityOnly:
			node.title = "Plain Fog Density " + std::to_string(PlainFogGetFloatParam(node, "density", 0.018f));
			break;
		case PlainFogNodeAction::ApplySettings:
		default:
			node.title = PlainFogGetBoolParam(node, "enable", true) ? "Plain Fog Apply" : "Plain Fog Apply OFF";
			break;
		}
	}

	static void ConfigurePlainFogControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(PlainFogNodeAction::ApplySettings);
		node.SetParam("enable", true);
		node.SetParam("density", 0.018f);
		node.SetParam("startDistance", 8.0f);
		node.SetParam("endDistance", 180.0f);
		node.SetParam("maxOpacity", 0.82f);
		node.SetParam("skyFogAmount", 0.08f);
		PlainFogSetColorParam(node, DirectX::XMFLOAT3(0.66f, 0.74f, 0.82f));
		node.SetParam("heightFogEnabled", false);
		node.SetParam("baseHeight", 0.0f);
		node.SetParam("heightFalloff", 0.035f);
		node.SetParam("heightStrength", 0.35f);
		node.cooldownSeconds = 0.0f;
		RefreshPlainFogTitle(node);
	}

	static void DrawPlainFogControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 4);

		static const char* kActions[] = {
			"Apply Settings / 設定を反映",
			"有効化（ON）",
			"無効化（OFF）",
			"Toggle / 切替",
			"Set Density Only / 濃さだけ変更"
		};
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 4);
		}

		const auto action = static_cast<PlainFogNodeAction>(node.updateControlAction);
		if (action == PlainFogNodeAction::ApplySettings)
		{
			bool enable = PlainFogGetBoolParam(node, "enable", true);
			if (ImGui::Checkbox("フォグを有効化###Fog Enabled", &enable)) node.SetParam("enable", enable);
		}

		if (action == PlainFogNodeAction::ApplySettings || action == PlainFogNodeAction::SetDensityOnly)
		{
			float density = PlainFogGetFloatParam(node, "density", 0.018f);
			if (ImGui::DragFloat("密度###Density", &density, 0.0005f, 0.0f, 1.0f, "%.4f")) node.SetParam("density", density);
		}

		if (action == PlainFogNodeAction::ApplySettings)
		{
			float startDistance = PlainFogGetFloatParam(node, "startDistance", 8.0f);
			float endDistance = PlainFogGetFloatParam(node, "endDistance", 180.0f);
			float maxOpacity = PlainFogGetFloatParam(node, "maxOpacity", 0.82f);
			float skyFogAmount = PlainFogGetFloatParam(node, "skyFogAmount", 0.08f);
			DirectX::XMFLOAT3 color = PlainFogGetColorParam(node);
			bool heightFogEnabled = PlainFogGetBoolParam(node, "heightFogEnabled", false);
			float baseHeight = PlainFogGetFloatParam(node, "baseHeight", 0.0f);
			float heightFalloff = PlainFogGetFloatParam(node, "heightFalloff", 0.035f);
			float heightStrength = PlainFogGetFloatParam(node, "heightStrength", 0.35f);

			if (ImGui::DragFloat("開始距離###Start Distance", &startDistance, 0.5f, 0.0f, 100000.0f, "%.1f")) node.SetParam("startDistance", startDistance);
			if (ImGui::DragFloat("終了距離###End Distance", &endDistance, 0.5f, 1.0f, 100000.0f, "%.1f")) node.SetParam("endDistance", endDistance);
			if (ImGui::SliderFloat("最大不透明度###Max Opacity", &maxOpacity, 0.0f, 1.0f, "%.3f")) node.SetParam("maxOpacity", maxOpacity);
			if (ImGui::SliderFloat("空フォグ量###Sky Fog Amount", &skyFogAmount, 0.0f, 1.0f, "%.3f")) node.SetParam("skyFogAmount", skyFogAmount);
			if (ImGui::ColorEdit3("フォグ色###Fog Color", &color.x)) PlainFogSetColorParam(node, color);

			ImGui::SeparatorText("Height Fog / 任意");
			if (ImGui::Checkbox("高さフォグ###Height Fog", &heightFogEnabled)) node.SetParam("heightFogEnabled", heightFogEnabled);
			if (ImGui::DragFloat("基準高さ###Base Height", &baseHeight, 0.5f, -100000.0f, 100000.0f, "%.1f")) node.SetParam("baseHeight", baseHeight);
			if (ImGui::DragFloat("高さ減衰###Height Falloff", &heightFalloff, 0.0005f, 0.0f, 10.0f, "%.4f")) node.SetParam("heightFalloff", heightFalloff);
			if (ImGui::SliderFloat("高さ強度###Height Strength", &heightStrength, 0.0f, 1.0f, "%.3f")) node.SetParam("heightStrength", heightStrength);

			if (ImGui::Button("薄い霧プリセット##NodePlainFog"))
			{
				node.SetParam("enable", true);
				node.SetParam("density", 0.014f);
				node.SetParam("startDistance", 12.0f);
				node.SetParam("endDistance", 220.0f);
				node.SetParam("maxOpacity", 0.62f);
				node.SetParam("skyFogAmount", 0.06f);
				PlainFogSetColorParam(node, DirectX::XMFLOAT3(0.68f, 0.76f, 0.84f));
				node.SetParam("heightFogEnabled", false);
			}
			ImGui::SameLine();
			if (ImGui::Button("濃い霧プリセット##NodePlainFog"))
			{
				node.SetParam("enable", true);
				node.SetParam("density", 0.040f);
				node.SetParam("startDistance", 3.0f);
				node.SetParam("endDistance", 120.0f);
				node.SetParam("maxOpacity", 0.92f);
				node.SetParam("skyFogAmount", 0.24f);
				PlainFogSetColorParam(node, DirectX::XMFLOAT3(0.72f, 0.76f, 0.78f));
				node.SetParam("heightFogEnabled", true);
				node.SetParam("baseHeight", 12.0f);
				node.SetParam("heightFalloff", 0.045f);
				node.SetParam("heightStrength", 0.42f);
			}
		}

		RefreshPlainFogTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("VolumetricFogではなく、Depth距離で色を混ぜる普通の霧を制御します。ON/OFFだけなら Enable / Disable を使います。");
	}

	static void ExecutePlainFogControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		const auto action = static_cast<PlainFogNodeAction>(std::clamp(context.node->updateControlAction, 0, 4));
		RuntimePlainFogSettings::Settings settings = RuntimePlainFogSettings::GetSettings();

		switch (action)
		{
		case PlainFogNodeAction::Enable:
			settings.enable = true;
			RuntimePlainFogSettings::RequestSettings(settings);
			break;
		case PlainFogNodeAction::Disable:
			settings.enable = false;
			RuntimePlainFogSettings::RequestSettings(settings);
			break;
		case PlainFogNodeAction::Toggle:
			settings.enable = !settings.enable;
			RuntimePlainFogSettings::RequestSettings(settings);
			break;
		case PlainFogNodeAction::SetDensityOnly:
			settings.density = PlainFogGetFloatParam(*context.node, "density", settings.density);
			RuntimePlainFogSettings::RequestSettings(settings);
			break;
		case PlainFogNodeAction::ApplySettings:
		default:
			RuntimePlainFogSettings::RequestSettings(PlainFogBuildSettingsFromNode(*context.node));
			break;
		}
	}

	void PlainFogNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"Graphics.PlainFog",
			"Plain Fog Control",
			"Graphics",
			"VolumetricFogではない普通の距離霧をON/OFF/濃さ/色/距離で制御します。",
			105,
			ownerId,
			&ConfigurePlainFogControl,
			&DrawPlainFogControlInspector,
			&ExecutePlainFogControl,
			nullptr,
			std::string_view{});
	}
}
