#include "Pch.h"
#include "Scr/Game/Ui/sys_TutorialHud.h"
#include "Scr/Game/Ui/GameMenuShared.h"
#include "Scr/Game/Ui/TutorialNavigatorCue.h"

using namespace GameMenuUi;

TutorialNavigatorCue& GetTutorialNavigatorCue()
{
	static TutorialNavigatorCue cue;
	return cue;
}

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
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

// =====================================================================
// sys_TutorialHud
// =====================================================================
namespace
{
	enum TutorialStepId
	{
		TS_Welcome = 0, TS_Move, TS_Camera, TS_Jump, TS_Shade, TS_FastForward, TS_Rewind, TS_Final, TS_Complete, TS_Count
	};

	struct TutorialStepText
	{
		const char* title;
		const char* body;
		std::vector<KeyHint> keys;
		// パッドで操作している時の説明と操作案内（空なら上と同じ）。
		const char* padBody = nullptr;
		std::vector<KeyHint> padKeys = {};

		const char* Body() const { return (IsPadUi() && padBody) ? padBody : body; }
		const std::vector<KeyHint>& Keys() const { return (IsPadUi() && !padKeys.empty()) ? padKeys : keys; }
	};

	const TutorialStepText& TutorialText(int step)
	{
		static const std::vector<TutorialStepText> texts = {
			{ "ようこそ", "日の光に当たると体が消えていく。影をつたって、奥の棺を目指そう。", {} },
			{ "光の輪まで歩こう", "W A S D で移動。光の印が行き先を教えてくれる。", { { { "W", "A", "S", "D" }, "移動" } },
				"左スティックで移動。光の印が行き先を教えてくれる。", { { { "@LS" }, "移動" } } },
			{ "カメラを回そう", "マウスを動かして、まわりを見回そう。", { { { "マウス" }, "カメラ" } },
				"右スティックを倒して、まわりを見回そう。", { { { "@RS" }, "カメラ" } } },
			{ "石の台に跳び乗ろう", "Space でジャンプ。", { { { "Space" }, "ジャンプ" } },
				"A ボタンでジャンプ。", { { { "@A" }, "ジャンプ" } } },
			{ "壁の影に入ろう", "日なたにいると左上のゲージがたまり、いっぱいになると消える。急いで壁の影へ！影の中なら回復する。", {} },
			{ "時間を早送りしよう", "E を押すと時間が速く進む。太陽が回り、影が動いていく。日なたに出ないよう、壁の影の中で。", { { { "E" }, "早送り" } },
				"RT を引くと時間が速く進む。太陽が回り、影が動いていく。日なたに出ないよう、壁の影の中で。", { { { "@RT" }, "早送り" } } },
			{ "時間を巻き戻そう", "Q を押すと時間が戻る。戻している間も、日なたではゲージがたまる。", { { { "Q" }, "巻き戻し" } },
				"LT を引くと時間が戻る。戻している間も、日なたではゲージがたまる。", { { { "@LT" }, "巻き戻し" } } },
			{ "塔の影をつたって棺へ", "歩き出すと時間が流れ始める。塔の影が棺の方（北）を向く昼ごろに渡ろう。", { { { "E" }, "早送り" }, { { "Q" }, "巻き戻し" } },
				nullptr, { { { "@RT" }, "早送り" }, { { "@LT" }, "巻き戻し" } } },
			{ "チュートリアル完了！", "基本の操作はこれで全部。ステージで遊んでみよう。", {} },
		};
		return texts[static_cast<size_t>(std::clamp(step, 0, static_cast<int>(texts.size()) - 1))];
	}

	// 段階ごとの行き先（build_tutorial.py の配置と合わせる）。行き先の無い段階は false。
	bool TutorialTarget(int step, Math::Vector3& out, float& radius)
	{
		switch (step)
		{
		case TS_Move:  out = Math::Vector3(-1.0f, 0.0f, -10.5f); radius = 1.4f; return true;
		case TS_Jump:  out = Math::Vector3(-4.5f, 1.6f, -7.5f); radius = 1.5f; return true;
		case TS_Shade: out = Math::Vector3(-1.5f, 0.0f, -3.6f); radius = 1.6f; return true;
		case TS_Final: out = Math::Vector3(1.5f, 0.0f, 11.0f); radius = 2.2f; return true;
		default: return false;
		}
	}

	struct TutorialSpark
	{
		float x = 0.0f, y = 0.0f, vx = 0.0f, vy = 0.0f;
		float life = 0.0f, maxLife = 1.0f, size = 10.0f, spin = 0.0f;
	};

	struct TutorialRuntime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		Canvas canvas;
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
		float time = 0.0f;
		float stepTime = 0.0f;       // 今の段階に入ってからの秒
		float doneTime = -1.0f;      // 段階をやり終えてからの秒（「OK!」を見せてから次へ）
		float progress = 0.0f;       // 段階の進み具合（0..1）
		float progressShown = 0.0f;  // 画面のゲージ（なめらかに追いかける）
		bool hasLastPos = false;
		Math::Vector3 lastPos{};
		float camTurned = 0.0f;
		bool hasLastCam = false;
		float lastYaw = 0.0f, lastPitch = 0.0f;
		bool sawAirborne = false;
		float shadeHold = 0.0f;
		bool sunReleased = false;    // 最後の段階: 歩き出した（太陽を動かし始めた）か
		bool hasStepStart = false;
		Math::Vector3 stepStart{};
		float ffHours = 0.0f, rwHours = 0.0f;
		float lastHour = -1.0f;
		bool leaving = false;
		bool active = false;
		bool respawnChecked = false; // 読み直した時の出現位置を決めたか
		float introDoneTime = 0.0f;  // 開始演出が終わってからの秒
		std::vector<TutorialSpark> sparks;
		uint32_t seed = 0x2545F491u;
		float burstTime = -10.0f;    // やり終えた瞬間（行き先の輪を広げる）
		Math::Vector3 burstAt{};
	};

	TutorialRuntime& TutorialState()
	{
		static TutorialRuntime state;
		return state;
	}

	bool IsTutorialScene()
	{
		const std::string json = SceneManager::Instance().GetCurrentSceneJsonPath();
		return json.find("scn_Tutorial") != std::string::npos;
	}

	float TutorialRandom(TutorialRuntime& s)
	{
		s.seed ^= s.seed << 13; s.seed ^= s.seed >> 17; s.seed ^= s.seed << 5;
		return static_cast<float>(s.seed & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
	}

	void TutorialBurst(TutorialRuntime& s, float x, float y, int count, float speed)
	{
		for (int i = 0; i < count; ++i)
		{
			TutorialSpark p{};
			const float a = TutorialRandom(s) * 2.0f * kPi;
			const float v = speed * (0.35f + 0.85f * TutorialRandom(s));
			p.x = x + (TutorialRandom(s) - 0.5f) * 300.0f; p.y = y;
			p.vx = std::cos(a) * v; p.vy = std::sin(a) * v + speed * 0.35f;
			p.maxLife = p.life = 0.5f + 0.6f * TutorialRandom(s);
			p.size = 10.0f + 16.0f * TutorialRandom(s);
			p.spin = (TutorialRandom(s) - 0.5f) * 12.0f;
			s.sparks.push_back(p);
		}
		if (s.sparks.size() > 200) s.sparks.erase(s.sparks.begin(), s.sparks.begin() + (s.sparks.size() - 200));
	}

	// ワールド座標 → HUD の座標（1920x1080 の中心原点、上が +Y）。画面外なら画面の縁へ寄せる。
	bool TutorialProjectToCanvas(const Math::Vector3& p, float vw, float vh, float& outX, float& outY, bool& onScreen)
	{
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return false;
		using namespace DirectX;
		const XMMATRIX viewProj = camera->GetCameraViewMatrix() * camera->GetProjMatrix();
		const XMVECTOR h = XMVector4Transform(XMVectorSet(p.x, p.y, p.z, 1.0f), viewProj);
		const float w = XMVectorGetW(h);
		if (!std::isfinite(w) || std::fabs(w) < 1.0e-5f) return false;
		float nx = XMVectorGetX(h) / w, ny = XMVectorGetY(h) / w;
		if (w < 0.0f) { nx = -nx; ny = -ny; }   // カメラの後ろ: 向きだけ使う
		constexpr float kEdgeX = 0.86f, kEdgeY = 0.74f;
		onScreen = w > 0.0f && std::fabs(nx) <= kEdgeX && std::fabs(ny) <= kEdgeY;
		if (!onScreen)
		{
			const float m = (std::max)(std::fabs(nx) / kEdgeX, std::fabs(ny) / kEdgeY);
			if (m > 1.0e-4f && (w < 0.0f || m > 1.0f)) { nx /= m; ny /= m; }
			if (w < 0.0f && m <= 1.0e-4f) ny = -kEdgeY;
		}
		outX = nx * vw * 0.5f;
		outY = ny * vh * 0.5f;
		return std::isfinite(outX) && std::isfinite(outY);
	}

	// 行き先の印: 地面の光の輪（RuntimeGroundIndicators）と、画面の上の矢印・距離
	void PushTutorialGroundRing(const TutorialRuntime& s, const Math::Vector3& at, float radius, float strength)
	{
		RuntimeGroundIndicators::Indicator ind{};
		ind.kind = RuntimeGroundIndicators::Kind::AttackTelegraph;
		ind.origin = DirectX::XMFLOAT3(at.x, at.y, at.z);
		ind.range = radius;
		ind.innerRadius = 0.0f;
		ind.arcDegrees = 360.0f;
		ind.baseColor = DirectX::XMFLOAT4(1.0f, 0.78f, 0.32f, 0.10f * strength);
		ind.accentColor = DirectX::XMFLOAT4(1.0f, 0.86f, 0.45f, 0.85f * strength);
		ind.edgeColor = DirectX::XMFLOAT4(1.0f, 0.80f, 0.36f, 0.75f * strength);
		ind.progress01 = std::fmod(s.time * 0.55f, 1.0f);
		ind.time = s.time;
		ind.ringThickness = 0.14f;
		ind.edgeThickness = 0.10f;
		ind.verticalFalloff = 1.2f;
		RuntimeGroundIndicators::Push(RuntimeGroundIndicators::Sanitize(ind));
	}

	void BuildTutorialMarker(Builder& b, TutorialRuntime& s, const Math::Vector3& target, float distance, float a)
	{
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		float x = 0.0f, y = 0.0f;
		bool onScreen = false;
		const float bob = std::sin(s.time * 3.2f) * 0.25f;
		if (!TutorialProjectToCanvas(target + Math::Vector3(0.0f, 2.2f + bob, 0.0f), vw, vh, x, y, onScreen)) return;
		// 案内役が指さす先
		TutorialNavigatorCue& cue = GetTutorialNavigatorCue();
		cue.hasMarker = true;
		cue.markerX = x;
		cue.markerY = y;
		const Color gold{ 1.0f, 0.82f, 0.38f, 1.0f };
		const float pulse = 0.75f + 0.25f * std::sin(s.time * 5.0f);
		char dist[32];
		std::snprintf(dist, sizeof(dist), "%dm", static_cast<int>(std::round(distance)));
		TextStyle ds; ds.size = 24.0f; ds.title = true; ds.pivotX = 0.5f; ds.shadow = true; ds.color = { 1.0f, 0.95f, 0.82f, 1.0f };
		if (onScreen)
		{
			b.Quad(T_SoftGlow, x, y, 120.0f, 120.0f, WithAlpha(gold, 0.45f * pulse * a), 50.0f);
			b.Quad(T_Diamond, x, y, 30.0f, 30.0f, WithAlpha(gold, a));
			b.Quad(T_Chevron, x, y - 34.0f, 26.0f, 26.0f, WithAlpha(gold, a), 0.0f, -kPi * 0.5f);
			b.Text("tu_mark_dist", dist, x, y + 40.0f, ds, a);
		}
		else
		{
			const float ang = std::atan2(y, x);
			b.Quad(T_SoftGlow, x, y, 140.0f, 140.0f, WithAlpha(gold, 0.40f * pulse * a), 60.0f);
			b.Quad(T_Chevron, x, y, 46.0f, 46.0f, WithAlpha(gold, a), 0.0f, ang);
			b.Text("tu_mark_dist", dist, x - std::cos(ang) * 64.0f, y - std::sin(ang) * 48.0f, ds, a);
		}
	}

	void BuildTutorialHud(Builder& b, TutorialRuntime& s, float a)
	{
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const Color accent = style.accentColor;
		const Color gold{ 1.0f, 0.82f, 0.38f, 1.0f };
		const int step = std::clamp(g_tutorialStep, 0, TS_Count - 1);
		const TutorialStepText& text = TutorialText(step);
		const bool done = s.doneTime >= 0.0f;

		// 段階が変わると、上から滑り込む
		const float appear = EaseOutCubic(s.stepTime / 0.45f);
		const float cx = 0.0f, cy = 382.0f - (1.0f - appear) * 50.0f;
		const float alpha = a * appear;
		const float panelW = 1040.0f, panelH = 176.0f;
		b.Quad(T_SoftGlow, cx, cy, panelW + 220.0f, panelH + 130.0f, Color{ 0.01f, 0.0f, 0.04f, 0.62f * alpha }, 120.0f);
		b.Quad(T_Pill, cx, cy, panelW, panelH, Color{ 0.04f, 0.03f, 0.09f, 0.84f * alpha }, 36.0f);
		const float flash = done ? std::clamp(1.0f - s.doneTime / 0.6f, 0.0f, 1.0f) : 0.0f;
		b.Quad(T_PillBorder, cx, cy, panelW, panelH, WithAlpha(done ? gold : accent, (0.85f + 0.15f * flash) * alpha), 36.0f);
		if (flash > 0.0f) b.Quad(T_SoftGlow, cx, cy, panelW + 120.0f, panelH + 100.0f, WithAlpha(gold, 0.35f * flash * a), 90.0f);

		// 段階の並び（◆）: 済んだ段階は金、今の段階は光る
		if (step >= TS_Move && step <= TS_Final)
		{
			const float n = static_cast<float>(TS_Final);
			for (int i = TS_Move; i <= TS_Final; ++i)
			{
				const float px = cx - (n - 1.0f) * 13.0f + 26.0f * static_cast<float>(i - TS_Move);
				const bool cur = i == step, past = i < step || (cur && done);
				if (cur) b.Quad(T_SoftGlow, px, cy + 70.0f, 40.0f, 40.0f, WithAlpha(accent, 0.6f * alpha), 18.0f);
				b.Quad(T_Diamond, px, cy + 70.0f, cur ? 15.0f : 10.0f, cur ? 15.0f : 10.0f,
					past ? WithAlpha(gold, alpha) : (cur ? WithAlpha(style.highlightColor, alpha) : Color{ 0.5f, 0.46f, 0.66f, 0.7f * alpha }));
			}
			TextStyle cs; cs.size = 18.0f; cs.title = true; cs.color = WithAlpha(style.highlightColor, 0.9f);
			char count[32];
			std::snprintf(count, sizeof(count), "STEP %d / %d", step, TS_Final);
			b.Text("tu_count", count, cx - panelW * 0.5f + 40.0f, cy + 70.0f, cs, alpha);
		}
		TextStyle ts; ts.size = 44.0f; ts.title = true; ts.pivotX = 0.5f; ts.shadow = true;
		ts.color = done ? Color{ 1.0f, 0.92f, 0.62f, 1.0f } : Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		b.Text("tu_title", text.title, cx, cy + 22.0f, ts, alpha);
		TextStyle bs; bs.size = 24.0f; bs.pivotX = 0.5f; bs.color = { 0.92f, 0.90f, 1.0f, 1.0f };
		b.Text("tu_body", text.Body(), cx, cy - 30.0f, bs, alpha);

		// 進み具合のゲージ
		if (step >= TS_Move && step <= TS_Final)
		{
			const float w = panelW - 180.0f;
			const float p = std::clamp(s.progressShown, 0.0f, 1.0f);
			b.Quad(T_Pill, cx, cy - 70.0f, w, 10.0f, Color{ 0.18f, 0.16f, 0.28f, 0.85f * alpha }, 5.0f);
			if (p > 0.001f)
			{
				b.Quad(T_Pill, cx - w * 0.5f + w * p * 0.5f, cy - 70.0f, w * p, 10.0f, WithAlpha(done ? gold : accent, alpha), 5.0f);
				b.Quad(T_SoftGlow, cx - w * 0.5f + w * p, cy - 70.0f, 46.0f, 30.0f, WithAlpha(done ? gold : style.highlightColor, 0.7f * alpha), 15.0f);
			}
		}
		const std::vector<KeyHint>& stepKeys = text.Keys();
		if (!stepKeys.empty())
		{
			const float kw = MeasureKeyHints(b.canvas(), stepKeys);
			BuildKeyHints(b, stepKeys, cx + kw * 0.5f, cy - panelH * 0.5f - 34.0f, alpha, "tu_keys");
		}

		// やり終えた瞬間の「OK!」
		if (done && step != TS_Complete)
		{
			const float pop = std::clamp(s.doneTime / 0.25f, 0.0f, 1.0f);
			const float size = 64.0f * (1.0f + 0.25f * std::sin(pop * kPi));
			TextStyle os; os.size = size; os.title = true; os.pivotX = 0.5f; os.shadow = true; os.color = gold;
			b.Text("tu_ok", "OK!", cx + panelW * 0.5f - 70.0f, cy + 16.0f, os, a * pop);
		}

		// 火花
		for (const TutorialSpark& p : s.sparks)
		{
			const float t = std::clamp(p.life / p.maxLife, 0.0f, 1.0f);
			b.Quad(T_Diamond, p.x, p.y, p.size * t, p.size * t, WithAlpha(gold, a * t), 0.0f, p.spin * (1.0f - t));
		}
	}
}

namespace
{
	float DistanceXZ(const Math::Vector3& a, const Math::Vector3& b)
	{
		return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z));
	}

	// 1 フレームの判定・表示で共有する値。
	struct TutorialFrame
	{
		float step = 0.0f;           // 実時間の経過秒
		int cur = 0;                 // このフレームで判定する段階
		bool switchingScene = false;
		bool editing = false;
		bool paused = false;
		bool pauseMenuOpen = false;
		bool introDone = false;
		cmp_Player* player = nullptr;
		Math::Vector3 playerPos{};
		bool hasCam = false;
		float camYaw = 0.0f, camPitch = 0.0f;
		float hour = 0.0f;
		float hourDelta = 0.0f;
		bool hasTarget = false;
		Math::Vector3 target{};
		float targetRadius = 1.0f;
		float targetDist = 0.0f;
	};

	// チュートリアルから出た: 借りていた設定を戻す。
	void LeaveTutorial(TutorialRuntime& s)
	{
		if (!s.active) return;
		GameSharedState::SetDebugPlayerInvincible(false);
		GamePauseState::SetDebugSunTimePaused(false);
		s.active = false;
	}

	void ResetTutorialForScene(TutorialRuntime& s, ECS::World& world, uint64_t serial)
	{
		s = TutorialRuntime{};
		s.world = &world;
		s.sceneSerial = serial;
		if (g_tutorialFreshStart) { g_tutorialStep = TS_Welcome; g_tutorialFreshStart = false; }
		// 確かめ用: PROJECT1_TUTORIAL_STEP=n で、最初に読んだ時だけ n 段階目から始める
		static bool s_envStepUsed = false;
		if (s_envStepUsed) return;
		s_envStepUsed = true;
		char* env = nullptr; size_t len = 0;
		if (_dupenv_s(&env, &len, "PROJECT1_TUTORIAL_STEP") == 0 && env && env[0])
			g_tutorialStep = std::clamp(std::atoi(env), 0, static_cast<int>(TS_Complete));
		std::free(env);
	}

	// ステージと同じ開始演出（sys_StageIntro）が終わったか。
	bool IsStageIntroFinished(const ECS::World& world, uint64_t serial)
	{
		const IntroRuntime& intro = IntroState();
		return intro.world == &world && intro.sceneSerial == serial &&
			(intro.phase == IntroRuntime::Done || (intro.phase == IntroRuntime::Go && intro.phaseTime > 0.6f));
	}

	void FindTutorialPlayerAndCamera(ECS::World& world, TutorialFrame& f)
	{
		world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player& p)
			{
				if (f.player) return;
				f.player = &p;
				if (auto* tr = world.Get<ECS::TransformComponent>(e)) f.playerPos = tr->world.Translation();
			});
		// カメラの向き（TPS カメラの yaw / pitch）
		world.ViewAll<cmp_PlayerCamera>([&](ECS::Entity, cmp_PlayerCamera& c)
			{
				if (f.hasCam) return;
				f.hasCam = true; f.camYaw = c.m_yaw; f.camPitch = c.m_pitch;
			});
	}

	// 段階ごとの決まり: 無敵・太陽の停止・消滅ゲージの上限・時間操作の入力可否。
	void ApplyTutorialStepRules(ECS::World& world, TutorialRuntime& s, const TutorialFrame& f)
	{
		const int cur = f.cur;
		cmp_Player* player = f.player;
		// 日なたのダメージは「影に入ろう」から（ステージと同じく、時間を操作している間も判定する）。
		GameSharedState::SetDebugPlayerInvincible(cur < TS_Shade || cur == TS_Complete);
		// 太陽は 1 秒に 30 分も進むので、説明を読んでいる間は止めておく:
		//   早送り・巻き戻しの段階は、時間を操作している間だけ動く。最後の段階は、歩き出すか時間を操作したら動きだす。
		const bool manipulatingTime = GameSharedState::IsTimeManipulationActive();
		if (cur == TS_Final && !s.sunReleased && f.introDone && player && !f.switchingScene)
		{
			if (!s.hasStepStart) { s.stepStart = f.playerPos; s.hasStepStart = true; }
			if (DistanceXZ(f.playerPos, s.stepStart) > 1.5f || manipulatingTime) s.sunReleased = true;
		}
		GamePauseState::SetDebugSunTimePaused(cur < TS_FastForward ||
			((cur == TS_FastForward || cur == TS_Rewind) && !manipulatingTime) ||
			(cur == TS_Final && !s.sunReleased));
		// 「影に入ろう」では消えない: ゲージがたまる様子だけ見せる（sys_Player より先に動くので、次のダメージを足しても 1 に届かない）
		if (cur == TS_Shade && player) player->m_disappearanceGauge = (std::min)(player->m_disappearanceGauge, 0.8f);

		// 時間操作の入力: 「早送り」から使える。早送り・巻き戻しの段階は、目標の時間に届いたら（「OK!」の間）止めて通常の時間へ戻す。
		// 早送りはとても速いので、止め遅れると壁の影まで回ってしまうため。
		// sys_TimeControl は毎フレーム cmp_TimeController::runtimeInputGateAllowed へ戻すので、両方そろえる。
		const bool stepReached = (cur == TS_FastForward || cur == TS_Rewind) && s.doneTime >= 0.0f;
		const bool allowTime = cur >= TS_FastForward && !stepReached && f.introDone && player && !player->m_gameOver && !player->m_goal;
		if (cur < TS_FastForward || allowTime || stepReached)
		{
			GameSharedState::SetTimeManipulationInputAllowed(allowTime);
			world.ViewAll<ECS::cmp_TimeController>([&](ECS::Entity, ECS::cmp_TimeController& c) { c.runtimeInputGateAllowed = allowTime; });
		}
	}

	// 時刻の変化を測り、早送り・巻き戻しした時間を数える。
	void TrackTutorialHours(TutorialRuntime& s, TutorialFrame& f)
	{
		f.hour = GamePauseState::GetTimeOfDayHour();
		if (s.lastHour >= 0.0f)
		{
			f.hourDelta = f.hour - s.lastHour;
			if (f.hourDelta > 12.0f) f.hourDelta -= 24.0f;
			if (f.hourDelta < -12.0f) f.hourDelta += 24.0f;
		}
		s.lastHour = f.hour;
		// 自動計測（PROJECT1_BENCH_PROBE=Tutorial/）用: 時刻と、影の中か
		if (Debug::CpuScopeProfiler::IsEnabled() && f.player)
		{
			Debug::CpuScopeProfiler::Record("Tutorial/hour (x100)", static_cast<double>(f.hour) * 100.0);
			Debug::CpuScopeProfiler::Record("Tutorial/in shadow (x100)", f.player->m_shadow ? 100.0 : 1.0);
			Debug::CpuScopeProfiler::Record("Tutorial/pos x (x100+10000)", static_cast<double>(f.playerPos.x) * 100.0 + 10000.0);
			Debug::CpuScopeProfiler::Record("Tutorial/pos z (x100+10000)", static_cast<double>(f.playerPos.z) * 100.0 + 10000.0);
		}
		// 巻き戻しの間はゲーム全体が止まっている扱い（IsStopPaused）なので、時刻の動きは止まっていても数える。
		if (!f.introDone || f.switchingScene || s.doneTime >= 0.0f) return;
		if (f.cur == TS_FastForward && GamePauseState::IsTimeFastForwarding() && f.hourDelta > 0.0f && f.hourDelta < 1.0f) s.ffHours += f.hourDelta;
		if (f.cur == TS_Rewind && f.hourDelta < 0.0f && f.hourDelta > -1.0f) s.rwHours += -f.hourDelta;
	}

	void TrackTutorialCameraTurn(TutorialRuntime& s, const TutorialFrame& f)
	{
		if (!f.hasCam) return;
		if (s.hasLastCam)
		{
			float dy = f.camYaw - s.lastYaw;
			while (dy > kPi) dy -= 2.0f * kPi;
			while (dy < -kPi) dy += 2.0f * kPi;
			const float dp = f.camPitch - s.lastPitch;
			if (std::fabs(dy) < 1.0f) s.camTurned += (std::fabs(dy) + std::fabs(dp)) * 57.2957795f;
		}
		s.lastYaw = f.camYaw; s.lastPitch = f.camPitch; s.hasLastCam = true;
	}

	// 最後の「完了」段階: 少し見せてからタイトルへ戻る。
	void LeaveCompletedTutorial(TutorialRuntime& s)
	{
		if (s.stepTime < 4.0f || s.leaving) return;
		const ECS::cmp_TitleMenu& menu = PauseStyle();
		if (!RequestSceneChange("scn_Title", "", menu.flowJsonPath)) return;
		s.leaving = true;
		g_titleResumeAtSettings = true;   // タイトルはメニューから
		g_titleResumeAtTutorial = true;
		GameSharedState::SetDebugPlayerInvincible(false);
		GamePauseState::SetDebugSunTimePaused(false);
	}

	// 今の段階の進み具合を更新し、やり終えたら true。
	bool EvaluateTutorialStep(TutorialRuntime& s, const TutorialFrame& f)
	{
		const cmp_Player& player = *f.player;
		switch (f.cur)
		{
		case TS_Welcome:
			s.progress = s.stepTime / 4.0f;
			return s.stepTime >= 4.0f;
		case TS_Move:
		{
			// 光の輪までの近さ
			if (!s.hasLastPos) { s.lastPos = f.playerPos; s.hasLastPos = true; }
			const float startDist = DistanceXZ(s.lastPos, f.target);
			s.progress = startDist > 0.1f ? 1.0f - std::clamp((f.targetDist - f.targetRadius) / (std::max)(startDist - f.targetRadius, 0.1f), 0.0f, 1.0f) : 0.0f;
			return f.targetDist <= f.targetRadius;
		}
		case TS_Camera:
			TrackTutorialCameraTurn(s, f);
			s.progress = s.camTurned / 180.0f;
			return s.camTurned >= 180.0f;
		case TS_Jump:
			if (!player.m_grounded) s.sawAirborne = true;
			s.progress = std::clamp(f.playerPos.y / 1.6f, 0.0f, 1.0f) * (s.sawAirborne ? 1.0f : 0.6f);
			if (s.sawAirborne && player.m_grounded && f.playerPos.y > 1.2f && f.targetDist <= f.targetRadius + 0.5f)
			{
				s.progress = 1.0f;
				return true;
			}
			return false;
		case TS_Shade:
			s.shadeHold = player.m_shadow ? s.shadeHold + f.step : 0.0f;
			s.progress = s.shadeHold / 2.0f;
			return s.shadeHold >= 2.0f;
		case TS_FastForward:
			s.progress = s.ffHours / 1.5f;
			return s.ffHours >= 1.5f;
		case TS_Rewind:
			s.progress = s.rwHours / 1.0f;
			return s.rwHours >= 1.0f;
		case TS_Final:
			s.progress = std::clamp(1.0f - (f.targetDist - f.targetRadius) / 24.0f, 0.0f, 1.0f);
			return f.targetDist <= f.targetRadius;
		case TS_Complete:
			s.progress = 1.0f;
			LeaveCompletedTutorial(s);
			return false;
		default:
			return false;
		}
	}

	// 段階をやり終えた瞬間: 「OK!」の表示を始め、輪と火花を広げて音を鳴らす。
	void OnTutorialStepDone(TutorialRuntime& s, const TutorialFrame& f)
	{
		s.doneTime = 0.0f;
		s.progress = 1.0f;
		// 棺に着いた時は、行き先の輪を広げない（ゴールしたのに行き先の印がまた出たように見えるため）。
		const bool isFinal = f.cur == TS_Final;
		if (!isFinal)
		{
			s.burstTime = s.time;
			s.burstAt = f.hasTarget ? f.target : f.playerPos;
		}
		TutorialBurst(s, 0.0f, 382.0f, isFinal ? 70 : 36, isFinal ? 900.0f : 620.0f);
		// 最後の段階もほかの段階と同じ音にする。ゴール演出の無いチュートリアルで達成の音は鳴らさない。
		const ECS::cmp_TitleMenu& menu = PauseStyle();
		PlaySe(UiSignals::Decide);
	}

	// 「OK!」を見せ終えたら次の段階へ進め、段階ごとの計測値を戻す。
	void AdvanceTutorialStepAfterOk(TutorialRuntime& s, const TutorialFrame& f)
	{
		if (s.doneTime < 0.0f) return;
		if (!f.pauseMenuOpen) s.doneTime += f.step;
		if (s.doneTime < 1.1f) return;

		g_tutorialStep = std::min(f.cur + 1, static_cast<int>(TS_Complete));
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			char info[48]; std::snprintf(info, sizeof(info), "step=%d hour=%.2f", g_tutorialStep, f.hour);
			Debug::CpuScopeProfiler::Record("Event/Tutorial step", 1.0, info);
		}
		s.doneTime = -1.0f;
		s.stepTime = 0.0f;
		s.progress = s.progressShown = 0.0f;
		s.hasLastPos = false;
		s.hasLastCam = false;
		s.sawAirborne = false;
		s.shadeHold = 0.0f;
		s.ffHours = s.rwHours = 0.0f;
		s.sunReleased = false;
		s.hasStepStart = false;
	}

	void UpdateTutorialSparks(TutorialRuntime& s, float step)
	{
		const float drag = std::exp(-2.5f * step);
		for (TutorialSpark& p : s.sparks)
		{
			p.life -= step;
			p.vy -= 1300.0f * step;
			p.vx *= drag;
			p.x += p.vx * step;
			p.y += p.vy * step;
		}
		s.sparks.erase(std::remove_if(s.sparks.begin(), s.sparks.end(), [](const TutorialSpark& p) { return p.life <= 0.0f; }), s.sparks.end());
	}

	// 地面の輪・HUD・行き先マーカーを出す。
	void BuildTutorialVisuals(ECS::World& world, TutorialRuntime& s, const TutorialFrame& f)
	{
		const bool visible = !f.editing && !f.switchingScene && !f.pauseMenuOpen && f.introDone && f.player && !f.player->m_gameOver;
		// 行き先は「今表示している段階」のもので出す。この Update の途中で次の段階へ進んだフレームに、
		// 進む前の段階の行き先を使うと、やり終えた行き先（最後は棺）の輪が 1 フレームだけ出てしまう。
		const int shownStep = std::clamp(g_tutorialStep, 0, TS_Count - 1);
		Math::Vector3 shownTarget = f.target;
		float shownRadius = f.targetRadius;
		const bool shownHasTarget = shownStep == f.cur ? f.hasTarget : TutorialTarget(shownStep, shownTarget, shownRadius);
		// 行き先の光の輪（地面）。やり終えた瞬間は、輪が大きく広がって消える。
		const bool showTargetRing = visible && shownHasTarget && s.doneTime < 0.0f;
		if (showTargetRing) PushTutorialGroundRing(s, shownTarget, shownRadius, 1.0f);
		const float sinceBurst = s.time - s.burstTime;
		const bool showBurstRing = visible && sinceBurst >= 0.0f && sinceBurst < 0.8f;
		if (showBurstRing) PushTutorialGroundRing(s, s.burstAt, 1.5f + sinceBurst * 6.0f, 1.0f - sinceBurst / 0.8f);
		// 自動計測（PROJECT1_BENCH_PROBE=Tutorial/）用: 地面の輪を出したか（1 = 行き先 / 2 = 広がる輪）
		if (Debug::CpuScopeProfiler::IsEnabled())
			Debug::CpuScopeProfiler::Record("Tutorial/ground ring", (showTargetRing ? 1.0 : 0.0) + (showBurstRing ? 2.0 : 0.0));

		// 案内役（sys_TutorialNavigator）へ今の様子を渡す。行き先の印の位置は BuildTutorialMarker が入れる。
		{
			TutorialNavigatorCue& cue = GetTutorialNavigatorCue();
			const TutorialStepText& text = TutorialText(shownStep);
			cue.world = &world;
			cue.sceneSerial = s.sceneSerial;
			cue.active = true;
			cue.visible = visible;
			cue.step = shownStep;
			cue.complete = shownStep == TS_Complete;
			cue.stepTime = s.stepTime;
			cue.doneTime = s.doneTime;
			cue.progress = s.progress;
			const std::string body = text.Body();
			int chars = 0;
			for (unsigned char ch : body) if ((ch & 0xC0) != 0x80) ++chars; // UTF-8 の文字数
			cue.bodyChars = chars;
			cue.hasMarker = false;
			cue.gauge = f.player ? std::clamp(f.player->m_disappearanceGauge, 0.0f, 1.0f) : 0.0f;
			cue.inShadow = f.player ? f.player->m_shadow : true;
		}

		Builder b(s.canvas, world);
		if (visible)
		{
			BuildTutorialHud(b, s, 1.0f);
			if (shownHasTarget && s.doneTime < 0.0f && s.stepTime > 0.3f)
				BuildTutorialMarker(b, s, shownTarget, shownHasTarget ? DistanceXZ(f.playerPos, shownTarget) : 0.0f, 1.0f);
		}
		b.Finish();
	}
}

void ECS::sys_TutorialHud::Update(ECS::World& world, float dt)
{
	(void)dt;
	TutorialRuntime& s = TutorialState();
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	if (!IsTutorialScene())
	{
		LeaveTutorial(s);
		GetTutorialNavigatorCue().active = false;
		return;
	}

	SceneManager& manager = SceneManager::Instance();
	const uint64_t serial = manager.GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial) ResetTutorialForScene(s, world, serial);
	s.active = true;

	EnsureCanvasResources(s.canvas, PauseStyle().textureFolder, "");
	TutorialFrame f;
	f.step = RealDeltaSeconds(s.last);
	f.switchingScene = manager.IsSwitching();
	f.editing = EditorRuntimeState::IsEditorUiVisible() && !EditorRuntimeState::IsPlayMode();
	f.paused = GamePauseState::IsStopPaused();
	f.pauseMenuOpen = PauseState().open;   // 巻き戻し中も IsStopPaused になるので、説明を隠すのはポーズ画面の時だけ

	// ステージと同じ開始演出が終わってから始める。
	if (IsStageIntroFinished(world, serial) && !f.switchingScene) s.introDoneTime += f.step; else s.introDoneTime = 0.0f;
	f.introDone = s.introDoneTime >= 0.5f;
	s.time += f.step;
	if (!f.switchingScene && !f.pauseMenuOpen && f.introDone) s.stepTime += f.step;

	// 日なたのダメージを教えた後に消えて読み直した時は、開始位置（日なた）ではなく北の壁の影から始める。
	if (!s.respawnChecked && !f.switchingScene)
	{
		s.respawnChecked = true;
		if (g_tutorialStep >= TS_Shade && g_tutorialStep < TS_Complete)
			GameSharedState::RequestDebugPlayerTeleport(-0.5f, 1.0f, -3.6f);
	}

	// ウユニ塩湖: 地平線より下の空を鏡写しにする（呼び続けている間だけ効く）
	StandardShader::SetSkyMirror(1.0f);

	FindTutorialPlayerAndCamera(world, f);
	f.cur = std::clamp(g_tutorialStep, 0, TS_Count - 1);
	ApplyTutorialStepRules(world, s, f);
	TrackTutorialHours(s, f);

	f.hasTarget = TutorialTarget(f.cur, f.target, f.targetRadius);
	f.targetDist = f.hasTarget ? DistanceXZ(f.playerPos, f.target) : 0.0f;

	const bool playing = f.introDone && !f.switchingScene && !f.editing && f.player && !f.player->m_gameOver &&
		(!f.paused || f.cur == TS_Rewind || f.cur == TS_FastForward);
	if (playing && s.doneTime < 0.0f && s.stepTime > 0.6f && EvaluateTutorialStep(s, f) && f.cur != TS_Complete)
	{
		OnTutorialStepDone(s, f);
	}
	AdvanceTutorialStepAfterOk(s, f);
	s.progressShown += (std::clamp(s.progress, 0.0f, 1.0f) - s.progressShown) * (1.0f - std::exp(-f.step * 10.0f));

	UpdateTutorialSparks(s, f.step);
	BuildTutorialVisuals(world, s, f);
}

void ECS::sys_TutorialHud::DrawSprite2D(ECS::World& world)
{
	TutorialRuntime& s = TutorialState();
	if (!s.active || s.world != &world || s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	DrawCanvas(s.canvas);
}

namespace HRGen_sys_TutorialHud
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TutorialHud);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_TutorialHud>(); }
}

void Register_sys_TutorialHud(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TutorialHud, 508, &HRGen_sys_TutorialHud::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TutorialHud::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TutorialHud::kTypeKey);
		host.Log(message.c_str());
	}
}
