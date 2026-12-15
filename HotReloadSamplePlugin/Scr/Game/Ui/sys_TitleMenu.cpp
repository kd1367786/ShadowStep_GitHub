#include "Pch.h"
#include "Scr/Game/Ui/sys_TitleMenu.h"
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
#include "Scr/Common/Puppet2D/cmp_Puppet2D.h"

namespace
{
	// タイトルロゴは 2D Live（cmp_Puppet2D / sys_Puppet2D）で動かす。
	// シーンに role = "TitleLogo" の cmp_Puppet2D があればそれを使い（エディタで調整できる）、無ければ作る。
	// タイトル画面が決めるのは「どこに・どれだけ見せるか」と「いつ登場・決定の動きを流すか」だけ。
	// 読み込み・動き・描画はすべて sys_Puppet2D が受け持つ。
	constexpr const char* kLogoRole = "TitleLogo";

	ECS::cmp_Puppet2D* FindLogoPuppet(ECS::World& w, TitleRuntime& s, const ECS::cmp_TitleMenu& menu)
	{
		if (auto* c = w.Get<ECS::cmp_Puppet2D>(s.logoEntity)) return c;
		s.logoEntity = {};
		ECS::cmp_Puppet2D* found = nullptr;
		w.ViewAll<ECS::cmp_Puppet2D>([&](ECS::Entity e, ECS::cmp_Puppet2D& c)
			{
				if (!found && c.role == kLogoRole) { found = &c; s.logoEntity = e; }
			});
		if (found || menu.logoPuppetPath.empty() || s.logoCreateTried) return found;

		s.logoCreateTried = true;
		const ECS::Entity e = w.Create();
		auto* c = w.Emplace<ECS::cmp_Puppet2D>(e);
		if (!c)
		{
			w.Destroy(e);
			return nullptr;
		}
		s.logoEntity = e;
		c->role = kLogoRole;
		c->puppetPath = menu.logoPuppetPath;
		// 枠・縁取り・すべり込み・視線は使わない。置き場所は毎フレーム Place で渡す。
		c->anchor = ECS::cmp_Puppet2D::Anchor_Center;
		c->offsetX = 0.0f;
		c->offsetY = menu.logoY;
		c->drawSize = menu.logoWidth;
		c->drawHeight = menu.logoWidth / 3.0f;
		c->slideDistance = 0.0f;
		c->fitArtboard = true;
		c->targetSize = 2048;
		c->idleMotion.clear();
		c->autoLook = false;
		c->drawFrame = false;
		c->clipToFrame = false;
		c->outlineWidth = 0.0f;
		c->glowWidth = 0.0f;
		c->startVisible = true;
		return c;
	}

	// BuildTitle の前: ロゴを 2D Live で描けるかを決める（描けない時は画像を貼る）。
	// .riv の取り込みが終わるまで（起動直後、rive の描画を別スレッドで準備している間）は画像を貼っておく。
	// 登場は、タイトルの時計が動き出していて、2D Live で描けるようになった時に流す。
	void BeginLogoPuppet(ECS::World& world, TitleRuntime& s, const ECS::cmp_TitleMenu& menu, bool select)
	{
		ECS::cmp_Puppet2D* c = FindLogoPuppet(world, s, menu);
		s.logoByPuppet = c && c->enabled && c->runtimeLoaded && c->runtimeError.empty() && c->runtimeArtboardW > 0.0f;
		if (!c) return;
		c->Show(true);
		if (!s.logoIntroSent && s.started && s.logoByPuppet)
		{
			s.logoIntroSent = true;
			c->PlayMotion("intro");
		}
		if (select) c->PlayMotion("select");
	}

	// BuildTitle の後: 決まった置き場所と不透明度、マウスの方への視線を渡す。
	void PlaceLogoPuppet(ECS::World& world, TitleRuntime& s, bool hasMouse, float mouseX, float mouseY)
	{
		auto* c = world.Get<ECS::cmp_Puppet2D>(s.logoEntity);
		if (!c) return;
		// アートボードはロゴの周りに余白がある（傾けても切れないように）。ロゴの絵 1 ピクセル = アートボード 1 ピクセルなので、
		// アートボードと画像の幅の比だけ大きく描くと、ロゴ自体は画像を貼っていた時と同じ大きさになる。
		float k = 1.0f;
		if (c->runtimeArtboardW > 0.0f && s.logoImageW > 0.0f) k = c->runtimeArtboardW / s.logoImageW;
		const float h = (c->runtimeArtboardW > 0.0f && c->runtimeArtboardH > 0.0f)
			? s.logoW * k * c->runtimeArtboardH / c->runtimeArtboardW
			: s.logoH;
		c->Place(s.logoX, s.logoY, s.logoW * k, h, s.logoByPuppet ? s.logoA : 0.0f);

		// マウスの方を少し向く（ロゴの中心から、横はロゴの幅の半分・縦はロゴの高さで端まで）。マウスが無い時は正面。
		float lookX = 0.0f, lookY = 0.0f;
		if (hasMouse && s.logoW > 1.0f && s.logoH > 1.0f)
		{
			lookX = std::clamp((mouseX - s.logoX) / (s.logoW * 0.5f), -1.0f, 1.0f);
			lookY = std::clamp((mouseY - s.logoY) / s.logoH, -1.0f, 1.0f);
		}
		c->SetLook(lookX, lookY);
	}
}


// =====================================================================
// sys_TitleMenu
// =====================================================================
void ECS::sys_TitleMenu::Update(ECS::World& world, float dt)
{
	(void)dt;
	TitleRuntime& s = TitleState();

	ECS::cmp_TitleMenu* menu = nullptr;
	world.View<ECS::cmp_TitleMenu>([&](ECS::Entity, ECS::cmp_TitleMenu& m) { if (!menu && m.enabled) menu = &m; });

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial || !menu)
	{
		if (s.world == &world && !menu && !s.canvas.texts.empty()) DestroyTexts(world, s.canvas);
		if (!menu)
		{
			if (s.world == &world)
			{
				s = TitleRuntime{};
				// タイトルを離れる時に、先読み待ちの間止めていた音を戻し忘れない。
				MyAudio::Instance().SetOutputHold(MyAudio::OutputHold::SceneIntro, false);
			}
			return;
		}
		s = TitleRuntime{};
		s.world = &world;
		s.sceneSerial = serial;
		s.canvas.titleFontPath = menu->titleFontPath;
		s.canvas.bodyFontPath = menu->bodyFontPath;
		s.canvas.textLayer = menu->textLayer;
		s.motes = MakeMotes(24681u, 40);
		if (g_titleResumeAtSettings)
		{
			g_titleResumeAtSettings = false;
			s.phase = TitleRuntime::Menu;
			s.phaseTime = 0.0f;
			s.selected = g_titleResumeAtTutorial ? TA_Tutorial : TA_Settings;
			g_titleResumeAtTutorial = false;
			s.time = 0.9f; // ロゴの登場は済ませた状態から
		}
	}

	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	EnsureCanvasResources(s.canvas, menu->textureFolder, menu->logoTexturePath);

	const float step = RealDeltaSeconds(s.last);
	// 前のシーンからの遷移が終わる（アイリスが開く）までは時計を進めず、ロゴの登場を見逃さないようにする。
	// 起動直後は文字の先読みが終わるまで暗い画面のまま待つ（途中でロゴがカクつかないように）。
	if (!SceneManager::Instance().IsSwitching())
	{
		s.waitTime += step;
		if (IsGlyphWarmupDone() || s.waitTime > 15.0f) s.started = true;
	}
	// 文字の先読みを待つ暗い画面の間は音も出さない。暗転が晴れ始める（s.started）瞬間に、
	// 起動シーンの BGM が頭から鳴り始めるようにする。先読みが済んでいる2回目以降のタイトルでは止めない。
	MyAudio::Instance().SetOutputHold(MyAudio::OutputHold::SceneIntro, !s.started && !IsGlyphWarmupDone());
	if (s.started)
	{
		s.time += step;
		s.phaseTime += step;
	}

	float mouseX = 0.0f, mouseY = 0.0f;
	const bool hasMouse = MouseVirtual(mouseX, mouseY) && s.phase != TitleRuntime::Leaving;
	const TitleRuntime::Phase phaseBefore = s.phase;
	if (s.phase != TitleRuntime::Leaving && !SceneManager::Instance().IsSwitching())
		TitleHandleInput(s, *menu, step, hasMouse, mouseX, mouseY);

	// ロゴ（2D Live）: 決定した時に光らせる
	BeginLogoPuppet(world, s, *menu, phaseBefore != TitleRuntime::Leaving && s.phase == TitleRuntime::Leaving);

	if (s.leaveAction == TA_Quit && !s.quitRequested && s.time - s.leaveTime >= 0.65f)
	{
		s.quitRequested = true;
		RuntimeDisplaySettings::RequestApplicationExit();
	}

	Builder b(s.canvas, world);
	BuildTitle(b, s, *menu, step, mouseX, mouseY, hasMouse);
	b.Finish();
	PlaceLogoPuppet(world, s, hasMouse, mouseX, mouseY);
}

void ECS::sys_TitleMenu::DrawSprite2D(ECS::World& world)
{
	TitleRuntime& s = TitleState();
	if (s.world != &world || s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	DrawCanvas(s.canvas);
}

namespace HRGen_sys_TitleMenu
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TitleMenu);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_TitleMenu>(); }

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

void Register_sys_TitleMenu(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	// 設定画面（507）の後、文字の描画（sys_RenderString2D = 509）の前に動かす。
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TitleMenu, 508, &HRGen_sys_TitleMenu::InstallFeature);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_TitleMenu, &HRGen_sys_TitleMenu::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TitleMenu::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TitleMenu::kTypeKey);
		host.Log(message.c_str());
	}
}
