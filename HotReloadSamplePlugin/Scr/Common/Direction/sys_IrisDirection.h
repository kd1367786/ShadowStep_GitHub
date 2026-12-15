#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	class sys_IrisDirection final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override;
		void Update(World& world, float dt) override;
		void ExportToEditor(World& world) override;
	};
}

void Register_sys_IrisDirection(HotReload::HostContext& host, HotReload::SceneContext& scene);
