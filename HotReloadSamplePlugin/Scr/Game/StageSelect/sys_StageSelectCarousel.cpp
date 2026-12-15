#include "Pch.h"
#include "Scr/Game/StageSelect/sys_StageSelectCarousel.h"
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
#include <chrono>

#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Game/Ui/GameMenuShared.h"


namespace
{
	// 列の表示位置を選択中のステージへ合わせ、スライド演出なしで止まった状態にする。
	void SnapCarouselToSelection(cmp_StageSelectCarousel& carousel)
	{
		carousel.runtimeVisualIndex = static_cast<float>(carousel.runtimeSelectedIndex);
		carousel.runtimeVisualTarget = carousel.runtimeVisualIndex;
		carousel.runtimeVisualInitialized = true;
		carousel.runtimeSlideFrom = carousel.runtimeVisualIndex;
		carousel.runtimeSlideElapsed = carousel.slideSeconds;
	}

	// Editor編集中。構図だけ見せて、選択の進行と入力は行わない。
	void ApplyCarouselEditorPreview(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel)
	{
		carousel.Sanitize();
		if (!carousel.enabled || !carousel.previewInEditor) return;
		// Editorでも同じロック状態を見せる。ここを飛ばすと、鎖と錠前が
		// 常に開放扱いで消えたままになり、配置を調整できない。
		RefreshProgressUnlocks(carousel);
		SnapCarouselToSelection(carousel);
		// Editorでは演出を進めず、施錠済みかどうかの結果だけを見せる。
		carousel.runtimeLockProgress = ResolveLockTarget(carousel);
		carousel.runtimeLockInitialized = true;
		carousel.runtimeLockPresence = 1.0f;
		ApplyLayout(world, entity, carousel, false);
	}

	// Play 最初のフレーム。ステージから戻ってきた時は、そのワールドを開き、遊んでいたステージのドームを正面にする。
	void OpenInitialWorld(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel)
	{
		carousel.runtimeWorldCount = (std::max)(DetectWorldCount(), 1);
		carousel.hint.clear(); // 操作説明は sys_StageSelectHud が出す
		StageProgress::LastPlayedStage last{};
		int startWorld = g_lastCarouselWorld > 0 ? g_lastCarouselWorld : 1;
		int preferStage = 0;
		if (StageProgress::ConsumeLastPlayedStage(last) && last.worldIndex >= 1)
		{
			startWorld = last.worldIndex;
			preferStage = last.stageIndex;
		}
		startWorld = std::clamp(startWorld, 1, carousel.runtimeWorldCount);
		ApplyWorld(world, entity, carousel, startWorld, preferStage);
		BeginUnlockPresentationIfPending(carousel, startWorld, preferStage);
		RefreshProgressUnlocks(carousel);
	}

	// ステージから戻ってきた時は、遊んでいたステージのドームを正面にして始める。初回は演出を挟まない。
	void InitializeCarouselVisual(cmp_StageSelectCarousel& carousel, int count)
	{
		StageProgress::LastPlayedStage last{};
		if (StageProgress::ConsumeLastPlayedStage(last) &&
			last.worldIndex == CarouselWorldIndex(carousel) &&
			last.stageIndex >= 1 && last.stageIndex <= count)
		{
			carousel.runtimeSelectedIndex = last.stageIndex - 1;
		}
		SnapCarouselToSelection(carousel);
	}

	// ワールド切り替え: 影で画面を覆い切った所で中身を差し替える。
	void UpdateWorldSwitch(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, float dt)
	{
		if (carousel.runtimeWorldSwitchTime < 0.0f) return;
		constexpr float kWorldSwapAt = cmp_StageSelectCarousel::kWorldSwapAt;
		const float before = carousel.runtimeWorldSwitchTime;
		carousel.runtimeWorldSwitchTime += dt;
		if (before < kWorldSwapAt && carousel.runtimeWorldSwitchTime >= kWorldSwapAt && carousel.runtimeWorldRequest > 0)
		{
			ApplyWorld(world, entity, carousel, carousel.runtimeWorldRequest, 0);
			carousel.runtimeWorldRequest = 0;
			RefreshProgressUnlocks(carousel);
		}
		if (carousel.runtimeWorldSwitchTime >= cmp_StageSelectCarousel::kWorldSwitchSeconds) carousel.runtimeWorldSwitchTime = -1.0f;
	}

	// このフレームのマウス入力。座標は sys_StageSelectHud と同じ仮想画面（1920x1080基準・中心原点・+Yが上）。
	struct CarouselMouse
	{
		bool valid = false;   // カーソルがゲーム画面の中にある
		float x = 0.0f, y = 0.0f;
		bool clicked = false;
		int wheel = 0;        // -1: 前へ（ホイール上） / +1: 次へ（ホイール下）
		bool consumed = false; // ワールド矢印などで使い切った
	};

	CarouselMouse ReadCarouselMouse()
	{
		CarouselMouse m{};
		if (!ImGui::GetCurrentContext()) return m;
		m.valid = GameMenuUi::MouseVirtual(m.x, m.y);
		if (!m.valid) return m;
		m.clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		const float wheel = ImGui::GetIO().MouseWheel;
		m.wheel = wheel > 0.0f ? -1 : (wheel < 0.0f ? 1 : 0);
		return m;
	}

	// 仮想画面の点を投影のNDCへ直す。
	ImVec2 VirtualToNdc(float x, float y)
	{
		const GameMenuUi::Screen s = GameMenuUi::CurrentScreen();
		const float hw = (std::max)(s.width * 0.5f, 1.0f);
		const float hh = (std::max)(s.height * 0.5f, 1.0f);
		return ImVec2(x * s.scale / hw, y * s.scale / hh);
	}

	// 右下のワールド切り替え札の左右の矢印（sys_StageSelectHud の配置と合わせる）。
	// 戻り値: -1 左の矢印 / +1 右の矢印 / 0 どちらでもない。
	int HitWorldArrow(const CarouselMouse& mouse)
	{
		if (!mouse.valid) return 0;
		constexpr float kCx = 600.0f, kCy = -326.0f;
		constexpr float kHalfH = 46.0f;
		if (std::fabs(mouse.y - kCy) > kHalfH) return 0;
		// 矢印からキー表示（Q/E）までを当たりにする。
		if (mouse.x >= kCx - 280.0f && mouse.x <= kCx - 135.0f) return -1;
		if (mouse.x >= kCx + 135.0f && mouse.x <= kCx + 300.0f) return 1;
		return 0;
	}

	// Q/E (上下・肩ボタン) と右下の矢印クリックで前後のワールドへ。
	void HandleWorldSwitchInput(cmp_StageSelectCarousel& carousel, CarouselMouse& mouse)
	{
		const int arrow = mouse.clicked ? HitWorldArrow(mouse) : 0;
		if (arrow != 0) mouse.consumed = true;
		const bool prev = KEY.ButtonOne('Q') || KEY.ButtonOne(VK_UP) || KEY.ControllerButtonOne(XINPUT_GAMEPAD_LEFT_SHOULDER)
			|| KEY.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_UP) || arrow < 0;
		const bool next = KEY.ButtonOne('E') || KEY.ButtonOne(VK_DOWN) || KEY.ControllerButtonOne(XINPUT_GAMEPAD_RIGHT_SHOULDER)
			|| KEY.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_DOWN) || arrow > 0;
		if (prev == next) return;
		const int n = carousel.runtimeWorldCount;
		carousel.runtimeWorldRequest = ((carousel.runtimeWorldIndex - 1 + (next ? 1 : -1)) % n + n) % n + 1;
		carousel.runtimeWorldSwitchDir = next ? 1 : -1;
		carousel.runtimeWorldSwitchTime = 0.0f;
	}

	// 選択を step 個ぶん動かす（負で左）。端で止まった時は何もしない。
	void StepSelection(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, int step)
	{
		if (step == 0) return;
		const int previous = carousel.runtimeSelectedIndex;
		const float previousTarget = carousel.runtimeVisualTarget;
		if (carousel.LoopActive())
		{
			// 目標を押した向きへ動かすだけにする。飛び先の添字を直接入れると、
			// 5→1のときに列が4つぶん逆走してしまう。
			carousel.runtimeVisualTarget += static_cast<float>(step);
			carousel.runtimeSelectedIndex = WrapIndex(std::lroundf(carousel.runtimeVisualTarget), count);
		}
		else
		{
			carousel.runtimeSelectedIndex = std::clamp(previous + step, 0, count - 1);
			carousel.runtimeVisualTarget = static_cast<float>(carousel.runtimeSelectedIndex);
		}
		// 端で止まった時は目標が動かないので、スライドも引き直さない。
		// ここで毎回引き直すと、押しっぱなしの間だけ列がその場で震える。
		if (carousel.runtimeVisualTarget != previousTarget) carousel.RestartSlide();
		if (carousel.runtimeSelectedIndex != previous) NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelectionChanged);
	}

	// 選択中のステージで決定する。施錠中のステージは錠前を揺らして断る。
	void ConfirmSelection(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count)
	{
		const int index = std::clamp(carousel.runtimeSelectedIndex, 0, count - 1);
		if (carousel.IsEntrySelectable(index))
		{
			// NodeGraphを組んでいなくても決定を拾えるように、演出側へラッチも残す。
			carousel.runtimeConfirmPending = true;
			carousel.runtimeConfirmIndex = index;
			EmitSelected(world, entity, index);
			return;
		}
		// 錠前を揺さぶって赤く光らせ、「開かない」ことを手応えで返す。
		carousel.runtimeLockDenied = 0.5f;
		carousel.runtimeLockShake = (std::max)(carousel.runtimeLockShake, 0.35f);
		NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselLocked);
	}

	// マウスのドラッグ状態。ステージセレクトの列は1つしかないので、ここで持つ。
	struct CarouselDrag
	{
		bool pressed = false;     // 列の上で押している
		bool dragging = false;    // 押したまま横へ動かした（クリックではなくドラッグ）
		float startNdcX = 0.0f;
		float lastNdcX = 0.0f;
		float startVisual = 0.0f; // 押した時の列の位置
		float stepNdcX = 0.6f;    // 列を1つ送った時のドームの横移動
		int pressDome = -1;       // 押した時にカーソルの下にあったドーム
		float velocity = 0.0f;    // 列の動く速さ（ステージ/秒）。離した時のはじきに使う
	};
	CarouselDrag g_drag{};

	void ResetDrag() { g_drag = CarouselDrag{}; }

	// ゴーストの上で押した時は、ドラッグではなく「ふれあう」に任せる。
	bool GhostTakesPointer(ECS::World& world)
	{
		bool taken = false;
		world.View<ECS::cmp_PersonaBackdrop>([&](ECS::Entity, ECS::cmp_PersonaBackdrop& backdrop)
			{
				if (backdrop.runtimeGhostPointerOver || backdrop.runtimeGhostPressed) taken = true;
			});
		return taken;
	}

	// 選択中の添字を、列の位置 visual に一番近いステージへ合わせる（列は動かさない）。
	void SyncSelectionToVisual(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, float visual)
	{
		const int previous = carousel.runtimeSelectedIndex;
		const long rounded = std::lroundf(visual);
		carousel.runtimeSelectedIndex = carousel.LoopActive()
			? WrapIndex(rounded, count)
			: std::clamp(static_cast<int>(rounded), 0, count - 1);
		if (carousel.runtimeSelectedIndex != previous) NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelectionChanged);
	}

	// 押したまま横へ動かした分だけ列を動かす。つかんだドームがカーソルについて来る。
	void UpdateDragFollow(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, float ndcX, float dt)
	{
		float visual = g_drag.startVisual - (ndcX - g_drag.startNdcX) / g_drag.stepNdcX;
		if (!carousel.LoopActive())
		{
			// 端より先は、引っ張るほど重くして少しだけ行き過ぎる。
			const float maxIndex = static_cast<float>(count - 1);
			const auto rubber = [](float over) { return 0.35f * (1.0f - std::exp(-over / 0.35f)); };
			if (visual < 0.0f) visual = -rubber(-visual);
			else if (visual > maxIndex) visual = maxIndex + rubber(visual - maxIndex);
		}

		// はじきの速さ。フレームごとの揺れをならしておく。
		if (dt > 1.0e-4f)
		{
			const float instant = -(ndcX - g_drag.lastNdcX) / g_drag.stepNdcX / dt;
			g_drag.velocity += (instant - g_drag.velocity) * (std::min)(1.0f, dt * 18.0f);
		}
		g_drag.lastNdcX = ndcX;

		// 目標も同じ位置へ置き、スライドは止まった状態にしておく（補間に引き戻されないように）。
		// ループ中は AdvanceCarouselSlide が位置を畳むが、RailCoordinate は周期的なので見た目は変わらない。
		carousel.runtimeVisualIndex = visual;
		carousel.runtimeVisualTarget = visual;
		carousel.runtimeSlideFrom = visual;
		carousel.runtimeSlideElapsed = carousel.slideSeconds;
		SyncSelectionToVisual(world, entity, carousel, count, visual);
	}

	// ドラッグを離した: はじいた向きと勢いを足して、一番近いステージで止める。
	void FinishDrag(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, const CarouselDrag& drag)
	{
		// 今の列の位置を基準にする。ループ中は AdvanceCarouselSlide が位置を畳んでいるので、
		// 押した時の値を基準にすると、列が何周ぶんも回って戻ってしまう。
		const float visual = carousel.runtimeVisualIndex;
		// 押してから動かした量（ステージ数）。カーソルの移動から出すので、畳みの影響を受けない。
		const float moved = -(drag.lastNdcX - drag.startNdcX) / drag.stepNdcX;
		const float flick = std::clamp(drag.velocity * 0.12f, -1.5f, 1.5f);
		const float origin = std::roundf(visual - moved); // 押した時に正面にあったステージ（同じ畳み方での値）
		float target = std::roundf(visual + flick);
		// 4分の1以上動かしたのに元のステージへ戻るなら、動かした向きへ1つ送る。
		if (std::fabs(moved) >= 0.25f && target == origin) target += moved > 0.0f ? 1.0f : -1.0f;
		if (!carousel.LoopActive()) target = std::clamp(target, 0.0f, static_cast<float>(count - 1));

		carousel.runtimeVisualTarget = target;
		carousel.RestartSlide();
		SyncSelectionToVisual(world, entity, carousel, count, target);
	}

	// ドラッグせずに離した: ドームをクリックしたことにする。
	// 選択中のドーム（水晶）なら決定、ほかのドームならそこへ寄せる。
	// 戻り値: 決定した（または断った）なら true。
	bool ClickDome(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, int picked)
	{
		if (picked < 0) return false;
		if (picked == std::clamp(carousel.runtimeSelectedIndex, 0, count - 1))
		{
			ConfirmSelection(world, entity, carousel, count);
			return true;
		}
		// 目標からの隔たりで動かす。ループ中は近い向きへ回る。
		const int step = static_cast<int>(std::lroundf(carousel.RailCoordinate(picked, carousel.runtimeVisualTarget)));
		StepSelection(world, entity, carousel, count, step);
		return false;
	}

	// マウス: 列をつかんで左右へドラッグするとステージが送られ、離すと一番近いステージで止まる。
	// ドームをクリックするとそこへ寄せ、選択中の水晶をクリックすると決定。ホイールでも前後へ送れる。
	// 戻り値: 決定した（または断った）なら true。
	bool HandleStageSelectMouse(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, CarouselMouse& mouse, float dt)
	{
		const auto* tr = world.Get<ECS::TransformComponent>(entity);
		const Math::Vector3 origin = tr ? tr->transform.position : Math::Vector3(0.0f, 0.0f, 0.0f);

		// 押し始め。ワールドの矢印やゴーストの上で押した時は列をつかまない。
		if (mouse.clicked && mouse.valid && !mouse.consumed && !g_drag.pressed && !GhostTakesPointer(world))
		{
			const ImVec2 ndc = VirtualToNdc(mouse.x, mouse.y);
			g_drag = CarouselDrag{};
			g_drag.pressed = true;
			g_drag.startNdcX = ndc.x;
			g_drag.lastNdcX = ndc.x;
			g_drag.startVisual = carousel.runtimeVisualIndex;
			g_drag.stepNdcX = DomeStepNdcX(carousel, origin);
			if (std::fabs(g_drag.stepNdcX) < 0.05f) g_drag.stepNdcX = 0.6f;
			g_drag.pressDome = PickDomeAtNdc(carousel, origin, ndc);
			mouse.consumed = true;
			return false;
		}

		if (g_drag.pressed)
		{
			const bool down = ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
			// 画面の外へ出ても、押している間は最後の位置のまま追い続ける。
			const float ndcX = mouse.valid ? VirtualToNdc(mouse.x, mouse.y).x : g_drag.lastNdcX;
			if (down)
			{
				// 少し動かしただけ（手ぶれ）はクリックのまま。画面幅の約1%を超えたらドラッグにする。
				if (!g_drag.dragging && std::fabs(ndcX - g_drag.startNdcX) > 0.02f) g_drag.dragging = true;
				if (g_drag.dragging) UpdateDragFollow(world, entity, carousel, count, ndcX, dt);
				else g_drag.lastNdcX = ndcX;
				return false;
			}

			// 離した
			const CarouselDrag released = g_drag;
			ResetDrag();
			if (released.dragging)
			{
				FinishDrag(world, entity, carousel, count, released);
				return false;
			}
			// 押した時と同じドームの上で離した時だけクリックとみなす。
			const int picked = mouse.valid ? PickDomeAtNdc(carousel, origin, VirtualToNdc(mouse.x, mouse.y)) : -1;
			if (picked >= 0 && picked == released.pressDome) return ClickDome(world, entity, carousel, count, picked);
			return false;
		}

		if (mouse.valid && !mouse.consumed && mouse.wheel != 0) StepSelection(world, entity, carousel, count, mouse.wheel);
		return false;
	}

	// 左右で選択を動かし、Enter で決定する。施錠中のステージは錠前を揺らして断る。
	void HandleStageSelectInput(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, int count, CarouselMouse& mouse, float dt)
	{
		if (HandleStageSelectMouse(world, entity, carousel, count, mouse, dt)) return;
		// ドラッグ中はキー・パッドで列を動かさない（つかんでいる位置と食い違うため）。
		if (g_drag.dragging) return;

		// パッド: 十字キー左右と左スティック。スティックは倒している間、少し間をあけて送り続ける。
		static auto s_lastStickTime = std::chrono::steady_clock::time_point{};
		static int s_stickDir = 0;
		float stickX = 0.0f, stickY = 0.0f;
		KEY.GetLeftStick(stickX, stickY);
		const int stickDir = stickX <= -0.55f ? -1 : (stickX >= 0.55f ? 1 : 0);
		bool stickLeft = false, stickRight = false;
		{
			const auto now = std::chrono::steady_clock::now();
			const float since = std::chrono::duration<float>(now - s_lastStickTime).count();
			if (stickDir != 0 && (stickDir != s_stickDir || since >= 0.28f))
			{
				(stickDir < 0 ? stickLeft : stickRight) = true;
				s_lastStickTime = now;
			}
			s_stickDir = stickDir;
		}
		const bool left = KEY.ButtonOne(VK_LEFT) || (carousel.useAdKeys && KEY.ButtonOne('A'))
			|| KEY.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_LEFT) || stickLeft;
		const bool right = KEY.ButtonOne(VK_RIGHT) || (carousel.useAdKeys && KEY.ButtonOne('D'))
			|| KEY.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_RIGHT) || stickRight;
		if (left != right) StepSelection(world, entity, carousel, count, left ? -1 : 1);

		if (!KEY.ButtonOne(VK_RETURN) && !KEY.ControllerButtonOne(XINPUT_GAMEPAD_A)) return;
		ConfirmSelection(world, entity, carousel, count);
	}

	// 列のスライド。開始位置からの時間補間で目標へ寄せる。
	//
	// 指数補間だと目標へ下から漸近するだけで、行き過ぎが作れない。
	// 開始値と経過時間を持たせて正規化したtで進めると、追い越して戻る補間をそのまま差し込める。
	void AdvanceCarouselSlide(cmp_StageSelectCarousel& carousel, int count, float dt)
	{
		const float target = carousel.runtimeVisualTarget;
		if (carousel.slideSeconds <= 0.0001f)
		{
			carousel.runtimeVisualIndex = target;
			carousel.runtimeSlideElapsed = carousel.slideSeconds;
		}
		else
		{
			// 到達後も足し続けると値が際限なく伸びるので、スライド中だけ進める。
			if (carousel.runtimeSlideElapsed < carousel.slideSeconds)
				carousel.runtimeSlideElapsed = (std::min)(carousel.runtimeSlideElapsed + dt, carousel.slideSeconds);
			const float t = std::clamp(carousel.runtimeSlideElapsed / carousel.slideSeconds, 0.0f, 1.0f);
			const float eased = cmp_StageSelectCarousel::EaseBackOut01(t, carousel.slideOvershoot);
			carousel.runtimeVisualIndex = carousel.runtimeSlideFrom + (target - carousel.runtimeSlideFrom) * eased;
		}

		// 行き過ぎ中は目標との差が一度広がるため、距離ではなく経過時間で終わりを判定する。
		// 距離で見ると、追い越し途中のたまたま一致した瞬間に止まってしまう。
		if (carousel.runtimeSlideElapsed < carousel.slideSeconds) return;
		carousel.runtimeVisualIndex = target;
		carousel.runtimeSlideFrom = target;
		// 何周もすると目標値が際限なく伸びるので、止まった時に畳んでおく。
		// ずらす量は必ずステージ数の倍数なので、RailCoordinateの結果は変わらない。
		if (!carousel.LoopActive()) return;
		const float period = static_cast<float>(count);
		float folded = std::fmod(carousel.runtimeVisualTarget, period);
		if (folded < 0.0f) folded += period;
		carousel.runtimeVisualTarget = folded;
		carousel.runtimeVisualIndex = folded;
		carousel.runtimeSlideFrom = folded;
	}

	void UpdatePlayCarousel(ECS::World& world, ECS::Entity entity, cmp_StageSelectCarousel& carousel, float dt, bool transitionBlocked)
	{
		carousel.Sanitize();
		if (!carousel.enabled) return;

		// 決定後の遷移演出中は、ドームのTransformとステージ名/ロックUIの主導権を
		// sys_StageSelectDomeTransition へ渡す。ここで構図を書き戻すと、
		// 画面いっぱいへ広がっていくドームが毎フレーム輪の上へ引き戻されてしまう。
		// 鎖の描き直しだけは止まらないので、隠す方向へは進めておく。
		if (carousel.runtimeLayoutSuspended)
		{
			UpdateLockFx(world, carousel, dt, carousel.runtimeLockProgress);
			return;
		}

		RefreshProgressUnlocks(carousel);
		const int count = std::clamp(carousel.entryCount, 1, cmp_StageSelectCarousel::kMaxEntries);
		if (carousel.worldSwitchEnabled && carousel.runtimeWorldIndex == 0) OpenInitialWorld(world, entity, carousel);
		if (!carousel.runtimeVisualInitialized) InitializeCarouselVisual(carousel, count);

		UpdateWorldSwitch(world, entity, carousel, dt);
		const bool worldSwitching = carousel.runtimeWorldSwitchTime >= 0.0f;
		const bool unlockPlaying = carousel.UnlockPresentationActive();
		// 開放の演出は、画面の切り替え（幕が開き切るまで）が終わってから始める。
		// 入力の受付はフェードインの途中から許されるため、それだけを見ていると幕の裏で列が動き始めていた。
		if (unlockPlaying && !transitionBlocked && !worldSwitching && !SceneManager::Instance().IsSwitching())
			UpdateUnlockPresentation(world, entity, carousel, dt);
		if (carousel.runtimeUnlockBannerTime >= 0.0f)
		{
			carousel.runtimeUnlockBannerTime += dt;
			if (carousel.runtimeUnlockBannerTime > kUnlockBannerSeconds) carousel.runtimeUnlockBannerTime = -1.0f;
		}

		const bool acceptInput = carousel.inputEnabled && !transitionBlocked && !worldSwitching && !unlockPlaying;
		CarouselMouse mouse = acceptInput ? ReadCarouselMouse() : CarouselMouse{};
		// つかんでいる間はワールドを切り替えない（つかんだ列が差し替わってしまうため）。
		if (acceptInput && !g_drag.pressed && carousel.worldSwitchEnabled && carousel.runtimeWorldCount > 1) HandleWorldSwitchInput(carousel, mouse);
		// ワールドの切り替えが始まったフレームは、同じクリックでステージを動かさない。
		if (acceptInput && carousel.runtimeWorldSwitchTime < 0.0f) HandleStageSelectInput(world, entity, carousel, count, mouse, dt);
		else if (g_drag.dragging) FinishDrag(world, entity, carousel, count, g_drag);
		if (!acceptInput || carousel.runtimeWorldSwitchTime >= 0.0f) ResetDrag();

		AdvanceCarouselSlide(carousel, count, dt);
		const float previousLockProgress = carousel.runtimeLockProgress;
		UpdateLockProgress(carousel, dt);
		UpdateLockFx(world, carousel, dt, previousLockProgress);
		ApplyLayout(world, entity, carousel, true);
	}
}

void ECS::sys_StageSelectCarousel::Apply(ECS::World& world, float dt, bool editorPreviewPass)
{
	if (world.IsInitializationPass()) return;

	if (!ShouldRunGameSimulationSafe())
	{
		if (!editorPreviewPass) return;
		world.View<cmp_StageSelectCarousel>([&](ECS::Entity entity, cmp_StageSelectCarousel& carousel)
			{
				ApplyCarouselEditorPreview(world, entity, carousel);
			});
		return;
	}

	// Play中にEditorPreviewも呼ばれる環境で、同じフレームを二重に進めない。
	if (editorPreviewPass) return;
	if (!std::isfinite(dt)) dt = 0.0f;
	dt = std::clamp(dt, 0.0f, 0.25f);

	const bool transitionBlocked = SceneManager::Instance().ShouldBlockInputForWorld(&world);
	world.View<cmp_StageSelectCarousel>([&](ECS::Entity entity, cmp_StageSelectCarousel& carousel)
		{
			UpdatePlayCarousel(world, entity, carousel, dt, transitionBlocked);
		});
}

void ECS::sys_StageSelectCarousel::Update(ECS::World& world, float dt)
{
	Apply(world, dt, false);
	world.View<cmp_StageSelectCarousel>([&](ECS::Entity, cmp_StageSelectCarousel& carousel)
		{
			SyncCrystalMeshVisibility(world, carousel);
			if (carousel.enabled && carousel.driveLockUi && carousel.lockWrapCrystal) EnsureLinkTextures();
		});
}

void ECS::sys_StageSelectCarousel::EditorPreview(ECS::World& world, float dt)
{
	Apply(world, dt, true);
	world.View<cmp_StageSelectCarousel>([&](ECS::Entity, cmp_StageSelectCarousel& carousel)
		{
			SyncCrystalMeshVisibility(world, carousel);
			if (carousel.enabled && carousel.driveLockUi && carousel.lockWrapCrystal) EnsureLinkTextures();
		});
}

void ECS::sys_StageSelectCarousel::ExportToEditor(ECS::World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	if (EditorRuntimeState::IsEditorUiVisible() && !EditorRuntimeState::IsPlayMode()) return;

	world.View<cmp_StageSelectCarousel>([&](ECS::Entity, cmp_StageSelectCarousel& carousel)
		{
			// 決定演出中は操作説明を消す。ドームが画面を覆っていく上に残ると浮いて見える。
			if (carousel.runtimeLayoutSuspended) return;
			DrawHint(carousel);
		});
}

namespace HRGen_sys_StageSelectCarousel
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageSelectCarousel);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_StageSelectCarousel>(); }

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

void Register_sys_StageSelectCarousel(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectCarousel, -17, &HRGen_sys_StageSelectCarousel::InstallFeature);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_StageSelectCarousel, &HRGen_sys_StageSelectCarousel::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageSelectCarousel::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageSelectCarousel::kTypeKey);
		host.Log(message.c_str());
	}
}
