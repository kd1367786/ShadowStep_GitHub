#include "Pch.h"
#include "Scr/Game/Ui/sys_PauseMenu.h"
#include "Scr/Game/Ui/GameMenuShared.h"

using namespace GameMenuUi;

#include <Xinput.h>
#include <imgui_internal.h>

#include "Framework/Runtime/RuntimeGroundIndicators.h"
#include "Framework/Runtime/UserSettings.h"
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Stage/cmp_StageViewCamera.h"
#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Common/Direction/cmp_IrisDirection.h"
#include "Scr/Common/Audio/cmp_SoundEmitter.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Common/Ui/cmp_CurvedUi2D.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Game/Ui/cmp_SettingsMenu.h"
#include "Scr/Game/Ui/cmp_TitleMenu.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Scr/Game/Player/PlayerPresentationRuntime.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Scr/Common/Render/sys_RenderString2D.h"
#include "Scr/Common/Effect/sys_EffectEmitter.h"
#include "Scr/Game/Ui/sys_SettingsMenu.h"
#include "Scr/Game/Ui/GameHudTimeUi.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

// =====================================================================
// sys_PauseMenu
// =====================================================================
void ECS::sys_PauseMenu::Update(ECS::World& world, float dt)
{
	(void)dt;
	PauseRuntime& s = PauseState();
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial)
	{
		// 別のシーンになった: 前の文字・設定 Entity は World ごと消えている。止めた時間だけは戻す。
		if (s.paused) GamePauseState::SetStopPaused(s.prevStopPaused);
		s = PauseRuntime{};
		s.world = &world;
		s.sceneSerial = serial;
	}

	const float step = RealDeltaSeconds(s.last);
	s.time += step;

	if (!s.open)
	{
		const bool pressed = KEY.ButtonOne(VK_ESCAPE) || KEY.ControllerButtonOne(XINPUT_GAMEPAD_START);
		if (pressed && CanOpenPause(world)) OpenPause(world, s);
		if (!s.open) return;
	}

	// ---- 設定を重ねて開いている間 ----
	if (s.settingsEntity.IsValid())
	{
		auto* settings = world.IsAlive(s.settingsEntity) ? world.Get<ECS::cmp_SettingsMenu>(s.settingsEntity) : nullptr;
		if (settings && !settings->closed)
		{
			world.AllowEntityDuringGlobalStop(s.settingsEntity, kTextPhases);
			ReleaseCursorForMenu();
			HideAllTexts(world, s.canvas);
			s.canvas.quads.clear();
			s.canvas.hits.clear();
			PrepareTextsWhilePaused(world);
			return;
		}
		// 閉じた: Entity を片付けてポーズへ戻る（閉じた Esc でポーズまで閉じないよう、このフレームの入力は捨てる）。
		CloseSettingsOverlay(world, s);
		s.openTime = s.time - 0.2f;
		s.stickCooldown = 0.3f;
		Builder b(s.canvas, world);
		BuildPause(b, s, step, 0.0f, 0.0f, false);
		b.Finish();
		PrepareTextsWhilePaused(world);
		return;
	}

	EnsureCanvasResources(s.canvas, PauseStyle().textureFolder, "");
	if (s.paused) ReleaseCursorForMenu();

	float mouseX = 0.0f, mouseY = 0.0f;
	const bool hasMouse = MouseVirtual(mouseX, mouseY) && !s.closing;
	if (!s.closing && !s.leaving) PauseHandleInput(world, s, step, hasMouse, mouseX, mouseY);

	if (s.closing && s.time - s.closeTime >= 0.18f)
	{
		s.open = false;
		s.closing = false;
		HideAllTexts(world, s.canvas);
		s.canvas.quads.clear();
		s.canvas.hits.clear();
		return;
	}

	Builder b(s.canvas, world);
	BuildPause(b, s, step, mouseX, mouseY, hasMouse && !s.leaving);
	b.Finish();
	PrepareTextsWhilePaused(world);
}

void ECS::sys_PauseMenu::DrawSprite2D(ECS::World& world)
{
	PauseRuntime& s = PauseState();
	if (s.world != &world || !s.open || s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	DrawCanvas(s.canvas);
}

namespace HRGen_sys_PauseMenu
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PauseMenu);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_PauseMenu>(); }
}

void Register_sys_PauseMenu(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PauseMenu, 508, &HRGen_sys_PauseMenu::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PauseMenu::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PauseMenu::kTypeKey);
		host.Log(message.c_str());
	}
}
