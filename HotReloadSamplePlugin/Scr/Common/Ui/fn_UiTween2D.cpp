#include "Pch.h"

#include "Scr/Common/Ui/cmp_UiTween2D.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace HRGen_fn_UiTween2D
{
	static constexpr const char* kTypeKey = "fn_UiTween2D";
	static constexpr const char* kRequiredComponent = "cmp_UiTween2D";

	static ECS::cmp_UiTween2D* FindTween(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_UiTween2D>(context.entity);
	}

	static void ConfigureHoverIn(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "UI2D Play Hover In";
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureHoverOut(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "UI2D Play Hover Out";
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureSnapHoverIn(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "UI2D Snap Hover In";
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureSnapHoverOut(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "UI2D Snap Hover Out";
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureCaptureNormal(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "UI2D Capture Normal";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTweenSummary(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("同じECSオブジェクトのcmp_UiTween2Dへ命令します。Collision2D PointerEnter/PointerExitからこのノードへ接続してください。");

		ECS::cmp_UiTween2D* tween = FindTween(context);
		if (!tween)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_UiTween2Dがありません。Inspectorでcmp_UiTween2Dを追加してから使ってください。");
			return;
		}

		const bool hover = tween->targetState == ECS::cmp_UiTween2D::TargetState::Hover;
		ImGui::SeparatorText("cmp_UiTween2D");
		ImGui::Text("有効: %s", tween->enabled ? "On" : "Off");
		ImGui::Text("対象: %s", hover ? "Hover" : "Normal");
		ImGui::Text("拡大速度: %.2f / 移動速度: %.2f", tween->scaleSpeed, tween->positionSpeed);
		ImGui::Text("ホバー拡大率: %.2f, %.2f, %.2f", tween->hoverScale.x, tween->hoverScale.y, tween->hoverScale.z);
		ImGui::Text("ホバー位置差: %.2f, %.2f, %.2f", tween->hoverOffset.x, tween->hoverOffset.y, tween->hoverOffset.z);
		ImGui::Text("Pulse: %s / Amount %.3f / 速度 %.2f", tween->hoverPulseEnabled ? "On" : "Off", tween->hoverPulseAmount, tween->hoverPulseFrequency);
		ImGui::TextWrapped("%s", tween->runtimeStatus.c_str());

		if (context.node)
		{
			ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		}
	}

	static void ExecuteHoverIn(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tween = FindTween(context);
		if (!tween)
		{
			Debug::Logger::Instance().Info("NodeGraph", "UI2D.PlayHoverIn failed: cmp_UiTween2D is missing.");
			return;
		}
		tween->RequestHoverIn(false);
	}

	static void ExecuteHoverOut(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tween = FindTween(context);
		if (!tween)
		{
			Debug::Logger::Instance().Info("NodeGraph", "UI2D.PlayHoverOut failed: cmp_UiTween2D is missing.");
			return;
		}
		tween->RequestHoverOut(false);
	}

	static void ExecuteSnapHoverIn(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tween = FindTween(context);
		if (!tween)
		{
			Debug::Logger::Instance().Info("NodeGraph", "UI2D.SnapHoverIn failed: cmp_UiTween2D is missing.");
			return;
		}
		tween->RequestHoverIn(true);
	}

	static void ExecuteSnapHoverOut(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tween = FindTween(context);
		if (!tween)
		{
			Debug::Logger::Instance().Info("NodeGraph", "UI2D.SnapHoverOut failed: cmp_UiTween2D is missing.");
			return;
		}
		tween->RequestHoverOut(true);
	}

	static void ExecuteCaptureNormal(Debug::NodeGraph::FunctionContext& context)
	{
		auto* tween = FindTween(context);
		if (!tween)
		{
			Debug::Logger::Instance().Info("NodeGraph", "UI2D.CaptureCurrentAsNormal failed: cmp_UiTween2D is missing.");
			return;
		}
		tween->RequestCaptureCurrentAsNormal();
	}

	static void RegisterFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"UI2D.PlayHoverIn",
			"Play Hover In",
			"UI2D",
			"cmp_UiTween2Dの目標状態をHoverにします。Pulse設定が有効なら、大きくなる→少し小さくなる→大きくなる動きを続けます。Collision2D.PointerEnterから接続します。",
			10,
			ownerId,
			&ConfigureHoverIn,
			&DrawTweenSummary,
			&ExecuteHoverIn,
			nullptr,
			kRequiredComponent);

		registry.RegisterRaw(
			"UI2D.PlayHoverOut",
			"Play Hover Out",
			"UI2D",
			"cmp_UiTween2Dの目標状態をNormalに戻します。Collision2D.PointerExitから接続します。",
			20,
			ownerId,
			&ConfigureHoverOut,
			&DrawTweenSummary,
			&ExecuteHoverOut,
			nullptr,
			kRequiredComponent);

		registry.RegisterRaw(
			"UI2D.SnapHoverIn",
			"Snap Hover In",
			"UI2D",
			"補間せずにHover状態へ即時反映します。",
			30,
			ownerId,
			&ConfigureSnapHoverIn,
			&DrawTweenSummary,
			&ExecuteSnapHoverIn,
			nullptr,
			kRequiredComponent);

		registry.RegisterRaw(
			"UI2D.SnapHoverOut",
			"Snap Hover Out",
			"UI2D",
			"補間せずにNormal状態へ即時反映します。",
			40,
			ownerId,
			&ConfigureSnapHoverOut,
			&DrawTweenSummary,
			&ExecuteSnapHoverOut,
			nullptr,
			kRequiredComponent);

		registry.RegisterRaw(
			"UI2D.CaptureCurrentAsNormal",
			"Capture Current As Normal",
			"UI2D",
			"現在のTransformを通常状態として再取得します。",
			50,
			ownerId,
			&ConfigureCaptureNormal,
			&DrawTweenSummary,
			&ExecuteCaptureNormal,
			nullptr,
			kRequiredComponent);

		if (host.Log)
		{
			host.Log("Registered NodeGraph UI2D tween function nodes.");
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

void Register_fn_UiTween2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_fn_UiTween2D::RegisterFunctions(ownerId, host);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, fn_UiTween2D, &HRGen_fn_UiTween2D::Cmd_Rebuild);
	(void)scene;
}
