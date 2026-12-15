#include "Pch.h"
#include "Scr/Game/Ui/sys_PersonaBackdrop.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Scr/Game/Ui/GameMenuShared.h"

// 背景のおばけ（ステージ選択）の反応。特定のEntityに属さないので、今のシーンでこのイベントの受信ノードを持つEntityへ送る。
// 音だけでなく、モーション・エフェクトをつなぐきっかけにも使える。
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostPoked, "Ghost.Poked", "おばけ: つつかれた", "Ghost", "背景のおばけをつついた時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostStroked, "Ghost.Stroked", "おばけ: なでられた", "Ghost", "背景のおばけをなでて、手が折り返した時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostHeart, "Ghost.Heart", "おばけ: ハートを出した", "Ghost", "喜びゲージが 1/3・2/3 を越えて、おばけが小さく喜んだ（ハートを出した）時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostLove, "Ghost.Love", "おばけ: 大喜び", "Ghost", "喜びゲージが満タンになって、おばけが大喜びした時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostGrumpy, "Ghost.Grumpy", "おばけ: 不機嫌になった", "Ghost", "つつかれすぎて、おばけが不機嫌になった時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostDizzy, "Ghost.Dizzy", "おばけ: 目を回した", "Ghost", "ぐるぐる回されて、おばけが目を回した時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGhostWake, "Ghost.Wake", "おばけ: 目を覚ました", "Ghost", "眠っていたおばけが目を覚ました時に発火します。")
#include "Framework/Core/AppMath.h"

#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Scr/Game/Shader/PersonaBackdropShader/PersonaBackdropShader.h"
#include "Scr/Game/Shader/PersonaCutInShader/PersonaCutInShader.h"
#include "Scr/Common/Shader/ModelCapture/ModelCaptureRenderer.h"
#include "Scr/Game/Shader/PersonaGhostFxShader/PersonaGhostFxShader.h"
#include "Scr/Game/Ui/PersonaGhostBrain.h"
#include "Scr/Game/Player/Face/PlayerFaceAtlas.h"
#include "Scr/Game/Ui/GameMenuShared.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Scene/SceneManager.h"
#include "Framework/Input/Key.h"
#include "Framework/Input/Mouse.h"

#include <imgui.h>

namespace ECS
{
	class sys_PersonaBackdrop::RuntimeShaderHolder
	{
	public:
		HRShader::PersonaBackdropShader shader;
		HRShader::PersonaCutInShader cutIn;
		HRShader::ModelCaptureRenderer capture;

		// ---- ふれあい ----
		PersonaGhostBrain brain;
		PersonaGhostBrain::Output brainOut;
		// 選択切り替え・決定は Advance の中で1回しか立たないので、脳の更新まで取っておく。
		bool pendingKick = false;
		bool pendingConfirm = false;
		float pendingKickDirection = 1.0f;
		// 当たり判定用に、前のフレームに描いた位置を覚えておく。
		DirectX::XMFLOAT2 drawnCenter{ -0.58f, -0.11f };
		float drawnHeight = 0.46f;
		float drawnRotation = 0.0f;
		bool drawnVisible = false;
		// シーン遷移中など、このワールドへの入力が止められている。
		bool sceneInputBlocked = false;

		// 切り抜きに描くモデル。シーンの3Dとは別に、このSystemだけが持って動かす。
		std::string modelPath;
		std::string extraAnimationPath;
		bool modelLoadFailed = false;
		std::shared_ptr<ModelData> modelData;
		std::unique_ptr<ModelWork> model;
		std::string idleName;
		std::string kickName;
		std::string confirmName;
		int idleIndex = -1;
		int kickIndex = -1;
		int confirmIndex = -1;
		float kickHoldSeconds = 0.0f;
		bool confirmPlaying = false;

		// ふれあいのモーション。待機（Idle）は流しっぱなしにして、反応は「重ねるレイヤー」で足す。
		// レイヤーは回転だけを重ねる（位置は重ねない）ので、モーションに移動が入っていても瞬間移動しない。
		std::string pokeName, grumpyName, pettedName, dizzyName, strokeName;
		int pokeIndex = -1;
		int grumpyIndex = -1;
		int pettedIndex = -1;
		int dizzyIndex = -1;
		int strokeIndex = -1;      // PetStroke（手の位置で再生位置を動かす）
		enum class Layer { None, OneShot, Kick, Stroke, Sustain };
		Layer layer = Layer::None;
		int sustainIndex = -1;     // 今重ねている、気分の間ずっと流すモーション
		int baseIndex = -1;        // 今流している待機（Idle、なでられ中は喜んで揺れる Pet）
		// EditorPreview の間に来た選択・決定のきっかけ（PostUpdate で使う）
		bool modelPendingKick = false;
		bool modelPendingConfirm = false;

		// 枠を測り直す合図。モデルを読んだ時とカメラを回した時だけ立てる。
		bool refit = true;
		float fittedYaw = 0.0f;
		float fittedPitch = 0.0f;

		// ---- 表情（顔パーツのアトラスのセル。PlayerFaceAtlas.h）----
		PlayerFaceAtlas::Blinker faceBlinker;
		float faceHeartTimer = 0.0f;      // なでて喜びが溜まった瞬間に、少しだけ笑顔にする
		const ModelData* faceAppliedModel = nullptr;
		int faceAppliedCell = -1;

		// ---- 顔の位置（2D エフェクトの付け所）----
		// 顔パーツの「鼻」「こめかみ」に当たる頂点。モデルを読んだ時に UV から探す。
		int facePart = -1;
		int faceNoseVertex = -1;
		int faceTempleVertex = -1;
		// 前に描いた時の位置（ゴーストの中心からの相対。高さを1、+Yが下）。脳とエフェクトへ渡す。
		bool faceAnchorValid = false;
		DirectX::XMFLOAT2 faceNose{ 0.06f, -0.12f };
		DirectX::XMFLOAT2 faceTemple{ 0.24f, -0.27f };
		float faceSide = 1.0f;
	};
}

namespace
{
	// ---- ふれあいの粒の受け渡し ----
	// 背景（505）は2D UI（sys_RenderSprite2D = 510）より先に描くので、粒をそこで描くと
	// 上の帯（ステージ名のバー）に隠れてしまう。粒だけはここへ預けて、UIの後の sys_PersonaGhostFx で描く。
	struct GhostFxHandoff
	{
		bool valid = false;
		const ECS::World* world = nullptr;
		HRShader::PersonaGhostFxShader::Params params{};
		HRShader::PersonaGhostFxShader::TrailParams trail{};
		ID3D12DescriptorHeap* heap = nullptr;
		D3D12_GPU_DESCRIPTOR_HANDLE srv{};
	};
	GhostFxHandoff g_ghostFx;

	void QueueGhostFx(const HRShader::PersonaGhostFxShader::Params& params, const HRShader::PersonaGhostFxShader::TrailParams& trail,
		ID3D12DescriptorHeap* heap, D3D12_GPU_DESCRIPTOR_HANDLE srv)
	{
		// ポーズ中（ポーズメニュー・設定画面）はメニューの上にエフェクトを出さない。
		bool paused = false;
		try { paused = GamePauseState::IsStopPaused(); }
		catch (...) { paused = true; }
		if (paused || !heap || srv.ptr == 0) return;
		if (params.count <= 0 && trail.trailCount <= 0) return;
		g_ghostFx.params = params;
		g_ghostFx.trail = trail;
		g_ghostFx.heap = heap;
		g_ghostFx.srv = srv;
		g_ghostFx.valid = true;
	}

	float EaseOutBack01(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		const float c1 = 1.4f;
		const float c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}
}

ECS::sys_PersonaBackdrop::sys_PersonaBackdrop()
	: m_runtimeShader(std::make_unique<RuntimeShaderHolder>())
{
}

ECS::sys_PersonaBackdrop::~sys_PersonaBackdrop() = default;

void ECS::sys_PersonaBackdrop::Advance(World& world, float dt, bool playPass)
{
	if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
	dt = std::clamp(dt, 0.0f, 0.25f);

	if (playPass)
	{
		try { m_runtimeShader->sceneInputBlocked = SceneManager::Instance().ShouldBlockInputForWorld(&world); }
		catch (...) { m_runtimeShader->sceneInputBlocked = true; }
	}

	// ステージセレクトの状態。同じシーンに1つだけ置く前提なので、最初に見つかったものを使う。
	bool hasCarousel = false;
	int carouselIndex = -1;
	int carouselCount = 0;
	float worldSwitchTime = -1.0f;
	world.View<cmp_StageSelectCarousel>([&](Entity, cmp_StageSelectCarousel& carousel)
		{
			if (hasCarousel || !carousel.enabled) return;
			hasCarousel = true;
			carouselIndex = carousel.runtimeSelectedIndex;
			carouselCount = carousel.entryCount;
			worldSwitchTime = carousel.runtimeWorldSwitchTime;
		});

	bool transitionRunning = false;
	world.View<cmp_StageSelectDomeTransition>([&](Entity, cmp_StageSelectDomeTransition& transition)
		{
			if (transition.enabled && transition.mode == cmp_StageSelectDomeTransition::Mode::Select && transition.IsRunning())
			{
				transitionRunning = true;
			}
		});

	world.View<cmp_PersonaBackdrop>([&](Entity, cmp_PersonaBackdrop& backdrop)
		{
			backdrop.Sanitize();

			if (backdrop.reactToStageSelect)
			{
				if (hasCarousel)
				{
					// 初回は今の選択を覚えるだけにする。シーンに入った瞬間に輪が走らないように。
					if (backdrop.runtimeLastCarouselIndex >= 0 && backdrop.runtimeLastCarouselIndex != carouselIndex)
					{
						backdrop.TriggerSelectionKick();
						// 端から端へ回り込んだ時は、差が大きい方を逆向きと読む。
						int diff = carouselIndex - backdrop.runtimeLastCarouselIndex;
						if (carouselCount > 1 && std::abs(diff) > carouselCount / 2)
						{
							diff = (diff > 0) ? diff - carouselCount : diff + carouselCount;
						}
						backdrop.runtimeKickDirection = (diff >= 0) ? 1.0f : -1.0f;
					}
					backdrop.runtimeLastCarouselIndex = carouselIndex;
				}
				if (transitionRunning && !backdrop.runtimeTransitionWasRunning)
				{
					backdrop.TriggerFlash();
				}
			}
			const bool confirmedNow = backdrop.reactToStageSelect && transitionRunning && !backdrop.runtimeTransitionWasRunning;
			const bool kickedNow = backdrop.runtimeSelectionKick >= 1.0f;
			backdrop.runtimeTransitionWasRunning = transitionRunning;

			// ---- ワールド切り替えの影 ----
			{
				// 調整用の試し流し。本物の切り替え中はそちらを優先する。
				float shadowTime = worldSwitchTime;
				if (backdrop.runtimePreviewSwitchTime >= 0.0f || backdrop.previewWorldSwitchLoop)
				{
					if (backdrop.runtimePreviewSwitchTime < 0.0f) backdrop.runtimePreviewSwitchTime = 0.0f;
					backdrop.runtimePreviewSwitchTime += dt;
					// 繰り返す時は、終わってから少し間を置く。
					const float period = cmp_StageSelectCarousel::kWorldSwitchSeconds + 0.6f;
					if (backdrop.runtimePreviewSwitchTime >= period)
					{
						backdrop.runtimePreviewSwitchTime = backdrop.previewWorldSwitchLoop ? 0.0f : -1.0f;
					}
					if (shadowTime < 0.0f && backdrop.runtimePreviewSwitchTime >= 0.0f
						&& backdrop.runtimePreviewSwitchTime < cmp_StageSelectCarousel::kWorldSwitchSeconds)
					{
						shadowTime = backdrop.runtimePreviewSwitchTime;
					}
				}
				const cmp_StageSelectCarousel::WorldShadowPhase phase = backdrop.worldSwitchShadow
					? cmp_StageSelectCarousel::EvaluateWorldShadow(shadowTime)
					: cmp_StageSelectCarousel::WorldShadowPhase{};
				// 足元＝描いた正方形の下端あたり（枠は余白を14%持たせて測っている）。
				const float feetY = backdrop.ghostCenter.y + backdrop.ghostHeight * 0.44f;
				backdrop.runtimeFloodOrigin = { backdrop.ghostCenter.x, feetY };
				// 画面の一番遠い角まで届く半径。縁の揺れの分だけ余らせる。
				float farX = 0.0f, farY = 0.0f;
				{
					const float w = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
					const float h = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
					const float halfW = 0.5f * w / h;
					farX = (std::max)(std::fabs(-halfW - backdrop.ghostCenter.x), std::fabs(halfW - backdrop.ghostCenter.x));
					farY = (std::max)(std::fabs(-0.5f - feetY), std::fabs(0.5f - feetY));
				}
				const float reach = std::sqrt(farX * farX + farY * farY) * 1.12f + 0.05f;
				backdrop.runtimeFloodActive = phase.active;
				backdrop.runtimeFloodAmount = phase.flood;
				backdrop.runtimeFloodRadius = phase.flood * reach;
				backdrop.runtimeShadowSink = phase.sink;
				backdrop.runtimeShadowPool = phase.pool;
				backdrop.runtimeShadowRipple = phase.active ? phase.ripple : -1.0f;
			}

			if (backdrop.cutInEnabled)
			{
				// 先にふれあいの「中身」（気分・視線・跳ね・粒）を決め、それに合わせてモデルのモーションを選ぶ。
				AdvanceGhostBrain(backdrop, dt, playPass, kickedNow, confirmedNow, transitionRunning);
				AdvanceCutInModel(backdrop, dt, playPass, kickedNow, confirmedNow, transitionRunning);
			}

			// 決定演出中は背景を開いていく。演出が終わって戻った時は同じ速さで閉じる。
			const float openTarget = (backdrop.openOnStageTransition && transitionRunning) ? 1.0f : 0.0f;
			if (backdrop.transitionOpenSeconds <= 0.0001f)
			{
				backdrop.runtimeTransitionOpen = openTarget;
			}
			else
			{
				const float step = dt / backdrop.transitionOpenSeconds;
				const float diff = openTarget - backdrop.runtimeTransitionOpen;
				backdrop.runtimeTransitionOpen = (std::fabs(diff) <= step)
					? openTarget
					: backdrop.runtimeTransitionOpen + (diff > 0.0f ? step : -step);
			}

			backdrop.runtimeTime += dt;
			// ストライプもハーフトーンも時間をそのまま位相に使う。
			// 放置で値が伸び続けると float の精度が落ちて縞が震えるため、適当な周期で折り返す。
			if (backdrop.runtimeTime > 100000.0f)
			{
				backdrop.runtimeTime = std::fmod(backdrop.runtimeTime, 1000.0f);
			}

			// どちらも1から0へ落とすだけ。演出側はTriggerを叩くだけでよくなる。
			if (backdrop.runtimeSelectionKick > 0.0f)
			{
				const float step = (backdrop.selectionKickSeconds > 0.0001f)
					? (dt / backdrop.selectionKickSeconds)
					: 1.0f;
				backdrop.runtimeSelectionKick = (std::max)(backdrop.runtimeSelectionKick - step, 0.0f);
			}

			if (backdrop.runtimeFlash > 0.0f)
			{
				const float step = (backdrop.flashSeconds > 0.0001f)
					? (dt / backdrop.flashSeconds)
					: 1.0f;
				backdrop.runtimeFlash = (std::max)(backdrop.runtimeFlash - step, 0.0f);
			}
		});
}

void ECS::sys_PersonaBackdrop::PostUpdate(World& world, float dt)
{
	// つまみ式の時間操作中は Gameplay dt が0になる。背景はゲーム内時間と無関係なので、
	// その間も実時間で流し続ける。ここを合わせないと、時間を止めた瞬間に背景も固まる。
	if (GameSharedState::IsTimeManipulationActive())
	{
		dt = std::clamp(DELTA_TIME, 0.0f, 0.1f);
	}
	Advance(world, dt, true);
}

void ECS::sys_PersonaBackdrop::EditorPreview(World& world, float dt)
{
	// Play前でも色と模様を見ながら詰められるようにする。
	Advance(world, dt, false);
}

namespace
{
	// マウスの位置を、背景と同じ座標（画面中心が原点、縦を1、+Yが下）へ直す。
	// エディタ表示中は Game ウィンドウの中、そうでなければウィンドウ全体を画面とみなす。
	bool ResolvePointer(DirectX::XMFLOAT2& out)
	{
		if (!ImGui::GetCurrentContext()) return false;

		float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
		bool hovered = false;
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		bool resolved = false;
		if (EditorRuntimeState::IsEditorUiVisible())
		{
			const EditorRuntimeState::GameViewport vp = EditorRuntimeState::GetGameViewport();
			if (vp.IsValid())
			{
				x = vp.x; y = vp.y; w = vp.width; h = vp.height;
				hovered = vp.hovered;
				resolved = true;
			}
		}
		if (!resolved)
		{
			const ImGuiViewport* main = ImGui::GetMainViewport();
			x = main ? main->Pos.x : 0.0f;
			y = main ? main->Pos.y : 0.0f;
			w = main ? main->Size.x : ImGui::GetIO().DisplaySize.x;
			h = main ? main->Size.y : ImGui::GetIO().DisplaySize.y;
			hovered = true;
		}
		if (!hovered || w <= 1.0f || h <= 1.0f) return false;
		if (!std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return false;

		const float u = (mouse.x - x) / w;
		const float v = (mouse.y - y) / h;
		if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return false;

		const float dw = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
		const float dh = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
		out = { (u - 0.5f) * (dw / dh), v - 0.5f };
		return true;
	}
}

void ECS::sys_PersonaBackdrop::AdvanceGhostBrain(cmp_PersonaBackdrop& backdrop, float dt, bool playPass, bool kicked, bool confirmed, bool transitionRunning)
{
	auto& h = *m_runtimeShader;
	if (kicked)
	{
		h.pendingKick = true;
		h.pendingKickDirection = backdrop.runtimeKickDirection;
	}
	if (confirmed) h.pendingConfirm = true;

	bool simulating = false;
	try { simulating = EditorRuntimeState::ShouldRunGameSimulation(); }
	catch (...) { simulating = false; }
	// Play中は PostUpdate 側で1回だけ進める（EditorPreview も呼ばれる環境で二重に進めない）。
	if (!playPass && simulating) return;

	PersonaGhostBrain& brain = h.brain;

	// ---- エディタのテストボタン ----
	if (backdrop.runtimeDebugPoke) { brain.DebugPoke(); backdrop.runtimeDebugPoke = false; }
	if (backdrop.runtimeDebugPet) { brain.DebugPet(2.5f); backdrop.runtimeDebugPet = false; }
	if (backdrop.runtimeDebugMood >= 0)
	{
		const auto mood = static_cast<PersonaGhostBrain::Mood>(backdrop.runtimeDebugMood);
		const float seconds = (mood == PersonaGhostBrain::Mood::Sleeping || mood == PersonaGhostBrain::Mood::Normal) ? 0.0f : 3.0f;
		brain.DebugSetMood(mood, seconds);
		backdrop.runtimeDebugMood = -1;
	}

	PersonaGhostBrain::Input in{};
	in.dt = dt;
	in.time = backdrop.runtimeTime;
	in.interactionEnabled = backdrop.interactionEnabled;

	bool inputBlocked = !playPass || !simulating || h.sceneInputBlocked;
	if (!inputBlocked)
	{
		try { inputBlocked = GamePauseState::IsStopPaused() || GamePauseState::IsEditorPlayPaused(); }
		catch (...) { inputBlocked = true; }
	}
	in.acceptInput = !inputBlocked;

	if (in.acceptInput)
	{
		in.pointerValid = ResolvePointer(in.pointer);
		in.padActive = KEY.IsGamepadActive();
		if (ImGui::GetCurrentContext())
		{
			in.pointerDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
			in.pointerPressed = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
			in.pointerReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
		}
		in.padPetPressed = KEY.ControllerButtonOne(XINPUT_GAMEPAD_Y);
		in.padPetDown = KEY.ControllerButtonPush(XINPUT_GAMEPAD_Y);
		in.padPetReleased = KEY.ControllerButtonUp(XINPUT_GAMEPAD_Y);
		KEY.GetRightStick(in.rightStick.x, in.rightStick.y);

		const POINT mouseDelta = MOUSE.GetScreenDelta();
		const bool mouseMoved = mouseDelta.x != 0 || mouseDelta.y != 0;
		const float stick = std::fabs(in.rightStick.x) + std::fabs(in.rightStick.y);
		float lx = 0.0f, ly = 0.0f;
		KEY.GetLeftStick(lx, ly);
		in.anyActivity = KEY.AnyButtonOne() || mouseMoved || in.padPetDown || stick > 0.2f
			|| std::fabs(lx) + std::fabs(ly) > 0.2f;
	}

	in.ghostCenter = h.drawnCenter;
	in.ghostHeight = h.drawnHeight;
	in.ghostRotationDegrees = h.drawnRotation;
	in.kicked = h.pendingKick;
	in.kickDirection = h.pendingKickDirection;
	in.confirmed = h.pendingConfirm;
	in.transitionRunning = transitionRunning;
	in.hidden = !h.drawnVisible || backdrop.runtimeFloodActive;
	in.faceAnchorValid = h.faceAnchorValid;
	in.faceNose = h.faceNose;
	in.faceTemple = h.faceTemple;
	in.faceSide = h.faceSide;
	h.pendingKick = false;
	h.pendingConfirm = false;

	brain.Update(in, h.brainOut);
	// なでて喜びが 1/3・2/3 溜まった合図（ハートの音）で、一瞬笑顔にする。
	if (h.brainOut.sounds & PersonaGhostBrain::Sound_Heart) h.faceHeartTimer = 0.8f;
	backdrop.runtimeGhostMood = static_cast<int>(brain.GetMood());
	backdrop.runtimeGhostPointerOver = backdrop.interactionEnabled && !in.hidden && brain.IsPointerOver();
	backdrop.runtimeGhostPressed = backdrop.interactionEnabled && brain.IsPressingGhost();

	// ---- 音 ----
	const uint32_t sounds = h.brainOut.sounds;
	if (sounds != 0 && playPass)
	{
		// おばけの反応をイベントとして今のシーンへ送る。
		// 音はそのイベントの受信ノード（Audio.PlayCue）が出す。
		auto react = [&](uint32_t bit, const ::Debug::NodeGraph::ProgramSignalHandle& event)
		{
			if (sounds & bit) GameMenuUi::PlaySe(event);
		};
		react(PersonaGhostBrain::Sound_Poke, kGhostPoked);
		react(PersonaGhostBrain::Sound_Heart, kGhostHeart);
		react(PersonaGhostBrain::Sound_Grumpy, kGhostGrumpy);
		react(PersonaGhostBrain::Sound_Love, kGhostLove);
		react(PersonaGhostBrain::Sound_Wake, kGhostWake);
		react(PersonaGhostBrain::Sound_Dizzy, kGhostDizzy);
		react(PersonaGhostBrain::Sound_Stroke, kGhostStroked);
	}
}

namespace
{
	// ゴーストの気分から表情を決める。
	//   通常 → 通常（まばたき）/ 押している → ぎゅっ / 気づいた → わくわく / つつかれた → びっくり
	//   つつかれすぎ → ぷんぷん / なでられ中 → うっとり（喜びの区切りで一瞬笑顔）/ 大喜び → 笑顔
	//   目が回った → ぐるぐる目 / うとうと → ねむい / 眠っている → すやすや / 決定 → 笑顔
	PlayerFaceExpression ResolveGhostFace(const ECS::PersonaGhostBrain& brain, bool interact, bool confirmPlaying, float heartTimer)
	{
		using Mood = ECS::PersonaGhostBrain::Mood;
		if (confirmPlaying) return PlayerFaceExpression::Happy;
		if (!interact) return PlayerFaceExpression::Normal;
		switch (brain.GetMood())
		{
		case Mood::Notice: return PlayerFaceExpression::Excited;
		case Mood::Surprised: return PlayerFaceExpression::Surprised;
		case Mood::Grumpy: return PlayerFaceExpression::Angry;
		case Mood::Petted: return heartTimer > 0.0f ? PlayerFaceExpression::Happy : PlayerFaceExpression::Bliss;
		case Mood::Love: return PlayerFaceExpression::Happy;
		case Mood::Dizzy: return PlayerFaceExpression::Dead;
		case Mood::Sleepy: return PlayerFaceExpression::Sleepy;
		case Mood::Sleeping: return PlayerFaceExpression::Sleep;
		case Mood::Excited: return PlayerFaceExpression::Happy;
		case Mood::Normal:
		default:
			if (heartTimer > 0.0f) return PlayerFaceExpression::Happy;
			// 押したまま、まだ動かしていない（つつく／なでる前）。
			if (brain.IsPressingGhost()) return PlayerFaceExpression::Land;
			return PlayerFaceExpression::Normal;
		}
	}
}

void ECS::sys_PersonaBackdrop::UpdateGhostFace(RuntimeShaderHolder& h, bool interact, float dt)
{
	if (!h.modelData) return;
	if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
	h.faceHeartTimer = std::max(0.0f, h.faceHeartTimer - dt);

	PlayerFaceExpression face = ResolveGhostFace(h.brain, interact, h.confirmPlaying, h.faceHeartTimer);
	const bool closed = h.faceBlinker.Tick(dt);
	if (closed && face == PlayerFaceExpression::Normal) face = PlayerFaceExpression::Blink;

	const int part = PlayerFaceAtlas::ResolveFacePart(*h.modelData, -1);
	if (part < 0) return;   // 顔パーツの無い古いモデル
	const int cell = static_cast<int>(face);
	if (h.faceAppliedModel == h.modelData.get() && h.faceAppliedCell == cell) return;
	if (PlayerFaceAtlas::ApplyCell(*h.modelData, part, cell))
	{
		h.faceAppliedModel = h.modelData.get();
		h.faceAppliedCell = cell;
	}
}

void ECS::sys_PersonaBackdrop::AdvanceCutInModel(cmp_PersonaBackdrop& backdrop, float dt, bool playPass, bool kicked, bool confirmed, bool transitionRunning)
{
	auto& h = *m_runtimeShader;

	// Play中は PostUpdate 側だけで進める。EditorPreview でも進めると、1フレームに2回アニメーションが進み、
	// モーションが倍速になってカクついて見える。選択・決定のきっかけは次の PostUpdate まで取っておく。
	{
		bool simulating = false;
		try { simulating = EditorRuntimeState::ShouldRunGameSimulation(); }
		catch (...) { simulating = false; }
		if (!playPass && simulating)
		{
			h.modelPendingKick = h.modelPendingKick || kicked;
			h.modelPendingConfirm = h.modelPendingConfirm || confirmed;
			return;
		}
		kicked = kicked || h.modelPendingKick;
		confirmed = confirmed || h.modelPendingConfirm;
		h.modelPendingKick = false;
		h.modelPendingConfirm = false;
	}

	// ---- 読み込み ----
	// パスが変わった時だけ読み直す。読めなかったパスは、変わるまで再挑戦しない。
	if (backdrop.cutInModelPath != h.modelPath || backdrop.extraAnimationPath != h.extraAnimationPath)
	{
		h.modelPath = backdrop.cutInModelPath;
		h.extraAnimationPath = backdrop.extraAnimationPath;
		h.modelLoadFailed = false;
		h.model.reset();
		h.modelData.reset();
		h.idleName.clear();
		h.kickName.clear();
		h.confirmName.clear();
		try
		{
			if (!h.modelPath.empty())
			{
				h.modelData = AssetsDX12::Instance().LoadModel(Win32PathUtils::Utf8ToFsPath(h.modelPath));
			}
		}
		catch (...)
		{
			h.modelData.reset();
		}
		// 追加モーション（なでられ "Pet" など）を足す。読み込んだモデルは他の場所と共有しているので、
		// 写しを作ってそちらへ足す。足せなかった時は元のモデルのまま使う。
		if (h.modelData && !h.extraAnimationPath.empty())
		{
			try
			{
				auto withExtra = std::make_shared<ModelData>(*h.modelData);
				ModelData::AnimationImportOptions options{};
				options.replaceExisting = false;
				// 位置も入れる（Pet は待機の上下の揺れも持っているので、待機と差し替えても体が跳ねない）
				options.includeTranslation = true;
				options.includeRotation = true;
				options.includeScale = false;
				options.keepRootMotion = false;
				options.overwriteDuplicateNames = true;
				ModelData::AnimationImportReport report{};
				if (withExtra->ImportAnimationsFromGltf(h.extraAnimationPath, options, &report) && report.importedClipCount + report.replacedClipCount > 0)
				{
					h.modelData = withExtra;
				}
			}
			catch (...) {}
		}
		// 表情で顔パーツの UV を書き換えるので、読み込みキャッシュと共有していない写しにする
		// （共有したまま書き換えると、ステージのプレイヤーやタイトルのゴーストの顔まで変わる）。
		if (h.modelData && h.modelData.use_count() > 1)
		{
			try { h.modelData = std::make_shared<ModelData>(*h.modelData); }
			catch (...) {}
		}
		h.faceAppliedModel = nullptr;
		h.faceAppliedCell = -1;
		if (h.modelData)
		{
			h.model = std::make_unique<ModelWork>(h.modelData);
			// 2D エフェクトの付け所（鼻・こめかみ）の頂点を、顔パーツの UV から探す。
			h.facePart = PlayerFaceAtlas::ResolveFacePart(*h.modelData, -1);
			h.faceNoseVertex = PlayerFaceAtlas::FindFaceVertex(*h.modelData, h.facePart, PlayerFaceAtlas::kNoseUv);
			h.faceTempleVertex = PlayerFaceAtlas::FindFaceVertex(*h.modelData, h.facePart, PlayerFaceAtlas::kTempleUv);
			h.faceAnchorValid = false;
			h.refit = true;
		}
		else
		{
			h.modelLoadFailed = true;
		}
	}
	if (!h.model) return;

	// モーション名が変わったら引き直す。待機は最初から流しておく。
	if (backdrop.cutInIdleAnimation != h.idleName || backdrop.cutInKickAnimation != h.kickName
		|| backdrop.cutInConfirmAnimation != h.confirmName
		|| backdrop.pokeAnimation != h.pokeName || backdrop.grumpyAnimation != h.grumpyName
		|| backdrop.pettedAnimation != h.pettedName || backdrop.dizzyAnimation != h.dizzyName
		|| backdrop.strokeAnimation != h.strokeName)
	{
		auto find = [&](const std::string& name) { return name.empty() ? -1 : h.model->FindAnimation(name); };
		h.idleName = backdrop.cutInIdleAnimation;
		h.kickName = backdrop.cutInKickAnimation;
		h.confirmName = backdrop.cutInConfirmAnimation;
		h.pokeName = backdrop.pokeAnimation;
		h.grumpyName = backdrop.grumpyAnimation;
		h.pettedName = backdrop.pettedAnimation;
		h.dizzyName = backdrop.dizzyAnimation;
		h.strokeName = backdrop.strokeAnimation;
		h.idleIndex = find(h.idleName);
		h.kickIndex = find(h.kickName);
		h.confirmIndex = find(h.confirmName);
		h.pokeIndex = find(h.pokeName);
		h.grumpyIndex = find(h.grumpyName);
		h.pettedIndex = find(h.pettedName);
		h.dizzyIndex = find(h.dizzyName);
		h.strokeIndex = find(h.strokeName);
		h.kickHoldSeconds = 0.0f;
		h.confirmPlaying = false;
		h.model->StopAnimationLayer(0.0f);
		h.layer = RuntimeShaderHolder::Layer::None;
		h.sustainIndex = -1;
		h.baseIndex = h.idleIndex;
		if (h.idleIndex >= 0) h.model->PlayAnimation(h.idleIndex, true);
		h.refit = true;
	}

	UpdateGhostFace(h, backdrop.interactionEnabled, dt);

	using Layer = RuntimeShaderHolder::Layer;
	auto playLayer = [&](int index, bool loop, float weight, float blendIn, float blendOut) -> bool
	{
		if (index < 0) return false;
		ModelWork::AnimationLayerDesc desc{};
		desc.animationIndex = index;
		desc.loop = loop;
		desc.weight = weight;
		desc.blendInSeconds = blendIn;
		desc.blendOutSeconds = blendOut;
		// 背骨から上（首・頭）と裾だけへ、回転だけを重ねる。
		// ルート（Bip001）は重ねない: Attack1 / StageClear などはルートごと170°以上回るので、重ねると逆さまに見える。
		// 位置も重ねない: モーションの移動が入ると瞬間移動して見える。
		desc.rootBoneNames = { "Bip001 Spine", "Bip001 Xtra01" };
		desc.maskFeatherDepth = 0;
		desc.blendTranslation = false;
		desc.blendRotation = true;
		desc.blendScale = false;
		return h.model->PlayAnimationLayer(desc);
	};
	auto stopLayer = [&](float blendOut)
	{
		if (h.model->IsAnimationLayerActive()) h.model->StopAnimationLayer(blendOut);
		h.layer = Layer::None;
		h.sustainIndex = -1;
	};

	// ---- 待機の速さ（眠い時はゆっくり）----
	const bool interact = backdrop.interactionEnabled;
	if (!h.confirmPlaying) h.model->SetAnimationSpeed(interact ? h.brainOut.animationSpeed : 1.0f);

	// 脳が立てたモーションのきっかけは1回だけ読む
	const uint32_t motions = interact ? h.brainOut.motions : 0u;
	h.brainOut.motions = 0u;

	// ---- 決定演出（待機そのものを差し替える。シーン遷移の動きなので、移動ごと流す）----
	if (confirmed && h.confirmIndex >= 0)
	{
		stopLayer(0.12f);
		h.model->SetAnimationSpeed(1.0f);
		h.model->PlayAnimationCrossFade(h.confirmIndex, false, 0.0f, 0.12f);
		h.confirmPlaying = true;
		h.kickHoldSeconds = 0.0f;
		h.baseIndex = h.confirmIndex;
	}
	else if (h.confirmPlaying && !transitionRunning)
	{
		// 決定演出から戻ってきた時（ロック中など）は待機へゆっくり戻す。
		h.confirmPlaying = false;
		if (h.idleIndex >= 0) h.model->PlayAnimationCrossFade(h.idleIndex, true, 0.0f, 0.35f);
		h.baseIndex = h.idleIndex;
	}

	// ---- 待機そのもの ----
	// なでられ中・大喜びの間は、待機の代わりに「喜んで揺れる」Pet を流す（速さはゲージの溜まりで上がる）。
	// その上へ、手に合わせて傾く PetStroke を半分くらいの強さで重ねるので、喜ぶ揺れと手の手応えが両方見える。
	if (!h.confirmPlaying)
	{
		int wantBase = h.idleIndex;
		if (interact && h.pettedIndex >= 0)
		{
			using Mood = PersonaGhostBrain::Mood;
			const Mood mood = h.brain.GetMood();
			if (mood == Mood::Petted || mood == Mood::Love) wantBase = h.pettedIndex;
		}
		if (wantBase >= 0 && wantBase != h.baseIndex)
		{
			h.model->PlayAnimationCrossFade(wantBase, true, 0.0f, 0.35f);
			h.baseIndex = wantBase;
		}
	}

	if (!h.confirmPlaying)
	{
		// ---- 一発もの（つつかれた・怒った）----
		if ((motions & PersonaGhostBrain::Motion_Grumpy) && playLayer(h.grumpyIndex, false, 1.0f, 0.10f, 0.35f))
		{
			h.layer = Layer::OneShot;
			h.sustainIndex = -1;
		}
		else if ((motions & PersonaGhostBrain::Motion_Poke) && playLayer(h.pokeIndex, false, 1.0f, 0.06f, 0.30f))
		{
			h.layer = Layer::OneShot;
			h.sustainIndex = -1;
		}
		else if (kicked && h.layer == Layer::None && playLayer(h.kickIndex, true, 0.8f, 0.10f, 0.30f))
		{
			// 選択を変えた瞬間だけ前へ出る動きを少し重ねる
			h.layer = Layer::Kick;
			h.kickHoldSeconds = (std::max)(backdrop.selectionKickSeconds, 0.2f) + 0.15f;
		}

		if (h.layer == Layer::OneShot && (!h.model->IsAnimationLayerActive() || h.model->IsAnimationLayerFinished()))
		{
			// 終わり際は ModelWork が自然に抜いてくれる。抜け切ったら次を選べるようにする。
			h.layer = Layer::None;
		}
		if (h.layer == Layer::Kick)
		{
			h.kickHoldSeconds -= dt;
			if (h.kickHoldSeconds <= 0.0f) stopLayer(0.30f);
		}

		// ---- なでている手に合わせる ----
		// PetStroke は時間で流さず、再生位置 = 手の左右の位置（先頭: 左端 / 末尾: 右端）として使う。
		// 手の位置は脳の ばね で少し遅れて追うので、頭は手に押されるように傾き、止めると揺り戻す。
		const float petAmount = interact ? h.brainOut.petAmount : 0.0f;
		const auto& data = h.model->GetData();
		if (h.layer != Layer::OneShot && petAmount > 0.01f && h.strokeIndex >= 0 && data
			&& h.strokeIndex < static_cast<int>(data->GetAnimations().size()))
		{
			float hand = std::clamp(h.brainOut.petHand, -1.0f, 1.0f);
			if (backdrop.mirrorStrokeDirection) hand = -hand;
			const float duration = data->GetAnimations()[static_cast<size_t>(h.strokeIndex)].duration;
			ModelWork::AnimationLayerDesc desc{};
			desc.animationIndex = h.strokeIndex;
			desc.loop = false;
			desc.holdLastFrame = true;  // 端で止めたまま（自動で抜けない）
			desc.speed = 0.0f;          // 再生位置はこちらで毎フレーム決める
			desc.startTime = (hand * 0.5f + 0.5f) * (std::max)(duration - 0.001f, 0.0f);
			// 下で流れている喜ぶ揺れ（Pet）が透けて見えるように、全部は上書きしない。
			// 触れ始め・離した後のなじませは脳の側で滑らかにしてある。
			desc.weight = petAmount * backdrop.strokeWeight;
			desc.blendInSeconds = 0.0f;
			desc.blendOutSeconds = 0.25f;
			desc.rootBoneNames = { "Bip001 Spine", "Bip001 Xtra01" };
			desc.maskFeatherDepth = 0;
			desc.blendTranslation = false;
			desc.blendRotation = true;
			desc.blendScale = false;
			if (h.model->PlayAnimationLayer(desc))
			{
				h.layer = Layer::Stroke;
				h.sustainIndex = -1;
				h.kickHoldSeconds = 0.0f;
			}
		}
		else if (h.layer == Layer::Stroke)
		{
			stopLayer(0.25f);
		}

		// ---- 気分の間ずっと重ねるもの（目が回った）----
		int sustain = -1;
		float sustainWeight = 0.7f;
		if (interact)
		{
			using Mood = PersonaGhostBrain::Mood;
			switch (h.brain.GetMood())
			{
			// なでられ中・大喜びは待機そのものを Pet にしているので、ここでは重ねない
			case Mood::Dizzy: sustain = h.dizzyIndex; sustainWeight = 0.6f; break;
			default: break;
			}
		}
		if (h.layer == Layer::None || h.layer == Layer::Sustain)
		{
			if (sustain != h.sustainIndex)
			{
				if (sustain >= 0 && playLayer(sustain, true, sustainWeight, 0.35f, 0.45f))
				{
					h.layer = Layer::Sustain;
					h.sustainIndex = sustain;
				}
				else if (h.layer == Layer::Sustain)
				{
					stopLayer(0.40f);
				}
			}
		}
	}

	h.model->Update(dt);
}

namespace
{
	// 主役の動きに関係しない見た目の設定 (版面・光・トーン・縁取り・窓・色・影の演出) を Shader の Params へ写す。
	void ApplyCutInStyle(const ECS::cmp_PersonaBackdrop& backdrop, float windowHalfHeight, bool floodActive, HRShader::PersonaCutInShader::Params& p)
	{
		p.plateTop = backdrop.plateTop;
		p.plateLineWidth = backdrop.plateLineWidth;
		p.plateStrength = backdrop.plateStrength;
		p.calmStart = backdrop.calmStart;
		p.calmEnd = backdrop.calmEnd;

		p.sunPosition = backdrop.sunPosition;
		p.beamHalfAngleDegrees = backdrop.beamHalfAngleDegrees;
		p.beamStrength = backdrop.beamStrength;
		p.beamSlats = backdrop.beamSlats;
		p.windowBeamKeep = backdrop.windowBeamKeep;

		p.inkThreshold = backdrop.inkThreshold;
		p.darkThreshold = backdrop.darkThreshold;
		p.lightThreshold = backdrop.lightThreshold;
		p.halftoneScale = backdrop.cutInHalftoneScale;
		p.fresnelRim = backdrop.fresnelRim;

		p.outlineWidth = backdrop.outlineWidth;
		p.rimWidth = backdrop.rimWidth;
		p.dropOffset = backdrop.dropOffset;
		p.dropStrength = backdrop.dropStrength;

		p.kick = backdrop.runtimeSelectionKick;
		p.kickDirection = backdrop.runtimeKickDirection;
		p.trailStrength = backdrop.trailStrength;
		p.flash = backdrop.runtimeFlash;

		p.windowHalfHeight = windowHalfHeight;
		p.windowCenterY = backdrop.windowCenterY;
		p.windowAngleDegrees = backdrop.windowAngleDegrees;
		p.windowEdgeWidth = backdrop.windowEdgeWidth;
		p.windowJag = backdrop.windowJag;

		p.plateColor = backdrop.plateColor;
		p.floodOrigin = backdrop.runtimeFloodOrigin;
		p.floodRadius = floodActive ? backdrop.runtimeFloodRadius : 0.0f;
		p.poolRadiusX = floodActive ? backdrop.ghostHeight * 0.36f * backdrop.runtimeShadowPool : 0.0f;
		p.poolRadiusY = p.poolRadiusX * 0.22f;
		p.ripple = floodActive ? backdrop.runtimeShadowRipple : -1.0f;
		p.clipAtPool = floodActive && backdrop.runtimeShadowPool > 0.0001f;
		p.floodColor = backdrop.floodColor;
		p.inkColor = backdrop.ghostInkColor;
		p.darkColor = backdrop.ghostDarkColor;
		p.midColor = backdrop.ghostMidColor;
		p.lightColor = backdrop.ghostLightColor;
		p.outlineColor = backdrop.outlineColor;
		p.rimColor = backdrop.rimColor;
		p.accentColor = backdrop.dropColor;
		p.beamColor = backdrop.beamColor;
		p.echoColor = backdrop.echoColor;
	}

	// 主役と壁の影の位置・大きさ・傾き。入り・浮遊・選択時の跳ね・決定時の吸い込み・影への沈みを重ねる。
	void ApplyCutInGhostMotion(const ECS::cmp_PersonaBackdrop& backdrop, float openEased, bool floodActive, float intro,
		HRShader::PersonaCutInShader::Params& p, float bobScale = 1.0f)
	{
		constexpr float kPi = kAppPi;
		constexpr float kTwoPi = 2.0f * kPi;
		const float time = backdrop.runtimeTime;

		// 浮遊。上下と傾きの周期をずらして、機械的な往復に見せない。
		const float bob = std::sin(time * kTwoPi * backdrop.ghostBobHz) * backdrop.ghostBobAmplitude * bobScale;
		const float sway = std::sin(time * kTwoPi * backdrop.ghostBobHz * 0.63f + 1.1f) * backdrop.ghostSwayDegrees;
		// 選択切り替え: 進む向きへ跳ねて戻る。kick は1から0へ落ちるので、sin で山を作る。
		const float kickPush = std::sin(backdrop.runtimeSelectionKick * kPi) * backdrop.ghostKickDistance * backdrop.runtimeKickDirection;

		// 決定演出では主役が画面の中央（選んだステージ）へ吸い込まれていく。
		const float dive = openEased;
		const float introOffset = (1.0f - intro) * -0.75f;
		p.ghostCenter = {
			backdrop.ghostCenter.x + introOffset + kickPush - backdrop.ghostCenter.x * dive * 0.6f,
			backdrop.ghostCenter.y + bob - backdrop.ghostCenter.y * dive * 0.6f };
		p.ghostHeight = backdrop.ghostHeight * (1.0f - 0.35f * dive);
		// 影へ沈む: 足元の面の下へ、Sink Depth ぶん下げる。面より下は描かない（PoolClip）。
		const float sink = floodActive ? backdrop.runtimeShadowSink : 0.0f;
		p.ghostCenter.y += sink * backdrop.ghostHeight * backdrop.sinkDepth;
		// 沈み切っている間は描かない。モーションで角が跳ねても面の上へ出ないように。
		if (sink >= 0.999f) p.hasGhost = false;
		// 跳ねる向きへ少し前のめりにする。
		p.ghostRotationDegrees = backdrop.ghostRotationDegrees + sway + kickPush * 120.0f;

		// 壁の影は、光源→主役の向きの先へ落とす。主役が浮くと影も少し遅れてついてくる。
		float dx = backdrop.ghostCenter.x - backdrop.sunPosition.x;
		float dy = backdrop.ghostCenter.y - backdrop.sunPosition.y;
		const float len = std::sqrt(dx * dx + dy * dy);
		if (len > 1.0e-4f) { dx /= len; dy /= len; }
		p.echoCenter = {
			backdrop.ghostCenter.x + dx * backdrop.echoDistance + backdrop.echoOffset.x + kickPush * 0.4f,
			backdrop.ghostCenter.y + dy * backdrop.echoDistance + backdrop.echoOffset.y + bob * 0.6f };
		p.echoHeight = backdrop.echoHeight;
		p.echoRotationDegrees = backdrop.echoRotationDegrees - sway * 0.5f;
		p.echoStrength = backdrop.echoStrength * (1.0f - sink);
		p.echoWindowKeep = backdrop.echoWindowKeep;
	}
}

void ECS::sys_PersonaBackdrop::DrawCutIn(const cmp_PersonaBackdrop& backdrop, float windowHalfHeight, float openEased)
{
	auto& h = *m_runtimeShader;
	h.drawnVisible = false;
	const bool drawGhost = backdrop.cutInEnabled && h.model;
	const bool floodActive = backdrop.runtimeFloodActive;
	if (!drawGhost && !floodActive) return;

	const float time = backdrop.runtimeTime;
	// 入り: 左の画面外から滑り込み、少し行き過ぎて戻る。
	const float introSeconds = backdrop.ghostIntroSeconds;
	const float intro = (introSeconds > 0.0001f) ? EaseOutBack01(time / introSeconds) : 1.0f;
	const float introAlpha = (introSeconds > 0.0001f) ? std::clamp(time / (introSeconds * 0.4f), 0.0f, 1.0f) : 1.0f;

	HRShader::PersonaCutInShader::Params p{};
	p.time = time;
	// 影の演出中は、主役を消していても影だけは出す。
	p.opacity = floodActive
		? backdrop.opacity * (1.0f - openEased)
		: backdrop.opacity * backdrop.cutInOpacity * introAlpha * (1.0f - openEased);
	if (p.opacity <= 0.001f) return;
	p.hasGhost = drawGhost && backdrop.cutInOpacity * introAlpha > 0.001f;
	const PersonaGhostBrain::Output& brain = h.brainOut;
	ApplyCutInGhostMotion(backdrop, openEased, floodActive, intro, p, backdrop.interactionEnabled ? brain.bobScale : 1.0f);
	ApplyCutInStyle(backdrop, windowHalfHeight, floodActive, p);

	// ---- ふれあい（3Dモデル）----
	// 跳ね・傾き・伸び縮み・カーソル反応のフチは版面側で、顔の向きはカメラを回して付ける。
	const bool interact3D = backdrop.interactionEnabled;
	if (interact3D)
	{
		p.ghostCenter.x += brain.offset.x;
		p.ghostCenter.y += brain.offset.y;
		p.ghostRotationDegrees += brain.rotationDegrees;
		p.echoCenter.x += brain.offset.x * 0.4f;
		p.echoCenter.y += brain.offset.y * 0.4f;
		p.squashX = brain.squashX;
		p.squashY = brain.squashY;
		p.hover = brain.hover;
	}

	// ---- モデルをその場で描く ----
	// 光は版面の光源と同じ向きから当てる。画面上の向き（+Yが下）をカメラ基準（+Yが上）へ直し、
	// 少し手前から当てて正面が真っ暗にならないようにする。
	HRShader::ModelCaptureRenderer::View view{};
	view.yawDegrees = backdrop.captureYawDegrees;
	view.pitchDegrees = backdrop.capturePitchDegrees;
	// 顔パーツ（表情アトラス）の瞳・ほっぺの色は版面にも残す。
	view.colorPart = h.facePart;
	// カーソルの方へ向く分。枠の測り直しの判定には入れない（向くたびに大きさが揺れるため）。
	float gazeYaw = 0.0f;
	float gazePitch = 0.0f;
	if (interact3D)
	{
		// yaw を減らすとモデルは画面の右を向く。ふだんの視線（ステージの方 = 0.45 * 0.75）の時に
		// Capture Yaw そのままになるよう、そこからの差だけ回す。
		constexpr float kNeutralAngleX = 0.45f * 0.75f;
		constexpr float kNeutralAngleY = 0.05f * 0.6f;
		gazeYaw = -(brain.angleX - kNeutralAngleX) * backdrop.gazeYawDegrees;
		gazePitch = (brain.angleY - kNeutralAngleY) * backdrop.gazePitchDegrees;
	}
	{
		float lx = backdrop.sunPosition.x - p.ghostCenter.x;
		float ly = backdrop.sunPosition.y - p.ghostCenter.y;
		const float len = std::sqrt(lx * lx + ly * ly);
		if (len > 1.0e-4f) { lx /= len; ly /= len; }
		view.lightFrom = { lx, -ly, -0.3f };
	}

	// 影だけ描く時も、読む先（描画先の SRV）は要るので用意だけはしておく。
	if (!h.capture.EnsureReady(static_cast<uint32_t>(backdrop.captureResolution))) return;
	if (p.hasGhost)
	{
		const bool cameraMoved = std::fabs(h.fittedYaw - view.yawDegrees) > 0.01f || std::fabs(h.fittedPitch - view.pitchDegrees) > 0.01f;
		bool rendered = false;
		if (h.refit || cameraMoved || std::fabs(gazeYaw) + std::fabs(gazePitch) < 0.01f)
		{
			// 枠は基準の向きで測る
			rendered = h.capture.Render(*h.model, view, h.refit || cameraMoved);
			if (rendered && (std::fabs(gazeYaw) + std::fabs(gazePitch) >= 0.01f))
			{
				HRShader::ModelCaptureRenderer::View turned = view;
				turned.yawDegrees += gazeYaw;
				turned.pitchDegrees += gazePitch;
				rendered = h.capture.Render(*h.model, turned, false);
			}
		}
		else
		{
			HRShader::ModelCaptureRenderer::View turned = view;
			turned.yawDegrees += gazeYaw;
			turned.pitchDegrees += gazePitch;
			rendered = h.capture.Render(*h.model, turned, false);
		}
		if (rendered)
		{
			h.refit = false;
			h.fittedYaw = view.yawDegrees;
			h.fittedPitch = view.pitchDegrees;
		}

		// 顔の位置を、描いたモデルから求める。描画先の UV → 切り抜きの伸び縮み・傾きを戻して、ゴーストの中心からの相対へ。
		// （PersonaCutIn の SpriteUV / SquashUV の逆）
		h.faceAnchorValid = false;
		if (rendered && h.facePart >= 0 && h.faceNoseVertex >= 0 && h.faceTempleVertex >= 0)
		{
			DirectX::XMFLOAT2 qn{}, qt{};
			if (h.capture.ProjectVertex(*h.model, static_cast<size_t>(h.facePart), static_cast<size_t>(h.faceNoseVertex), qn) &&
				h.capture.ProjectVertex(*h.model, static_cast<size_t>(h.facePart), static_cast<size_t>(h.faceTempleVertex), qt))
			{
				const float sx = (std::max)(p.squashX, 0.3f);
				const float sy = (std::max)(p.squashY, 0.3f);
				const float rot = p.ghostRotationDegrees * (kAppPi / 180.0f);
				const float cr = std::cos(rot), sr = std::sin(rot);
				auto toGhost = [&](const DirectX::XMFLOAT2& q)
				{
					const float lx = (q.x - 0.5f) * sx;
					const float ly = (q.y - 0.94f) * sy + 0.94f - 0.5f;
					return DirectX::XMFLOAT2{ lx * cr - ly * sr, lx * sr + ly * cr };
				};
				h.faceNose = toGhost(qn);
				h.faceTemple = toGhost(qt);
				h.faceSide = (h.faceTemple.x >= h.faceNose.x) ? 1.0f : -1.0f;
				h.faceAnchorValid = std::isfinite(h.faceNose.x) && std::isfinite(h.faceNose.y) &&
					std::isfinite(h.faceTemple.x) && std::isfinite(h.faceTemple.y);
			}
		}
		else
		{
			p.hasGhost = false;
		}
	}

	h.drawnCenter = p.ghostCenter;
	h.drawnHeight = p.ghostHeight;
	h.drawnRotation = p.ghostRotationDegrees;
	h.drawnVisible = p.hasGhost && openEased < 0.01f;
	if (!p.hasGhost && !floodActive) return;

	h.cutIn.Draw(p, h.capture.GetSrvHeap(), h.capture.GetSrv());

	// 人魂・Zzz・怒りマークなどの粒と、なでた軌跡。
	// 上の帯などの2D UIより手前に出すため、描くのは sys_PersonaGhostFx（518）
	if (interact3D && p.hasGhost)
	{
		HRShader::PersonaGhostFxShader::Params pp{};
		pp.time = time;
		pp.opacity = p.opacity;
		pp.center = p.ghostCenter;
		pp.height = p.ghostHeight;
		pp.wispColor = backdrop.heartColor;
		pp.sparkleColor = backdrop.sparkleColor;
		pp.inkColor = p.inkColor;
		pp.particles = brain.particles;
		pp.count = brain.particleCount;
		if (h.faceAnchorValid)
			HRShader::GhostNoseBubble::Append(pp, brain.bubble, brain.bubblePop, h.faceNose, h.faceSide);

		HRShader::PersonaGhostFxShader::TrailParams tp{};
		tp.time = time;
		tp.opacity = p.opacity;
		tp.trailColor = backdrop.trailColor;
		tp.trail = brain.trail;
		tp.trailCount = brain.trailCount;
		QueueGhostFx(pp, tp, h.capture.GetSrvHeap(), h.capture.GetSrv());
	}
}

void ECS::sys_PersonaBackdrop::DrawSprite2D(World& world)
{
	g_ghostFx.valid = false;
	g_ghostFx.world = &world;
	if (!m_runtimeShader) return;

	world.View<cmp_PersonaBackdrop>([&](Entity, cmp_PersonaBackdrop& backdrop)
		{
			if (!backdrop.enabled) return;

			// 開く進みは ease-in で効かせる。フラッシュが抜けるまでは背景を残しておきたい。
			const float open = std::clamp(backdrop.runtimeTransitionOpen, 0.0f, 1.0f);
			const float openEased = open * open;
			const float opacity = backdrop.opacity * (1.0f - openEased);
			if (opacity <= 0.001f) return;

			HRShader::PersonaBackdropShader::Params params{};
			params.time = backdrop.runtimeTime;
			params.opacity = opacity;

			params.stripeAngleDegrees = backdrop.stripeAngleDegrees;
			params.stripeWidth = backdrop.stripeWidth;
			params.stripeScrollSpeed = backdrop.stripeScrollSpeed;
			params.stripeSoftness = backdrop.stripeSoftness;
			params.stripeStrength = backdrop.stripeStrength;

			params.halftoneScale = backdrop.halftoneScale;
			params.halftoneStrength = backdrop.halftoneStrength;
			params.halftoneScrollSpeed = backdrop.halftoneScrollSpeed;

			params.burstStrength = backdrop.burstStrength;
			params.burstSpinSpeed = backdrop.burstSpinSpeed;
			params.burstCenterX = backdrop.burstCenterX;
			params.burstCenterY = backdrop.burstCenterY;
			params.rayCount = backdrop.rayCount;

			params.vignetteStrength = backdrop.vignetteStrength;
			params.grainStrength = backdrop.grainStrength;

			params.holeRadius = backdrop.holeRadius;
			params.holeSoftness = backdrop.holeSoftness;

			// 窓は開く進みに合わせて上下へ押し広げる。
			params.windowHalfHeight = (backdrop.windowHalfHeight > 0.0001f)
				? backdrop.windowHalfHeight + openEased * 1.2f
				: 0.0f;
			params.windowCenterY = backdrop.windowCenterY;
			params.windowAngleDegrees = backdrop.windowAngleDegrees;
			params.windowSoftness = backdrop.windowSoftness;
			params.windowEdgeWidth = backdrop.windowEdgeWidth;
			params.windowJag = backdrop.windowJag;
			params.windowTintStrength = backdrop.windowTintStrength;

			params.selectionKick = backdrop.runtimeSelectionKick;
			params.flashPulse = backdrop.runtimeFlash;

			params.backColor = backdrop.backColor;
			params.stripeColor = backdrop.stripeColor;
			params.halftoneColor = backdrop.halftoneColor;
			params.accentColor = backdrop.accentColor;
			params.flashColor = backdrop.flashColor;

			m_runtimeShader->shader.Draw(params);

			const bool floodVisible = backdrop.runtimeFloodActive
				&& (backdrop.runtimeFloodRadius > 0.0001f || backdrop.runtimeShadowPool > 0.0001f);
			if ((backdrop.cutInEnabled && backdrop.cutInOpacity > 0.001f) || floodVisible)
			{
				DrawCutIn(backdrop, params.windowHalfHeight, openEased);
			}
		});
}

namespace ECS
{
	// ふれあいの粒（人魂・キラキラ・Zzz・怒りマーク・汗）を、2D UI の後に描く。
	// 中身は sys_PersonaBackdrop が同じフレームに預けたもの（g_ghostFx）。
	class sys_PersonaGhostFx final : public ISystem
	{
	public:
		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }
		SystemPhaseMask GetPhaseMask() const override { return PhaseBit(SystemPhase::Sprite2D); }

		void DrawSprite2D(World& world) override
		{
			if (!g_ghostFx.valid || g_ghostFx.world != &world) return;
			g_ghostFx.valid = false;
			// 軌跡を先に、粒をその上へ
			m_shader.DrawTrail(g_ghostFx.trail, g_ghostFx.heap, g_ghostFx.srv);
			m_shader.Draw(g_ghostFx.params, g_ghostFx.heap, g_ghostFx.srv);
		}

	private:
		HRShader::PersonaGhostFxShader m_shader;
	};
}

namespace HRGen_sys_PersonaBackdrop
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PersonaBackdrop);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_PersonaBackdrop>();
	}

	static void InstallFx(ECS::World& world)
	{
		world.AddSystem<ECS::sys_PersonaGhostFx>();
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

void Register_sys_PersonaBackdrop(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// sys_RenderSprite2D(510)より前に走らせて、シーンの2D UIをこの背景の上へ乗せる。
		// 520側(sys_SunBurnUI)と違い、これは重ねる演出ではなく下敷きなので順番が逆になる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PersonaBackdrop, 505, &HRGen_sys_PersonaBackdrop::InstallFeature);
		// 粒は 2D UI（510〜517の設定ウィジェットまで）の後、日焼けの重ね（520）の前に描く。
		HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PersonaGhostFx, 518, &HRGen_sys_PersonaBackdrop::InstallFx);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PersonaBackdrop, &HRGen_sys_PersonaBackdrop::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PersonaBackdrop::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PersonaBackdrop::kTypeKey);
		host.Log(message.c_str());
	}
}
