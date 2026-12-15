#include "Pch.h"
#include "Scr/Common/Physics/sys_ContactColorChange.h"

namespace HRGen_sys_ContactColorChange
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ContactColorChange);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_ContactColorChange>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_ContactColorChange(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_ContactColorChange, 210, &HRGen_sys_ContactColorChange::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_ContactColorChange, &HRGen_sys_ContactColorChange::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ContactColorChange::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ContactColorChange::kTypeKey);
		host.Log(message.c_str());
	}
}
