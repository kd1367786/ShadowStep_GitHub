#include "Pch.h"
#include "Scr/Game/Ui/sys_GameHud.h"
#include "Scr/Game/Ui/GameMenuShared.h"
#include "Scr/Game/Player/PlayerSignals.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"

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
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

// =====================================================================
// sys_GameHud
// =====================================================================
namespace
{
	struct HudRuntime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		Canvas canvas;
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
		float time = 0.0f;

		StageProgress::Context context;
		int stageCount = 0;

		float alpha = 0.0f;         // HUD 全体の表示（演出中・ポーズ中は消す）
		float playTime = 0.0f;      // 操作できるようになってからの時間（操作説明の表示に使う）
		float sunBlend = 0.0f;      // 0=影の中, 1=日なた
		float gaugeShown = 0.0f;    // 消えるまでのゲージ（表示用になめらかにした値）
		float dangerBlend = 0.0f;   // 夜の危険

		// チェックポイント到達の知らせ
		int lastCheckpointIndex = -1;
		bool checkpointKnown = false;
		float checkpointToastTime = -10.0f;

		// 鍵を拾った時の光
		int lastHeldKeys = 0;
		float keyFlashTime = -10.0f;

		// 日なたダメージの演出
		float damage = 0.0f;          // 演出の強さ（日なたで上がり、影で引く）
		float beatPhase = 0.0f;       // 鼓動
		float sunHitTime = -10.0f;    // 日なたに出た瞬間
		bool wasInSun = false;
		std::vector<Mote> embers;

		// ゲームオーバー
		bool wasGameOver = false;
		float gameOverTime = -1.0f;   // 倒れた瞬間（-1 なら未発生）
		// 倒れた瞬間の実時間。最後の暗転だけはこちらで進める（下の DrawSprite2D）。
		std::chrono::steady_clock::time_point gameOverReal{};
		int gameOverCause = 0;        // 0: 力尽きた, 1: 日の光, 2: 夜の闇
		bool gameOverFromCheckpoint = false;
		std::vector<Mote> wisps;

		// 時間操作
		// 画面下の時間操作の台（巻き戻し Q / 早送り E）
		float deckActive[2] = { 0.0f, 0.0f };          // それぞれのボタンが光っている具合（0: 巻き戻し, 1: 早送り）
		float deckPressTime[2] = { -10.0f, -10.0f };   // 押した瞬間（ぽんと弾ませる）
		float deckFlow = 0.0f;                         // 矢印が流れる位置
		int deckLastMode = 0;
		float shownTimeGauge = 1.0f;

		// 円形ゲージの演出
		float visibleTime = 0.0f;     // HUD が出てきてからの時間（部品が順に出てくる）
		float gaugeTrail = 0.0f;      // 消えるまでのゲージの「減った跡」（少し遅れて追う）
		float stateSwapTime = -10.0f; // 影の中 ⇔ 日なた が替わった瞬間
		bool stateKnown = false;
		bool lastInShadow = true;
		float soulSpin = 0.0f;        // 回る目盛り（度）
		float timeSpin = 0.0f;
		float clockSpin = 0.0f;
		float hourglassRot = 0.0f;    // 時の力の砂時計（ラジアン）
		// 操作説明: 止まっている間にもう一度出す
		float idleTime = 0.0f;
		bool hasLastPlayerPos = false;
		float lastPlayerX = 0.0f, lastPlayerY = 0.0f, lastPlayerZ = 0.0f;
		float controlsShow = 0.0f;
	};

	HudRuntime& HudState()
	{
		static HudRuntime state;
		return state;
	}

	const char* TimeOfDayLabel(float hour)
	{
		if (hour >= 5.0f && hour < 7.0f) return "夜明け";
		if (hour >= 7.0f && hour < 16.5f) return "昼";
		if (hour >= 16.5f && hour < 19.0f) return "夕方";
		return "夜";
	}


	// 鼓動の形（ドクン・ドクン）。phase は 0..1 を1拍として繰り返す。
	float Heartbeat(float phase)
	{
		const float f = phase - std::floor(phase);
		const float first = std::exp(-f * 9.0f);
		const float second = f > 0.2f ? 0.65f * std::exp(-(f - 0.2f) * 10.0f) : 0.0f;
		return Sat(first + second);
	}

	// 日なたにいる間の演出: 上から照りつける光、鼓動に合わせて脈打つ焼けた縁、
	// 立ちのぼる火の粉と、影の体がほどけていく紫の粒。ゲージが溜まるほど赤く、速く、強くなる。
	void BuildHudSunDamage(Builder& b, HudRuntime& s, float gauge, bool suppressWarning, float hudAlpha)
	{
		// HUD と一緒に出し入れする。開始演出の間も日なたの濃さは溜まっているので、
		// HUD の濃さを掛けないと、HUD が出た最初のフレームで縁が一気に色づいていた。
		const float I = s.damage * hudAlpha;
		// 日なたに出た瞬間のひらめき。いきなり最大で出すと画面の縁が1フレームで金色に跳ねるので、
		// 約0.2秒かけて灯してから、0.5秒かけて引く。
		const float sunAge = s.time - s.sunHitTime;
		const float flashRise = Sat(sunAge / 0.18f);
		const float flash = flashRise * flashRise * (3.0f - 2.0f * flashRise) * (1.0f - Sat((sunAge - 0.18f) / 0.50f)) * hudAlpha;
		if (I <= 0.002f && flash <= 0.002f) return;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		const float g = Sat(gauge);
		const float beat = Heartbeat(s.beatPhase);

		const Color warm{ 1.0f, 0.62f, 0.26f, 1.0f };
		const Color crimson{ 0.92f, 0.12f, 0.20f, 1.0f };
		const Color edge{ Lerp(warm.x, crimson.x, g), Lerp(warm.y, crimson.y, g), Lerp(warm.z, crimson.z, g), 1.0f };

		// 上から照りつける光
		b.Quad(T_GradientV, 0.0f, vh * 0.5f - vh * 0.28f, vw, vh * 0.56f, Color{ 1.0f, 0.80f, 0.45f, 0.10f * I }, -1.0f, kPi);
		// 焼けた縁（鼓動で脈打つ）
		b.Quad(T_Vignette, 0.0f, 0.0f, vw, vh, WithAlpha(edge, (0.30f + 0.20f * beat * (0.4f + 0.6f * g)) * I));
		b.Quad(T_Vignette, 0.0f, 0.0f, vw * 0.92f, vh * 0.92f, WithAlpha(edge, (0.18f + 0.30f * beat) * g * I));
		// 消えかけの時は画面全体をわずかに赤く沈める
		if (g > 0.7f) b.Quad(T_White, 0.0f, 0.0f, vw, vh, Color{ 0.35f, 0.0f, 0.05f, 0.14f * Sat((g - 0.7f) / 0.3f) * (0.6f + 0.4f * beat) * I });
		// 日なたに出た瞬間のひらめき
		if (flash > 0.002f) b.Quad(T_Vignette, 0.0f, 0.0f, vw, vh, Color{ 1.0f, 0.90f, 0.62f, 0.13f * flash });

		// 熱気の線・火の粉の粒は使わない（画面がにぎやかになりすぎ、作り物っぽく見えるため）。
		// ゲージが半分を超えたら、影へ戻るよう促す。
		// 時間のダイアルを開いている間は、ダイアル上の警告に任せる（画面下で重なるため）。
		const float warn = suppressWarning ? 0.0f : SmoothStepf(0.4f, 0.6f, g) * I;
		if (warn > 0.002f)
		{
			TextStyle ts; ts.size = 44.0f; ts.title = true; ts.pivotX = 0.5f; ts.shadow = true;
			ts.color = Color{ 1.0f, 0.86f, 0.80f, 1.0f };
			b.Text("h_warn", "影に入れ！", 0.0f, -292.0f + 5.0f * beat, ts, warn);
			TextStyle es; es.size = 16.0f; es.title = true; es.pivotX = 0.5f; es.color = Color{ 1.0f, 0.70f, 0.62f, 0.95f };
			b.Text("h_warn_en", Spaced("FIND SHADOW"), 0.0f, -340.0f, es, warn);
			b.Quad(T_Chevron, -210.0f - 8.0f * beat, -292.0f, 28.0f, 28.0f, WithAlpha(edge, warn));
			b.Quad(T_Chevron, 210.0f + 8.0f * beat, -292.0f, 28.0f, 28.0f, WithAlpha(edge, warn), 0.0f, kPi);
		}
	}

	// ゲームオーバー: 光がはじけて画面が沈み、影の体がほどけて昇っていく。
	// 帯の上に「ゲームオーバー」が1文字ずつ落ちてきて、倒れた理由とやり直す場所を出し、最後は暗転して再挑戦へつなぐ。
	// 文字が消えて暗転が始まる時刻。
	// 読み込み直し（プレイヤーのノード: State.Over.Enter → 3.4秒待つ → Scene.ReloadCurrentStage）は、
	// 始まると数フレーム画面が止まる。以前は 2.9 秒から 0.45 秒かけて暗転していたので、
	// 真っ黒になりきる前に画面が止まり、暗い赤のまま固まってから急に真っ黒へ切り替わっていた。
	// 読み込みより十分前（3.05 秒）に真っ黒になるよう早める。
	constexpr float kGameOverFadeStart = 2.6f;

	void BuildHudGameOver(Builder& b, HudRuntime& s, const Color& accent, const Color& highlight)
	{
		if (s.gameOverTime < 0.0f) return;
		const float t = s.time - s.gameOverTime;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);

		const Color causeColor = s.gameOverCause == 1 ? Color{ 1.0f, 0.55f, 0.30f, 1.0f }
			: s.gameOverCause == 2 ? Color{ 0.45f, 0.55f, 1.0f, 1.0f } : accent;

		// 倒れた瞬間のひらめき。画面を白く飛ばすと、日なたの赤い縁や崩れていく体が見えなくなるので、
		// 0.15秒かけてうっすら立ち上げるだけにする（3Dの色の差し込み・GameFeel の閃光と重なる）。
		const float flash = Sat(t / 0.15f) * (1.0f - Sat((t - 0.15f) / 0.45f));
		if (flash > 0.002f) b.Quad(T_White, 0.0f, 0.0f, vw, vh, Color{ 0.90f, 0.82f, 1.0f, 0.10f * flash });

		// 画面が沈み、縁から闇が迫る。
		// 3Dシーン自体の色抜け・暗転は sys_GameFeel（PostProcess の Scene Grade）が受け持つので、
		// ここで画面全体を濃く塗ると白黒になった世界が見えなくなる。重ねる量は控えめにする。
		const float sink = EaseOutCubic(t / 1.1f);
		b.Quad(T_White, 0.0f, 0.0f, vw, vh, Color{ 0.02f, 0.0f, 0.05f, 0.22f * sink });
		const float close = EaseOutCubic(t / 1.6f);
		b.Quad(T_Vignette, 0.0f, 0.0f, vw * (1.25f - 0.30f * close), vh * (1.25f - 0.30f * close), Color{ 0.0f, 0.0f, 0.0f, 0.70f * close });
		// 色の付いた縁取り・光る粒は使わない（体が崩れる演出は 3D 側のディゾルブが受け持つ）。

		// 帯と文字
		const float bandT = EaseOutCubic((t - 0.55f) / 0.35f);
		const float textFade = 1.0f - Sat((t - kGameOverFadeStart) / 0.3f);
		if (bandT > 0.002f)
		{
			const float a = bandT * textFade;
			const float bandH = 210.0f * bandT;
			// 平らな暗い帯と、上下の細い線（原因の色）だけ。ぼかした光は重ねない。
			b.Quad(T_White, 0.0f, 10.0f, vw, bandH, Color{ 0.04f, 0.03f, 0.07f, 0.78f * a });
			const float lineW = vw * EaseOutCubic((t - 0.55f) / 0.6f);
			b.Quad(T_White, 0.0f, 10.0f + bandH * 0.5f, lineW, 2.0f, WithAlpha(causeColor, 0.9f * a));
			b.Quad(T_White, 0.0f, 10.0f - bandH * 0.5f, lineW, 2.0f, WithAlpha(causeColor, 0.9f * a));

			// 「ゲームオーバー」を1文字ずつ上から落とす
			static const std::vector<std::string> kChars = SplitUtf8Chars("ゲームオーバー");
			constexpr float kSize = 92.0f;
			float total = 0.0f;
			std::vector<float> widths;
			for (const auto& ch : kChars) { widths.push_back(MeasureText(b.canvas().titleFont, ch, kSize)); total += widths.back(); }
			float x = -total * 0.5f;
			for (size_t i = 0; i < kChars.size(); ++i)
			{
				const float ct = (t - 0.75f - 0.07f * static_cast<float>(i)) / 0.45f;
				const float drop = (1.0f - EaseOutBack(ct)) * 46.0f;
				TextStyle ts; ts.size = kSize; ts.title = true; ts.pivotX = 0.5f; ts.shadow = true;
				b.Text("go_c" + std::to_string(i), kChars[i], x + widths[i] * 0.5f, 34.0f + drop, ts, Sat(ct * 1.6f) * textFade);
				x += widths[i];
			}

			TextStyle en; en.size = 20.0f; en.title = true; en.pivotX = 0.5f; en.color = WithAlpha(highlight, 0.95f);
			b.Text("go_en2", Spaced("GAME OVER"), 0.0f, -34.0f, en, EaseOutCubic((t - 1.2f) / 0.4f) * textFade);

			const char* cause = s.gameOverCause == 1 ? "日の光に焼かれてしまった"
				: s.gameOverCause == 2 ? "夜の闇に呑まれてしまった" : "力尽きてしまった";
			TextStyle cs; cs.size = 26.0f; cs.pivotX = 0.5f; cs.color = { 0.90f, 0.86f, 1.0f, 1.0f };
			b.Text("go_cause", cause, 0.0f, -72.0f, cs, EaseOutCubic((t - 1.45f) / 0.45f) * textFade);
		}

		// やり直す場所（くるくる回る印つき）
		const float hintA = EaseOutCubic((t - 1.9f) / 0.4f) * (1.0f - Sat((t - kGameOverFadeStart) / 0.3f));
		if (hintA > 0.002f)
		{
			const char* where = s.gameOverFromCheckpoint ? "チェックポイントからやり直します" : "ステージの最初からやり直します";
			TextStyle hs; hs.size = 24.0f; hs.pivotX = 0.5f; hs.color = { 0.82f, 0.78f, 0.96f, 1.0f };
			b.Text("go_where", where, 16.0f, -200.0f, hs, hintA);
			(void)highlight;
		}

		// 再挑戦の読み込みへの暗転は、ここではなく DrawSprite2D で実時間で描く（GameOverBlackAlpha）。
		// 読み込み直しの切り替えが始まるとゲームの更新が止まり、ここで作った絵もその瞬間で止まる。
		// 以前は暗転が半分の所で止まり、暗い赤の画面のまま固まってから急に真っ黒へ切り替わっていた。
	}

	Color LerpC(const Color& a, const Color& b, float t)
	{
		return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t), Lerp(a.w, b.w, t) };
	}

	// 光る円弧: 下に広い光、上に芯と照り。headDot なら先端に光の玉。
	void HudGlowArc(Builder& b, float cx, float cy, float r, float fromDeg, float toDeg, float thick, const Color& color, float a, bool headDot)
	{
		if (std::fabs(toDeg - fromDeg) < 0.2f || a <= 0.002f) return;
		HudArc(b, cx, cy, r, fromDeg, toDeg, thick * 3.4f, WithAlpha(color, 0.40f * a), T_ArcGlow);
		HudArc(b, cx, cy, r, fromDeg, toDeg, thick, WithAlpha(color, a));
		HudArc(b, cx, cy, r + thick * 0.12f, fromDeg, toDeg, thick * 0.32f, WithAlpha(kWhite, 0.50f * a));
		if (headDot)
		{
			const float rad = toDeg * kDeg;
			const float hx = cx + std::sin(rad) * r, hy = cy + std::cos(rad) * r;
			b.Quad(T_CircleGlow, hx, hy, thick * 4.2f, thick * 4.2f, WithAlpha(color, 0.95f * a));
			b.Quad(T_Circle, hx, hy, thick * 0.95f, thick * 0.95f, WithAlpha(kWhite, a));
		}
	}

	// 放射状の目盛り。majorEvery ごとに長く太くする。
	void HudTicks(Builder& b, float cx, float cy, float r0, float r1, int count, float offsetDeg, float width, const Color& color,
		int majorEvery = 0, float majorBoost = 1.0f)
	{
		if (color.w <= 0.002f) return;
		for (int i = 0; i < count; ++i)
		{
			const bool major = majorEvery > 0 && i % majorEvery == 0;
			const float rad = (offsetDeg + 360.0f * static_cast<float>(i) / static_cast<float>(count)) * kDeg;
			const float rr0 = major ? r0 - (r1 - r0) * 0.9f : r0;
			const float rm = (rr0 + r1) * 0.5f;
			const Color c = major ? WithAlpha(color, (std::min)(1.0f, color.w * majorBoost)) : color;
			b.Quad(T_White, cx + std::sin(rad) * rm, cy + std::cos(rad) * rm, major ? width * 1.7f : width, r1 - rr0, c, -1.0f, -rad);
		}
	}

	// ゲージの下地: 暗い円盤と、まわりの後光。
	void HudDisc(Builder& b, float cx, float cy, float r, const Color& tint, float glow, float a)
	{
		if (glow > 0.002f) b.Quad(T_RingGlow, cx, cy, r * 2.9f, r * 2.9f, WithAlpha(tint, glow * a));
		b.Quad(T_Disc, cx, cy, r * 2.0f, r * 2.0f, Color{ 0.035f, 0.03f, 0.09f, 0.82f * a });
	}

	// HUD が出てきてからの時間で、部品ごとに少しずつ遅らせて出す（delay 秒後から dur 秒で 0→1）。
	float HudIntro(const HudRuntime& s, float delay, float dur = 0.45f) { return EaseOutCubic((s.visibleTime - delay) / dur); }

	// 配置（仮想 1920×1080、中心が原点、上が +Y）は下の v2 の定数。

	// ---- ゲーム中 HUD（v2） ----
	// 左上: ステージ名と、横長の体力ゲージ。右上: 時刻の札と鍵の穴。
	// 部品は Docs/tools/make_hud_v2_textures.py で作る PNG（平らな形とはっきりした縁だけ）。
	// 光のぼかし・粒・震え・回る目盛りは使わない（重ねるほど「生成した絵」のように見えるため）。
	constexpr float kHpIconX = -884.0f, kHpRowY = 452.0f, kHpIconSize = 46.0f;
	constexpr float kHpFrameX0 = -852.0f, kHpFrameX1 = -472.0f, kHpFrameH = 30.0f, kHpInset = 5.0f;
	constexpr float kStageNameY = 500.0f;
	constexpr float kClockRight = 920.0f, kClockPanelY = 466.0f, kClockW = 214.0f, kClockH = 56.0f;
	constexpr float kKeyRowY = 404.0f;
	const Color kUiInk{ 0.95f, 0.94f, 0.98f, 1.0f };

	// 左上: 体力ゲージ。日なたで減り、影の中で戻る（消えるまでの残り）。
	// 減った分は白い「減った跡」が少し遅れて追いかける。左の印は 影（おばけ）⇔ 太陽 が入れ替わる。
	void BuildHudSoulGauge(Builder& b, HudRuntime& s, float a, const Color& highlight)
	{
		(void)highlight;
		const float in = HudIntro(s, 0.0f, 0.45f);
		const float ta = a * in;
		if (ta <= 0.002f) return;
		const float slide = (1.0f - in) * -30.0f;
		const float health = 1.0f - Sat(s.gaugeShown);
		const float trail = (std::max)(health, 1.0f - Sat(s.gaugeTrail));
		const float sunT = s.sunBlend;
		const Color safe{ 0.62f, 0.88f, 0.95f, 1.0f };
		const Color warm{ 0.98f, 0.72f, 0.36f, 1.0f };
		const Color danger{ 0.94f, 0.34f, 0.30f, 1.0f };
		Color fill = MixColor(safe, warm, sunT);
		fill = MixColor(fill, danger, SmoothStepf(0.55f, 0.20f, health) * sunT);
		// 残りが少ない日なたでは、ゆっくり明滅させて知らせる（震えや光の輪は使わない）。
		const float lowBlink = sunT * SmoothStepf(0.35f, 0.10f, health) * (0.5f + 0.5f * std::sin(s.time * 7.0f));
		fill = MixColor(fill, Color{ 1.0f, 0.86f, 0.82f, 1.0f }, 0.35f * lowBlink);

		// 枠
		const float x0 = kHpFrameX0 + slide, x1 = kHpFrameX1 + slide;
		b.Quad(T_V2Frame, (x0 + x1) * 0.5f, kHpRowY, x1 - x0, kHpFrameH, Color{ 1.0f, 1.0f, 1.0f, ta }, 12.0f);
		// 中身（左から残りの割合ぶん切り出す）
		const float ix0 = x0 + kHpInset, iw = (x1 - x0) - 2.0f * kHpInset, ih = kHpFrameH - 2.0f * kHpInset;
		if (trail > health + 0.002f)
		{
			const float tx0 = ix0 + iw * health, tw = iw * (trail - health);
			b.QuadUV(T_V2Fill, tx0 + tw * 0.5f, kHpRowY, tw, ih, health, 0.0f, trail, 1.0f, Color{ 1.0f, 0.95f, 0.90f, 0.70f * ta });
		}
		if (health > 0.002f)
		{
			const float fw = iw * health;
			b.QuadUV(T_V2Fill, ix0 + fw * 0.5f, kHpRowY, fw, ih, 0.0f, 0.0f, health, 1.0f, WithAlpha(fill, ta));
		}
		// 25% ごとの区切り
		for (int i = 1; i < 4; ++i)
			b.Quad(T_White, ix0 + iw * 0.25f * static_cast<float>(i), kHpRowY, 2.0f, ih, Color{ 0.07f, 0.06f, 0.11f, 0.55f * ta });

		// 左の印: 影（おばけ）と太陽。替わった瞬間だけ少し弾む。
		const float swap = EaseOutBack((s.time - s.stateSwapTime) / 0.3f);
		const float iconS = kHpIconSize * (0.9f + 0.1f * swap);
		const float ix = kHpIconX + slide;
		if (sunT < 0.999f) b.Quad(T_V2Ghost, ix, kHpRowY + 1.0f, iconS, iconS, WithAlpha(kUiInk, (1.0f - sunT) * ta));
		if (sunT > 0.001f) b.Quad(T_V2Sun, ix, kHpRowY, iconS, iconS, WithAlpha(warm, sunT * ta));
	}

	// 左上: ステージ名と、今の状態（影の中 / 日なた）。
	void BuildHudStageInfo(Builder& b, HudRuntime& s, float a, const Color& accent, const Color& highlight)
	{
		(void)accent; (void)highlight;
		const float in = HudIntro(s, 0.08f, 0.45f);
		const float ta = a * in;
		if (ta <= 0.002f) return;
		const float slide = (1.0f - in) * -30.0f;
		char stage[48];
		if (s.context.tutorial) std::snprintf(stage, sizeof(stage), "チュートリアル");
		else std::snprintf(stage, sizeof(stage), "ステージ %d-%d", s.context.worldIndex, s.context.stageIndex);
		TextStyle st; st.size = 24.0f; st.title = true; st.shadow = true; st.color = WithAlpha(kUiInk, 0.92f);
		b.Text("h_stage", stage, -910.0f + slide, kStageNameY, st, ta);

		const float sunT = s.sunBlend;
		const Color tint = MixColor(Color{ 0.70f, 0.90f, 0.96f, 1.0f }, Color{ 0.99f, 0.76f, 0.44f, 1.0f }, sunT);
		TextStyle ls; ls.size = 18.0f; ls.title = true; ls.shadow = true; ls.color = tint;
		b.Text("h_shadow", sunT > 0.5f ? "日なた" : "影の中", kHpFrameX0 + 4.0f + slide, kHpRowY - 32.0f, ls, ta);
	}

	// 右上: 時刻の札。太陽 / 月の印・時刻・時間帯。夜の危険の間は文字と縁が赤くなる。
	float ClockDeg(float hour) { return (hour - 12.0f) * 15.0f; }

	void BuildHudClockDial(Builder& b, HudRuntime& s, float a, const Color& highlight)
	{
		(void)highlight;
		const float in = HudIntro(s, 0.05f, 0.45f);
		const float ta = a * in;
		if (ta <= 0.002f) return;
		float hour = GamePauseState::GetTimeOfDayHour();
		if (!std::isfinite(hour)) hour = 12.0f;
		hour = std::fmod(std::fmod(hour, 24.0f) + 24.0f, 24.0f);
		const float night = Sat(GamePauseState::GetTimeOfDayNightFactor());
		const Color dayC{ 0.99f, 0.82f, 0.45f, 1.0f };
		const Color nightC{ 0.70f, 0.78f, 1.0f, 1.0f };
		const Color dangerC{ 0.96f, 0.38f, 0.34f, 1.0f };
		const float dz = s.dangerBlend;
		Color tint = MixColor(dayC, nightC, night);
		tint = MixColor(tint, dangerC, dz);
		const float slide = (1.0f - in) * 30.0f;
		const float cx = kClockRight - kClockW * 0.5f + slide;
		const Color frameC = MixColor(Color{ 1.0f, 1.0f, 1.0f, 1.0f }, Color{ 1.0f, 0.55f, 0.52f, 1.0f }, dz);
		b.Quad(T_V2Frame, cx, kClockPanelY, kClockW, kClockH, WithAlpha(frameC, ta), 14.0f);

		const float iconX = kClockRight - kClockW + 32.0f + slide;
		if (night > 0.5f) b.Quad(T_V2Moon, iconX, kClockPanelY, 30.0f, 30.0f, WithAlpha(nightC, ta));
		else b.Quad(T_V2Sun, iconX, kClockPanelY, 34.0f, 34.0f, WithAlpha(dayC, ta));

		const int hh = static_cast<int>(hour);
		const int mm = (std::min)(static_cast<int>((hour - static_cast<float>(hh)) * 60.0f), 59);
		char clock[16];
		std::snprintf(clock, sizeof(clock), "%02d:%02d", hh, mm);
		TextStyle cs; cs.size = 30.0f; cs.title = true; cs.shadow = true; cs.color = kUiInk;
		b.Text("h_clock", clock, iconX + 26.0f, kClockPanelY + 1.0f, cs, ta);
		TextStyle ls; ls.size = 18.0f; ls.title = true; ls.pivotX = 1.0f; ls.color = tint; ls.shadow = true;
		b.Text("h_tod", dz > 0.5f ? "危険" : TimeOfDayLabel(hour), kClockRight - 16.0f + slide, kClockPanelY + 1.0f, ls, ta);
	}

	// 右上の下: 鍵の穴。拾うと金の鍵がはまって、一度だけ弾む。
	void BuildHudKeys(Builder& b, HudRuntime& s, float a, int total, int held, int used, const Color& highlight, float kY)
	{
		(void)highlight;
		if (total <= 0) return;
		const float in = HudIntro(s, 0.2f, 0.45f);
		const float ta = a * in;
		if (ta <= 0.002f) return;
		constexpr float kSlot = 40.0f, kGap = 8.0f;
		const Color gold{ 0.98f, 0.80f, 0.40f, 1.0f };
		const float since = s.time - s.keyFlashTime;
		const int got = held + used;
		const int shown = (std::min)(total, 10);
		const float slide = (1.0f - in) * 30.0f;
		for (int i = 0; i < shown; ++i)
		{
			const float x = kClockRight - kSlot * 0.5f - (kSlot + kGap) * static_cast<float>(shown - 1 - i) + slide;
			const bool have = i < got;
			const bool latest = have && i == got - 1;
			const float scale = latest ? EaseOutBack(Sat(since / 0.4f)) : 1.0f;
			b.Quad(T_V2Slot, x, kY, kSlot, kSlot, Color{ 1.0f, 1.0f, 1.0f, (have ? 1.0f : 0.75f) * ta });
			if (have) b.Quad(T_V2Key, x, kY, kSlot * 0.66f * scale, kSlot * 0.66f * scale, WithAlpha(gold, ta), -1.0f, 0.6f);
			else b.Quad(T_V2Key, x, kY, kSlot * 0.58f, kSlot * 0.58f, Color{ 0.62f, 0.60f, 0.72f, 0.40f * ta }, -1.0f, 0.6f);
		}
	}

	// 左中: チェックポイントに着いた時の知らせ。
	void BuildHudCheckpointToast(Builder& b, HudRuntime& s, float a, const Color& accent, const Color& highlight)
	{
		const float t = s.time - s.checkpointToastTime;
		if (t < 0.0f || t > 2.8f) return;
		const float inT = EaseOutCubic(t / 0.35f);
		const float outT = 1.0f - EaseOutCubic((t - 2.3f) / 0.5f);
		const float ta = inT * outT * a;
		const float x = -960.0f + 250.0f * inT;
		constexpr float kY = 170.0f;
		b.Quad(T_SoftGlow, x - 30.0f, kY, 560.0f, 170.0f, WithAlpha(accent, 0.35f * ta), 80.0f);
		b.Quad(T_Panel, x - 40.0f, kY, 440.0f, 84.0f, Color{ 0.06f, 0.05f, 0.13f, 0.88f * ta }, 18.0f);
		b.Quad(T_PanelBorder, x - 40.0f, kY, 440.0f, 84.0f, WithAlpha(highlight, 0.7f * ta), 18.0f);
		b.Quad(T_Diamond, x - 220.0f, kY, 22.0f, 22.0f, WithAlpha(highlight, ta));
		TextStyle ts; ts.size = 32.0f; ts.title = true; ts.shadow = true;
		b.Text("h_cp", "チェックポイント", x - 196.0f, kY + 10.0f, ts, ta);
		TextStyle es; es.size = 14.0f; es.title = true; es.color = WithAlpha(highlight, 0.9f);
		b.Text("h_cp_en", Spaced("CHECKPOINT"), x - 194.0f, kY - 24.0f, es, ta);
	}

	// =================================================================
	// 時間操作（時の力・状態バッジ・ダイアル・解放演出）
	// =================================================================
	// 仮想キー → キーキャップの文字。KeyHint は const char* を持つので、文字列は使い回す。
	const char* KeyCapLabel(int vk)
	{
		static std::array<std::string, 256> s_labels;
		if (vk < 0 || vk > 255) return "?";
		std::string& label = s_labels[static_cast<size_t>(vk)];
		if (label.empty())
		{
			if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) label = std::string(1, static_cast<char>(vk));
			else if (vk == VK_SPACE) label = "Space";
			else if (vk == VK_TAB) label = "Tab";
			else if (vk == VK_SHIFT) label = "Shift";
			else if (vk == VK_CONTROL) label = "Ctrl";
			else if (vk >= VK_F1 && vk <= VK_F12) label = "F" + std::to_string(vk - VK_F1 + 1);
			else label = "Key" + std::to_string(vk);
		}
		return label.c_str();
	}

	// 時間操作が使える状態か（時間操作は常時使える。演出中のロックは呼び出し側で見る）。
	bool TimeAbilityUsable(const ECS::cmp_TimeController& c)
	{
		return c.enabled;
	}

	void BuildKeyHintsCentered(Builder& b, const std::vector<KeyHint>& hints, float centerX, float y, float a, const std::string& prefix)
	{
		BuildKeyHints(b, hints, centerX + MeasureKeyHints(b.canvas(), hints) * 0.5f, y, a, prefix);
	}

	// ダイアルの位置と大きさ（仮想画面）。sys_TimeControl の当たり判定と同じ式で求める。
	// 時間の状態。0: 通常, 1: 停止, 2: 巻き戻し, 3: 早送り
	enum TimeHudMode { TM_Normal = 0, TM_Pause = 1, TM_Rewind = 2, TM_Forward = 3 };

	int ResolveTimeHudMode()
	{
		if (!GameSharedState::IsTimeManipulationActive()) return TM_Normal;
		switch (GamePauseState::GetTimeFlowMode())
		{
		case GamePauseState::TimeFlowMode::Paused: return TM_Pause;
		case GamePauseState::TimeFlowMode::Rewind: return TM_Rewind;
		case GamePauseState::TimeFlowMode::FastForward: return TM_Forward;
		default: return TM_Normal;
		}
	}

	Color TimeModeColor(int mode)
	{
		switch (mode)
		{
		// 巻き戻しは青、早送りはオレンジ（時の足場のモデルも同じ色）。
		case TM_Rewind: return Color{ 0.30f, 0.58f, 1.0f, 1.0f };
		case TM_Forward: return Color{ 1.0f, 0.52f, 0.14f, 1.0f };
		case TM_Pause: return Color{ 0.84f, 0.82f, 1.0f, 1.0f };
		default: return Color{ 0.62f, 0.90f, 1.0f, 1.0f };
		}
	}

	// 巻き戻し / 早送り / 停止の印（矢印2つ・縦棒2本）。
	void BuildTimeModeGlyph(Builder& b, int mode, float x, float y, float size, const Color& color)
	{
		if (mode == TM_Pause)
		{
			b.Quad(T_Pill, x - size * 0.22f, y, size * 0.2f, size * 0.8f, color, size * 0.1f);
			b.Quad(T_Pill, x + size * 0.22f, y, size * 0.2f, size * 0.8f, color, size * 0.1f);
			return;
		}
		const float rot = mode == TM_Rewind ? kPi : 0.0f;
		const float dir = mode == TM_Rewind ? -1.0f : 1.0f;
		b.Quad(T_Chevron, x - dir * size * 0.22f, y, size * 0.62f, size * 0.62f, color, 0.0f, rot);
		b.Quad(T_Chevron, x + dir * size * 0.22f, y, size * 0.62f, size * 0.62f, color, 0.0f, rot);
	}

	// 画面下のまん中: 時間操作の台（v2）。まん中の丸い板に時の力の輪（区切りなしの円）と砂時計、
	// 左右に「Q 巻き戻し」「早送り E」の札。部品は Docs/tools/make_hud_v2_textures.py の PNG。
	// 光のぼかし・残像・粒は使わない。使っている側は札の縁と印が状態の色になり、名前の下に速さが出る。
	//   使い切って回復を待つ間: 札が沈み、輪が赤くなって下に「回復待ち」
	constexpr float kDeckY = -404.0f;          // 右下の操作説明（y -490、板の上端 -461）と重ならない高さ
	constexpr float kDeckPanelW = 236.0f, kDeckPanelH = 62.0f;
	constexpr float kDeckPanelGap = 74.0f;    // 丸い板の中心から札の内側の端まで
	constexpr float kDeckDiscR = 56.0f;
	constexpr float kDeckGaugeR = 44.0f;

	void BuildDeckWing(Builder& b, HudRuntime& s, int side, const ECS::cmp_TimeController& c, bool locked, float a, float in)
	{
		const bool rewind = side == 0;
		const Color tint = TimeModeColor(rewind ? TM_Rewind : TM_Forward);
		const float on = s.deckActive[side];
		const float dir = rewind ? -1.0f : 1.0f;                 // 外側の向き
		const float since = s.time - s.deckPressTime[side];
		const float pop = 1.0f + 0.05f * std::sin(kPi * Sat(since / 0.25f)) * (since < 0.25f ? 1.0f : 0.0f);
		const float slide = (1.0f - in) * 40.0f * dir;
		const float cx = dir * (kDeckPanelGap + kDeckPanelW * 0.5f) + slide;
		const float cy = kDeckY;
		const float w = kDeckPanelW * pop, h = kDeckPanelH * pop;
		const float sink = locked ? 0.5f : 1.0f;

		const Color frameC = MixColor(Color{ 1.0f, 1.0f, 1.0f, 1.0f }, tint, on);
		b.Quad(T_V2Frame, cx, cy, w, h, WithAlpha(frameC, (0.92f + 0.08f * on) * sink * a), 14.0f);

		// キーの札（外側の端）
		const float keyX = cx + dir * (w * 0.5f - 34.0f);
		if (IsPadUi())
		{
			// パッド: 巻き戻しは LT、早送りは RT の絵（押せない間は暗く沈める）。
			const int glyph = PadGlyphs::Find(rewind ? "@LT" : "@RT");
			const float gh = 48.0f, gw = gh * PadGlyphs::kGlyphs[glyph].aspect;
			const float shade = locked ? 0.6f : 1.0f;
			b.Quad(static_cast<Tex>(T_PadA + glyph), keyX, cy, gw, gh, Color{ shade, shade, shade, sink * a }, 0.0f);
		}
		else
		{
			b.Quad(T_Keycap, keyX, cy, 40.0f, 40.0f, Color{ 0.40f, 0.35f, 0.62f, 0.96f * sink * a }, 14.0f);
			TextStyle ks; ks.size = 20.0f; ks.title = true; ks.pivotX = 0.5f; ks.layerOffset = 2;
			b.Text(rewind ? "dk_kq" : "dk_ke", KeyCapLabel(rewind ? c.automaticRewindKey : c.automaticFastForwardKey), keyX, cy + 3.0f, ks, sink * a);
		}

		// 印（内側、丸い板寄り）
		const float iconX = cx - dir * (w * 0.5f - 30.0f);
		const Color iconC = MixColor(Color{ 0.80f, 0.78f, 0.90f, 1.0f }, tint, (std::max)(on, 0.35f));
		b.Quad(T_V2FF, iconX, cy, 30.0f, 30.0f, WithAlpha(iconC, sink * a), 0.0f, rewind ? kPi : 0.0f);

		// 名前と、使っている間は速さ
		const float textX = (keyX + iconX) * 0.5f;
		TextStyle ls; ls.size = 24.0f; ls.title = true; ls.pivotX = 0.5f; ls.shadow = true; ls.color = kUiInk;
		if (on > 0.5f)
		{
			b.Text(rewind ? "dk_lq" : "dk_le", rewind ? "巻き戻し" : "早送り", textX, cy + 10.0f, ls, sink * a);
			const float speed = rewind ? c.automaticRewindPlaybackSpeed * c.runtimeAutomaticBurstScale : GamePauseState::GetFastForwardScale();
			char text[24];
			std::snprintf(text, sizeof(text), "×%.1f", speed);
			TextStyle ss; ss.size = 18.0f; ss.title = true; ss.pivotX = 0.5f; ss.color = tint;
			b.Text(rewind ? "dk_sq" : "dk_se", text, textX, cy - 15.0f, ss, a);
		}
		else
		{
			b.Text(rewind ? "dk_lq" : "dk_le", rewind ? "巻き戻し" : "早送り", textX, cy + 1.0f, ls, sink * a);
		}
	}

	void BuildHudTimeDeck(Builder& b, HudRuntime& s, float a, const ECS::cmp_TimeController& c, int mode, const Color& highlight)
	{
		(void)highlight;
		const float in = HudIntro(s, 0.3f, 0.45f);
		const float ta = a * in;
		if (ta <= 0.002f) return;
		const bool locked = c.IsGaugeUseLocked();
		const bool cooling = c.IsAutomaticCoolingDown();

		// 待ちの間は札を沈めて「まだ押せない」を見せる。
		BuildDeckWing(b, s, 0, c, locked || cooling, ta, in);
		BuildDeckWing(b, s, 1, c, locked || cooling, ta, in);

		// まん中: 丸い板と、時の力の輪（区切りなしの円）
		const float g = Sat(s.shownTimeGauge);
		const bool using_ = mode == TM_Rewind || mode == TM_Forward;
		const Color lockC{ 0.94f, 0.36f, 0.34f, 1.0f };
		const Color lowC{ 1.0f, 0.30f, 0.22f, 1.0f };
		// 残りわずか: 鼓動のように2回打って休む。減るほど速く、使っている間はさらに速い。
		const float low = c.GaugeLowWeight();
		const float beatPhase = std::fmod(s.time * (1.1f + 1.1f * low + (using_ ? 0.6f : 0.0f)), 1.0f);
		const float beat = low > 0.0001f
			? Sat(std::exp(-beatPhase * 14.0f) + 0.6f * std::exp(-std::fabs(beatPhase - 0.22f) * 16.0f))
			: 0.0f;
		const Color baseTint = locked ? lockC : (using_ ? TimeModeColor(mode) : Color{ 0.62f, 0.86f, 0.95f, 1.0f });
		const Color tint = MixColor(baseTint, lowC, Sat(low * 1.6f) * (0.55f + 0.45f * beat));
		// 押せない時に押したら、板を横に震わせて赤く光らせる。
		const float denied = Sat(c.runtimeGaugeDeniedFlash);
		const float cx = std::sin(s.time * 70.0f) * 7.0f * denied, cy = kDeckY;
		const float R = kDeckDiscR * (0.9f + 0.1f * EaseOutBack((s.visibleTime - 0.3f) / 0.4f)) * (1.0f + 0.04f * beat * low);
		if (low > 0.0001f)
			b.Quad(T_CircleGlow, cx, cy, R * 3.4f, R * 3.4f, WithAlpha(lowC, (0.18f + 0.50f * beat) * Sat(low * 2.0f) * ta));
		if (denied > 0.002f)
			b.Quad(T_CircleGlow, cx, cy, R * 3.0f, R * 3.0f, WithAlpha(lockC, 0.75f * denied * ta));
		b.Quad(T_V2Disc, cx, cy, R * 2.0f, R * 2.0f, Color{ 1.0f, 1.0f, 1.0f, ta });
		const float gr = kDeckGaugeR * R / kDeckDiscR;
		// 区切りのない1本の円ゲージ（12時から時計回りに満ちる）
		HudArc(b, cx, cy, gr, 0.0f, 360.0f, 8.0f, Color{ 1.0f, 1.0f, 1.0f, 0.12f * ta }, T_V2Arc);
		if (g > 0.002f) HudArc(b, cx, cy, gr, 0.0f, 360.0f * g, 8.0f, WithAlpha(tint, ta), T_V2Arc);
		b.Quad(T_V2Hourglass, cx, cy, gr * 1.05f, gr * 1.05f, WithAlpha(locked ? Color{ 1.0f, 0.75f, 0.72f, 1.0f } : kUiInk, ta), -1.0f, s.hourglassRot);

		// 次の操作までの待ち: 輪の外側を細い弧が12時から減っていく。
		if (cooling && c.runtimeAutomaticCooldownTotal > 0.0001f)
		{
			const float left = Sat(c.runtimeAutomaticCooldownRemaining / c.runtimeAutomaticCooldownTotal);
			HudArc(b, cx, cy, R + 7.0f, 0.0f, 360.0f * left, 4.0f, Color{ 1.0f, 1.0f, 1.0f, 0.75f * ta }, T_V2Arc);
		}

		if (locked)
		{
			const float pulse = 0.65f + 0.35f * std::sin(s.time * 6.0f);
			TextStyle ls; ls.size = 18.0f; ls.title = true; ls.pivotX = 0.5f; ls.shadow = true; ls.color = Color{ 1.0f, 0.78f, 0.76f, 1.0f };
			b.Text("dk_name", "回復待ち", cx, kDeckY + R + 18.0f, ls, ta * pulse);
		}
		else if (low > 0.0001f)
		{
			TextStyle ls; ls.size = 18.0f; ls.title = true; ls.pivotX = 0.5f; ls.shadow = true; ls.color = Color{ 1.0f, 0.62f, 0.56f, 1.0f };
			b.Text("dk_name", "残りわずか", cx, kDeckY + R + 18.0f, ls, ta * (0.55f + 0.45f * beat));
		}
	}

	// 右下: 操作説明。始まってしばらくと、立ち止まっている間に右から滑り込んで出す。動き出すと引っ込み、
	// 「ポーズ」だけ残す。時間操作を手に入れた後は、時間操作のキーも入れる。
	void BuildHudControls(Builder& b, HudRuntime& s, float a, const ECS::cmp_TimeController* timeController)
	{
		const float show = EaseOutCubic(s.controlsShow) * EaseOutCubic((s.playTime - 0.4f) / 0.6f);
		const float y = -490.0f;
		const bool timeUsable = timeController && TimeAbilityUsable(*timeController) && GameSharedState::IsTimeManipulationInputAllowed();
		if (show > 0.002f)
		{
			std::vector<KeyHint> hints;
			if (IsPadUi())
			{
				hints = {
					{ { "@LS" }, "移動" },
					{ { "@RS" }, "カメラ" },
					{ { "@A" }, "ジャンプ" },
				};
			}
			else
			{
				hints = {
					{ { "W", "A", "S", "D" }, "移動" },
					{ { "Space" }, "ジャンプ" },
				};
			}
			(void)timeUsable; // 巻き戻し・早送りのキーは、画面下のまん中の台に出している
			hints.push_back({ { IsPadUi() ? "@MENU" : "Esc" }, "ポーズ" });
			const float width = MeasureKeyHints(b.canvas(), hints);
			const float slide = (1.0f - show) * 140.0f;
			// 下に平らな板を敷いて、背景が明るくても読めるようにする（ぼかした光は使わない）。
			b.Quad(T_V2Frame, 900.0f - width * 0.5f + slide, y, width + 36.0f, 58.0f, Color{ 1.0f, 1.0f, 1.0f, 0.95f * show * a }, 14.0f);
			BuildKeyHints(b, hints, 900.0f + slide, y, a * show, "h_ctl");
		}
		const float minA = (1.0f - show) * 0.55f;
		if (minA > 0.002f) BuildKeyHints(b, { { { IsPadUi() ? "@MENU" : "Esc" }, "ポーズ" } }, 900.0f, y, a * minA, "h_ctl_min");
	}
}

namespace
{
	// HUD が読むゲームの状態 (1フレーム分)。
	struct HudGameState
	{
		bool inShadow = true;
		bool gameOver = false;
		float gauge = 0.0f;
		int keyTotal = 0, keyHeld = 0, keyUsed = 0;
		int activeCheckpoint = -1;
		const ECS::cmp_TimeController* timeController = nullptr;
	};

	HudGameState ReadHudGameState(ECS::World& world)
	{
		HudGameState g{};
		world.View<cmp_Player>([&](ECS::Entity, cmp_Player& player)
			{
				g.inShadow = player.m_shadow;
				g.gameOver = player.m_gameOver;
				g.gauge = player.m_disappearanceGauge;
			});
		world.View<cmp_KeyItem>([&](ECS::Entity, cmp_KeyItem& key)
			{
				if (!key.m_enabled) return;
				++g.keyTotal;
				if (key.m_runtimeState == static_cast<int>(cmp_KeyItem::State::Held)) ++g.keyHeld;
				else if (key.m_runtimeState == static_cast<int>(cmp_KeyItem::State::Used)) ++g.keyUsed;
			});
		world.View<cmp_Checkpoint>([&](ECS::Entity e, cmp_Checkpoint& cp)
			{
				if (cp.m_isActive) g.activeCheckpoint = static_cast<int>(e.index);
			});
		// 時間操作（sys_TimeControl と同じく、有効なものの中で一番若いEntityを使う）
		uint32_t timeControllerIndex = UINT32_MAX;
		world.View<ECS::cmp_TimeController>([&](ECS::Entity e, ECS::cmp_TimeController& c)
			{
				if (!c.enabled) return;
				if (!g.timeController || e.index < timeControllerIndex)
				{
					g.timeController = &c;
					timeControllerIndex = e.index;
				}
			});
		return g;
	}

	// 日なたダメージの赤い演出と、焼ける音。
	void UpdateHudSunDamage(ECS::World& world, HudRuntime& s, const HudGameState& g, bool gameplay, float step)
	{
		const bool inSun = gameplay && !g.inShadow && !g.gameOver && !GameSharedState::IsDebugPlayerInvincible();
		const float gaugeNow = Sat(g.gauge);
		// 倒れた時は、赤い縁をゆっくり引く（倒れた瞬間に消すと、縁が突然消えたように見える）。
		s.damage = Approach(s.damage, inSun ? 0.45f + 0.55f * gaugeNow : 0.0f, step, inSun ? 3.0f : (g.gameOver ? 1.6f : 3.5f));
		s.beatPhase += step * Lerp(1.1f, 2.5f, gaugeNow);
		if (inSun && !s.wasInSun)
		{
			s.sunHitTime = s.time;
			// じゅっと焼ける音。影の縁を出入りして鳴りっぱなしにならないよう、間を空ける。
			// 「日なたに出た」(Player.Sunlight.Enter) をプレイヤーへ送る。音などはその受信ノードが出す。
			std::vector<ECS::Entity> players;
			world.View<cmp_Player>([&](ECS::Entity e, cmp_Player&) { players.push_back(e); });
			for (const ECS::Entity e : players) NODEGRAPH_SIGNAL(world, e, PlayerSignals::PlayerSunlightEnter);
		}
		s.wasInSun = inSun;
		if (s.embers.empty()) s.embers = MakeMotes(97531u, 42);
	}

	// ゲームオーバーになった瞬間 (原因とやり直す場所)、チェックポイント・鍵の知らせ。
	void UpdateHudEvents(HudRuntime& s, const HudGameState& g, bool introDone, bool editing)
	{
		if (g.gameOver && !s.wasGameOver && !editing)
		{
			s.gameOverTime = s.time;
			s.gameOverReal = std::chrono::steady_clock::now();
			s.gameOverCause = GamePauseState::IsNightShadowPhaseActive() ? 2 : (s.wasInSun || g.gauge >= 0.95f ? 1 : 0);
			CheckpointRuntime::ActiveCheckpointInfo info{};
			s.gameOverFromCheckpoint = CheckpointRuntime::GetActiveCheckpoint(info) && info.valid;
			if (s.wisps.empty()) s.wisps = MakeMotes(13579u, 36);
			// この後の読み込み直しを、次のシーンでリトライ演出として受け取る。
			NoteRetryHandoff(s.context);
		}
		s.wasGameOver = g.gameOver;

		// 新しいチェックポイントを有効にした時だけ知らせる（ステージ開始時の状態は知らせない）。
		if (!s.checkpointKnown && introDone)
		{
			s.checkpointKnown = true;
			s.lastCheckpointIndex = g.activeCheckpoint;
		}
		else if (s.checkpointKnown && g.activeCheckpoint != s.lastCheckpointIndex)
		{
			if (g.activeCheckpoint >= 0) s.checkpointToastTime = s.time;
			s.lastCheckpointIndex = g.activeCheckpoint;
		}
		if (g.keyHeld + g.keyUsed > s.lastHeldKeys) s.keyFlashTime = s.time;
		s.lastHeldKeys = g.keyHeld + g.keyUsed;
	}

	// 円形ゲージ・時計・砂時計の回転などの演出値。
	void UpdateHudGaugeAnimation(HudRuntime& s, const HudGameState& g, bool visible, int timeMode, float step)
	{
		if (visible) s.visibleTime += step;
		else if (s.alpha < 0.01f) s.visibleTime = 0.0f; // 隠れきったら、次に出る時にもう一度順に出す
		// 減った跡: 増える時は遅れて追い、回復する時はすぐ合わせる。
		if (s.gaugeShown <= s.gaugeTrail) s.gaugeTrail = s.gaugeShown;
		else s.gaugeTrail = Approach(s.gaugeTrail, s.gaugeShown, step, 2.2f);
		if (!s.stateKnown)
		{
			s.stateKnown = true;
			s.lastInShadow = g.inShadow;
		}
		else if (g.inShadow != s.lastInShadow)
		{
			s.lastInShadow = g.inShadow;
			s.stateSwapTime = s.time;
		}
		s.soulSpin += step * (5.0f + 70.0f * s.sunBlend);

		const float rate = GamePauseState::GetTimeOfDayManipulationRate();
		const float rateDeg = std::isfinite(rate) ? std::clamp(rate * 90.0f, -360.0f, 360.0f) : 0.0f;
		s.clockSpin += step * (timeMode == TM_Normal ? 3.0f : rateDeg);
		s.timeSpin += step * (timeMode == TM_Forward ? 160.0f : timeMode == TM_Rewind ? -160.0f : timeMode == TM_Pause ? 0.0f : 8.0f);
		if (timeMode == TM_Forward) s.hourglassRot -= step * 5.0f;
		else if (timeMode == TM_Rewind) s.hourglassRot += step * 5.0f;
		else s.hourglassRot = Approach(s.hourglassRot, std::round(s.hourglassRot / kPi) * kPi, step, 8.0f); // 使い終わったら、近いほうの向き（立った砂時計）へ戻す。
	}

	// 止まっている時間（操作説明をもう一度出すため）。
	void UpdateHudIdleTime(ECS::World& world, HudRuntime& s, float step)
	{
		world.View<cmp_Player, ECS::TransformComponent>([&](ECS::Entity, cmp_Player&, ECS::TransformComponent& tr)
			{
				const auto p = tr.world.Translation();
				const float dx = p.x - s.lastPlayerX, dy = p.y - s.lastPlayerY, dz = p.z - s.lastPlayerZ;
				const bool moved = !s.hasLastPlayerPos || dx * dx + dy * dy + dz * dz > 0.0004f;
				s.idleTime = moved ? 0.0f : s.idleTime + step;
				s.lastPlayerX = p.x;
				s.lastPlayerY = p.y;
				s.lastPlayerZ = p.z;
				s.hasLastPlayerPos = true;
			});
		const bool wantControls = s.playTime < 9.0f || s.idleTime > 1.8f;
		s.controlsShow = Approach(s.controlsShow, wantControls ? 1.0f : 0.0f, step, wantControls ? 5.0f : 4.0f);
	}

	// 画面下の時間操作の台: 使っている側を光らせ、押した瞬間を覚える。
	void UpdateHudTimeDeck(HudRuntime& s, const ECS::cmp_TimeController* controller, int timeMode, bool gameplay, float step)
	{
		if (controller)
		{
			const float gaugeRatio = controller->gaugeMax > 0.0001f ? Sat(controller->runtimeGauge / controller->gaugeMax) : 0.0f;
			s.shownTimeGauge = Approach(s.shownTimeGauge, gaugeRatio, step, 14.0f);
		}
		for (int side = 0; side < 2; ++side)
		{
			const int myMode = side == 0 ? TM_Rewind : TM_Forward;
			const bool on = timeMode == myMode && gameplay;
			s.deckActive[side] = Approach(s.deckActive[side], on ? 1.0f : 0.0f, step, on ? 16.0f : 9.0f);
			if (on && s.deckLastMode != myMode) s.deckPressTime[side] = s.time;
		}
		s.deckLastMode = timeMode;
		s.deckFlow += step * 1.6f;
	}

	// HUD 本体を組み立てる。
	void BuildGameHudFrame(Builder& b, HudRuntime& s, const HudGameState& g, int timeMode)
	{
		const float a = s.alpha;
		if (a <= 0.002f) return;
		const ECS::cmp_TitleMenu& style = PauseStyle();
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		// 画面のふちを少しだけ暗くして奥行きを出す。
		b.Quad(T_Vignette, 0, 0, vw, vh, Color{ 0.0f, 0.0f, 0.02f, 0.32f * a });
		BuildHudSunDamage(b, s, Sat(g.gauge), false, a);

		// 画面の配置（仮想 1920×1080、中心が原点）。重ならないよう、四隅ごとに上から順に積む。
		//   左上: ステージ名 → 影メーター
		//   右上: 時計 → 鍵
		//   左中: チェックポイントの知らせ / 右下: 操作説明 / 中央下: 時間操作の台（巻き戻し・時の力・早送り）
		BuildHudSoulGauge(b, s, a, style.highlightColor);
		BuildHudStageInfo(b, s, a, style.accentColor, style.highlightColor);
		// 力を手に入れていて、このステージで時間操作を使える時だけ出す（使えないステージで Q / E を見せない）。
		if (g.timeController && g.timeController->stageGaugeHudEnabled && TimeAbilityUsable(*g.timeController) &&
			GameSharedState::IsTimeManipulationInputAllowed())
			BuildHudTimeDeck(b, s, a, *g.timeController, timeMode, style.highlightColor);
		BuildHudClockDial(b, s, a, style.highlightColor);
		BuildHudKeys(b, s, a, g.keyTotal, g.keyHeld, g.keyUsed, style.highlightColor, kKeyRowY); // 時刻の札の下
		BuildHudCheckpointToast(b, s, a, style.accentColor, style.highlightColor);
		BuildHudControls(b, s, a, g.timeController);
	}
}

void ECS::sys_GameHud::Update(ECS::World& world, float dt)
{
	(void)dt;
	HudRuntime& s = HudState();
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial)
	{
		s = HudRuntime{};
		s.world = &world;
		s.sceneSerial = serial;
		s.context = StageProgress::ResolveCurrent();
		if (s.context.IsStage()) s.stageCount = CountStagesInWorld(s.context.worldIndex);
	}
	if (!s.context.IsPlayable()) return;

	const float step = RealDeltaSeconds(s.last);
	s.time += step;

	// ---- 表示してよい時だけ出す（開始演出・ポーズ・クリア演出・エディタ編集中は隠す） ----
	const IntroRuntime& intro = IntroState();
	const bool introDone = intro.world == &world && intro.sceneSerial == serial &&
		(intro.phase == IntroRuntime::Done || (intro.phase == IntroRuntime::Go && intro.phaseTime > 0.6f));
	const PauseRuntime& pause = PauseState();
	const bool paused = pause.world == &world && pause.open;
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	const bool stopped = !scene || scene->IsGameplaySimulationStopped();
	const bool editing = EditorRuntimeState::IsEditorUiVisible() && !EditorRuntimeState::IsPlayMode();

	const HudGameState g = ReadHudGameState(world);
	// 開始演出・ゲームオーバーの間は、エフェクトや木の時計を演出の上に出さない（PresentationRuntime）。
	PresentationRuntime::Publish(&world, !introDone, g.gameOver);

	const bool gameplay = introDone && !paused && !stopped && !editing;
	const bool visible = gameplay && !g.gameOver;
	// 倒れた時はゲージやボタンもゆっくり引く（一瞬で消すと、画面が切り替わったように見える）。
	s.alpha = Approach(s.alpha, visible ? 1.0f : 0.0f, step, visible ? 6.0f : (g.gameOver ? 4.0f : 14.0f));
	if (visible) s.playTime += step;
	s.sunBlend = Approach(s.sunBlend, g.inShadow ? 0.0f : 1.0f, step, 10.0f);
	s.gaugeShown = Approach(s.gaugeShown, Sat(g.gauge), step, 12.0f);
	s.dangerBlend = Approach(s.dangerBlend, GamePauseState::IsNightShadowPhaseActive() ? 1.0f : 0.0f, step, 5.0f);

	UpdateHudSunDamage(world, s, g, gameplay, step);
	UpdateHudEvents(s, g, introDone, editing);
	const int timeMode = g.timeController ? ResolveTimeHudMode() : TM_Normal;
	UpdateHudGaugeAnimation(s, g, visible, timeMode, step);
	UpdateHudIdleTime(world, s, step);
	// ステージ中は時間操作の表示をこの HUD が受け持つ（sys_TimeControl の ImGui 版は止まる）。
	if (!editing && g.timeController) GameHudTimeUi::MarkSpriteHudActive();
	UpdateHudTimeDeck(s, g.timeController, timeMode, gameplay, step);

	EnsureCanvasResources(s.canvas, PauseStyle().textureFolder, "");
	Builder b(s.canvas, world);
	BuildGameHudFrame(b, s, g, timeMode);
	BuildHudGameOver(b, s, PauseStyle().accentColor, PauseStyle().highlightColor);
	b.Finish();
	PrepareTextsWhilePaused(world);
}

void ECS::sys_GameHud::DrawSprite2D(ECS::World& world)
{
	HudRuntime& s = HudState();
	if (s.world != &world || s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial())
	{
		PresentationRuntime::PublishScreenBlack(&world, 0.0f);
		return;
	}
	if (s.alpha <= 0.002f && s.damage <= 0.002f && s.gameOverTime < 0.0f)
	{
		PresentationRuntime::PublishScreenBlack(&world, 0.0f);
		return;
	}

	// ゲームオーバーの最後の暗転。倒れた瞬間からの実時間で進めるので、読み込みの切り替えで
	// ゲームの更新が止まっても途中で止まらず、真っ黒まで届く。
	float black = 0.0f;
	if (s.gameOverTime >= 0.0f)
	{
		const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - s.gameOverReal).count();
		black = EaseInOutSine((t - kGameOverFadeStart) / 0.45f);
	}
	PresentationRuntime::PublishScreenBlack(&world, black);
	if (black > 0.002f)
	{
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		GameMenuUi::Quad q;
		q.tex = T_White; q.x = 0.0f; q.y = 0.0f; q.w = vw; q.h = vh; q.color = Color{ 0.0f, 0.0f, 0.0f, black }; q.corner = -1.0f; q.rotation = 0.0f;
		s.canvas.quads.push_back(q);
		DrawCanvas(s.canvas);
		s.canvas.quads.pop_back();
		return;
	}
	DrawCanvas(s.canvas);
}

namespace HRGen_sys_GameHud
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_GameHud);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_GameHud>(); }
}

void Register_sys_GameHud(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	// ゲーム中の HUD は開始演出・ポーズより奥に描く。
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GameHud, 506, &HRGen_sys_GameHud::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_GameHud::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_GameHud::kTypeKey);
		host.Log(message.c_str());
	}
}
