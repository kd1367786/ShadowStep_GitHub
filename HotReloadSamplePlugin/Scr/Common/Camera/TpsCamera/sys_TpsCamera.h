#pragma once

#include "Scr/Common/Camera/TpsCamera/cmp_TpsCamera.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_TpsCamera final : public ECS::ISystem
{
public:
	bool RunsDuringTimeRewind() const override { return true; }

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PostUpdate) | ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	void PostUpdate(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_TpsCamera = ECS::sys_TpsCamera;

namespace TpsCameraRuntime
{
	bool ShouldRunCameraSimulation();
	void ResetTpsCameraRuntime(cmp_TpsCamera& camera);
	// targetPositionOverride: 追従する位置（足元）を呼び出し側が決める時に渡す。
	// 追従の遅れや「着地してから高さを合わせる」など、ゲーム固有の追従はゲーム側で計算して、ここへ渡す。
	// nullptr なら従来どおり対象の Transform の位置をそのまま使う。
	// collisionOriginOverride: カメラの壁判定を飛ばす始点（ワールド）。nullptr なら注視点から。
	// 注視点がプレイヤーより遅れて付いてくる時は、本当のプレイヤーの位置から判定すると、
	// 遅れた注視点が壁の向こうにあってもカメラが壁の裏へ回らない（注視点を急に引き寄せる必要がない）。
	void UpdateOneTpsCamera(ECS::World& world, ECS::Entity cameraEntity, cmp_TpsCamera& camera, bool playerCameraCompatInput = false, bool editorPreview = false,
		const DirectX::SimpleMath::Vector3* targetPositionOverride = nullptr,
		const DirectX::SimpleMath::Vector3* collisionOriginOverride = nullptr);
	// 追従対象を解決する（UpdateOneTpsCamera と同じ規則）。見つからなければ無効な Entity。
	ECS::Entity ResolveFollowTargetEntity(ECS::World& world, ECS::Entity cameraEntity, cmp_TpsCamera& camera);
}

void Register_sys_TpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
