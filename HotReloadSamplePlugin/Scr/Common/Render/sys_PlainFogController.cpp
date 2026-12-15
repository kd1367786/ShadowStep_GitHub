#include "Pch.h"
#include "Scr/Common/Render/sys_PlainFogController.h"

#include "Scr/Common/Render/cmp_PlainFogController.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"

namespace HRGen_sys_PlainFogController
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PlainFogController);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_PlainFogController>();
	}

	static RuntimePlainFogSettings::Settings ToRuntimeSettings(const ECS::cmp_PlainFogController& c)
	{
		RuntimePlainFogSettings::Settings s{};
		s.enable = c.fogEnabled;
		s.density = c.density;
		s.startDistance = c.startDistance;
		s.endDistance = c.endDistance;
		s.maxOpacity = c.maxOpacity;
		s.skyFogAmount = c.skyFogAmount;
		s.heightFogEnabled = c.heightFogEnabled;
		s.baseHeight = c.baseHeight;
		s.heightFalloff = c.heightFalloff;
		s.heightStrength = c.heightStrength;
		s.color = c.color;
		return RuntimePlainFogSettings::Sanitize(s);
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

void ECS::sys_PlainFogController::ApplyControllers(ECS::World& world, float dt, bool editorPreview)
{
	(void)dt;

	bool hasActiveController = false;
	// PlainFog is persistent render/environment state. It must not disappear when gameplay
	// phases are globally stopped by Run Only / Stop All. View() applies the current
	// update-phase entity filter, so a stopped controller would look as if it did not
	// exist and ClearPlainFogControllerSettings() below would turn the fog off.
	world.ViewAll<ECS::cmp_PlainFogController>([&](ECS::Entity entity, ECS::cmp_PlainFogController& fog)
		{
			(void)entity;
			if (!fog.enabled)
			{
				fog.runtimeStatus = editorPreview ? "Editor: component disabled" : "Component disabled";
				return;
			}

			fog.Sanitize();
			hasActiveController = true;

			// applyEveryFrame ONなら、Play中でもEdit中でも描画前に毎フレーム反映する。
			// applyOnceOnPlay は名前を残しているが、Edit中でも初回ロード時の反映に使う。
			if (!fog.applyEveryFrame && (!fog.applyOnceOnPlay || fog.runtimeApplied))
			{
				return;
			}

			RuntimePlainFogSettings::RequestPlainFogControllerSettings(HRGen_sys_PlainFogController::ToRuntimeSettings(fog));
			fog.runtimeApplied = true;
			fog.runtimeStatus = fog.fogEnabled
				? (editorPreview ? "Editor PlainFog適用中" : "PlainFog適用中")
				: (editorPreview ? "Editor PlainFog OFFを適用中" : "PlainFog OFFを適用中");
		});

	if (!hasActiveController)
	{
		RuntimePlainFogSettings::ClearPlainFogControllerSettings();
	}
}

void ECS::sys_PlainFogController::PreUpdate(ECS::World& world, float dt)
{
	ApplyControllers(world, dt, false);
}

void ECS::sys_PlainFogController::Update(ECS::World& world, float dt)
{
	ApplyControllers(world, dt, false);
}

void ECS::sys_PlainFogController::EditorPreview(ECS::World& world, float dt)
{
	ApplyControllers(world, dt, true);
}

void Register_sys_PlainFogController(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PlainFogController, 955, &HRGen_sys_PlainFogController::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PlainFogController, &HRGen_sys_PlainFogController::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PlainFogController::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PlainFogController::kTypeKey);
		host.Log(message.c_str());
	}
}
