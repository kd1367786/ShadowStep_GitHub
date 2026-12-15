#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/PointFogNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"

namespace SceneNodes
{
	enum class PointFogNodeAction : int
	{
		ApplyToEntity = 0,
		Enable = 1,
		Disable = 2,
		Toggle = 3,
		SetRadiusDensity = 4,
		TransitionDensityOpacity = 5,
	};

	static float PointFogGetFloatParam(const Debug::NodeGraph::NodeGraphNode& node, const char* key, float fallback)
	{
		if (!node.params.is_object()) return fallback;
		return node.params.value(key, fallback);
	}

	static bool PointFogGetBoolParam(const Debug::NodeGraph::NodeGraphNode& node, const char* key, bool fallback)
	{
		if (!node.params.is_object()) return fallback;
		return node.params.value(key, fallback);
	}

	static int PointFogGetIntParam(const Debug::NodeGraph::NodeGraphNode& node, const char* key, int fallback)
	{
		if (!node.params.is_object()) return fallback;
		return node.params.value(key, fallback);
	}

	static DirectX::XMFLOAT3 PointFogGetVec3Param(const Debug::NodeGraph::NodeGraphNode& node, const char* key, const DirectX::XMFLOAT3& fallback)
	{
		DirectX::XMFLOAT3 value = fallback;
		if (node.params.is_object() && node.params.contains(key) && node.params[key].is_array() && node.params[key].size() >= 3)
		{
			value.x = node.params[key][0].get<float>();
			value.y = node.params[key][1].get<float>();
			value.z = node.params[key][2].get<float>();
		}
		return value;
	}

	static void PointFogSetVec3Param(Debug::NodeGraph::NodeGraphNode& node, const char* key, const DirectX::XMFLOAT3& value)
	{
		node.SetParam(key, Json::array({ value.x, value.y, value.z }));
	}

	static void RefreshPointFogTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<PointFogNodeAction>(std::clamp(node.updateControlAction, 0, 5));
		const auto target = static_cast<EntityUpdateControlTarget>(node.updateControlTarget);
		const char* targetText = target == EntityUpdateControlTarget::NamedEntity ? "Target" : "This";
		switch (action)
		{
		case PointFogNodeAction::Enable:
			node.title = std::string("Point Fog Enable ") + targetText;
			break;
		case PointFogNodeAction::Disable:
			node.title = std::string("Point Fog Disable ") + targetText;
			break;
		case PointFogNodeAction::Toggle:
			node.title = std::string("Point Fog Toggle ") + targetText;
			break;
		case PointFogNodeAction::SetRadiusDensity:
			node.title = std::string("Point Fog Shape/Radius ") + targetText;
			break;
		case PointFogNodeAction::TransitionDensityOpacity:
			node.title = std::string("Point Fog Transition ") + targetText;
			break;
		case PointFogNodeAction::ApplyToEntity:
		default:
			node.title = std::string("Point Fog Apply ") + targetText;
			break;
		}
	}

	static void ConfigurePointFogControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlAction = static_cast<int>(PointFogNodeAction::ApplyToEntity);
		node.updateControlTarget = static_cast<int>(EntityUpdateControlTarget::ThisEntity);
		node.SetParam("fogEnabled", true);
		node.SetParam("followTransform", true);
		node.SetParam("shape", static_cast<int>(ECS::PointFogShape::Ellipsoid));
		PointFogSetVec3Param(node, "manualPosition", DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
		PointFogSetVec3Param(node, "offset", DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
		node.SetParam("horizontalRadius", 18.0f);
		node.SetParam("verticalRadius", 10.0f);
		node.SetParam("innerRadius", 0.0f);
		node.SetParam("density", 0.85f);
		node.SetParam("maxOpacity", 0.75f);
		node.SetParam("targetDensity", 0.0f);
		node.SetParam("targetMaxOpacity", 0.0f);
		node.SetParam("transitionEaseMode", 2);
		node.SetParam("disableAtEnd", true);
		node.waitSeconds = 2.5f;
		PointFogSetVec3Param(node, "color", DirectX::XMFLOAT3(0.66f, 0.74f, 0.82f));
		RefreshPointFogTitle(node);
	}

	static const char* const kPointFogShapeItems[] = {
		"Ellipsoid / 丸い霧",
		"Box / 四角",
		"Cylinder / 円柱",
		"Donut / ドーナッツ"
	};

	static int PointFogGetShapeParam(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return std::clamp(PointFogGetIntParam(node, "shape", static_cast<int>(ECS::PointFogShape::Ellipsoid)), 0, static_cast<int>(ECS::PointFogShape::Donut));
	}

	// Apply: ON/OFF・中心・不透明度・色。
	static void DrawPointFogApplySection(Debug::NodeGraph::NodeGraphNode& node)
	{
		bool fogEnabled = PointFogGetBoolParam(node, "fogEnabled", true);
		bool followTransform = PointFogGetBoolParam(node, "followTransform", true);
		int shape = PointFogGetShapeParam(node);
		DirectX::XMFLOAT3 manualPosition = PointFogGetVec3Param(node, "manualPosition", DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
		DirectX::XMFLOAT3 offset = PointFogGetVec3Param(node, "offset", DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
		DirectX::XMFLOAT3 color = PointFogGetVec3Param(node, "color", DirectX::XMFLOAT3(0.66f, 0.74f, 0.82f));

		if (ImGui::Checkbox("ポイントフォグを有効化###Point Fog Enabled", &fogEnabled)) node.SetParam("fogEnabled", fogEnabled);
		if (ImGui::Checkbox("Transform座標を中心にする", &followTransform)) node.SetParam("followTransform", followTransform);
		if (ImGui::Combo("Fog Shape / 形", &shape, kPointFogShapeItems, IM_ARRAYSIZE(kPointFogShapeItems))) node.SetParam("shape", shape);
		if (!followTransform && ImGui::DragFloat3("手動位置###Manual Position", &manualPosition.x, 0.1f)) PointFogSetVec3Param(node, "manualPosition", manualPosition);
		if (ImGui::DragFloat3("オフセット###Offset", &offset.x, 0.1f)) PointFogSetVec3Param(node, "offset", offset);

		float maxOpacity = PointFogGetFloatParam(node, "maxOpacity", 0.75f);
		if (ImGui::SliderFloat("最大不透明度###Max Opacity", &maxOpacity, 0.0f, 1.0f, "%.3f")) node.SetParam("maxOpacity", maxOpacity);
		if (ImGui::ColorEdit3("フォグ色###Fog Color", &color.x)) PointFogSetVec3Param(node, "color", color);
	}

	// 形・半径・濃さ。
	static void DrawPointFogRadiusSection(Debug::NodeGraph::NodeGraphNode& node)
	{
		int shape = PointFogGetShapeParam(node);
		float horizontalRadius = PointFogGetFloatParam(node, "horizontalRadius", 18.0f);
		float verticalRadius = PointFogGetFloatParam(node, "verticalRadius", 10.0f);
		float innerRadius = PointFogGetFloatParam(node, "innerRadius", 0.0f);
		float density = PointFogGetFloatParam(node, "density", 0.85f);
		if (ImGui::Combo("Fog Shape / 形##Radius", &shape, kPointFogShapeItems, IM_ARRAYSIZE(kPointFogShapeItems))) node.SetParam("shape", shape);
		if (ImGui::DragFloat("Horizontal Radius / 横半径", &horizontalRadius, 0.1f, 0.01f, 100000.0f, "%.2f")) node.SetParam("horizontalRadius", horizontalRadius);
		if (ImGui::DragFloat("Vertical Radius / 高さ半径", &verticalRadius, 0.1f, 0.01f, 100000.0f, "%.2f")) node.SetParam("verticalRadius", verticalRadius);
		const bool donutShape = shape == static_cast<int>(ECS::PointFogShape::Donut);
		if (ImGui::DragFloat(donutShape ? "Inner Radius / 穴の半径" : "Inner Radius / 中心の濃い範囲", &innerRadius, 0.1f, 0.0f, 100000.0f, "%.2f")) node.SetParam("innerRadius", innerRadius);
		if (donutShape) ImGui::TextDisabled("DonutではHorizontalが外側半径、Innerが穴の半径、Verticalが霧の太さです。");
		if (ImGui::DragFloat("密度###Density", &density, 0.01f, 0.0f, 10.0f, "%.3f")) node.SetParam("density", density);
	}

	// 濃さ・不透明度を時間で補間する。
	static void DrawPointFogTransitionSection(Debug::NodeGraph::NodeGraphNode& node)
	{
		float targetDensity = PointFogGetFloatParam(node, "targetDensity", 0.0f);
		float targetMaxOpacity = PointFogGetFloatParam(node, "targetMaxOpacity", 0.0f);
		int easeMode = std::clamp(PointFogGetIntParam(node, "transitionEaseMode", 2), 0, 2);
		bool disableAtEnd = PointFogGetBoolParam(node, "disableAtEnd", true);

		ImGui::DragFloat("遷移秒###Transition Seconds", &node.waitSeconds, 0.01f, 0.0f, 60.0f, "%.2f sec");
		if (node.waitSeconds < 0.0f) node.waitSeconds = 0.0f;
		if (ImGui::DragFloat("対象密度###Target Density", &targetDensity, 0.01f, 0.0f, 10.0f, "%.3f")) node.SetParam("targetDensity", targetDensity);
		if (ImGui::SliderFloat("対象最大不透明度###Target Max Opacity", &targetMaxOpacity, 0.0f, 1.0f, "%.3f")) node.SetParam("targetMaxOpacity", targetMaxOpacity);
		static const char* kEaseItems[] = { "線形", "減速補間", "滑らかな加減速" };
		if (ImGui::Combo("遷移 Ease###Transition Ease", &easeMode, kEaseItems, IM_ARRAYSIZE(kEaseItems))) node.SetParam("transitionEaseMode", easeMode);
		if (ImGui::Checkbox("Finish時にPoint FogをOFF", &disableAtEnd)) node.SetParam("disableAtEnd", disableAtEnd);
		ImGui::TextWrapped("現在のDensity / MaxOpacityを開始値として、Targetへ補間します。OUTはTransition完了まで待機します。");
	}

	// よく使う霧の形と濃さ。2つずつ横に並べる。
	static void DrawPointFogPresets(Debug::NodeGraph::NodeGraphNode& node)
	{
		struct FogPreset
		{
			const char* label;
			ECS::PointFogShape shape;
			float horizontalRadius, verticalRadius, innerRadius, density, maxOpacity;
			DirectX::XMFLOAT3 color;
		};
		static const FogPreset kPresets[] = {
			{ "Soft Point Fog Preset##NodePointFog", ECS::PointFogShape::Ellipsoid, 22.0f, 12.0f, 4.0f, 0.55f, 0.52f, { 0.68f, 0.76f, 0.84f } },
			{ "Dense Point Fog Preset##NodePointFog", ECS::PointFogShape::Ellipsoid, 16.0f, 9.0f, 3.0f, 1.35f, 0.86f, { 0.72f, 0.76f, 0.78f } },
			{ "Box Fog Preset##NodePointFog", ECS::PointFogShape::Box, 14.0f, 8.0f, 2.0f, 0.95f, 0.72f, { 0.66f, 0.74f, 0.82f } },
			{ "Donut Fog Preset##NodePointFog", ECS::PointFogShape::Donut, 22.0f, 4.5f, 9.0f, 1.15f, 0.78f, { 0.68f, 0.76f, 0.84f } },
		};
		for (size_t i = 0; i < std::size(kPresets); ++i)
		{
			if (i % 2 == 1) ImGui::SameLine();
			const FogPreset& preset = kPresets[i];
			if (!ImGui::Button(preset.label)) continue;
			node.SetParam("fogEnabled", true);
			node.SetParam("shape", static_cast<int>(preset.shape));
			node.SetParam("horizontalRadius", preset.horizontalRadius);
			node.SetParam("verticalRadius", preset.verticalRadius);
			node.SetParam("innerRadius", preset.innerRadius);
			node.SetParam("density", preset.density);
			node.SetParam("maxOpacity", preset.maxOpacity);
			PointFogSetVec3Param(node, "color", preset.color);
		}
	}

	static void DrawPointFogControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 5);

		static const char* kActions[] = {
			"Apply To Entity / 対象Entityへ設定",
			"有効化（ON）",
			"無効化（OFF）",
			"Toggle / 切替",
			"Set Shape + Radius + Density / 形・半径・濃さだけ変更",
			"Transition Density + Opacity / 濃さ・透明度を時間補間"
		};
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 5);
		}
		DrawUpdateControlTargetSelector(context);

		const auto action = static_cast<PointFogNodeAction>(node.updateControlAction);
		if (action == PointFogNodeAction::ApplyToEntity) DrawPointFogApplySection(node);
		if (action == PointFogNodeAction::ApplyToEntity || action == PointFogNodeAction::SetRadiusDensity) DrawPointFogRadiusSection(node);
		if (action == PointFogNodeAction::TransitionDensityOpacity) DrawPointFogTransitionSection(node);
		if (action == PointFogNodeAction::ApplyToEntity) DrawPointFogPresets(node);

		RefreshPointFogTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("対象Entityへcmp_PointFogControllerを追加または更新します。Transform座標を中心にする場合、そのEntityが動くと霧も追従します。");
	}

	static void ApplyPointFogNodeParamsToComponent(const Debug::NodeGraph::NodeGraphNode& node, ECS::cmp_PointFogController& fog)
	{
		fog.enabled = true;
		fog.fogEnabled = PointFogGetBoolParam(node, "fogEnabled", true);
		fog.followTransform = PointFogGetBoolParam(node, "followTransform", true);
		fog.shape = std::clamp(PointFogGetIntParam(node, "shape", static_cast<int>(ECS::PointFogShape::Ellipsoid)), 0, static_cast<int>(ECS::PointFogShape::Donut));
		fog.manualPosition = PointFogGetVec3Param(node, "manualPosition", DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
		fog.offset = PointFogGetVec3Param(node, "offset", DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
		fog.horizontalRadius = PointFogGetFloatParam(node, "horizontalRadius", 18.0f);
		fog.verticalRadius = PointFogGetFloatParam(node, "verticalRadius", 10.0f);
		fog.innerRadius = PointFogGetFloatParam(node, "innerRadius", 0.0f);
		fog.density = PointFogGetFloatParam(node, "density", 0.85f);
		fog.maxOpacity = PointFogGetFloatParam(node, "maxOpacity", 0.75f);
		fog.color = PointFogGetVec3Param(node, "color", DirectX::XMFLOAT3(0.66f, 0.74f, 0.82f));
		fog.Sanitize();
		fog.ResetRuntimeVisualState();
	}

	static void EnsurePointFogRuntimeOverride(ECS::cmp_PointFogController& fog)
	{
		if (fog.runtimeOverrideActive) return;

		fog.runtimeOverrideActive = true;
		fog.runtimeOverrideFogEnabled = fog.fogEnabled;
		fog.runtimeOverrideDensity = fog.density;
		fog.runtimeOverrideMaxOpacity = fog.maxOpacity;
	}

	static void ExecutePointFogControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return;

		ECS::Entity target = ResolveEntityUpdateControlTarget(context);
		if (!target.IsValid() || !context.world->IsAlive(target)) return;

		const auto action = static_cast<PointFogNodeAction>(std::clamp(context.node->updateControlAction, 0, 5));
		auto* fog = context.world->Get<ECS::cmp_PointFogController>(target);

		if (!fog && action != PointFogNodeAction::Disable)
		{
			fog = context.world->Emplace<ECS::cmp_PointFogController>(target);
		}
		if (!fog) return;

		switch (action)
		{
		case PointFogNodeAction::Enable:
			fog->transitionActive = false;
			fog->enabled = true;
			EnsurePointFogRuntimeOverride(*fog);
			fog->runtimeOverrideFogEnabled = true;
			break;
		case PointFogNodeAction::Disable:
			fog->transitionActive = false;
			EnsurePointFogRuntimeOverride(*fog);
			fog->runtimeOverrideFogEnabled = false;
			break;
		case PointFogNodeAction::Toggle:
			fog->transitionActive = false;
			fog->enabled = true;
			EnsurePointFogRuntimeOverride(*fog);
			fog->runtimeOverrideFogEnabled = !fog->runtimeOverrideFogEnabled;
			break;
		case PointFogNodeAction::SetRadiusDensity:
			fog->transitionActive = false;
			fog->enabled = true;
			fog->shape = std::clamp(PointFogGetIntParam(*context.node, "shape", fog->shape), 0, static_cast<int>(ECS::PointFogShape::Donut));
			fog->horizontalRadius = PointFogGetFloatParam(*context.node, "horizontalRadius", fog->horizontalRadius);
			fog->verticalRadius = PointFogGetFloatParam(*context.node, "verticalRadius", fog->verticalRadius);
			fog->innerRadius = PointFogGetFloatParam(*context.node, "innerRadius", fog->innerRadius);
			fog->density = PointFogGetFloatParam(*context.node, "density", fog->density);
			fog->Sanitize();
			break;
		case PointFogNodeAction::TransitionDensityOpacity:
		{
			fog->enabled = true;
			EnsurePointFogRuntimeOverride(*fog);
			fog->runtimeOverrideFogEnabled = true;
			fog->transitionStartDensity = fog->runtimeOverrideDensity;
			fog->transitionStartMaxOpacity = fog->runtimeOverrideMaxOpacity;
			fog->transitionTargetDensity = PointFogGetFloatParam(*context.node, "targetDensity", fog->runtimeOverrideDensity);
			fog->transitionTargetMaxOpacity = PointFogGetFloatParam(*context.node, "targetMaxOpacity", fog->runtimeOverrideMaxOpacity);
			fog->transitionDurationSeconds = std::clamp(context.node->waitSeconds, 0.0f, 60.0f);
			fog->transitionElapsedSeconds = 0.0f;
			fog->transitionEaseMode = std::clamp(PointFogGetIntParam(*context.node, "transitionEaseMode", 2), 0, 2);
			fog->disableAtTransitionEnd = PointFogGetBoolParam(*context.node, "disableAtEnd", false);
			fog->Sanitize();

			if (fog->transitionDurationSeconds <= 0.0001f)
			{
				fog->runtimeOverrideDensity = fog->transitionTargetDensity;
				fog->runtimeOverrideMaxOpacity = fog->transitionTargetMaxOpacity;
				fog->transitionActive = false;
				if (fog->disableAtTransitionEnd) fog->runtimeOverrideFogEnabled = false;
				break;
			}

			fog->transitionActive = true;

			// 実際のPointFog補間完了をUpdatePointFogTransitionNodeWaitRuntimeで監視する。
			// durationとは別に余裕を持たせた値は、対象消失などに対する安全タイムアウト。
			context.node->runtimeWaitActive = true;
			context.node->runtimeWaitRemaining = (std::max)(10.0f, fog->transitionDurationSeconds + 5.0f);
			context.continueExecution = false;
			break;
		}
		case PointFogNodeAction::ApplyToEntity:
		default:
			fog->transitionActive = false;
			ApplyPointFogNodeParamsToComponent(*context.node, *fog);
			break;
		}
	}

	void PointFogNodes::UpdatePointFogTransitionNodeWaitRuntime(ECS::World& world)
	{
		world.ViewAll<cmp_NodeGraph>([&](ECS::Entity owner, cmp_NodeGraph& component)
		{
			for (auto& node : component.graph.nodes)
			{
				if (!node.runtimeWaitActive ||
					node.functionKey != "Graphics.PointFog" ||
					static_cast<PointFogNodeAction>(std::clamp(node.updateControlAction, 0, 5)) != PointFogNodeAction::TransitionDensityOpacity)
				{
					continue;
				}

				Debug::NodeGraph::FunctionContext context{};
				context.world = &world;
				context.entity = owner;
				context.graph = &component.graph;
				context.node = &node;

				const ECS::Entity target = ResolveEntityUpdateControlTarget(context);
				const auto* fog = target.IsValid() && world.IsAlive(target)
					? world.Get<ECS::cmp_PointFogController>(target)
					: nullptr;

				if (!fog || !fog->transitionActive)
				{
					node.runtimeWaitRemaining = 0.0f;
				}
			}
		});
	}

	void PointFogNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"Graphics.PointFog",
			"Point Fog Control",
			"Graphics",
			"対象EntityのTransform座標を中心に、指定半径の地点霧を追加・ON/OFF・半径変更します。",
			106,
			ownerId,
			&ConfigurePointFogControl,
			&DrawPointFogControlInspector,
			&ExecutePointFogControl,
			nullptr,
			std::string_view{});
	}
}
