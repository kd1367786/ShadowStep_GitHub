#include "Pch.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNodeFunctions.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlayShader.h"
#include "Scr/Game/Ui/GameHudTimeUi.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Runtime/UserSettings.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"
#include "Scr/Game/TimeControl/Detail/TimeControlDial.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNightDanger.h"

namespace TimeControlRuntime
{
	namespace
	{
	enum class TimeControllerTargetMode : int
	{
		ThisEntity = 0,
		NamedEntity = 1,
		FirstEnabledController = 2,
	};

	ECS::Entity ResolveControllerEntity(FunctionContext& context)
	{
		if (!context.world) return {};

		int modeValue = context.node
			? context.node->GetParam<int>("targetMode", static_cast<int>(TimeControllerTargetMode::ThisEntity))
			: static_cast<int>(TimeControllerTargetMode::ThisEntity);
		modeValue = std::clamp(modeValue, 0, 2);
		const auto mode = static_cast<TimeControllerTargetMode>(modeValue);

		if (mode == TimeControllerTargetMode::ThisEntity)
		{
			if (!context.entity.IsValid() || !context.world->IsAlive(context.entity)) return {};
			return context.world->Get<ECS::cmp_TimeController>(context.entity) ? context.entity : ECS::Entity{};
		}

		if (mode == TimeControllerTargetMode::NamedEntity)
		{
			if (!context.node) return {};
			const std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
			if (targetName.empty()) return {};

			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			if (!scene || &scene->GetECS() != context.world) return {};
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsAlive() || obj.GetName() != targetName) continue;
				const ECS::Entity entity = obj.Handle();
				if (context.world->Get<ECS::cmp_TimeController>(entity)) return entity;
			}
			return {};
		}

		ECS::Entity first{};
		context.world->ViewAll<ECS::cmp_TimeController>([&](ECS::Entity entity, ECS::cmp_TimeController& controller)
			{
				if (!controller.enabled) return;
				if (!first.IsValid() || entity.index < first.index) first = entity;
			});
		return first;
	}

	ECS::cmp_TimeController* ControllerFromContext(FunctionContext& context)
	{
		const ECS::Entity entity = ResolveControllerEntity(context);
		return entity.IsValid() && context.world ? context.world->Get<ECS::cmp_TimeController>(entity) : nullptr;
	}

	ECS::cmp_TimeController* RequireControllerFromContext(FunctionContext& context)
	{
		auto* controller = ControllerFromContext(context);
		if (!controller || !controller->enabled)
		{
			context.continueExecution = false;
			return nullptr;
		}
		return controller;
	}

	void DrawControllerTargetSelector(FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		if (!node.params.is_object()) node.params = Json::object();

		int targetMode = std::clamp(node.GetParam<int>("targetMode", static_cast<int>(TimeControllerTargetMode::ThisEntity)), 0, 2);
		const char* targetModes[] = { "このEntity", "名前で指定したEntity", "最初の有効Controller" };
		if (ImGui::Combo("時間コントローラー 対象###Time Controller Target", &targetMode, targetModes, IM_ARRAYSIZE(targetModes)))
			node.SetParam("targetMode", targetMode);

		if (targetMode == static_cast<int>(TimeControllerTargetMode::NamedEntity))
		{
			std::string targetName = node.GetParam<std::string>("targetName", std::string());
			const std::string preview = targetName.empty() ? std::string("未設定") : targetName;
			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			if (scene && context.world && &scene->GetECS() == context.world && ImGui::BeginCombo("時間コントローラー Entity###Time Controller Entity", preview.c_str()))
			{
				for (auto& obj : scene->GetECSGameObjects())
				{
					if (!obj.IsAlive() || obj.GetName().empty()) continue;
					const ECS::Entity entity = obj.Handle();
					if (!context.world->Get<ECS::cmp_TimeController>(entity)) continue;

					std::string itemLabel = obj.GetName();
					itemLabel += " [" + std::to_string(entity.index) + ":" + std::to_string(entity.generation) + "]";
					const bool selected = obj.GetName() == targetName;
					if (ImGui::Selectable(itemLabel.c_str(), selected))
					{
						targetName = obj.GetName();
						node.SetParam("targetName", targetName);
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			else
			{
				ImGui::TextDisabled("シーン／Worldの準備が完了するまでEntity一覧は利用できません。");
			}

			ImGui::InputText("対象名###Target Name", &targetName);
			if (ImGui::IsItemDeactivatedAfterEdit()) node.SetParam("targetName", targetName);
		}

		const ECS::Entity resolved = ResolveControllerEntity(context);
		if (resolved.IsValid())
			ImGui::TextDisabled("解決済み cmp_TimeController: %u:%u", resolved.index, resolved.generation);
		else
			ImGui::TextDisabled("cmp_TimeController を持つ対象Entityが見つかりません。");
	}

	ECS::sys_TimeControl* TimeSystemFromContext(FunctionContext& context)
	{
		return context.world ? context.world->GetSystem<ECS::sys_TimeControl>() : nullptr;
	}

	void ConfigureLockManipulationInput(Node& node) { node.title = "Lock Time Manipulation Input"; }
	void ConfigureUnlockManipulationInput(Node& node) { node.title = "Unlock Time Manipulation Input"; }

	void DrawManipulationInputGateInspector(FunctionContext&)
	{
		ImGui::Text("入力許可: %s", GameSharedState::IsTimeManipulationInputAllowed() ? "UNLOCKED" : "LOCKED");
		ImGui::TextWrapped("ステージ演出の境界用です。cmp_TimeControllerが見つからなくてもOUTを止めず、後続ノードを必ず実行します。");
	}

	void ApplyManipulationInputGateFromNode(FunctionContext& context, bool allowed)
	{
		bool handledBySystem = false;
		if (context.world)
		{
			if (auto* system = TimeSystemFromContext(context))
			{
				system->ApplyManipulationInputGate(
					*context.world,
					allowed,
					allowed ? "通常プレイ / 時間操作を解禁" : "ステージ演出中 / 時間操作をロック");
				handledBySystem = true;
			}
		}

		// Systemが無いSceneでもゲート状態だけは反映する。Systemがある場合は、
		// 先に状態を書き換えると「変化なし」と誤判定されるためSystemへ一任する。
		if (!handledBySystem)
			GameSharedState::SetTimeManipulationInputAllowed(allowed);

		// このノードは演出フローの制御ノードではない。
		// TimeController/Systemの有無を理由にcontinueExecutionをfalseへしない。
	}

	void ExecuteLockManipulationInput(FunctionContext& context)
	{
		ApplyManipulationInputGateFromNode(context, false);
	}

	void ExecuteUnlockManipulationInput(FunctionContext& context)
	{
		ApplyManipulationInputGateFromNode(context, true);
	}

	void ConfigureSetMode(Node& node)
	{
		node.title = "Set Time Mode";
		node.SetParam("mode", static_cast<int>(TimeMode::Normal));
	}

	void DrawControllerRuntime(FunctionContext& context)
	{
		DrawControllerTargetSelector(context);
		ImGui::Separator();
		if (auto* controller = ControllerFromContext(context))
		{
			controller->Sanitize();
			ImGui::Text("現在のモード: %s", TimeModeName(GamePauseState::GetTimeFlowMode()));
			ImGui::Text("ゲージ: %.2f / %.2f", controller->runtimeGauge, controller->gaugeMax);
			ImGui::ProgressBar(controller->gaugeMax > 0.0f ? controller->runtimeGauge / controller->gaugeMax : 0.0f, ImVec2(-1.0f, 0.0f));
			if (auto* system = TimeSystemFromContext(context))
			{
				ImGui::Text("記録サンプル数: %zu", system->GetRecordedSampleCount());
			}
		}
		else
		{
			ImGui::TextWrapped("cmp_TimeControllerがありません。");
		}
	}

	void DrawSetModeInspector(FunctionContext& context)
	{
		if (!context.node) return;
		int mode = std::clamp(context.node->GetParam("mode", 0), 0, 3);
		const char* items[] = { "Normal / 通常", "Paused / 停止", "Fast Forward / 加速", "Rewind / 巻き戻し" };
		if (ImGui::Combo("モード###Mode", &mode, items, IM_ARRAYSIZE(items))) context.node->SetParam("mode", mode);
		DrawControllerRuntime(context);
	}

	bool RequestMode(FunctionContext& context, TimeMode mode)
	{
		auto* controller = RequireControllerFromContext(context);
		if (!controller) return false;
		controller->Sanitize();

		if (mode != TimeMode::Normal && !GameSharedState::IsTimeManipulationInputAllowed())
		{
			controller->runtimeStatus = "ステージ演出中のため時間操作できません";
			context.continueExecution = false;
			return false;
		}

		if (mode != TimeMode::Normal && !controller->HasGauge(0.001f))
		{
			controller->runtimeStatus = "時間ゲージが空のため開始できません";
			context.continueExecution = false;
			return false;
		}

		if (mode == TimeMode::Rewind)
		{
			auto* system = TimeSystemFromContext(context);
			if (!system || !context.world || !system->HasRewindAvailable(*context.world))
			{
				controller->runtimeStatus = "巻き戻し可能なcmp_TimeRewindableがありません";
				context.continueExecution = false;
				return false;
			}
		}

		GamePauseState::SetFastForwardScale(controller->fastForwardScale);
		controller->runtimePendingMode = static_cast<int>(mode);
		controller->runtimeHasPendingMode = true;
		controller->runtimeStatus = std::string("Time Mode予約 -> ") + TimeModeName(mode);
		return true;
	}

	void ExecuteSetMode(FunctionContext& context)
	{
		if (!context.node) return;
		const int mode = std::clamp(context.node->GetParam("mode", 0), 0, 3);
		RequestMode(context, static_cast<TimeMode>(mode));
	}

	void ConfigureRequireMode(Node& node)
	{
		node.title = "Require Time Mode";
		node.SetParam("mode", static_cast<int>(TimeMode::Normal));
	}
	void DrawRequireModeInspector(FunctionContext& context)
	{
		DrawSetModeInspector(context);
		ImGui::TextWrapped("現在モードが指定値と一致する時だけOUTへ進みます。");
	}
	void ExecuteRequireMode(FunctionContext& context)
	{
		if (!context.node || !RequireControllerFromContext(context)) return;
		const int required = std::clamp(context.node->GetParam("mode", 0), 0, 3);
		if (static_cast<int>(GamePauseState::GetTimeFlowMode()) != required)
			context.continueExecution = false;
	}

	void ConfigurePause(Node& node) { node.title = "Start Time Pause"; }
	void ConfigureFast(Node& node) { node.title = "Start Fast Forward"; }
	void ConfigureRewind(Node& node) { node.title = "Start Rewind"; }
	void ConfigureNormal(Node& node) { node.title = "Resume Normal Time"; }
	void ExecutePause(FunctionContext& c) { RequestMode(c, TimeMode::Paused); }
	void ExecuteFast(FunctionContext& c) { RequestMode(c, TimeMode::FastForward); }
	void ExecuteRewind(FunctionContext& c) { RequestMode(c, TimeMode::Rewind); }
	void ExecuteNormal(FunctionContext& c) { RequestMode(c, TimeMode::Normal); }

	void ConfigureGaugeSet(Node& node) { node.title = "Set Time Gauge"; node.SetParam("value", 100.0f); }
	void ConfigureGaugeAdd(Node& node) { node.title = "Add Time Gauge"; node.SetParam("value", 10.0f); }
	void ConfigureGaugeConsume(Node& node) { node.title = "Consume Time Gauge"; node.SetParam("amount", 10.0f); }
	void ConfigureGaugeRequire(Node& node) { node.title = "Require Time Gauge"; node.SetParam("amount", 1.0f); }

	void DrawGaugeValueInspector(FunctionContext& context, const char* label, const char* key)
	{
		if (!context.node) return;
		float value = context.node->GetParam(key, 0.0f);
		if (ImGui::DragFloat(label, &value, 0.1f, -1000000.0f, 1000000.0f, "%.2f")) context.node->SetParam(key, value);
		DrawControllerRuntime(context);
	}
	void DrawGaugeSetInspector(FunctionContext& c) { DrawGaugeValueInspector(c, "Gauge Value", "value"); }
	void DrawGaugeAddInspector(FunctionContext& c) { DrawGaugeValueInspector(c, "Add Value", "value"); }
	void DrawGaugeAmountInspector(FunctionContext& c) { DrawGaugeValueInspector(c, "Amount", "amount"); }

	void ExecuteGaugeSet(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node) return;
		c->SetGauge(context.node->GetParam("value", 0.0f)); c->runtimeStatus = "ノードで時間ゲージを設定";
	}
	void ExecuteGaugeAdd(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node) return;
		c->AddGauge(context.node->GetParam("value", 0.0f)); c->runtimeStatus = "ノードで時間ゲージを増減";
	}
	void ExecuteGaugeConsume(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node) return;
		const float amount = std::max(0.0f, context.node->GetParam("amount", 0.0f));
		if (!c->HasGauge(amount)) { context.continueExecution = false; c->runtimeStatus = "時間ゲージ不足"; return; }
		c->AddGauge(-amount); c->runtimeStatus = "ノードで時間ゲージを消費";
	}
	void ExecuteGaugeRequire(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node) return;
		const float amount = std::max(0.0f, context.node->GetParam("amount", 0.0f));
		if (!c->HasGauge(amount)) { context.continueExecution = false; c->runtimeStatus = "Require Time Gauge: 不足"; }
	}

	void ConfigureGaugeVariable(Node& node) { node.title = "Write Time Gauge To Variable"; node.SetParam("variable", std::string("TimeGauge")); }
	void ConfigureModeVariable(Node& node) { node.title = "Write Time Mode To Variable"; node.SetParam("variable", std::string("TimeMode")); }
	void DrawVariableInspector(FunctionContext& context)
	{
		if (!context.node) return;
		std::string name = context.node->GetParam("variable", std::string("TimeValue"));
		if (ImGui::InputText("Variable 名前###Variable Name", &name)) context.node->SetParam("variable", name);
		DrawControllerRuntime(context);
	}
	void ExecuteGaugeVariable(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node || !context.graph) return;
		const std::string name = context.node->GetParam("variable", std::string("TimeGauge")); if (name.empty()) return;
		auto& v = context.graph->GetOrAddVariable(name);
		v.floatValue = c->runtimeGauge; v.intValue = static_cast<int>(std::lround(c->runtimeGauge));
		v.boolValue = c->runtimeGauge > 0.0001f; v.stringValue = std::to_string(c->runtimeGauge);
	}
	void ExecuteModeVariable(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node || !context.graph) return;
		const std::string name = context.node->GetParam("variable", std::string("TimeMode")); if (name.empty()) return;
		const TimeMode mode = GamePauseState::GetTimeFlowMode();
		auto& v = context.graph->GetOrAddVariable(name);
		v.intValue = static_cast<int>(mode); v.boolValue = mode != TimeMode::Normal; v.stringValue = TimeModeName(mode);
		v.floatValue = mode == TimeMode::FastForward
			? GamePauseState::GetFastForwardScale()
			: mode == TimeMode::Rewind
				? (c->runtimeAutomaticMode == kAutomaticModeRewind
					? c->runtimeAutomaticEffectivePlaybackScale
					: c->runtimeDialOpen ? c->runtimeDialRewindPlaybackSpeed : c->rewindPlaybackSpeed)
				: mode == TimeMode::Normal ? 1.0f : 0.0f;
	}

	void ConfigureSetFastScale(Node& node) { node.title = "Set Fast Forward Scale"; node.SetParam("scale", 2.0f); }
	void DrawFastScaleInspector(FunctionContext& context)
	{
		if (!context.node) return;
		float scale = std::clamp(context.node->GetParam("scale", 2.0f), 1.0f, 8.0f);
		if (ImGui::DragFloat("拡大率###Scale", &scale, 0.05f, 1.0f, 8.0f, "x%.2f")) context.node->SetParam("scale", scale);
		DrawControllerRuntime(context);
	}
	void ExecuteSetFastScale(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node) return;
		c->fastForwardScale = std::clamp(context.node->GetParam("scale", 2.0f), 1.0f, 8.0f);
		GamePauseState::SetFastForwardScale(c->fastForwardScale);
	}

	void ConfigureSetRewindSpeed(Node& node) { node.title = "Set Rewind Playback Speed"; node.SetParam("speed", 1.0f); }
	void DrawRewindSpeedInspector(FunctionContext& context)
	{
		if (!context.node) return;
		float speed = std::clamp(context.node->GetParam("speed", 1.0f), 0.05f, 8.0f);
		if (ImGui::DragFloat("再生速度###Playback Speed", &speed, 0.05f, 0.05f, 8.0f, "x%.2f")) context.node->SetParam("speed", speed);
		DrawControllerRuntime(context);
	}
	void ExecuteSetRewindSpeed(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context); if (!c || !context.node) return;
		c->rewindPlaybackSpeed = std::clamp(context.node->GetParam("speed", 1.0f), 0.05f, 8.0f);
		c->runtimeStatus = "ノードで巻き戻し速度を変更";
	}

	void ConfigureRequireRewindAvailable(Node& node) { node.title = "Require Rewind Available"; }
	void DrawRequireRewindAvailableInspector(FunctionContext& context)
	{
		DrawControllerRuntime(context);
		ImGui::TextWrapped("ゲージが残り、Recorded HistoryまたはPreset Motionの巻き戻し対象が存在する時だけOUTへ進みます。");
	}
	void ExecuteRequireRewindAvailable(FunctionContext& context)
	{
		auto* c = RequireControllerFromContext(context);
		auto* system = TimeSystemFromContext(context);
		if (!c || !c->HasGauge(0.001f) || !system || !context.world || !system->HasRewindAvailable(*context.world))
			context.continueExecution = false;
	}

	void ConfigureClearHistory(Node& node) { node.title = "Clear Rewind History"; }
	void ExecuteClearHistory(FunctionContext& context)
	{
		auto* controller = RequireControllerFromContext(context);
		auto* system = TimeSystemFromContext(context);
		if (!controller || !system)
		{
			context.continueExecution = false;
			return;
		}
		system->ClearHistory();
		controller->runtimeStatus = "巻き戻し履歴をクリア";
	}
	}

	void RegisterTimeNodes(uint64_t ownerId)
	{
		auto& r = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		// Function NodeはCheckpointノードと同じく対象EntityをInspectorで選択する。
		// cmp_NodeGraphとcmp_TimeControllerを同じEntityへ固定しない。
		constexpr std::string_view required = {};
		r.RegisterRaw("Time.Manipulation.LockInput", "Lock Time Manipulation Input", "Time Control / Input Gate", "ステージ演出中の時間操作入力を禁止します。Controllerが無くてもOUTを継続します。", 1, ownerId, &ConfigureLockManipulationInput, &DrawManipulationInputGateInspector, &ExecuteLockManipulationInput, nullptr, required);
		r.RegisterRaw("Time.Manipulation.UnlockInput", "Unlock Time Manipulation Input", "Time Control / Input Gate", "通常プレイへ戻る地点で時間操作入力を解禁します。Controllerが無くてもOUTを継続します。", 2, ownerId, &ConfigureUnlockManipulationInput, &DrawManipulationInputGateInspector, &ExecuteUnlockManipulationInput, nullptr, required);
		r.RegisterRaw("Time.SetMode", "Set Time Mode", "Time Control", "通常/停止/加速/巻き戻しを選択して切り替えます。", 10, ownerId, &ConfigureSetMode, &DrawSetModeInspector, &ExecuteSetMode, nullptr, required);
		r.RegisterRaw("Time.Pause", "Start Time Pause", "Time Control", "時間停止を開始します。ゲージが空ならOUTへ進みません。", 20, ownerId, &ConfigurePause, &DrawControllerRuntime, &ExecutePause, nullptr, required);
		r.RegisterRaw("Time.FastForward", "Start Fast Forward", "Time Control", "時間加速を開始します。", 21, ownerId, &ConfigureFast, &DrawControllerRuntime, &ExecuteFast, nullptr, required);
		r.RegisterRaw("Time.Rewind", "Start Rewind", "Time Control", "cmp_TimeRewindableのRecorded HistoryまたはPreset Motionを巻き戻します。対象が無い場合はOUTへ進みません。", 22, ownerId, &ConfigureRewind, &DrawControllerRuntime, &ExecuteRewind, nullptr, required);
		r.RegisterRaw("Time.ResumeNormal", "Resume Normal Time", "Time Control", "通常時間へ戻します。", 23, ownerId, &ConfigureNormal, &DrawControllerRuntime, &ExecuteNormal, nullptr, required);
		r.RegisterRaw("Time.Mode.Require", "Require Time Mode", "Time Control / State", "現在モードが指定値と一致する時だけOUTへ進みます。", 30, ownerId, &ConfigureRequireMode, &DrawRequireModeInspector, &ExecuteRequireMode, nullptr, required);
		r.RegisterRaw("Time.Gauge.Set", "Set Time Gauge", "Time Control / Gauge", "時間ゲージを指定値へ設定します。", 100, ownerId, &ConfigureGaugeSet, &DrawGaugeSetInspector, &ExecuteGaugeSet, nullptr, required);
		r.RegisterRaw("Time.Gauge.Add", "Add Time Gauge", "Time Control / Gauge", "時間ゲージを増減します。負数で減少します。", 101, ownerId, &ConfigureGaugeAdd, &DrawGaugeAddInspector, &ExecuteGaugeAdd, nullptr, required);
		r.RegisterRaw("Time.Gauge.Consume", "Consume Time Gauge", "Time Control / Gauge", "指定量を消費します。不足時はOUTへ進みません。", 102, ownerId, &ConfigureGaugeConsume, &DrawGaugeAmountInspector, &ExecuteGaugeConsume, nullptr, required);
		r.RegisterRaw("Time.Gauge.Require", "Require Time Gauge", "Time Control / Gauge", "指定量以上のゲージがある時だけOUTへ進みます。消費はしません。", 103, ownerId, &ConfigureGaugeRequire, &DrawGaugeAmountInspector, &ExecuteGaugeRequire, nullptr, required);
		r.RegisterRaw("Time.Gauge.WriteVariable", "Write Time Gauge To Variable", "Time Control / Gauge", "現在ゲージをNodeGraph変数へ書きます。", 110, ownerId, &ConfigureGaugeVariable, &DrawVariableInspector, &ExecuteGaugeVariable, nullptr, required);
		r.RegisterRaw("Time.Mode.WriteVariable", "Write Time Mode To Variable", "Time Control", "現在モードをNodeGraph変数へ書きます。int=0 Normal/1 Pause/2 Fast/3 Rewind。", 111, ownerId, &ConfigureModeVariable, &DrawVariableInspector, &ExecuteModeVariable, nullptr, required);
		r.RegisterRaw("Time.SetFastForwardScale", "Set Fast Forward Scale", "Time Control", "加速倍率を1x〜8xで変更します。", 120, ownerId, &ConfigureSetFastScale, &DrawFastScaleInspector, &ExecuteSetFastScale, nullptr, required);
		r.RegisterRaw("Time.SetRewindPlaybackSpeed", "Set Rewind Playback Speed", "Time Control / Rewind", "巻き戻し再生速度を0.05x〜8xで変更します。", 121, ownerId, &ConfigureSetRewindSpeed, &DrawRewindSpeedInspector, &ExecuteSetRewindSpeed, nullptr, required);
		r.RegisterRaw("Time.Rewind.RequireAvailable", "Require Rewind Available", "Time Control / State", "ゲージと履歴があり、巻き戻し可能な時だけOUTへ進みます。", 190, ownerId, &ConfigureRequireRewindAvailable, &DrawRequireRewindAvailableInspector, &ExecuteRequireRewindAvailable, nullptr, required);
		r.RegisterRaw("Time.Rewind.ClearHistory", "Clear Rewind History", "Time Control / Rewind", "現在の巻き戻し履歴を破棄します。", 200, ownerId, &ConfigureClearHistory, &DrawControllerRuntime, &ExecuteClearHistory, nullptr, required);
	}
	void RegisterTimeSignals(uint64_t ownerId)
	{
		auto& r = Debug::NodeGraph::NodeGraphSignalRegistry::Instance();
		constexpr std::string_view required = "cmp_TimeController";
		r.RegisterRaw("Time.Mode.Normal.Enter", "Time Normal Enter", "Time Control", "通常時間へ切り替わった時に発火します。", required, 10, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Mode.Paused.Enter", "Time Pause Enter", "Time Control", "時間停止へ切り替わった時に発火します。", required, 11, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Mode.FastForward.Enter", "Time Fast Forward Enter", "Time Control", "時間加速へ切り替わった時に発火します。", required, 12, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Mode.Rewind.Enter", "Time Rewind Enter", "Time Control", "巻き戻しへ切り替わった時に発火します。", required, 13, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Gauge.Empty", "Time Gauge Empty", "Time Control", "時間ゲージが0になった瞬間に発火します。", required, 20, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Gauge.Full", "Time Gauge Full", "Time Control", "時間ゲージが最大になった瞬間に発火します。", required, 21, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Rewind.HistoryEmpty", "Rewind History Empty", "Time Control / Rewind", "巻き戻しが履歴の先頭へ到達した瞬間に発火します。", required, 22, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Dial.Opened", "Time Dial Opened", "Time Control / Dial", "つまみ式時間操作UIを開いた瞬間に発火します。", required, 30, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Dial.Closed", "Time Dial Closed", "Time Control / Dial", "つまみ式時間操作UIを閉じた瞬間に発火します。", required, 31, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Night.Warning.Enter", "Night Warning Enter", "Time Control / Night", "夜の接近警告へ入った瞬間に発火します。Playerへは直接依存しません。", required, 40, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Night.Warning.Exit", "Night Warning Exit", "Time Control / Night", "夜の接近警告から出た瞬間に発火します。", required, 41, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Night.Danger.Enter", "Night Danger Enter", "Time Control / Night", "夜の致死危険域へ入った瞬間に発火します。", required, 42, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Night.Danger.Exit", "Night Danger Exit", "Time Control / Night", "夜の致死危険域から出た瞬間に発火します。", required, 43, ownerId, __FILE__, __LINE__);
		r.RegisterRaw("Time.Night.GameOver", "Night GameOver", "Time Control / Night", "夜の危険時間が上限へ達した瞬間に一度だけ発火します。GameOver処理はNodeGraph側で接続します。", required, 44, ownerId, __FILE__, __LINE__);
	}
}
