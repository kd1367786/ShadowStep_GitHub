#include "Pch.h"
#include "Scr/Game/StageSelect/sys_StageSelectLockFx.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"
#include "Scr/Game/StageSelect/StageSelectSignals.h"

using namespace StageSelectRuntime;
using namespace StageSelectSignals;

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"

void ECS::sys_StageSelectLockFx::DrawSprite2D(ECS::World& world)
{
	// Editor（Play前）はシーンのスプライトをそのまま見せているので、ここでは描かない。
	if (!ShouldRunGameSimulationSafe()) return;
	world.View<cmp_StageSelectCarousel>([&](ECS::Entity, cmp_StageSelectCarousel& carousel)
		{
			if (!carousel.enabled || !carousel.driveLockUi) return;
			DrawLockFx(world, carousel);
		});
}

namespace HRGen_sys_StageSelectLockFx
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageSelectLockFx);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_StageSelectLockFx>(); }
}

void Register_sys_StageSelectLockFx(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectLockFx, 507, &HRGen_sys_StageSelectLockFx::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageSelectLockFx::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageSelectLockFx::kTypeKey);
		host.Log(message.c_str());
	}
}
