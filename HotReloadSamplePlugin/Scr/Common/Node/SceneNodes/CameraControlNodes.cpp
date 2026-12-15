#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/CameraControlNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"
#include "Scr/Common/Camera/CameraExtension.h"

namespace SceneNodes
{
	enum class CameraControlAction : int
	{
		Disable = 0,
		Enable = 1,
		Toggle = 2,
	};

	static void RefreshCameraControlTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<CameraControlAction>(node.updateControlAction);
		const auto target = static_cast<EntityUpdateControlTarget>(node.updateControlTarget);
		const char* targetText = target == EntityUpdateControlTarget::NamedEntity ? "Target Camera" : "This Camera";
		switch (action)
		{
		case CameraControlAction::Enable:  node.title = std::string("Enable ") + targetText; break;
		case CameraControlAction::Toggle:  node.title = std::string("Toggle ") + targetText; break;
		default:                           node.title = std::string("Disable ") + targetText; break;
		}
	}

	static void ConfigureCameraControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.updateControlAction = static_cast<int>(CameraControlAction::Disable);
		node.updateControlTarget = static_cast<int>(EntityUpdateControlTarget::ThisEntity);
		RefreshCameraControlTitle(node);
	}

	static ECS::Entity ResolveCameraControlTarget(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return {};
		const auto target = static_cast<EntityUpdateControlTarget>(context.node->updateControlTarget);
		if (target == EntityUpdateControlTarget::ThisEntity)
		{
			if (!context.world || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return {};
			return context.entity;
		}
		return ResolveUpdateControlTargetEntity(context.world, *context.node);
	}

	static bool IsAnyCameraComponentActive(ECS::World* world, ECS::Entity entity)
	{
		if (!world || !entity.IsValid() || !world->IsAlive(entity)) return false;
		if (auto* camera = world->Get<cmp_Camera>(entity))
		{
			if (camera->enabled) return true;
		}
		// ECSは型ごとのStorageを使うため、cmp_Camera派生でもGet<cmp_Camera>()では拾えない。
		// Camera.Controlでは、描画候補になる全Camera Componentを明示的に対象にする。
		if (auto* tpsCamera = world->Get<cmp_TpsCamera>(entity))
		{
			if (tpsCamera->enabled) return true;
		}
		if (auto* fpsCamera = world->Get<cmp_FpsCamera>(entity))
		{
			if (fpsCamera->enabled) return true;
		}
		// ゲーム側が登録したカメラ型（CameraExtension::Provider）。
		return CameraExtension::AnyProviderCameraEnabled(*world, entity);
	}

	static void SetCameraComponentEnabled(cmp_Camera& camera, bool enabled)
	{
		camera.SetCameraEnabled(enabled);
	}

	static void SetTpsCameraComponentEnabled(cmp_TpsCamera& camera, bool enabled)
	{
		camera.SetCameraEnabled(enabled);
		camera.m_runtimeCameraValid = false;
		camera.m_runtimeTargetAnchorValid = false;
		camera.m_enterLookActive = false;
	}

	static void SetFpsCameraComponentEnabled(cmp_FpsCamera& camera, bool enabled)
	{
		camera.SetCameraEnabled(enabled);
		camera.m_runtimeCameraValid = false;
		camera.m_runtimeTargetAnchorValid = false;
	}


	static void DrawCameraControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		static const char* kActions[] = { "無効化", "有効化", "切り替え" };
		static const char* kTargets[] = { "このEntity", "名前で指定したEntity" };
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			if (node.updateControlAction < 0 || node.updateControlAction > 2) node.updateControlAction = 0;
		}
		if (ImGui::Combo("対象###Target", &node.updateControlTarget, kTargets, IM_ARRAYSIZE(kTargets)))
		{
			if (node.updateControlTarget < 0 || node.updateControlTarget > 1) node.updateControlTarget = 0;
		}

		if (static_cast<EntityUpdateControlTarget>(node.updateControlTarget) == EntityUpdateControlTarget::NamedEntity)
		{
			DrawUpdateControlTargetSelector(context);
		}

		RefreshCameraControlTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		const ECS::Entity targetEntity = ResolveCameraControlTarget(context);
		cmp_Camera* camera = (context.world && targetEntity.IsValid()) ? context.world->Get<cmp_Camera>(targetEntity) : nullptr;
		cmp_TpsCamera* tpsCamera = (context.world && targetEntity.IsValid()) ? context.world->Get<cmp_TpsCamera>(targetEntity) : nullptr;
		cmp_FpsCamera* fpsCamera = (context.world && targetEntity.IsValid()) ? context.world->Get<cmp_FpsCamera>(targetEntity) : nullptr;
		const bool extensionCamera = context.world && targetEntity.IsValid() &&
			CameraExtension::AnyProviderHasCamera(*context.world, targetEntity);
		if (!camera && !tpsCamera && !fpsCamera && !extensionCamera)
		{
			ImGui::TextWrapped("対象Entityに Camera系Component がありません。cmp_Camera / cmp_TpsCamera / cmp_FpsCamera（またはゲーム側で登録されたCamera型）を持つEntity、またはNamed Entityを指定してください。");
		}
		else
		{
			if (camera)
			{
				ImGui::Text("cmp_Camera 有効: %s", camera->enabled ? "true" : "false");
			}
			if (tpsCamera)
			{
				ImGui::Text("cmp_TpsCamera 有効: %s", tpsCamera->enabled ? "true" : "false");
			}
			if (fpsCamera)
			{
				ImGui::Text("cmp_FpsCamera 有効: %s", fpsCamera->enabled ? "true" : "false");
			}
			if (extensionCamera)
			{
				CameraExtension::DrawProviderInspectorStatus(*context.world, targetEntity);
			}
		}
		ImGui::TextWrapped("Camera.ControlはCamera系Component専用です。無効化したカメラが現在のActiveCameraなら解除し、次のPreDrawで別カメラまたはFallbackへ戻します。");
	}

	static void ExecuteCameraControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return;
		const ECS::Entity targetEntity = ResolveCameraControlTarget(context);
		if (!targetEntity.IsValid())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Camera Control failed: target entity is not found.");
			return;
		}

		auto* camera = context.world->Get<cmp_Camera>(targetEntity);
		auto* tpsCamera = context.world->Get<cmp_TpsCamera>(targetEntity);
		auto* fpsCamera = context.world->Get<cmp_FpsCamera>(targetEntity);
		const bool extensionCamera = CameraExtension::AnyProviderHasCamera(*context.world, targetEntity);
		if (!camera && !tpsCamera && !fpsCamera && !extensionCamera)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Camera Control failed: Camera component is missing.");
			return;
		}

		const auto action = static_cast<CameraControlAction>(context.node->updateControlAction);
		const bool currentEnabled = IsAnyCameraComponentActive(context.world, targetEntity);
		bool nextEnabled = currentEnabled;
		switch (action)
		{
		case CameraControlAction::Enable:  nextEnabled = true; break;
		case CameraControlAction::Toggle:  nextEnabled = !currentEnabled; break;
		default:                           nextEnabled = false; break;
		}

		if (camera)
		{
			SetCameraComponentEnabled(*camera, nextEnabled);
		}
		if (tpsCamera)
		{
			SetTpsCameraComponentEnabled(*tpsCamera, nextEnabled);
		}
		if (fpsCamera)
		{
			SetFpsCameraComponentEnabled(*fpsCamera, nextEnabled);
		}
		if (extensionCamera)
		{
			CameraExtension::SetProviderCamerasEnabled(*context.world, targetEntity, nextEnabled, context.entity);
		}
	}


	static constexpr const char* kCameraBlendEaseParam = "easeInOut";
	static constexpr const char* kCameraBlendDisableOthersParam = "disableOtherCamerasAtFinish";
	static constexpr const char* kCameraBlendWaitForCompletionParam = "waitForCompletion";

	struct CameraBlendNodeWait
	{
		ECS::Entity ownerEntity{};
		int nodeId = -1;
		CameraBlendRuntime::BlendRequestId requestId = 0;
	};

	static std::vector<CameraBlendNodeWait>& CameraBlendNodeWaits()
	{
		static std::vector<CameraBlendNodeWait> waits;
		return waits;
	}

	static void ArmCameraBlendNodeWait(
		Debug::NodeGraph::FunctionContext& context,
		CameraBlendRuntime::BlendRequestId requestId,
		float durationSeconds)
	{
		if (!context.node || !context.world || requestId == 0) return;

		auto& waits = CameraBlendNodeWaits();
		auto it = std::find_if(waits.begin(), waits.end(), [&](const CameraBlendNodeWait& wait)
		{
			return wait.ownerEntity == context.entity && wait.nodeId == context.node->id;
		});

		CameraBlendNodeWait wait{};
		wait.ownerEntity = context.entity;
		wait.nodeId = context.node->id;
		wait.requestId = requestId;

		if (it != waits.end()) *it = wait;
		else waits.push_back(wait);

		// 実際のCamera Blend完了時に0へする。duration+5秒はTarget Cameraが生成できない時の安全タイムアウト。
		context.node->runtimeWaitActive = true;
		context.node->runtimeWaitRemaining = (std::max)(5.0f, durationSeconds + 5.0f);
		context.continueExecution = false;
	}

	void CameraControlNodes::UpdateCameraBlendNodeWaitRuntime(ECS::World& world)
	{
		auto& waits = CameraBlendNodeWaits();
		for (size_t i = 0; i < waits.size();)
		{
			const CameraBlendNodeWait wait = waits[i];

			if (!wait.ownerEntity.IsValid() || !world.IsAlive(wait.ownerEntity))
			{
				waits.erase(waits.begin() + static_cast<std::vector<CameraBlendNodeWait>::difference_type>(i));
				continue;
			}

			auto* graphComponent = world.Get<cmp_NodeGraph>(wait.ownerEntity);
			auto* node = graphComponent ? graphComponent->graph.FindNode(wait.nodeId) : nullptr;
			if (!node || !node->runtimeWaitActive || node->functionKey != "Camera.BlendTo")
			{
				waits.erase(waits.begin() + static_cast<std::vector<CameraBlendNodeWait>::difference_type>(i));
				continue;
			}

			if (CameraBlendRuntime::IsBlendRequestCompleted(wait.requestId))
			{
				node->runtimeWaitRemaining = 0.0f;
				waits.erase(waits.begin() + static_cast<std::vector<CameraBlendNodeWait>::difference_type>(i));
				continue;
			}

			if (!CameraBlendRuntime::IsBlendRequestPending(wait.requestId))
			{
				// 別Camera要求による上書き / Cancel / 無効Target。永続待機にはせずOUTへ解放する。
				Debug::Logger::Instance().Info(
					"NodeGraph",
					"Camera.BlendTo wait released because request %llu is no longer pending.",
					static_cast<unsigned long long>(wait.requestId));
				node->runtimeWaitRemaining = 0.0f;
				waits.erase(waits.begin() + static_cast<std::vector<CameraBlendNodeWait>::difference_type>(i));
				continue;
			}

			++i;
		}
	}

	static bool HasAnyCameraComponent(ECS::World* world, ECS::Entity entity)
	{
		if (!world || !entity.IsValid() || !world->IsAlive(entity)) return false;
		return world->Get<cmp_Camera>(entity) ||
			world->Get<cmp_TpsCamera>(entity) ||
			world->Get<cmp_FpsCamera>(entity) ||
			CameraExtension::AnyProviderHasCamera(*world, entity);
	}

	static void RefreshCameraBlendToTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto target = static_cast<EntityUpdateControlTarget>(node.updateControlTarget);
		node.title = target == EntityUpdateControlTarget::NamedEntity ? "Blend To Target Camera" : "Blend To This Camera";
	}

	static void ConfigureCameraBlendTo(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.waitSeconds = 0.75f;
		node.updateControlTarget = static_cast<int>(EntityUpdateControlTarget::ThisEntity);
		node.SetParam(kCameraBlendEaseParam, true);
		node.SetParam(kCameraBlendDisableOthersParam, true);
		node.SetParam(kCameraBlendWaitForCompletionParam, false);
		RefreshCameraBlendToTitle(node);
	}

	static void DrawCameraBlendToInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		static const char* kTargets[] = { "このEntity", "名前で指定したEntity" };
		if (ImGui::Combo("対象###Target", &node.updateControlTarget, kTargets, IM_ARRAYSIZE(kTargets)))
		{
			if (node.updateControlTarget < 0 || node.updateControlTarget > 1) node.updateControlTarget = 0;
		}

		if (static_cast<EntityUpdateControlTarget>(node.updateControlTarget) == EntityUpdateControlTarget::NamedEntity)
		{
			DrawUpdateControlTargetSelector(context);
		}

		ImGui::DragFloat("ブレンド所要時間###Blend Duration", &node.waitSeconds, 0.01f, 0.0f, 60.0f, "%.2f 秒");
		if (node.waitSeconds < 0.0f) node.waitSeconds = 0.0f;

		bool easeInOut = node.GetParam<bool>(kCameraBlendEaseParam, true);
		if (ImGui::Checkbox("加速・減速###Ease In / Out", &easeInOut))
		{
			node.SetParam(kCameraBlendEaseParam, easeInOut);
		}

		bool disableOthers = node.GetParam<bool>(kCameraBlendDisableOthersParam, true);
		if (ImGui::Checkbox("Finish時に他CameraをOFF", &disableOthers))
		{
			node.SetParam(kCameraBlendDisableOthersParam, disableOthers);
		}

		bool waitForCompletion = node.GetParam<bool>(kCameraBlendWaitForCompletionParam, false);
		if (ImGui::Checkbox("Blend完了までOUTを待つ", &waitForCompletion))
		{
			node.SetParam(kCameraBlendWaitForCompletionParam, waitForCompletion);
		}

		RefreshCameraBlendToTitle(node);

		const ECS::Entity targetEntity = ResolveCameraControlTarget(context);
		if (!targetEntity.IsValid())
		{
			ImGui::TextWrapped("対象Camera Entityが見つかりません。This Entityの場合はこのノードをCamera系Component付きEntityに置くか、Named Entityを指定してください。");
		}
		else if (!HasAnyCameraComponent(context.world, targetEntity))
		{
			ImGui::TextWrapped("対象Entityに Camera系Component がありません。cmp_Camera / cmp_TpsCamera / cmp_FpsCamera（またはゲーム側で登録されたCamera型）のいずれかを付けてください。");
		}
		else
		{
			ImGui::Text("対象Entity: %u:%u", targetEntity.index, targetEntity.generation);
		}

		ImGui::Text("実行時ブレンド: %s", CameraBlendRuntime::IsBlendActive() ? "Active" : (CameraBlendRuntime::IsBlendRequested() ? "Waiting Target Camera" : "Idle"));
		ImGui::TextWrapped("対象CameraをONにし、現在描画中のCamera行列から対象Camera行列へ補間します。Transformは変更しません。『Blend完了までOUTを待つ』をONにすると、固定秒数のWaitではなくCamera Blendの実完了通知で次ノードへ進みます。");
	}

	static void ExecuteCameraBlendTo(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return;
		const ECS::Entity targetEntity = ResolveCameraControlTarget(context);
		if (!targetEntity.IsValid() || !context.world->IsAlive(targetEntity))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Camera Blend To failed: target entity is not found.");
			return;
		}

		auto* camera = context.world->Get<cmp_Camera>(targetEntity);
		auto* tpsCamera = context.world->Get<cmp_TpsCamera>(targetEntity);
		auto* fpsCamera = context.world->Get<cmp_FpsCamera>(targetEntity);
		const bool extensionCamera = CameraExtension::AnyProviderHasCamera(*context.world, targetEntity);
		if (!camera && !tpsCamera && !fpsCamera && !extensionCamera)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Camera Blend To failed: Camera component is missing.");
			return;
		}

		if (camera)
		{
			SetCameraComponentEnabled(*camera, true);
		}
		if (tpsCamera)
		{
			SetTpsCameraComponentEnabled(*tpsCamera, true);
		}
		if (fpsCamera)
		{
			SetFpsCameraComponentEnabled(*fpsCamera, true);
		}
		if (extensionCamera)
		{
			CameraExtension::SetProviderCamerasEnabled(*context.world, targetEntity, true, context.entity);
		}

		const float duration = std::clamp(context.node->waitSeconds, 0.0f, 60.0f);
		const bool easeInOut = context.node->GetParam<bool>(kCameraBlendEaseParam, true);
		const bool disableOthers = context.node->GetParam<bool>(kCameraBlendDisableOthersParam, true);
		const bool waitForCompletion = context.node->GetParam<bool>(kCameraBlendWaitForCompletionParam, false);
		const auto requestId = CameraBlendRuntime::RequestBlendTo(targetEntity, duration, easeInOut, disableOthers);

		if (waitForCompletion)
		{
			ArmCameraBlendNodeWait(context, requestId, duration);
		}
	}


	// ---------------------------------------------------------------------
	// StringRender Control nodes
	// NodeGraphNodeのABIを増やさず、既存の保存フィールドを用途別に使う。
	// target: updateControlTarget / updateControlTargetName
	// position: sceneTransitionType(0=Transform,1=Fixed), moveX/moveY
	// visibility: updateControlAction(0=Disable,1=Enable,2=Toggle)
	// fade: waitSeconds(duration), sceneUseTransition(disableAfter)
	// gradient: updateControlAction(0=Disable,1=Set,2=Toggle), sceneShowLoadingBar(true=Rainbow preset), moveX(angle), moveY(strength), moveZ(range), sceneFadeOutSeconds(offset), sceneUseTransition(animate), sceneFadeInSeconds(speed), message(color pair)

	void CameraControlNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		// Add Menuの対象Component。ゲーム側のCamera型はCameraExtension::Providerの型名から足す
		// （GameCommonIntegration::Install は各ノード登録より前に呼ばれる）。
		std::string cameraComponentKeys = "cmp_Camera|cmp_TpsCamera|cmp_FpsCamera";
		CameraExtension::ForEachProvider([&](const CameraExtension::Provider& provider)
			{
				if (provider.typeName && *provider.typeName)
				{
					cameraComponentKeys += '|';
					cameraComponentKeys += provider.typeName;
				}
			});

		registry.RegisterRaw(
			"Camera.Control",
			"Camera Enable / Disable",
			"Camera",
			"Camera系Componentを持つEntity専用です。TPS / FPS と、ゲーム側で登録されたCamera型もEnable / Disable / Toggleで切り替えます。",
			90,
			ownerId,
			&ConfigureCameraControl,
			&DrawCameraControlInspector,
			&ExecuteCameraControl,
			nullptr,
			std::string_view{ cameraComponentKeys });

		registry.RegisterRaw(
			"Camera.BlendTo",
			"Blend To Camera",
			"Camera",
			"対象CameraをEnableし、現在の描画Cameraから対象Cameraへ指定秒数で補間して切り替えます。EntityのTransformは変更しません。",
			91,
			ownerId,
			&ConfigureCameraBlendTo,
			&DrawCameraBlendToInspector,
			&ExecuteCameraBlendTo,
			nullptr,
			std::string_view{});
	}
}
