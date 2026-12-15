#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_StageViewCamera final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PostUpdate) | ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	void PostUpdate(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_StageViewCamera = ECS::sys_StageViewCamera;

void Register_sys_StageViewCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
