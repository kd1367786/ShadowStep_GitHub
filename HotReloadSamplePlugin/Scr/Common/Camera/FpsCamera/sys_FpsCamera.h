#pragma once

#include "Scr/Common/Camera/FpsCamera/cmp_FpsCamera.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_FpsCamera final : public ECS::ISystem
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
using sys_FpsCamera = ECS::sys_FpsCamera;

namespace FpsCameraRuntime
{
	void UpdateOneFpsCamera(ECS::World& world, ECS::Entity cameraEntity, cmp_FpsCamera& camera, bool editorPreview = false);
}

void Register_sys_FpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
