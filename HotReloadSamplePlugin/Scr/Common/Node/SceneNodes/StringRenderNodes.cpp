#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/StringRenderNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"

namespace SceneNodes
{
	// ---------------------------------------------------------------------
	// StringRender Control nodes
	// NodeGraphNodeのABIを増やさず、既存の保存フィールドを用途別に使う。
	// target: updateControlTarget / updateControlTargetName
	// position: sceneTransitionType(0=Transform,1=Fixed), moveX/moveY
	// visibility: updateControlAction(0=Disable,1=Enable,2=Toggle)
	// fade: waitSeconds(duration), sceneUseTransition(disableAfter)
	// gradient: updateControlAction(0=Disable,1=Set,2=Toggle), sceneShowLoadingBar(true=Rainbow preset), moveX(angle), moveY(strength), moveZ(range), sceneFadeOutSeconds(offset), sceneUseTransition(animate), sceneFadeInSeconds(speed), message(color pair)

	enum class StringRenderTargetMode : int
	{
		ThisEntity = 0,
		NamedEntity = 1,
	};

	enum class StringRenderVisibilityAction : int
	{
		Disable = 0,
		Enable = 1,
		Toggle = 2,
	};

	enum class StringRenderPositionMode : int
	{
		Transform = 0,
		Fixed = 1,
	};

	enum class StringRenderGradientAction : int
	{
		Disable = 0,
		SetGradient = 1,
		Toggle = 2,
	};

	struct StringRenderGradientColorPair
	{
		DirectX::XMFLOAT4 left{ 1.0f, 0.55f, 0.15f, 1.0f };
		DirectX::XMFLOAT4 right{ 0.15f, 0.75f, 1.0f, 1.0f };
	};

	static void ClampStringRenderNodeTarget(Debug::NodeGraph::NodeGraphNode& node)
	{
		if (node.updateControlTarget < 0 || node.updateControlTarget > 1) node.updateControlTarget = 0;
	}

	static ECS::Entity ResolveStringRenderTarget(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return {};
		ClampStringRenderNodeTarget(*context.node);
		if (static_cast<StringRenderTargetMode>(context.node->updateControlTarget) == StringRenderTargetMode::ThisEntity)
		{
			if (!context.world || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return {};
			return context.entity;
		}
		return ResolveUpdateControlTargetEntity(context.world, *context.node);
	}

	static ECS::cmp_StringRender* ResolveStringRenderComponent(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world) return nullptr;
		const ECS::Entity target = ResolveStringRenderTarget(context);
		if (!target.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_StringRender>(target);
	}

	static void DrawStringRenderTargetSelector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		static const char* kTargets[] = { "このEntity", "名前で指定したEntity" };
		if (ImGui::Combo("対象###Target", &node.updateControlTarget, kTargets, IM_ARRAYSIZE(kTargets)))
		{
			ClampStringRenderNodeTarget(node);
		}
		if (static_cast<StringRenderTargetMode>(node.updateControlTarget) == StringRenderTargetMode::NamedEntity)
		{
			DrawUpdateControlTargetSelector(context);
		}

		ECS::cmp_StringRender* sr = ResolveStringRenderComponent(context);
		if (!sr)
		{
			ImGui::TextWrapped("対象Entityに cmp_StringRender がありません。This Entityに付けるか、Named Entityで文字Entityを指定してください。");
		}
		else
		{
			ImGui::TextDisabled("現在: enabled=%s alpha=%.2f fixed=%s pos=(%.1f, %.1f)",
				sr->enabled ? "true" : "false",
				sr->displayAlpha,
				sr->useFixedScreenPosition ? "true" : "false",
				sr->useFixedScreenPosition ? sr->fixedScreenPosition.x : sr->offset.x,
				sr->useFixedScreenPosition ? sr->fixedScreenPosition.y : sr->offset.y);
		}
	}

	static void RefreshStringRenderVisibilityTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<StringRenderVisibilityAction>(node.updateControlAction);
		const char* targetText = static_cast<StringRenderTargetMode>(node.updateControlTarget) == StringRenderTargetMode::NamedEntity
			? "Target Text" : "This Text";
		switch (action)
		{
		case StringRenderVisibilityAction::Enable: node.title = std::string("Show ") + targetText; break;
		case StringRenderVisibilityAction::Toggle: node.title = std::string("Toggle ") + targetText; break;
		default: node.title = std::string("Hide ") + targetText; break;
		}
	}

	static void ConfigureStringRenderVisibility(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlAction = static_cast<int>(StringRenderVisibilityAction::Enable);
		node.updateControlTarget = static_cast<int>(StringRenderTargetMode::ThisEntity);
		RefreshStringRenderVisibilityTitle(node);
	}

	static void DrawStringRenderVisibilityInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		static const char* kActions[] = { "無効化／非表示", "有効化／表示", "切り替え" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			if (node.updateControlAction < 0 || node.updateControlAction > 2) node.updateControlAction = 0;
		}
		DrawStringRenderTargetSelector(context);
		RefreshStringRenderVisibilityTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("表示ON/OFFだけを切り替えます。Enable時はalphaも1へ戻すため、FadeOut後の再表示にも使えます。");
	}

	static void ExecuteStringRenderVisibility(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::cmp_StringRender* sr = ResolveStringRenderComponent(context);
		if (!sr)
		{
			Debug::Logger::Instance().Info("NodeGraph", "StringRender Visibility failed: cmp_StringRender is missing.");
			return;
		}

		const auto action = static_cast<StringRenderVisibilityAction>(context.node ? context.node->updateControlAction : 0);
		switch (action)
		{
		case StringRenderVisibilityAction::Enable:
			sr->enabled = true;
			sr->SetDisplayAlpha(1.0f);
			break;
		case StringRenderVisibilityAction::Toggle:
			sr->enabled = !sr->enabled;
			if (sr->enabled) sr->SetDisplayAlpha(1.0f);
			break;
		default:
			sr->enabled = false;
			sr->fadeActive = false;
			break;
		}
	}

	static void RefreshStringRenderPositionTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const bool fixed = node.sceneTransitionType == static_cast<int>(StringRenderPositionMode::Fixed);
		const char* targetText = static_cast<StringRenderTargetMode>(node.updateControlTarget) == StringRenderTargetMode::NamedEntity
			? "Target Text" : "This Text";
		node.title = std::string(fixed ? "Set Fixed Position " : "Use Transform Position ") + targetText;
	}

	static void ConfigureStringRenderPosition(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlTarget = static_cast<int>(StringRenderTargetMode::ThisEntity);
		node.sceneTransitionType = static_cast<int>(StringRenderPositionMode::Fixed);
		node.moveX = 0.0f;
		node.moveY = 0.0f;
		node.moveZ = 0.0f;
		RefreshStringRenderPositionTitle(node);
	}

	static void DrawStringRenderPositionInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		static const char* kModes[] = { "Transformとオフセットを使う", "画面位置を固定" };
		if (ImGui::Combo("位置モード###Position Mode", &node.sceneTransitionType, kModes, IM_ARRAYSIZE(kModes)))
		{
			if (node.sceneTransitionType < 0 || node.sceneTransitionType > 1) node.sceneTransitionType = 0;
		}
		DrawStringRenderTargetSelector(context);
		if (node.sceneTransitionType == static_cast<int>(StringRenderPositionMode::Fixed))
		{
			float fixed[2]{ node.moveX, node.moveY };
			if (ImGui::DragFloat2("固定 X/Y###Fixed X/Y", fixed, 0.5f))
			{
				node.moveX = fixed[0];
				node.moveY = fixed[1];
			}
			ImGui::TextDisabled("画面中心原点です。例: 0,0=中央 / -640,360=左上付近 / 640,-360=右下付近");
		}
		RefreshStringRenderPositionTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
	}

	static void ExecuteStringRenderPosition(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::cmp_StringRender* sr = ResolveStringRenderComponent(context);
		if (!sr)
		{
			Debug::Logger::Instance().Info("NodeGraph", "StringRender Position failed: cmp_StringRender is missing.");
			return;
		}
		if (context.node && context.node->sceneTransitionType == static_cast<int>(StringRenderPositionMode::Fixed))
		{
			sr->SetFixedScreenPosition(context.node->moveX, context.node->moveY);
		}
		else
		{
			sr->UseTransformPosition();
		}
	}

	static void ConfigureStringRenderFadeOut(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "FadeOut Text";
		node.cooldownSeconds = 0.0f;
		node.updateControlTarget = static_cast<int>(StringRenderTargetMode::ThisEntity);
		node.waitSeconds = 0.5f;
		node.sceneUseTransition = true; // disable after complete
	}

	static void DrawStringRenderFadeOutInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		DrawStringRenderTargetSelector(context);
		ImGui::DragFloat("フェード秒###Fade Seconds", &node.waitSeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
		ImGui::Checkbox("完了時にEnabledもOFF", &node.sceneUseTransition);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("現在のalphaから0へフェードします。再表示は StringRender Visibility の Enable / Show を使ってください。");
	}

	static void ExecuteStringRenderFadeOut(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::cmp_StringRender* sr = ResolveStringRenderComponent(context);
		if (!sr)
		{
			Debug::Logger::Instance().Info("NodeGraph", "StringRender FadeOut failed: cmp_StringRender is missing.");
			return;
		}
		const float seconds = context.node ? std::max(0.0f, context.node->waitSeconds) : 0.0f;
		const bool disableAfter = context.node ? context.node->sceneUseTransition : true;
		sr->BeginFadeTo(0.0f, seconds, disableAfter);
	}

	static StringRenderGradientColorPair ParseStringRenderGradientColorPair(const std::string& text)
	{
		StringRenderGradientColorPair pair;
		float lr = pair.left.x, lg = pair.left.y, lb = pair.left.z, la = pair.left.w;
		float rr = pair.right.x, rg = pair.right.y, rb = pair.right.z, ra = pair.right.w;
		if (!text.empty())
		{
			#if defined(_MSC_VER)
			const int n = sscanf_s(text.c_str(), "%f,%f,%f,%f;%f,%f,%f,%f", &lr, &lg, &lb, &la, &rr, &rg, &rb, &ra);
#else
			const int n = std::sscanf(text.c_str(), "%f,%f,%f,%f;%f,%f,%f,%f", &lr, &lg, &lb, &la, &rr, &rg, &rb, &ra);
#endif
			if (n == 8)
			{
				pair.left = { std::clamp(lr, 0.0f, 1.0f), std::clamp(lg, 0.0f, 1.0f), std::clamp(lb, 0.0f, 1.0f), std::clamp(la, 0.0f, 1.0f) };
				pair.right = { std::clamp(rr, 0.0f, 1.0f), std::clamp(rg, 0.0f, 1.0f), std::clamp(rb, 0.0f, 1.0f), std::clamp(ra, 0.0f, 1.0f) };
			}
		}
		return pair;
	}

	static std::string FormatStringRenderGradientColorPair(const DirectX::XMFLOAT4& left, const DirectX::XMFLOAT4& right)
	{
		char buffer[160]{};
#if defined(_MSC_VER)
		sprintf_s(buffer, sizeof(buffer), "%.4f,%.4f,%.4f,%.4f;%.4f,%.4f,%.4f,%.4f", left.x, left.y, left.z, left.w, right.x, right.y, right.z, right.w);
#else
		std::snprintf(buffer, sizeof(buffer), "%.4f,%.4f,%.4f,%.4f;%.4f,%.4f,%.4f,%.4f", left.x, left.y, left.z, left.w, right.x, right.y, right.z, right.w);
#endif
		return std::string(buffer);
	}

	static void RefreshStringRenderGradientTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<StringRenderGradientAction>(node.updateControlAction);
		const char* targetText = static_cast<StringRenderTargetMode>(node.updateControlTarget) == StringRenderTargetMode::NamedEntity
			? "Target Text" : "This Text";
		switch (action)
		{
		case StringRenderGradientAction::Disable: node.title = std::string("Gradient OFF ") + targetText; break;
		case StringRenderGradientAction::Toggle: node.title = std::string("Toggle Gradient ") + targetText; break;
		default:
			node.title = std::string(node.sceneShowLoadingBar ? "Rainbow Gradient " : "Set Gradient ") + targetText;
			break;
		}
	}

	static void ConfigureStringRenderGradient(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlTarget = static_cast<int>(StringRenderTargetMode::ThisEntity);
		node.updateControlAction = static_cast<int>(StringRenderGradientAction::SetGradient);
		node.moveX = 0.0f;  // angle
		node.moveY = 1.0f;  // strength
		node.moveZ = 0.0f;  // range px, 0=whole text
		node.sceneFadeOutSeconds = 0.0f; // offset
		node.sceneUseTransition = false; // animate
		node.sceneShowLoadingBar = false; // Rainbow preset
		node.sceneFadeInSeconds = 0.0f;  // anim speed
		const StringRenderGradientColorPair pair;
		node.message = FormatStringRenderGradientColorPair(pair.left, pair.right);
		RefreshStringRenderGradientTitle(node);
	}

	static void DrawStringRenderGradientInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		static const char* kActions[] = { "無効化", "グラデーションを設定", "切り替え" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			if (node.updateControlAction < 0 || node.updateControlAction > 2) node.updateControlAction = 1;
		}
		DrawStringRenderTargetSelector(context);

		StringRenderGradientColorPair pair = ParseStringRenderGradientColorPair(node.message);
		if (node.updateControlAction == static_cast<int>(StringRenderGradientAction::SetGradient))
		{
			ImGui::Checkbox("虹プリセット###Rainbow Preset", &node.sceneShowLoadingBar);
			if (!node.sceneShowLoadingBar)
			{
				float left[4]{ pair.left.x, pair.left.y, pair.left.z, pair.left.w };
				float right[4]{ pair.right.x, pair.right.y, pair.right.z, pair.right.w };
				bool changedColor = false;
				if (ImGui::ColorEdit4("左色###Left Color", left)) changedColor = true;
				if (ImGui::ColorEdit4("右色###Right Color", right)) changedColor = true;
				if (changedColor)
				{
					pair.left = { left[0], left[1], left[2], left[3] };
					pair.right = { right[0], right[1], right[2], right[3] };
					node.message = FormatStringRenderGradientColorPair(pair.left, pair.right);
				}
			}
		}

		ImGui::DragFloat("強度###Strength", &node.moveY, 0.01f, 0.0f, 1.0f, "%.2f");
		node.moveY = std::clamp(node.moveY, 0.0f, 1.0f);
		ImGui::DragFloat("方向角度###Direction Angle", &node.moveX, 1.0f, -360.0f, 360.0f, "%.0f deg");
		ImGui::DragFloat("範囲 px###Range px", &node.moveZ, 1.0f, 0.0f, 4096.0f, "%.0f");
		node.moveZ = std::max(0.0f, node.moveZ);
		ImGui::DragFloat("オフセット###Offset", &node.sceneFadeOutSeconds, 0.01f, -10.0f, 10.0f, "%.2f");
		ImGui::Checkbox("アニメーション###Animate", &node.sceneUseTransition);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(112.0f);
		ImGui::DragFloat("速度###Speed", &node.sceneFadeInSeconds, 0.01f, -10.0f, 10.0f, "%.2f");
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		RefreshStringRenderGradientTitle(node);
		ImGui::TextWrapped("文字全体の基本Gradientを操作します。Rich Textで範囲Gradientを設定した文字は、その範囲設定が優先されます。");
	}

	static void ExecuteStringRenderGradient(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::cmp_StringRender* sr = ResolveStringRenderComponent(context);
		if (!sr || !context.node)
		{
			Debug::Logger::Instance().Info("NodeGraph", "StringRender Gradient failed: cmp_StringRender is missing.");
			return;
		}

		const auto action = static_cast<StringRenderGradientAction>(context.node->updateControlAction);
		if (action == StringRenderGradientAction::Disable)
		{
			sr->gradient = false;
			return;
		}
		if (action == StringRenderGradientAction::Toggle)
		{
			sr->gradient = !sr->gradient;
			return;
		}

		const float angle = context.node->moveX;
		const float strength = std::clamp(context.node->moveY, 0.0f, 1.0f);
		const float range = std::max(0.0f, context.node->moveZ);
		const float offset = context.node->sceneFadeOutSeconds;
		const bool animate = context.node->sceneUseTransition;
		const float speed = context.node->sceneFadeInSeconds;

		if (context.node->sceneShowLoadingBar)
		{
			auto colors = ECS::cmp_StringRender::MakeRainbowGradientColors();
			sr->SetWholeTextGradient(true, colors.front(), colors.back(), strength, angle, range, offset, animate, speed, std::move(colors));
			return;
		}

		const StringRenderGradientColorPair pair = ParseStringRenderGradientColorPair(context.node->message);
		sr->SetWholeTextGradient(true, pair.left, pair.right, strength, angle, range, offset, animate, speed,
			ECS::cmp_StringRender::MakeDefaultGradientColors(pair.left, pair.right));
	}

	void StringRenderNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"StringRender.Visibility",
			"StringRender Visibility",
			"StringRender",
			"cmp_StringRenderの表示ON/OFF/ToggleをNodeGraphから制御します。",
			70,
			ownerId,
			&ConfigureStringRenderVisibility,
			&DrawStringRenderVisibilityInspector,
			&ExecuteStringRenderVisibility,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"StringRender.Position",
			"StringRender Position",
			"StringRender",
			"cmp_StringRenderをTransform連動または固定画面座標へ切り替えます。",
			71,
			ownerId,
			&ConfigureStringRenderPosition,
			&DrawStringRenderPositionInspector,
			&ExecuteStringRenderPosition,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"StringRender.FadeOut",
			"StringRender FadeOut",
			"StringRender",
			"cmp_StringRenderを現在の透明度から0へフェードアウトします。",
			72,
			ownerId,
			&ConfigureStringRenderFadeOut,
			&DrawStringRenderFadeOutInspector,
			&ExecuteStringRenderFadeOut,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"StringRender.Gradient",
			"StringRender Gradient",
			"StringRender",
			"cmp_StringRenderの文字全体GradientをEnable/Disable/Toggle/Rainbowで操作します。",
			73,
			ownerId,
			&ConfigureStringRenderGradient,
			&DrawStringRenderGradientInspector,
			&ExecuteStringRenderGradient,
			nullptr,
			std::string_view{});
	}
}
