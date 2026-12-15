#include "Pch.h"
#include "Scr/Common/Render/sys_ModelAura.h"

#include "Scr/Common/Render/cmp_ModelAura.h"

namespace
{
	constexpr float kMaxDeltaSeconds = 0.10f;

	float ClampDelta(float dt)
	{
		if (!std::isfinite(dt)) return 0.0f;
		return std::clamp(dt, 0.0f, kMaxDeltaSeconds);
	}
}

namespace ECS
{
	void sys_ModelAura::Update(World& world, float dt)
	{
		const float scaledDt = ClampDelta(dt);
		const float unscaledDt = ClampDelta(static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()));

		world.View<cmp_ModelAura>(
			[&](Entity, cmp_ModelAura& aura)
			{
				if (!aura.enabled) return;
				aura.Tick(scaledDt, unscaledDt);
			});
	}
}

namespace HRGen_sys_ModelAura
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ModelAura);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_ModelAura>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
	}
}

void Register_sys_ModelAura(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_ModelAura, 901, &HRGen_sys_ModelAura::InstallFeature);

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_ModelAura, &HRGen_sys_ModelAura::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ModelAura::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ModelAura::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
