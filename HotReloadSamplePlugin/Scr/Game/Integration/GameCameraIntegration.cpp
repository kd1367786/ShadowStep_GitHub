#include "Pch.h"
#include "Scr/Game/Integration/GameCommonIntegration.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Camera/CameraExtension.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Game/Stage/cmp_StageViewCamera.h"

// ゲーム固有カメラ(PlayerCamera / StageViewCamera)・演出(死亡カメラ / 揺れ)・既定の追従対象(Player)を
// 汎用カメラ(sys_Camera / FPS / TPS / Camera系ノード / 設定UI)へ登録する。
namespace
{
	bool SameEntity(ECS::Entity a, ECS::Entity b)
	{
		return a.index == b.index && a.generation == b.generation;
	}

	// ---- cmp_PlayerCamera（cmp_TpsCamera の互換派生。ECS格納は別型なので個別に扱う） ----

	void PlayerCamera_Submit(ECS::World& world, CameraExtension::RuntimeCameraSink& sink)
	{
		// 旧仕様ではPlayerCamera側のPreDrawが後からSetToShaderしていたため、
		// 優先度が同値ならPlayerCameraを勝たせて既存Sceneの見え方を保つ(typeOrder=20)。
		CameraExtension::SubmitRuntimeCamerasOfType<cmp_PlayerCamera>(world, sink, 20, true);
	}

	bool PlayerCamera_Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Get<cmp_PlayerCamera>(entity) != nullptr;
	}

	bool PlayerCamera_IsEnabled(ECS::World& world, ECS::Entity entity)
	{
		const auto* camera = world.Get<cmp_PlayerCamera>(entity);
		return camera && camera->enabled;
	}

	void PlayerCamera_SetEnabledComponent(cmp_PlayerCamera& camera, bool enabled)
	{
		camera.SetCameraEnabled(enabled);
		camera.m_runtimeCameraValid = false;
		camera.m_runtimeTargetAnchorValid = false;
		camera.m_enterLookActive = false;
	}

	void PlayerCamera_SetEnabled(ECS::World& world, ECS::Entity entity, bool enabled, ECS::Entity)
	{
		if (auto* camera = world.Get<cmp_PlayerCamera>(entity)) PlayerCamera_SetEnabledComponent(*camera, enabled);
	}

	void PlayerCamera_DisableAllExcept(ECS::World& world, ECS::Entity keepEntity)
	{
		world.View<cmp_PlayerCamera>([&](ECS::Entity entity, cmp_PlayerCamera& camera)
			{
				if (SameEntity(entity, keepEntity)) return;
				PlayerCamera_SetEnabledComponent(camera, false);
			});
	}

	void PlayerCamera_ApplySetting(ECS::World& world, CameraExtension::CameraSetting setting, float value)
	{
		switch (setting)
		{
		case CameraExtension::CameraSetting::LookSensitivity:
			world.ViewAll<cmp_PlayerCamera>([&](ECS::Entity, cmp_PlayerCamera& camera) { camera.m_sensitivity = value; });
			break;
		case CameraExtension::CameraSetting::FovDeg:
			world.ViewAll<cmp_PlayerCamera>([&](ECS::Entity, cmp_PlayerCamera& camera) { camera.fovDeg = value; });
			break;
		}
	}

	void PlayerCamera_DrawStatus(ECS::World& world, ECS::Entity entity)
	{
		if (const auto* camera = world.Get<cmp_PlayerCamera>(entity))
		{
			ImGui::Text("cmp_PlayerCamera 有効: %s", camera->enabled ? "true" : "false");
		}
	}

	// ---- cmp_StageViewCamera（ステージ見渡し演出） ----

	void StageViewCamera_Submit(ECS::World& world, CameraExtension::RuntimeCameraSink& sink)
	{
		// 演出中だけruntimeCameraValidになる。演出Cameraは同じPriorityなら通常/Player系より優先(typeOrder=30)。
		CameraExtension::SubmitRuntimeCamerasOfType<cmp_StageViewCamera>(world, sink, 30, false);
	}

	bool StageViewCamera_Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Get<cmp_StageViewCamera>(entity) != nullptr;
	}

	bool StageViewCamera_IsEnabled(ECS::World& world, ECS::Entity entity)
	{
		const auto* camera = world.Get<cmp_StageViewCamera>(entity);
		return camera && camera->enabled;
	}

	void StageViewCamera_Stop(cmp_StageViewCamera& camera)
	{
		camera.SetCameraEnabled(false);
		// 無効化された時は、軌道再生も止めてActiveCameraを確実に外す。
		camera.RequestStop(false);
		camera.m_runtimeCameraValid = false;
	}

	void StageViewCamera_SetEnabled(ECS::World& world, ECS::Entity entity, bool enabled, ECS::Entity signalReceiver)
	{
		auto* camera = world.Get<cmp_StageViewCamera>(entity);
		if (!camera) return;
		if (enabled)
		{
			// StageViewCameraは有効化だけでは静止状態になりやすいため、
			// 共通Camera.ControlのEnable/Toggle ONでも軌道を開始する。
			camera->RequestPlay(signalReceiver, true, false);
			return;
		}
		StageViewCamera_Stop(*camera);
	}

	void StageViewCamera_DisableAllExcept(ECS::World& world, ECS::Entity keepEntity)
	{
		world.View<cmp_StageViewCamera>([&](ECS::Entity entity, cmp_StageViewCamera& camera)
			{
				if (SameEntity(entity, keepEntity)) return;
				StageViewCamera_Stop(camera);
			});
	}

	void StageViewCamera_ApplySetting(ECS::World& world, CameraExtension::CameraSetting setting, float value)
	{
		if (setting != CameraExtension::CameraSetting::FovDeg) return;
		world.ViewAll<cmp_StageViewCamera>([&](ECS::Entity, cmp_StageViewCamera& camera) { camera.fovDeg = value; });
	}

	void StageViewCamera_DrawStatus(ECS::World& world, ECS::Entity entity)
	{
		if (const auto* camera = world.Get<cmp_StageViewCamera>(entity))
		{
			ImGui::Text("cmp_StageViewCamera 有効: %s", camera->enabled ? "true" : "false");
			ImGui::TextDisabled("Enable / Toggle ON で軌道を最初から再生します。個別制御したい場合は Play / Stop Stage View Camera ノードを使ってください。");
		}
	}

	// ---- 描画行列への演出 ----

	Math::Matrix ApplyDeathCamera(const Math::Matrix& cameraWorld)
	{
		// 死亡演出のカメラ（倒れたプレイヤーへ寄る）を先に掛ける。
		return GameFeelRuntime::ApplyDeathCamera(cameraWorld);
	}

	Math::Matrix ApplyCameraShake(const Math::Matrix& cameraWorld)
	{
		return GameFeelRuntime::ApplyCameraShake(cameraWorld);
	}

	// ---- 既定の追従対象 = 最初の Player ----

	bool ResolveFirstPlayer(ECS::World& world, ECS::Entity& outEntity)
	{
		bool found = false;
		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity entity, cmp_Player&, ECS::TransformComponent&)
			{
				if (found) return;
				outEntity = entity;
				found = true;
			});
		return found;
	}
}

void GameCommonIntegration::Detail::InstallCamera(uint64_t ownerId)
{
	// 登録順 = 候補提出順。旧 sys_Camera と同じく StageView → Player の順にする。
	CameraExtension::Provider stageView{};
	stageView.typeName = "cmp_StageViewCamera";
	stageView.submitCandidates = &StageViewCamera_Submit;
	stageView.hasCamera = &StageViewCamera_Has;
	stageView.isCameraEnabled = &StageViewCamera_IsEnabled;
	stageView.setCameraEnabled = &StageViewCamera_SetEnabled;
	stageView.disableAllExcept = &StageViewCamera_DisableAllExcept;
	stageView.applySetting = &StageViewCamera_ApplySetting;
	stageView.drawInspectorStatus = &StageViewCamera_DrawStatus;
	CameraExtension::RegisterProvider(ownerId, stageView);

	CameraExtension::Provider player{};
	player.typeName = "cmp_PlayerCamera";
	player.submitCandidates = &PlayerCamera_Submit;
	player.hasCamera = &PlayerCamera_Has;
	player.isCameraEnabled = &PlayerCamera_IsEnabled;
	player.setCameraEnabled = &PlayerCamera_SetEnabled;
	player.disableAllExcept = &PlayerCamera_DisableAllExcept;
	player.applySetting = &PlayerCamera_ApplySetting;
	player.drawInspectorStatus = &PlayerCamera_DrawStatus;
	CameraExtension::RegisterProvider(ownerId, player);

	// 死亡カメラを掛けた上から揺らす（旧: ApplyCameraShake(ApplyDeathCamera(m))）。
	CameraExtension::RegisterWorldMatrixModifier(ownerId, &ApplyDeathCamera, 0);
	CameraExtension::RegisterWorldMatrixModifier(ownerId, &ApplyCameraShake, 100);

	CameraExtension::RegisterDefaultFollowTargetResolver(ownerId, &ResolveFirstPlayer);
}
