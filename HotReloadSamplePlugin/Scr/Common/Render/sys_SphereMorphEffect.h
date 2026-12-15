#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	class sys_SphereMorphEffect final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update);
		}

		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		void Update(World& world, float dt) override;
	};
}

void Register_sys_SphereMorphEffect(HotReload::HostContext& host, HotReload::SceneContext& scene);
