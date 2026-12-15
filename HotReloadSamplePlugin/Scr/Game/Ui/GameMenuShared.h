#pragma once
#include "Framework/Core/AppMath.h"

// タイトル/ポーズ/HUD等のゲームメニュー系システムで共有する描画・入力・遷移の補助。

#include "framework.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <DirectXMath.h>
#include <Xinput.h>
#include <imgui.h>
#include <imgui_internal.h>
#include "Framework/Audio/MyAudio.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Framework/Core/AssetsDX12.h"
#include "Framework/Runtime/RuntimeGroundIndicators.h"
#include "Framework/Camera/Camera.h"
#include "Framework/Runtime/UserSettings.h"
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Input/Key.h"
#include "Framework/Input/Mouse.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/ShaderManager.h"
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
#include "Framework/Scene/BaseScene.h"
#include "Framework/Scene/SceneFactory.h"
#include "Framework/Scene/SceneManager.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Ui/PadGlyphs.h"

namespace GameMenuUi
{
	using Color = DirectX::XMFLOAT4;

	constexpr float kPi = kAppPi;


	// ---------------------------------------------------------------
	// 補間・色
	// ---------------------------------------------------------------
	float Sat(float v);

	float Lerp(float a, float b, float t);

	float EaseOutCubic(float t);

	float SmoothStepf(float e0, float e1, float x);

	float EaseInOutSine(float t);

	float EaseOutBack(float t);

	float Approach(float current, float target, float dt, float speed);

	Color WithAlpha(const Color& c, float a);

	Color ToLinear(const Color& c);

	Color MixColor(const Color& a, const Color& b, float t);

	inline const Color kWhite{ 1.0f, 1.0f, 1.0f, 1.0f };


	// 英字を1文字ずつ空けて、見出しの下に添える飾り文字にする（"PAUSE" -> "P A U S E"）。
	std::string Spaced(const std::string& text);


	// UI はゲーム時間ではなく実時間で動かす（ポーズ中・重いフレームでも止まらないように）。
	float RealDeltaSeconds(std::chrono::steady_clock::time_point& last);


	// ---------------------------------------------------------------
	// 画像（設定画面と同じフォルダの部品を使う）
	// ---------------------------------------------------------------
	enum Tex
	{
		T_White, T_Panel, T_PanelBorder, T_Pill, T_PillBorder, T_SoftGlow, T_GradientV, T_LineFade,
		T_Vignette, T_CircleGlow, T_Chevron, T_Diamond, T_Ornament, T_Keycap, T_Circle, T_Logo,
		T_ArcSeg, T_ArcGlow, T_RingGlow, T_Disc, T_IconSun, T_IconMoon, T_IconGhost, T_IconKey, T_IconHourglass,
		T_DeckWingL, T_DeckWingR, T_DeckEdgeL, T_DeckEdgeR, T_DeckGlowL, T_DeckGlowR, T_DeckMedal, T_DeckIconFF,
		T_KeyBadge, T_KeyBadgeRim,
		// ゲーム中 HUD（v2）。Docs/tools/make_hud_v2_textures.py で作る。
		T_V2Frame, T_V2Fill, T_V2Ghost, T_V2Sun, T_V2Moon, T_V2Key, T_V2Slot,
		T_V2Disc, T_V2Arc, T_V2Hourglass, T_V2FF,
		// Xbox コントローラーのボタンの絵（PadGlyphs::kGlyphs と同じ並び）。
		T_PadA, T_PadB, T_PadX, T_PadY, T_PadLB, T_PadRB, T_PadLT, T_PadRT,
		T_PadMenu, T_PadView, T_PadDpad, T_PadDpadUD, T_PadDpadLR, T_PadLS, T_PadRS,
		T_Count
	};
	static_assert(T_Count - T_PadA == PadGlyphs::kCount, "PadGlyphs::kGlyphs と Tex の並びをそろえる");


	// 仮想画面（1920×1080、中心が原点、上が +Y）上の1枚の絵。
	struct Quad
	{
		Tex tex = T_White;
		float x = 0, y = 0, w = 0, h = 0;
		Color color{ 1, 1, 1, 1 };
		float rotation = 0.0f;
		float corner = -1.0f;
		// 画像のどこを貼るか（ゲージを割合ぶんだけ切り出す時に使う）。9-slice の板では使わない。
		float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
	};


	struct TextStyle
	{
		float size = 28.0f;
		Color color{ 1, 1, 1, 1 };
		float pivotX = 0.0f, pivotY = 0.5f;
		bool title = false;
		bool shadow = false;
		int layerOffset = 0;
	};


	struct TextSlot
	{
		ECS::Entity entity{};
		bool used = false;
	};


	struct Hit
	{
		int type = 0;  // 0: メニュー項目, 1: はい, 2: いいえ
		int index = 0;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		bool Contains(float x, float y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
	};


	struct Mote { float x, y, speed, size, phase, alpha; };


	// 1つのメニュー画面が持つ描画の材料（板・文字・当たり判定）。
	struct Canvas
	{
		std::vector<Quad> quads;
		std::vector<Hit> hits;
		std::unordered_map<std::string, TextSlot> texts;
		std::shared_ptr<Texture> textures[T_Count];
		bool texturesLoaded = false;
		ImFont* titleFont = nullptr;
		ImFont* bodyFont = nullptr;
		std::string titleFontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Bold.ttf";
		std::string bodyFontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Medium.ttf";
		int textLayer = 900;
	};


	struct Screen { float width, height, scale; };

	Screen CurrentScreen();


	// 画面全体を覆う大きさ（仮想ピクセル）。
	void ScreenExtent(float& vw, float& vh);


	bool MouseVirtual(float& outX, float& outY);


	float MeasureText(ImFont* font, const std::string& text, float size);


	void EnsureCanvasResources(Canvas& c, const std::string& textureFolder, const std::string& logoPath);


	std::vector<Mote> MakeMotes(uint32_t seed, int count);


	// 文字の Entity で使う Update フェーズ（ポーズ中の一括停止の対象外にする）。
	constexpr ECS::SystemPhaseMask kTextPhases =
		ECS::PhaseBit(ECS::SystemPhase::PreUpdate) | ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::PostUpdate);


	bool IsGameUiHidden();

	class Builder
	{
	public:
		Builder(Canvas& c, ECS::World& world) : m_c(c), m_world(world)
		{
			m_c.quads.clear();
			m_c.hits.clear();
			for (auto& [key, slot] : m_c.texts) slot.used = false;
		}

		void Quad(Tex tex, float x, float y, float w, float h, const Color& color, float corner = -1.0f, float rotation = 0.0f)
		{
			if (color.w <= 0.002f || w <= 0.0f || h <= 0.0f) return;
			GameMenuUi::Quad q;
			q.tex = tex; q.x = x; q.y = y; q.w = w; q.h = h; q.color = color; q.corner = corner; q.rotation = rotation;
			m_c.quads.push_back(q);
		}

		// 画像の一部（u0..u1, v0..v1）だけを貼る。
		void QuadUV(Tex tex, float x, float y, float w, float h, float u0, float v0, float u1, float v1, const Color& color)
		{
			if (color.w <= 0.002f || w <= 0.0f || h <= 0.0f) return;
			GameMenuUi::Quad q;
			q.tex = tex; q.x = x; q.y = y; q.w = w; q.h = h; q.color = color; q.corner = 0.0f;
			q.u0 = u0; q.v0 = v0; q.u1 = u1; q.v1 = v1;
			m_c.quads.push_back(q);
		}

		void Rect(Tex tex, float x0, float y0, float x1, float y1, const Color& color, float corner = -1.0f)
		{
			Quad(tex, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, std::fabs(x1 - x0), std::fabs(y1 - y0), color, corner);
		}

		void AddHit(int type, int index, float x0, float y0, float x1, float y1)
		{
			Hit h;
			h.type = type; h.index = index;
			h.x0 = (std::min)(x0, x1); h.x1 = (std::max)(x0, x1);
			h.y0 = (std::min)(y0, y1); h.y1 = (std::max)(y0, y1);
			m_c.hits.push_back(h);
		}

		void Text(const std::string& key, const std::string& text, float x, float y, const TextStyle& style, float alpha)
		{
			if (alpha <= 0.002f || text.empty() || IsGameUiHidden()) return;
			TextSlot& slot = m_c.texts[key];
			ECS::cmp_StringRender* sr = nullptr;
			if (slot.entity.IsValid() && m_world.IsAlive(slot.entity)) sr = m_world.Get<ECS::cmp_StringRender>(slot.entity);
			if (!sr)
			{
				slot.entity = m_world.Create();
				sr = m_world.Emplace<ECS::cmp_StringRender>(slot.entity);
				if (!sr)
				{
					m_world.Destroy(slot.entity);
					slot.entity = {};
					return;
				}
				sr->useFixedScreenPosition = true;
				sr->highQualityLargeText = true;
				sr->fontBakeScale = 1.5f;
				sr->maxFontBakeSize = 256.0f;
			}
			// ポーズ中（Scene 全体の Update 停止中）でも文字を更新する。
			m_world.AllowEntityDuringGlobalStop(slot.entity, kTextPhases);
			slot.used = true;
			const Screen screen = CurrentScreen();
			const std::string& font = style.title ? m_c.titleFontPath : m_c.bodyFontPath;
			if (sr->text != text) sr->text = text;
			if (sr->fontPath != font) sr->fontPath = font;
			sr->enabled = true;
			sr->fixedScreenPosition = { x * screen.scale, y * screen.scale };
			sr->pivot = { style.pivotX, style.pivotY };
			sr->fontSize = (std::max)(style.size * screen.scale, 1.0f);
			sr->color = ToLinear(style.color);
			sr->displayAlpha = Sat(alpha * style.color.w);
			sr->color.w = 1.0f;
			sr->layer = m_c.textLayer + style.layerOffset;
			sr->wrapWidth = 0.0f;
			sr->shadow = style.shadow;
			sr->shadowOffset = { 2.0f * screen.scale, 3.0f * screen.scale };
			sr->shadowColor = { 0.0f, 0.0f, 0.0f, 0.6f };
		}

		void Finish()
		{
			for (auto& [key, slot] : m_c.texts)
			{
				if (slot.used) continue;
				if (auto* sr = (slot.entity.IsValid() && m_world.IsAlive(slot.entity)) ? m_world.Get<ECS::cmp_StringRender>(slot.entity) : nullptr)
				{
					sr->displayAlpha = 0.0f;
					sr->enabled = false;
				}
			}
		}

		Canvas& canvas() { return m_c; }

	private:
		Canvas& m_c;
		ECS::World& m_world;
	};


	void HideAllTexts(ECS::World& world, Canvas& c);


	void DestroyTexts(ECS::World& world, Canvas& c);


	// 撮影用（ステージのプレビュー画像づくりなど）。環境変数 PROJECT1_NO_GAME_UI=1 の間は、このファイルの UI を描かない。
	bool IsGameUiHidden();


	void DrawCanvas(const Canvas& c);


	// ---------------------------------------------------------------
	// 音
	// ---------------------------------------------------------------
	void PlaySe(const std::string& path, float volume);

	// メニューのイベント。特定のEntityに属さないので、今のシーンでこのイベントの受信ノードを持つ全Entityへ送る。
	// 音はこのイベントの受信ノード（Audio.PlayCue）が出す。
	namespace UiSignals
	{
		inline constexpr ::Debug::NodeGraph::ProgramSignalHandle Cursor{ "UI.Cursor", "UI: カーソル移動", "UI", "メニューの選択を動かした時に発火します。", nullptr, __FILE__, __LINE__ };
		inline constexpr ::Debug::NodeGraph::ProgramSignalHandle Decide{ "UI.Decide", "UI: 決定", "UI", "メニューで決定した時に発火します（ダイアログの開閉・設定の切り替えを含む）。", nullptr, __FILE__, __LINE__ };
		inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PauseOpen{ "UI.Pause.Open", "UI: ポーズを開いた", "UI", "ポーズメニューを開いた時に発火します。", nullptr, __FILE__, __LINE__ };
		inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PauseClose{ "UI.Pause.Close", "UI: ポーズを閉じた", "UI", "ポーズメニューを閉じた時に発火します。", nullptr, __FILE__, __LINE__ };
		inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageUnlocked{ "UI.StageUnlocked", "UI: ステージ開放", "UI", "ステージ選択で新しいステージが開放された時に発火します。", nullptr, __FILE__, __LINE__ };
	}

	// メニューのイベントを今のシーンへ送る。音はこのイベントの受信ノード（Audio.PlayCue）が出す。
	void PlaySe(const ::Debug::NodeGraph::ProgramSignalHandle& event);


	// 右下の操作案内。{キー, 説明} を右から左へ並べる。
	// キーに "@A" "@LB" "@DPAD_UD" などを書くと、キーキャップではなくパッドのボタンの絵を描く（PadGlyphs.h）。
	struct KeyHint { std::vector<const char*> keys; const char* label; };

	// 操作案内をパッドのボタンで出すか（最後に触られたのがパッド）。
	inline bool IsPadUi() { return PadGlyphs::IsPadUi(); }

	void BuildKeyHints(Builder& b, const std::vector<KeyHint>& hints, float rightX, float y, float a, const std::string& prefix);


	// 画面遷移（アイリスアウト/イン）。設定画面の「戻る」と同じ見た目にそろえる。
	bool RequestSceneChange(const std::string& sceneKey, const std::string& jsonPath, const std::string& flowJsonPath);


	bool IsCurrentSceneWorld(ECS::World& world);

	enum TitleAction { TA_Start = 0, TA_Tutorial = 1, TA_Settings = 2, TA_Quit = 3 };

	inline int g_tutorialStep = 0;

	inline bool g_titleResumeAtTutorial = false; // チュートリアルを終えて戻った時は、カーソルを「チュートリアル」に

	inline bool g_tutorialFreshStart = false;   // タイトルから入った時だけ最初から


	struct TitleRuntime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		Canvas canvas;
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();

		float time = 0.0f;
		bool started = false;
		float waitTime = 0.0f;    // 起動時の先読みを待っている時間
		enum Phase { Press, Menu, Leaving } phase = Press;
		float phaseTime = 0.0f;
		int selected = 0;
		float highlightY = 0.0f;
		bool highlightSnap = true;

		bool dialogOpen = false;
		float dialogTime = 0.0f;
		int dialogChoice = 1;

		int leaveAction = -1;
		float leaveTime = 0.0f;
		bool quitRequested = false;

		float stickCooldown = 0.0f;
		float lastMouseX = FLT_MAX, lastMouseY = FLT_MAX;
		float lastCursorSound = -10.0f;
		std::vector<Mote> motes;

		// ロゴ。BuildTitle が置き場所と不透明度を決める（仮想画面の座標）。
		// logoByPuppet が true なら画像は貼らず、sys_TitleMenu が 2D Live（cmp_Puppet2D）のロゴへ渡して描かせる。
		bool logoByPuppet = false;
		float logoX = 0.0f, logoY = 0.0f, logoW = 0.0f, logoH = 0.0f, logoA = 0.0f;
		float logoImageW = 0.0f;   // ロゴの画像の幅（ピクセル）。2D Live のアートボードとの大きさの比に使う
		ECS::Entity logoEntity{};
		bool logoCreateTried = false;
		bool logoIntroSent = false;
	};


	TitleRuntime& TitleState();


	// タイトル → 設定 → タイトル と戻った時は「ボタンを押してください」を挟まず、メニューから始める。
	inline bool g_titleResumeAtSettings = false;


	void TitleHandleInput(TitleRuntime& s, const ECS::cmp_TitleMenu& menu, float dt, bool hasMouse, float mouseX, float mouseY);


	void BuildTitle(Builder& b, TitleRuntime& s, const ECS::cmp_TitleMenu& menu, float dt, float mouseX, float mouseY, bool hasMouse);


	// =================================================================
	// ポーズ
	// =================================================================
	enum PauseAction { PA_Resume, PA_Retry, PA_WorldMap, PA_Settings, PA_Title };

	struct PauseItem { PauseAction action; const char* label; const char* english; };


	struct PauseRuntime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		Canvas canvas;
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
		float time = 0.0f;

		bool open = false;
		bool closing = false;
		float openTime = 0.0f;
		float closeTime = 0.0f;

		// ゲームを止めているか（止めた時の StopPaused を覚えて戻す）。
		bool paused = false;
		bool prevStopPaused = false;

		StageProgress::Context context;
		std::vector<PauseItem> items;
		int selected = 0;
		float highlightY = 0.0f;
		bool highlightSnap = true;

		bool dialogOpen = false;
		float dialogTime = 0.0f;
		int dialogChoice = 1;
		PauseAction dialogAction = PA_Resume;

		ECS::Entity settingsEntity{};
		bool leaving = false;

		float stickCooldown = 0.0f;
		float lastMouseX = FLT_MAX, lastMouseY = FLT_MAX;
		float lastCursorSound = -10.0f;
	};


	PauseRuntime& PauseState();


	// 見た目・音はタイトル／設定画面の既定値に合わせる。
	const ECS::cmp_TitleMenu& PauseStyle();


	void ReleaseCursorForMenu();


	void CloseSettingsOverlay(ECS::World& world, PauseRuntime& s);


	void OpenPause(ECS::World& world, PauseRuntime& s);


	void PauseHandleInput(ECS::World& world, PauseRuntime& s, float dt, bool hasMouse, float mouseX, float mouseY);


	void BuildPause(Builder& b, PauseRuntime& s, float dt, float mouseX, float mouseY, bool hasMouse);


	// ポーズを開いてよい状態か（演出中・遷移中・ほかのメニューを開いている間は開かない）。
	bool CanOpenPause(ECS::World& world);


	void PrepareTextsWhilePaused(ECS::World& world);


	struct IntroRuntime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		Canvas canvas;
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
		float time = 0.0f;
		bool started = false;

		enum Phase { Waiting, Flyover, Closing, RetryCard, Go, Done } phase = Waiting;
		float phaseTime = 0.0f;
		float flyProgress = 0.0f;
		bool sawIrisIn = false;
		bool sawIrisAny = false; // アイリスの段で、アイリスが動いているのを一度でも見たか
		float irisDoneSeconds = 0.0f; // アイリスが開き切ってから、ゲームが動き出すのを待っている時間
		bool retry = false;
		// 待ちの段で、ステージの描画の準備ができてから経った時間。
		// 開始の合図（＝周回カメラ）は準備ができてから出るので、待ち時間はここから数える。
		float waitReadySeconds = 0.0f;

		// リトライ演出: 読み込み直した瞬間から黒で覆い、時計の針を巻き戻してから幕を開ける。
		// 演出の間はポーズと同じ方法でゲームを止め、「スタート！」で動かし始める。
		float cardTime = 0.0f;        // 演出の進み（ゲームを止められるまでは暗転のまま待つ）
		bool frozeGame = false;
		bool prevStopPaused = false;
		int readyFrames = 0;
		int attempt = 1;              // 何回目の挑戦か
		bool attemptDecided = false;
		bool fromCheckpoint = false;
		float retryHeldSeconds = 0.0f; // 計測用: 止められるまで幕の動きを止めていた合計

		StageProgress::Context context;
		int stageCount = 0;
	};



	IntroRuntime& IntroState();



	// ゲームオーバーから同じステージを読み込み直す時の引き継ぎ。シーンが変わっても残す。
	// 次のシーンの最初のフレームから暗転で覆い、ステージが一瞬見えてから演出が始まるのを防ぐ。
	struct RetryHandoff
	{
		bool pending = false;
		int worldIndex = 0;
		int stageIndex = 0;
		std::chrono::steady_clock::time_point when{};
	};



	RetryHandoff& RetryHandoffState();



	void NoteRetryHandoff(const StageProgress::Context& context);



	// このWorldのステージ数（Data/Stage/scn_Stage<W>-<N>.json が続く数）。タイトルカードの印に使う。
	int CountStagesInWorld(int worldIndex);




	// UTF-8 の文字列を1文字ずつに分ける（ゲームオーバーの文字を1文字ずつ落とすため）。
	std::vector<std::string> SplitUtf8Chars(const std::string& text);



	// =================================================================
	// 円形ゲージの部品
	// =================================================================
	// 角度は「真上 0°・時計回りが正」。円弧は arc_seg（太さ方向だけ縁がやわらかい短い棒）を並べて描く。
	constexpr float kDeg = kPi / 180.0f;



	void HudArc(Builder& b, float cx, float cy, float r, float fromDeg, float toDeg, float thick, const Color& color, Tex tex = T_ArcSeg);



	// BuildKeyHints と同じ並べ方での全体の幅（中央そろえに使う）。
	float MeasureKeyHints(const Canvas& c, const std::vector<KeyHint>& hints);



	// 円弧（ダイアル用）。HUD の円形ゲージと同じ、縁のなめらかな描き方。
	void BuildArc(Builder& b, float cx, float cy, float radius, float fromDeg, float toDeg, float thickness, const Color& color);



	struct GlyphJob { bool title; float size; std::string text; bool highQuality; };



	struct WarmupRuntime
	{
		// アプリ全体で1回だけ（画像・音・文字は一度読めば以降は使い回される）
		bool listed = false;
		std::vector<std::string> textures;
		size_t textureIndex = 0;
		// ステージの絵（ドームに貼る。ドームと同じ読み込み経路で先に読む）
		std::vector<std::string> modelTextures;
		size_t modelTextureIndex = 0;
		bool soundsLoaded = false;

		// 文字: 小さなかたまりに分けて、1フレームに1つずつ見えない Entity で焼かせる
		float glyphScale = -1.0f;   // 文字を焼いた時の画面の大きさ（変わったら焼き直す）
		std::vector<GlyphJob> glyphJobs;
		size_t glyphJobIndex = 0;
		ECS::World* glyphWorld = nullptr;
		uint64_t glyphSerial = 0;
		struct Live { ECS::Entity entity; int frames; };
		std::vector<Live> glyphLive;

		// シーンごと
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		int sceneStep = 0;
		std::vector<std::string> sceneSounds;
		size_t sceneSoundIndex = 0;
	};



	WarmupRuntime& WarmupState();



	// 起動時の文字の先読みが終わったか（タイトルはそれまで暗い画面で待ち、終わってからロゴを出す）。
	bool IsGlyphWarmupDone();


	constexpr int kWipeSpriteCount = 4;



	struct StageSelectRuntime
	{
		std::array<ECS::Entity, kWipeSpriteCount> wipeSprites{};
		std::shared_ptr<Texture> whiteTexture;
		// ワールド切り替えの影で、上の帯（曲線UI）を消している間だけ、元の不透明度を覚えておく。
		std::unordered_map<uint32_t, float> bandBaseAlpha;
		bool bandFaded = false;
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		Canvas canvas;
		std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
		float time = 0.0f;
		float alpha = 0.0f;

		Color uiColor{ 0.63f, 0.50f, 1.00f, 1.0f };
		Color nameColor{ 0.36f, 0.10f, 0.62f, 1.0f };
		bool nameColorSet = false;
		int shownWorld = 0;          // 画面に出しているワールド（切り替え演出の真ん中で変わる）
		int lastSelected = -1;
		float selectTime = -10.0f;   // ステージを動かした瞬間（情報カードの出直し）
		bool wasSwitching = false;
		bool wasSuspended = false;
		bool leaving = false;
		bool pauseAllowed = false;   // ポーズを開いてよい（決定・切り替え・遷移の最中ではない）
		float stickCooldown = 0.0f;
		uint32_t lastUnlockSerial = 0;  // 開放の演出で鎖が砕けた回数（音を一度だけ鳴らす）
		bool ghostHint = false;         // 操作案内に「ふれあう」（2Dゴースト）を出す
	};



	StageSelectRuntime& StageSelectState();

}
