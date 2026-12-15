#include "Pch.h"
#include "Scr/Game/Ui/sys_StageIntro.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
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
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

// =====================================================================
// sys_StageIntro
// =====================================================================
namespace
{

	bool ConsumeRetryHandoff(const StageProgress::Context& context)
	{
		RetryHandoff& h = RetryHandoffState();
		if (!h.pending) return false;
		h.pending = false;
		const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - h.when).count();
		return h.worldIndex == context.worldIndex && h.stageIndex == context.stageIndex && age < 20.0f;
	}

	// ステージごとの挑戦回数（アプリを閉じるまで）。初回開始で1へ戻す。
	int& StageAttemptCount(const StageProgress::Context& context)
	{
		static std::unordered_map<int, int> attempts;
		return attempts[context.worldIndex * 1000 + context.stageIndex];
	}

	void IntroFreezeGame(IntroRuntime& s)
	{
		if (s.frozeGame) return;
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return;
		scene->RuntimeStopAllGameUpdates();
		s.prevStopPaused = GamePauseState::IsStopPaused();
		GamePauseState::SetStopPaused(true);
		s.frozeGame = true;
	}

	void IntroUnfreezeGame(IntroRuntime& s)
	{
		if (!s.frozeGame) return;
		GamePauseState::SetStopPaused(s.prevStopPaused);
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene()) scene->RuntimeRestorePreviousGameUpdates();
		s.frozeGame = false;
		// 動き出した瞬間にカメラが跳ねないよう、演出中に動かしたマウスの量を捨てる。
		MOUSE.OverrideCurrentFrameDelta(0, 0);
		MOUSE.ClearRelativeMouseDelta();
	}

	void IntroSetPhase(IntroRuntime& s, IntroRuntime::Phase phase)
	{
		// 計測中だけ、各段の長さを記録する（演出が待ちで止まって見える所を、フレーム時間とは別に追うため）。
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			static const char* const kPhaseNames[] = {
				"StageIntro/phase Waiting (ms)", "StageIntro/phase Flyover (ms)", "StageIntro/phase Closing (ms)",
				"StageIntro/phase RetryCard (ms)", "StageIntro/phase Go (ms)", "StageIntro/phase Done (ms)" };
			const int index = static_cast<int>(s.phase);
			if (index >= 0 && index < static_cast<int>(std::size(kPhaseNames)))
				Debug::CpuScopeProfiler::Record(kPhaseNames[index], static_cast<double>(s.phaseTime) * 1000.0);
		}
		s.phase = phase;
		s.phaseTime = 0.0f;
	}

	void BuildIntroCard(Builder& b, IntroRuntime& s)
	{
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const Color accent = style.accentColor;
		const Color highlight = style.highlightColor;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);

		const bool flying = s.phase == IntroRuntime::Flyover;
		// 入り: 0.6 秒で黒帯が入り、カードが左から滑り込む。出: アイリスが閉じ始めたら 0.4 秒で引く。
		const float inT = flying ? s.phaseTime : 10.0f;
		const float outA = flying ? 1.0f : 1.0f - EaseOutCubic(s.phaseTime / 0.4f);
		const float bars = (flying ? EaseOutCubic(s.phaseTime / 0.6f) : 1.0f) * outA;

		// ---- 映画のような上下の黒帯 ----
		constexpr float kBarH = 118.0f;
		const float barH = kBarH * bars;
		if (barH > 0.5f)
		{
			b.Rect(T_White, -vw * 0.5f, vh * 0.5f, vw * 0.5f, vh * 0.5f - barH, Color{ 0.0f, 0.0f, 0.0f, 0.92f });
			b.Rect(T_White, -vw * 0.5f, -vh * 0.5f + barH, vw * 0.5f, -vh * 0.5f, Color{ 0.0f, 0.0f, 0.0f, 0.92f });
			b.Quad(T_LineFade, 0.0f, vh * 0.5f - barH, vw * 0.9f, 2.0f, WithAlpha(accent, 0.5f * bars));
			b.Quad(T_LineFade, 0.0f, -vh * 0.5f + barH, vw * 0.9f, 2.0f, WithAlpha(accent, 0.5f * bars));
		}

		// ---- タイトルカード（左下） ----
		const float cardA = EaseOutCubic((inT - 0.35f) / 0.6f) * outA;
		if (cardA > 0.002f)
		{
			constexpr float kLeft = -820.0f;
			const float slide = (1.0f - EaseOutCubic((inT - 0.35f) / 0.7f)) * -70.0f;
			b.Quad(T_SoftGlow, kLeft + 330.0f, -250.0f, 1100.0f, 340.0f, Color{ 0.01f, 0.0f, 0.04f, 0.55f * cardA }, 120.0f);

			char world[32];
			if (s.context.tutorial) std::snprintf(world, sizeof(world), "TUTORIAL");
			else std::snprintf(world, sizeof(world), "WORLD %d", s.context.worldIndex);
			const float smallA = EaseOutCubic((inT - 0.35f) / 0.5f) * outA;
			b.Quad(T_Diamond, kLeft - 22.0f + slide, -172.0f, 16.0f, 16.0f, WithAlpha(accent, smallA));
			TextStyle worldStyle; worldStyle.size = 22.0f; worldStyle.title = true; worldStyle.color = WithAlpha(highlight, 0.95f);
			b.Text("i_world", Spaced(world), kLeft + slide, -170.0f, worldStyle, smallA);

			char stage[48];
			if (s.context.tutorial) std::snprintf(stage, sizeof(stage), "チュートリアル");
			else std::snprintf(stage, sizeof(stage), "ステージ %d-%d", s.context.worldIndex, s.context.stageIndex);
			const float bigA = EaseOutCubic((inT - 0.5f) / 0.6f) * outA;
			const float bigSlide = (1.0f - EaseOutCubic((inT - 0.5f) / 0.8f)) * -90.0f;
			TextStyle big; big.size = 88.0f; big.title = true; big.shadow = true;
			b.Text("i_stage", stage, kLeft + bigSlide, -240.0f, big, bigA);

			// 下線がのびる。
			const float lineT = EaseOutCubic((inT - 0.7f) / 0.8f) * outA;
			const float lineW = 640.0f * lineT;
			b.Quad(T_LineFade, kLeft + lineW * 0.5f, -300.0f, lineW, 3.0f, WithAlpha(accent, 0.9f * lineT));

			// このWorldの中での位置（◆ を並べ、今のステージだけ光らせる）。
			const int count = (std::max)(s.stageCount, s.context.stageIndex);
			for (int i = 0; i < count; ++i)
			{
				const float pipA = EaseOutCubic((inT - 0.85f - 0.06f * i) / 0.4f) * outA;
				const bool current = i + 1 == s.context.stageIndex;
				const float x = kLeft + 8.0f + 38.0f * i;
				if (current)
				{
					const float pulse = 0.75f + 0.25f * std::sin(s.time * 4.0f);
					b.Quad(T_SoftGlow, x, -334.0f, 70.0f, 70.0f, WithAlpha(accent, 0.55f * pulse * pipA), 30.0f);
					b.Quad(T_Diamond, x, -334.0f, 22.0f, 22.0f, WithAlpha(highlight, pipA));
				}
				else
				{
					b.Quad(T_Diamond, x, -334.0f, 14.0f, 14.0f, Color{ 0.55f, 0.50f, 0.72f, 0.7f * pipA });
				}
			}
		}

		// ---- 下の黒帯: スキップ案内と、周回カメラの進み具合 ----
		if (flying && barH > 1.0f)
		{
			const float hintA = EaseOutCubic((s.phaseTime - 0.8f) / 0.5f);
			BuildKeyHints(b, { { { IsPadUi() ? "@A" : "Enter" }, "スキップ" } }, 880.0f, -vh * 0.5f + barH * 0.5f, hintA, "i_hint");
			const float y = -vh * 0.5f + barH;
			const float x1 = -vw * 0.5f + vw * Sat(s.flyProgress);
			b.Rect(T_White, -vw * 0.5f, y + 1.5f, x1, y - 1.5f, WithAlpha(highlight, 0.85f));
			b.Quad(T_CircleGlow, x1, y, 26.0f, 26.0f, WithAlpha(highlight, 0.9f));
		}
	}

	// リトライ: 暗転の中で時計の針がうしろへ巻き戻り、「リトライ」が1文字ずつ落ちてきて、
	// 幕が上下に割れてステージが現れる。最後は「スタート！」（BuildIntroGo）へつなぐ。
	// 幕が上下に割れ始める時刻（BuildIntroRetry の open）。ここからプレイヤーが巻き戻るように現れる。
	constexpr float kRetryCurtainOpenSeconds = 1.10f;
	constexpr float kRetryCurtainOpenDuration = 0.65f;
	// 幕が開き切った瞬間に「スタート！」とし、同時にゲームを動かす（初回の、アイリスが開き切る→スタート！と同じ区切り）。
	// 以前は幕が割れ始めた時点（1.10秒）でゲームを動かし、2.25秒で「スタート！」を出していたため、
	// リトライだけ「スタート！」より約1秒早く操作できてしまっていた。
	constexpr float kRetryCardSeconds = kRetryCurtainOpenSeconds + kRetryCurtainOpenDuration;
	// 時計の針が 12 時ちょうどに戻り切る時刻。幕が割れ始める少し前に揃えて、止まった姿を見せてから消す。
	constexpr float kRetryClockLandSeconds = 0.95f;

	void BuildIntroRetry(Builder& b, IntroRuntime& s)
	{
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const Color accent = style.accentColor;
		const Color highlight = style.highlightColor;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		const float t = s.cardTime;

		// ---- 幕（黒）: 真ん中から上下に割れて開く ----
		const float open = EaseInOutSine((t - kRetryCurtainOpenSeconds) / kRetryCurtainOpenDuration);
		const float seam = open * vh * 0.5f;
		if (open < 0.999f)
		{
			b.Rect(T_White, -vw * 0.5f, vh * 0.5f, vw * 0.5f, seam, Color{ 0.0f, 0.0f, 0.0f, 1.0f });
			b.Rect(T_White, -vw * 0.5f, -seam, vw * 0.5f, -vh * 0.5f, Color{ 0.0f, 0.0f, 0.0f, 1.0f });
			// 幕の内側にうっすら紫の明かり
			const float tintA = 0.35f * (1.0f - open);
			b.Quad(T_GradientV, 0.0f, seam + 90.0f, vw, 180.0f, Color{ 0.18f, 0.10f, 0.36f, tintA });
			b.Quad(T_GradientV, 0.0f, -seam - 90.0f, vw, 180.0f, Color{ 0.18f, 0.10f, 0.36f, tintA }, -1.0f, kPi);
		}
		// 幕の縁に走る光の線（最初は真ん中の1本、開くと上下へ分かれて消える）
		const float lineW = vw * EaseOutCubic((t - 0.05f) / 0.5f);
		const float lineA = (1.0f - Sat((open - 0.6f) / 0.4f));
		if (lineA > 0.002f && lineW > 1.0f)
		{
			b.Quad(T_LineFade, 0.0f, seam, lineW, 3.0f, WithAlpha(highlight, 0.95f * lineA));
			b.Quad(T_LineFade, 0.0f, -seam, lineW, 3.0f, WithAlpha(highlight, 0.95f * lineA));
		}

		// ---- 巻き戻しの流線（右から左へ） ----
		const float streakA = 1.0f - Sat((t - 0.9f) / 0.4f);
		for (int i = 0; i < 12 && streakA > 0.002f; ++i)
		{
			const float k = static_cast<float>(i);
			const float y = std::fmod(k * 173.0f + 60.0f, vh) - vh * 0.5f;
			if (std::fabs(y) < seam) continue; // 開いた所（ステージ）には流さない
			const float speed = 1400.0f + 380.0f * std::fmod(k * 1.7f, 3.0f);
			const float x = vw * 0.5f - std::fmod(s.time * speed + k * 410.0f, vw + 600.0f) + 300.0f;
			b.Quad(T_LineFade, x, y, 260.0f + 60.0f * std::fmod(k, 3.0f), 2.0f, WithAlpha(accent, 0.30f * streakA));
		}

		// ---- 時計: 針がうしろへ回って 12 時へ戻る ----
		const float clockA = EaseOutCubic((t - 0.05f) / 0.35f) * (1.0f - EaseOutCubic((t - 1.15f) / 0.40f));
		if (clockA > 0.002f)
		{
			// 12 時に戻り切った瞬間の光（0 → 1 → 0）。
			const float landT = t - kRetryClockLandSeconds;
			const float flash = landT >= 0.0f ? 1.0f - EaseOutCubic(landT / 0.45f) : 0.0f;
			const float cy = 150.0f + 20.0f * EaseOutCubic((t - 1.15f) / 0.40f);
			const float radius = 112.0f * (0.85f + 0.15f * EaseOutBack(t / 0.5f)) * (1.0f + 0.05f * flash);
			BuildArc(b, 0.0f, cy, radius, 0.0f, 360.0f, 3.0f, WithAlpha(highlight, 0.85f * clockA));
			BuildArc(b, 0.0f, cy, radius * 0.86f, 0.0f, 360.0f, 1.5f, WithAlpha(accent, 0.55f * clockA));
			for (int i = 0; i < 12; ++i)
			{
				const float rad = static_cast<float>(i) * kPi / 6.0f;
				const bool major = (i % 3) == 0;
				const float len = major ? 14.0f : 7.0f;
				const float rr = radius * 0.86f - len * 0.5f - 4.0f;
				b.Quad(T_White, std::sin(rad) * rr, cy + std::cos(rad) * rr, len, major ? 3.0f : 2.0f,
					WithAlpha(highlight, (major ? 0.9f : 0.5f) * clockA), -1.0f, kPi * 0.5f - rad);
			}
			// 長針: 3周ぶん反時計回りに巻き戻り（残像つき）、kRetryClockLandSeconds で 12 時ちょうどに戻り切る。
			// 短針は長針の 1/12 なので 3 時 → 12 時へ戻り、長針と短針が 12 時で重なって揃う。
			// 以前は戻り切る前から前向きの回転を足していたため、12 時を素通りして
			// 消える頃には 3 時近くまで進み、中途半端な位置で消えていた。
			const float spin = 1.0f - EaseOutCubic(Sat(t / kRetryClockLandSeconds));
			const float handDeg = spin * 1080.0f;
			for (int ghost = 3; ghost >= 0; --ghost)
			{
				const float deg = handDeg + static_cast<float>(ghost) * 14.0f * spin;
				const float rad = deg * (kPi / 180.0f);
				const float len = radius * 0.74f;
				const float ga = ghost == 0 ? 1.0f : 0.22f / static_cast<float>(ghost);
				b.Quad(T_Pill, std::sin(rad) * len * 0.5f, cy + std::cos(rad) * len * 0.5f, len, 6.0f,
					WithAlpha(ghost == 0 ? kWhite : highlight, ga * clockA), 3.0f, kPi * 0.5f - rad);
			}
			// 短針は長針の 1/12 の速さ
			const float shortRad = (handDeg / 12.0f) * (kPi / 180.0f);
			b.Quad(T_Pill, std::sin(shortRad) * radius * 0.25f, cy + std::cos(shortRad) * radius * 0.25f, radius * 0.5f, 7.0f,
				WithAlpha(highlight, clockA), 3.5f, kPi * 0.5f - shortRad);
			b.Quad(T_Circle, 0.0f, cy, 16.0f, 16.0f, WithAlpha(kWhite, clockA));
			// 12 時に揃った瞬間に光る: 中心の光と、外へ広がって消える輪、12 時の目盛りの光。
			if (flash > 0.002f)
			{
				const float ringR = radius * (1.0f + 0.45f * (1.0f - flash));
				BuildArc(b, 0.0f, cy, ringR, 0.0f, 360.0f, 2.5f, WithAlpha(highlight, 0.8f * flash * clockA));
				b.Quad(T_SoftGlow, 0.0f, cy, radius * 1.6f, radius * 1.6f, WithAlpha(accent, 0.45f * flash * clockA), radius * 0.6f);
				b.Quad(T_CircleGlow, 0.0f, cy + radius * 0.86f - 11.0f, 34.0f, 34.0f, WithAlpha(kWhite, 0.9f * flash * clockA));
			}
		}

		// ---- 文字: 「リトライ」が1文字ずつ落ちてくる ----
		// 幕が開き切る（＝「スタート！」が出る）前に消し終える。
		const float textOut = 1.0f - EaseOutCubic((t - 1.20f) / 0.40f);
		const float drift = EaseOutCubic((t - 1.20f) / 0.40f) * 30.0f;
		if (textOut > 0.002f)
		{
			static const std::vector<std::string> kChars = SplitUtf8Chars("リトライ");
			constexpr float kSize = 92.0f;
			float total = 0.0f;
			std::vector<float> widths;
			for (const auto& ch : kChars) { widths.push_back(MeasureText(b.canvas().titleFont, ch, kSize) + 10.0f); total += widths.back(); }
			float x = -total * 0.5f;
			for (size_t i = 0; i < kChars.size(); ++i)
			{
				const float ct = (t - 0.30f - 0.07f * static_cast<float>(i)) / 0.40f;
				const float drop = (1.0f - EaseOutBack(ct)) * 44.0f;
				TextStyle ts; ts.size = kSize; ts.title = true; ts.pivotX = 0.5f; ts.shadow = true;
				b.Text("r_c" + std::to_string(i), kChars[i], x + widths[i] * 0.5f, -40.0f + drop + drift, ts, Sat(ct * 1.6f) * textOut);
				x += widths[i];
			}
			TextStyle en; en.size = 20.0f; en.title = true; en.pivotX = 0.5f; en.color = WithAlpha(highlight, 0.95f);
			b.Text("r_en", Spaced("RETRY"), 0.0f, -108.0f + drift, en, EaseOutCubic((t - 0.65f) / 0.35f) * textOut);

			// 再開する場所と、何回目の挑戦か
			char info[96];
			std::snprintf(info, sizeof(info), "%s   ・   %d回目の挑戦",
				s.fromCheckpoint ? "チェックポイントから再開" : "ステージの最初から", s.attempt);
			const float infoA = EaseOutCubic((t - 0.80f) / 0.35f) * textOut;
			TextStyle is; is.size = 24.0f; is.pivotX = 0.5f; is.color = Color{ 0.84f, 0.80f, 0.96f, 1.0f };
			b.Text("r_info", info, 0.0f, -158.0f + drift, is, infoA);
			const float infoW = MeasureText(b.canvas().bodyFont, info, 24.0f);
			b.Quad(T_Diamond, -infoW * 0.5f - 26.0f, -158.0f + drift, 14.0f, 14.0f, WithAlpha(accent, infoA), 0.0f, t * 3.0f);
			b.Quad(T_Diamond, infoW * 0.5f + 26.0f, -158.0f + drift, 14.0f, 14.0f, WithAlpha(accent, infoA), 0.0f, -t * 3.0f);
		}
	}

	void BuildIntroGo(Builder& b, IntroRuntime& s)
	{
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const Color accent = style.accentColor;
		const Color highlight = style.highlightColor;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);

		const float t = s.phaseTime;
		const float open = EaseOutCubic(t / 0.25f);
		const float fade = 1.0f - EaseOutCubic((t - 1.1f) / 0.4f);
		const float a = open * fade;
		if (a <= 0.002f) return;

		// 横に走る帯。
		const float bandH = 150.0f * (0.35f + 0.65f * open);
		b.Quad(T_White, 0.0f, 0.0f, vw, bandH, Color{ 0.03f, 0.02f, 0.08f, 0.62f * a });
		const float lineW = vw * EaseOutCubic(t / 0.45f);
		b.Quad(T_LineFade, 0.0f, bandH * 0.5f, lineW, 3.0f, WithAlpha(highlight, 0.9f * a));
		b.Quad(T_LineFade, 0.0f, -bandH * 0.5f, lineW, 3.0f, WithAlpha(highlight, 0.9f * a));


		// 文字: ぽんと出て、最後は右へ流れて消える。
		const float pop = EaseOutBack(t / 0.35f);
		const float drift = EaseOutCubic((t - 1.1f) / 0.4f) * 60.0f;
		TextStyle big; big.size = 96.0f; big.title = true; big.pivotX = 0.5f; big.shadow = true;
		// 大きさは変えず（文字の焼き直しを避ける）、上から落として弾ませる。
		b.Text("go_jp", s.retry ? "リトライ" : "スタート！", drift, 14.0f + (1.0f - pop) * 40.0f, big, a * Sat(t / 0.15f));
		TextStyle en; en.size = 20.0f; en.title = true; en.pivotX = 0.5f; en.color = WithAlpha(highlight, 0.95f);
		b.Text("go_en", Spaced(s.retry ? "RETRY" : "START"), drift * 1.4f, -50.0f, en, a * EaseOutCubic((t - 0.1f) / 0.3f));
		b.Quad(T_Chevron, -300.0f - drift, 0.0f, 34.0f, 34.0f, WithAlpha(highlight, a));
		b.Quad(T_Chevron, 300.0f + drift, 0.0f, 34.0f, 34.0f, WithAlpha(highlight, a), 0.0f, kPi);
	}

	// プレイヤーを幕の向こうに隠しておく場面か。
	// sys_PlayerDissolve は、これが外れた瞬間から体を現し始める。
	//   初回   : 周回カメラ〜アイリスが閉じている間は隠し、アイリスが開き始めたら現れる。
	//   リトライ: 時計が巻き戻っている間は隠し、幕が割れ始めたら現れる。
	bool IntroHidesPlayer(const IntroRuntime& s, bool irisOpening)
	{
		switch (s.phase)
		{
		case IntroRuntime::Waiting:
		case IntroRuntime::Flyover:
			return true;
		case IntroRuntime::Closing:
			return !(s.sawIrisIn || irisOpening);
		case IntroRuntime::RetryCard:
			return s.cardTime < kRetryCurtainOpenSeconds;
		default:
			return false;
		}
	}

	void PublishIntroToPlayer(ECS::World& world, const IntroRuntime& s, bool active, bool irisOpening)
	{
		// 幕・開始演出が画面を覆っている間は、エフェクトや日なたの縁を出さない（sys_GameHud の introDone と同じ区切り）。
		const bool covering = active && s.phase != IntroRuntime::Done
			&& !(s.phase == IntroRuntime::Go && s.phaseTime > 0.6f);
		PresentationRuntime::PublishIntroCovering(&world, covering);
		PlayerPresentationRuntime::PublishIntro(
			&world, s.sceneSerial, active,
			active && IntroHidesPlayer(s, irisOpening),
			s.retry || s.phase == IntroRuntime::RetryCard);
	}

	// シーンが変わったら演出の状態を作り直す。ゲームオーバーからの読み込み直しならリトライ演出から始める。
	void ResetIntroForScene(ECS::World& world, IntroRuntime& s, uint64_t serial)
	{
		// 止めたままシーンが変わった時は、全体の一時停止フラグだけ戻す（Scene 側の停止は Scene と一緒に消える）。
		if (s.frozeGame) GamePauseState::SetStopPaused(s.prevStopPaused);
		s = IntroRuntime{};
		s.world = &world;
		s.sceneSerial = serial;
		s.context = StageProgress::ResolveCurrent();
		// ゲームオーバーの引き継ぎは、どのシーンへ移っても必ずここで捨てる。
		// 以前はステージ以外（ワールドマップ・タイトル）では捨てずに残していたため、
		// ゲームオーバー → メニューからワールドマップ → 20秒以内に同じステージを選ぶ、で
		// 初回の開始なのにリトライ演出から始まっていた。
		const bool retryHandoff = ConsumeRetryHandoff(s.context);
		if (!s.context.IsPlayable()) return;
		s.stageCount = s.context.IsStage() ? CountStagesInWorld(s.context.worldIndex) : 0;
		// 最初のフレームから暗転で覆ってリトライ演出へ入る。
		if (retryHandoff)
		{
			s.retry = true;
			s.phase = IntroRuntime::RetryCard;
		}
	}

	// 演出の進行を決める、シーン側の周回カメラとアイリスの状態。
	struct IntroSceneSignals
	{
		bool hasFlyoverCamera = false;
		bool flyoverPlaying = false;
		// このシーンで周回カメラが再生を終えた（最後まで / スキップ）。
		// スキップが早いと、演出側が「再生中」を一度も見ないまま終わる（切り替えの幕の間に Enter を押した時など）。
		// その時も「初回の開始で、周回カメラは済んだ」と分かるようにする。
		bool flyoverFinished = false;
		bool irisPlaying = false;
		bool irisOpening = false;
	};

	IntroSceneSignals ObserveIntroSceneSignals(ECS::World& world, IntroRuntime& s)
	{
		IntroSceneSignals signals;
		// 以前の白い「ステージ ○-○」とスキップ表示は、この演出で置き換える。
		world.View<cmp_StageViewCamera>([&](ECS::Entity e, cmp_StageViewCamera& camera)
		{
			signals.hasFlyoverCamera = true;
			camera.m_showSkipHint = false;
			if (auto* sr = world.Get<ECS::cmp_StringRender>(e)) { sr->enabled = false; sr->displayAlpha = 0.0f; }
			if (camera.m_finished && !camera.m_playing) signals.flyoverFinished = true;
			if (camera.m_playing)
			{
				signals.flyoverPlaying = true;
				s.flyProgress = camera.m_runtimeTotalSeconds > 0.0f ? camera.m_runtimeElapsed / camera.m_runtimeTotalSeconds : 0.0f;
			}
		});
		world.View<ECS::cmp_IrisDirection>([&](ECS::Entity, ECS::cmp_IrisDirection& iris)
		{
			if (!iris.enabled || !iris.playing) return;
			signals.irisPlaying = true;
			if (iris.direction == static_cast<int>(ECS::cmp_IrisDirection::Direction::IrisIn)) signals.irisOpening = true;
		});
		return signals;
	}

	// リトライ演出の始まり: 何回目の挑戦か・どこから再開するかを決める。
	void BeginRetryCard(IntroRuntime& s)
	{
		s.retry = true;
		if (s.phase != IntroRuntime::RetryCard) IntroSetPhase(s, IntroRuntime::RetryCard);
		int& attempts = StageAttemptCount(s.context);
		attempts = (std::max)(attempts, 1) + 1;
		s.attempt = attempts;
		CheckpointRuntime::ActiveCheckpointInfo info{};
		s.fromCheckpoint = CheckpointRuntime::GetActiveCheckpoint(info) && info.valid;
		s.attemptDecided = true;
	}

	// 周回カメラを待つ。始まらなかったらリトライ開始（または周回カメラの無いステージ）。
	//
	// 待ちの段はプレイヤーを隠しているので、ここに長く留まると「透明なまま」になる。
	// どの道を通っても、描画の準備ができてから数秒以内に必ず次の段（周回カメラ / リトライ / スタート！）へ進める。
	void UpdateIntroWaiting(ECS::World& world, IntroRuntime& s, const IntroSceneSignals& signals, float step)
	{
		if (signals.flyoverPlaying)
		{
			StageAttemptCount(s.context) = 1; // 周回カメラから始まる = 初回の開始
			IntroSetPhase(s, IntroRuntime::Flyover);
			return;
		}
		// 周回カメラは見ないうちに終わっていた（すぐスキップされた）。初回の開始として、アイリスが開くのを待つ段へ。
		// 以前はここを見ていなかったため、「周回カメラが動かない＝リトライ」と取り違えてリトライ演出になったり、
		// 待ちの段（プレイヤーを隠す）に留まって透明なままになったりしていた。
		if (signals.flyoverFinished)
		{
			StageAttemptCount(s.context) = 1;
			s.retry = false;
			IntroSetPhase(s, IntroRuntime::Closing);
			return;
		}
		SceneManager& manager = SceneManager::Instance();
		if (manager.IsCurrentScenePresentationReady(&world)) s.waitReadySeconds += step;

		// シーンの開始種別（リロード＝リトライ / それ以外＝初回）が分かっていれば、それを優先する。
		SceneNodes::SceneStartKind startKind = SceneNodes::SceneStartKind::FirstStart;
		const bool startKnown = SceneNodes::TryGetCurrentSceneStartKind(startKind);
		if (signals.hasFlyoverCamera && startKnown && startKind == SceneNodes::SceneStartKind::RetryStart)
		{
			BeginRetryCard(s);
			return;
		}

		// 「周回カメラが動かない＝リトライ」の判定は、描画の準備ができてから数える。
		// 以前は読み込み中の時間も数えていたため、重いステージで開始の合図（＝周回カメラ）が1秒より遅れると、
		// 初回なのにリトライ演出になっていた。初回と分かっている時は、周回カメラを少し長めに待つ。
		const float grace = (startKnown && startKind == SceneNodes::SceneStartKind::FirstStart) ? 2.0f : 1.0f;
		// 準備の知らせが来ないまま長引いた時の逃げ道（従来どおり、シーン開始から数える）。
		const bool readyEnough = s.waitReadySeconds > grace || s.phaseTime > 6.0f;
		if (!readyEnough) return;

		BaseScene* scene = manager.GetCurrentScene();
		const bool running = scene && !scene->IsGameplaySimulationStopped();
		if (running || s.phaseTime > 8.0f)
		{
			if (signals.hasFlyoverCamera && running)
			{
				// 周回カメラがあるのに始まらなかった = リトライ（読み込み直し）の開始。
				BeginRetryCard(s);
			}
			else
			{
				// 周回カメラの無いステージ、または止まったまま長引いた時。必ず「スタート！」を出して姿を見せる。
				s.retry = false;
				IntroSetPhase(s, IntroRuntime::Go);
			}
		}
	}

	void UpdateIntroRetryCard(ECS::World& world, IntroRuntime& s, const IntroSceneSignals& signals, float step)
	{
		// 引き継ぎがあっても周回カメラが始まった（またはスキップされてもう終わった）= 通常の開始だった。
		// リトライ演出はやめて開始演出へ。
		if (signals.flyoverPlaying || signals.flyoverFinished)
		{
			IntroUnfreezeGame(s);
			s.retry = false;
			s.attemptDecided = false;
			StageAttemptCount(s.context) = 1;
			IntroSetPhase(s, signals.flyoverPlaying ? IntroRuntime::Flyover : IntroRuntime::Closing);
			return;
		}
		// リトライ用のノード（カメラの切り替えなど）を先に流すため、表示の準備ができて数フレーム経ってから止める。
		SceneManager& manager = SceneManager::Instance();
		BaseScene* scene = manager.GetCurrentScene();
		// 止めておくのは幕が開き切る（＝「スタート！」）まで。幕が割れている 0.65 秒の間は、
		// 初回のアイリスが開く間と同じく止めたまま見せ、開き切った瞬間に「スタート！」と同時に動かす。
		if (!s.frozeGame && s.cardTime < kRetryCurtainOpenSeconds - 0.2f)
		{
			if (manager.IsCurrentScenePresentationReady(&world)) ++s.readyFrames;
			if (s.readyFrames >= 4 && scene && !scene->IsGameplaySimulationStopped()) IntroFreezeGame(s);
		}
		s.cardTime += step;
		// 止められるまでは暗転のまま待つ（重いステージでも、動き出したステージを幕の向こうで進めない）。
		// 以前は 0.5 秒の所で止めて待っていたため、時計の針が回っている途中の姿で固まり、
		// 準備ができた瞬間に続きから急に動き出していた。演出が始まる前（真っ暗な幕）で待ち、
		// 準備ができてから時計を最初から出す。
		if (!s.frozeGame && s.phaseTime < 3.5f && s.cardTime < kRetryCurtainOpenSeconds)
		{
			s.cardTime = 0.0f;
			s.retryHeldSeconds += step;
		}
		if (s.cardTime >= kRetryCardSeconds)
		{
			if (Debug::CpuScopeProfiler::IsEnabled())
				Debug::CpuScopeProfiler::Record("StageIntro/RetryCard held waiting freeze (ms per card)", static_cast<double>(s.retryHeldSeconds) * 1000.0);
			IntroUnfreezeGame(s);
			s.retry = false; // 最後は「スタート！」
			IntroSetPhase(s, IntroRuntime::Go);
		}
	}

	void AdvanceIntroPhase(ECS::World& world, IntroRuntime& s, const IntroSceneSignals& signals, float step)
	{
		switch (s.phase)
		{
		case IntroRuntime::Waiting:
			UpdateIntroWaiting(world, s, signals, step);
			break;
		case IntroRuntime::RetryCard:
			UpdateIntroRetryCard(world, s, signals, step);
			break;
		case IntroRuntime::Flyover:
			if (!signals.flyoverPlaying) IntroSetPhase(s, IntroRuntime::Closing);
			break;
		case IntroRuntime::Closing:
			// アイリスが閉じ → 開き切った瞬間（プレイヤーが動けるようになる時）に「スタート！」。
		{
			if (signals.irisOpening) s.sawIrisIn = true;
			if (signals.irisPlaying) s.sawIrisAny = true;
			// アイリスの閉じ→開きが、この段に入る前に終わっていることがある（周回カメラをすぐスキップした時）。
			// その時はアイリスの「開く」を見られないので、アイリスが止まっていてゲームが動き出していれば済んだとみなす。
			// 見逃したまま 6 秒待つと、その間プレイヤーが透明なままになっていた。
			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			const bool running = scene && !scene->IsGameplaySimulationStopped();
			const bool irisMissed = !s.sawIrisAny && !signals.irisPlaying && running && s.phaseTime > 0.6f;
			// 「スタート！」は、プレイヤーが実際に動けるようになった瞬間（ノードの Resume All 後）に出す。
			// 以前はアイリスが開き切った所で出していたが、その後の StageStart モーション＋Resume All までは
			// 操作できないため、文字と操作できる瞬間がずれ、リトライ（幕が開くと同時に操作）とも揃っていなかった。
			const bool irisDone = s.sawIrisIn && !signals.irisPlaying;
			if (irisDone) s.irisDoneSeconds += step; else s.irisDoneSeconds = 0.0f;
			// Resume All が来ないステージでも止まらないよう、開き切ってから 3 秒で出す。
			const bool irisDoneAndRunning = irisDone && (running || s.irisDoneSeconds > 3.0f);
			if (irisDoneAndRunning || irisMissed || s.phaseTime > 8.0f) IntroSetPhase(s, IntroRuntime::Go);
			break;
		}
		case IntroRuntime::Go:
			if (s.phaseTime > 1.6f) IntroSetPhase(s, IntroRuntime::Done);
			break;
		default:
			break;
		}
	}
}

void ECS::sys_StageIntro::Update(ECS::World& world, float dt)
{
	(void)dt;
	IntroRuntime& s = IntroState();
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial) ResetIntroForScene(world, s, serial);
	if (!s.context.IsPlayable())
	{
		PublishIntroToPlayer(world, s, false, false);
		return;
	}
	// エディタの編集中（Play していない時）は出さない。
	if (EditorRuntimeState::IsEditorUiVisible() && !EditorRuntimeState::IsPlayMode())
	{
		PublishIntroToPlayer(world, s, false, false);
		IntroUnfreezeGame(s);
		HideAllTexts(world, s.canvas);
		s.canvas.quads.clear();
		return;
	}

	const IntroSceneSignals signals = ObserveIntroSceneSignals(world, s);
	EnsureCanvasResources(s.canvas, PauseStyle().textureFolder, "");
	const float step = RealDeltaSeconds(s.last);
	if (!SceneManager::Instance().IsSwitching()) s.started = true;
	if (!s.started)
	{
		// 切り替え中でも、リトライの暗転だけは先に敷いておく（ステージが一瞬見えないように）。
		if (s.phase == IntroRuntime::RetryCard)
		{
			// 流線の動き（s.time）はここでも進める。進めないと、切り替えが終わるまで流線が止まった絵のまま見えていた。
			// 演出の段取り（cardTime / phaseTime）は進めないので、テンポは変わらない。
			s.time += step;
			Builder b(s.canvas, world);
			BuildIntroRetry(b, s);
			b.Finish();
		}
		// 切り替えの幕が開いた瞬間に姿が見えてしまわないよう、この間から隠しておく。
		PublishIntroToPlayer(world, s, true, signals.irisOpening);
		return;
	}
	s.time += step;
	s.phaseTime += step;

	if (s.phase == IntroRuntime::RetryCard && !s.attemptDecided) BeginRetryCard(s);
	AdvanceIntroPhase(world, s, signals, step);
	PublishIntroToPlayer(world, s, true, signals.irisOpening);

	Builder b(s.canvas, world);
	if (s.phase == IntroRuntime::Flyover || s.phase == IntroRuntime::Closing) BuildIntroCard(b, s);
	else if (s.phase == IntroRuntime::RetryCard) BuildIntroRetry(b, s);
	else if (s.phase == IntroRuntime::Go) BuildIntroGo(b, s);
	b.Finish();
	PrepareTextsWhilePaused(world);
}

void ECS::sys_StageIntro::DrawSprite2D(ECS::World& world)
{
	IntroRuntime& s = IntroState();
	if (s.world != &world || s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	if (s.phase == IntroRuntime::Waiting || s.phase == IntroRuntime::Done) return;
	DrawCanvas(s.canvas);
}

namespace HRGen_sys_StageIntro
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageIntro);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_StageIntro>(); }
}

void Register_sys_StageIntro(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageIntro, 508, &HRGen_sys_StageIntro::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageIntro::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageIntro::kTypeKey);
		host.Log(message.c_str());
	}
}
