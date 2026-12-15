#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_SoundEmitter final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update);
	}

	void Update(ECS::World& world, float dt) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_SoundEmitter = ECS::sys_SoundEmitter;

void Register_sys_SoundEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
