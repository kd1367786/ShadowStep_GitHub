#include "Pch.h"
#include "Scr/Game/Ui/sys_AssetWarmup.h"
#include "Framework/Core/ExceptionDiagnostics.h"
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
// sys_AssetWarmup
// =====================================================================
namespace
{
	// 画面に出る文字を、大きさの段（Bake サイズ）ごとに先に焼いておく一覧。
	// 文字は初めて出た瞬間にフォントの画像へ焼かれ、画像全体を GPU へ送り直すので、その時に固まる。
	// ここに無い文字やサイズを新しく出す時は、この一覧にも足すこと。
	struct WarmupText { bool title; float size; std::string text; bool highQuality; };
	std::vector<WarmupText> BuildWarmupTexts()
	{
		std::vector<WarmupText> texts = {
			// 大きい文字（開始演出・ゲームオーバー・ポーズ見出し）
			{ true, 96.0f, "スタート！リトライ", true },
			{ true, 92.0f, "ゲームオーバーリトライ", true },
			{ true, 88.0f, "ステージ 0123456789-", true },
			{ true, 70.0f, "ポーズ", true },
			{ true, 62.0f, "設定", true },
			{ true, 44.0f, "影に入れ！", true },
			// 時間操作（時のダイアル・状態バッジ）
			{ true, 46.0f, "時間停止巻き戻し早送り", true },
			{ true, 30.0f, "×0123456789.", true },
			{ true, 26.0f, "×0123456789.日なたにいる！%", true },
			{ true, 24.0f, "時間停止自動巻き戻し早送り", true },
			{ true, 18.0f, "時の力TIMEDIALMANIPULATION ", true },
			{ false, 20.0f, "太陽+-0123456789.時間/秒", true },
			{ false, 18.0f, "ABCDEFGHIJKLMNOPQRSTUVWXYZでとめる", true },
			{ false, 24.0f, "つまみを回す回している自動巻き戻し自動早送り閉じる時のダイアル巻き戻し早送りダイアル", true },
			{ true, 20.0f, "ドラッグ", true },
			{ true, 22.0f, "時の力回復待ち", true },
			// 中くらいの文字（メニュー・HUD）
			{ true, 38.0f, "ゲームを終了しますか？タイトルへ戻りますか？ステージをやり直しますか？ステージセレクトへ戻りますか？", true },
			{ true, 36.0f, "ステージ 0123456789-", true },
			{ true, 34.0f, "はじめる設定ゲーム終了ボタンを押してくださいゲームに戻るステージをやり直すステージセレクトへ戻るタイトルへ戻る", true },
			{ true, 32.0f, "チェックポイント0123456789:", true },
			{ true, 29.0f, "はいいえ", true },
			{ true, 27.0f, "ワールド0123456789　ステージ", true },
			// 小さい文字（英字の飾り・キー・ラベル）
			{ true, 22.0f, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -:/!'日なた影の中鍵夜明け昼夕方危険", true },
			{ true, 20.0f, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -:/!'夜明け昼夕方危険", true },
			{ true, 16.0f, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -:/!'", true },
			{ true, 14.0f, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -:/!'", true },
			// 本文フォント
			{ false, 26.0f, "日の光に焼かれてしまった夜の闇に呑まれてしまった力尽きてしまった", true },
			{ false, 24.0f, "チェックポイントから再開ステージの最初から・0123456789回目の挑戦", true },
			{ false, 25.0f, "セーブされていない進み具合は失われます。このステージの進み具合は失われます。ワールドでの現在位置は保存されません。最初からもう一度挑戦します。", true },
			{ false, 24.0f, "選択決定終了ゲームに戻るスキップ移動ジャンプ時間を操るポーズチェックポイントからやり直しますステージの最初からやり直します", true },
			// チュートリアル
			{ true, 34.0f, "はじめるチュートリアル設定ゲーム終了TUTORIAL", true },
			{ true, 44.0f, "チュートリアルようこそ光の輪まで歩こうカメラを回そう石の台に跳び乗ろう壁の影に入ろう時間を早送りしよう時間を巻き戻そう塔の影をつたって棺へ完了！", true },
			{ false, 24.0f, "日の光に当たると体が消えていく。影をつたって、奥の棺を目指そう。WASDで移動。光の印が行き先を教えてくれる。マウスを動かして、まわりを見回そう。Spaceでジャンプ。日なたにいると左上のゲージがたまり、いっぱいになると消える。急いで壁の影へ！影の中なら回復する。Eを押すと時間が速く進む。太陽が回り、塔の影が動いていく。日なたに出ないよう、壁の影の中で。Qを押すと時間が戻る。行き過ぎても戻せる。戻している間も、日なたではゲージがたまる。塔の影は時刻で向きが変わる。影が棺の方（北）を向く昼ごろに渡ろう。歩き出すと時間が流れ始める。塔の影が棺の方（北）を向く昼ごろに渡ろう。基本の操作はこれで全部。ステージで遊んでみよう。", true },
			{ true, 24.0f, "0123456789m", true },
			{ true, 18.0f, "STEP 0123456789/", true },
			{ true, 64.0f, "OK!", true },
			// ステージセレクト
			{ true, 96.0f, "ワールド 0123456789", true },
			{ true, 60.0f, "ステージ 0123456789-", true },
			{ true, 44.0f, "ワールド 0123456789", true },
			{ true, 24.0f, "ロック中クリア済み未クリア", true },
			{ true, 22.0f, "クリア 0123456789/", true },
			{ true, 24.0f, "ワールド0123456789をクリアすると開放", true },
			{ false, 20.0f, "このワールドはまだ開いていません1つ前のステージをクリアすると開放", true },
			{ false, 24.0f, "ステージワールド決定タイトルへ", true },
			// FPS 表示（sys_FpsOverlay）
			{ true, 26.0f, "0123456789 FPS(描画)", true },
			// ゴール演出の「STAGE CLEAR」（固定の Bake サイズで描く）
			{ true, 118.0f, "STAGE CLEARWORLD 0123456789-", false },
		};
		// 設定画面（ポーズから重ねて開く時も含む）。本文・ラベルは 23〜30、見出しは 40。
		const std::string settingsAll = SettingsMenuWarmupCharacters(false);
		const std::string settingsHeadings = SettingsMenuWarmupCharacters(true);
		texts.push_back({ true, 27.0f, settingsAll, true });
		texts.push_back({ false, 27.0f, settingsAll, true });
		texts.push_back({ true, 40.0f, settingsHeadings, true });
		return texts;
	}

	// 1回に焼く量（1フレームに1かたまり。多いと、その1フレームが固まる）。
	constexpr size_t kGlyphChunkChars = 48;

	// フォルダの中の画像を、各システムが読む時と同じ書き方のパスで並べる（読み込みの共有キャッシュに当てるため）。
	void ListTextures(const std::string& folder, std::vector<std::string>& out)
	{
		std::error_code ec;
		const std::filesystem::path dir = Win32PathUtils::Utf8ToFsPath(folder);
		if (!std::filesystem::is_directory(dir, ec) || ec) return;
		for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
		{
			if (ec) break;
			if (!entry.is_regular_file()) continue;
			std::string ext = entry.path().extension().string();
			std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (ext != ".png") continue; // UI の画像はすべて PNG
			out.push_back(folder + "/" + Win32PathUtils::FsPathToUtf8Generic(entry.path().filename()));
		}
	}

	void BuildGlyphJobs(WarmupRuntime& s)
	{
		s.glyphJobs.clear();
		s.glyphJobIndex = 0;
		for (const WarmupText& t : BuildWarmupTexts())
		{
			const std::vector<std::string> chars = SplitUtf8Chars(t.text);
			std::string chunk;
			size_t count = 0;
			for (const std::string& ch : chars)
			{
				if (ch == " " || ch == "　") continue;
				chunk += ch;
				if (++count >= kGlyphChunkChars)
				{
					s.glyphJobs.push_back({ t.title, t.size, chunk, t.highQuality });
					chunk.clear();
					count = 0;
				}
			}
			if (!chunk.empty()) s.glyphJobs.push_back({ t.title, t.size, chunk, t.highQuality });
		}
		s.glyphScale = Sprite2DCanvas::Scale();
	}

	ECS::Entity CreateGlyphEntity(ECS::World& world, const GlyphJob& job)
	{
		const Screen screen = CurrentScreen();
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const ECS::Entity e = world.Create();
		auto* sr = world.Emplace<ECS::cmp_StringRender>(e);
		if (!sr) { world.Destroy(e); return {}; }
		sr->useFixedScreenPosition = true;
		sr->fixedScreenPosition = { -100000.0f, -100000.0f };
		sr->highQualityLargeText = job.highQuality;
		sr->fontBakeScale = 1.5f;
		sr->maxFontBakeSize = 256.0f;
		sr->fontPath = job.title ? style.titleFontPath : style.bodyFontPath;
		sr->fontSize = (std::max)(job.size * screen.scale, 1.0f);
		sr->text = job.text;
		sr->displayAlpha = 0.0f;
		sr->enabled = true;
		sr->layer = -1000;
		world.AllowEntityDuringGlobalStop(e, kTextPhases);
		return e;
	}

	// 文字の先読みを1フレーム分進める。まだ処理があれば true。
	bool StepGlyphWarmup(ECS::World& world, WarmupRuntime& s)
	{
		const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
		if (s.glyphWorld != &world || s.glyphSerial != serial)
		{
			// 前のシーンの Entity は World ごと消えている。
			s.glyphLive.clear();
			s.glyphWorld = &world;
			s.glyphSerial = serial;
		}
		if (std::fabs(s.glyphScale - Sprite2DCanvas::Scale()) > 1.0e-3f) BuildGlyphJobs(s);

		// 焼き終わった（数フレーム置いた）ものを片付ける。
		for (auto it = s.glyphLive.begin(); it != s.glyphLive.end();)
		{
			if (++it->frames >= 3)
			{
				if (it->entity.IsValid() && world.IsAlive(it->entity)) world.Destroy(it->entity);
				it = s.glyphLive.erase(it);
			}
			else
			{
				world.AllowEntityDuringGlobalStop(it->entity, kTextPhases);
				++it;
			}
		}

		if (s.glyphJobIndex < s.glyphJobs.size())
		{
			const ECS::Entity e = CreateGlyphEntity(world, s.glyphJobs[s.glyphJobIndex++]);
			if (e.IsValid()) s.glyphLive.push_back({ e, 0 });
		}
		if (!s.glyphLive.empty()) PrepareTextsWhilePaused(world);
		return s.glyphJobIndex < s.glyphJobs.size() || !s.glyphLive.empty();
	}

	// シーンの中の効果音を一覧にする（初めて鳴った瞬間に固まらないよう、後で1フレームに1つずつ先に読む）。
	// 以前は全部を1フレームで読んでいて、ステージ開始演出の最初のフレームが十数ms止まっていた。
	std::vector<std::string> CollectSceneSoundPaths(ECS::World& world)
	{
		std::vector<std::string> paths;
		world.ViewAll<cmp_SoundEmitter>([&](ECS::Entity, cmp_SoundEmitter& emitter)
			{
				for (const auto& cue : emitter.cues)
				{
					if (cue.path.empty()) continue;
					if (std::find(paths.begin(), paths.end(), cue.path) == paths.end()) paths.push_back(cue.path);
				}
			});
		return paths;
	}
}

void ECS::sys_AssetWarmup::Update(ECS::World& world, float dt)
{
	(void)dt;
	WarmupRuntime& s = WarmupState();
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	SceneManager& manager = SceneManager::Instance();
	if (manager.IsSwitching()) return;

	// ---- シーンごと: 効果音とエフェクト（最初の2フレーム） ----
	const uint64_t serial = manager.GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial)
	{
		s.world = &world;
		s.sceneSerial = serial;
		s.sceneStep = 0;
		s.sceneSounds = CollectSceneSoundPaths(world);
		s.sceneSoundIndex = 0;
	}
	if (s.sceneStep == 0)
	{
		if (s.sceneSoundIndex < s.sceneSounds.size())
		{
			try { MyAudio::Instance().LoadSounds({ s.sceneSounds[s.sceneSoundIndex] }); }
			catch (...) { Debug::LogCaughtExceptionNoThrow("AssetWarmup", "シーン音声の先読み"); }
			++s.sceneSoundIndex;
			return;
		}
		++s.sceneStep;
		return;
	}
	if (s.sceneStep == 1)
	{
		if (auto* effects = world.GetSystem<sys_EffectEmitter>()) effects->Warmup(world);
		++s.sceneStep;
		return;
	}

	// ---- 文字（1フレームに1かたまり） ----
	if (StepGlyphWarmup(world, s)) return;

	// ---- アプリ全体で1回: UI の画像・演出の画像・メニューの音（1フレームに1枚ずつ） ----
	if (!s.listed)
	{
		s.listed = true;
		ListTextures(PauseStyle().textureFolder, s.textures);
		ListTextures("Asset/Texture/MyGame/Effect", s.textures);
		// パッドのボタンの絵（パッドに持ち替えた瞬間に操作案内の画像を読んで固まらないように）。
		ListTextures("Asset/Texture/UI/Pad", s.textures);
		s.textures.push_back(PauseStyle().logoTexturePath);
		s.textures.push_back("Asset/Texture/white.png");
		// ステージで操作説明（sys_Player）が初めて出る瞬間に、画像の読み込みで開始演出がカクつかないよう先に読む。
		s.textures.push_back("Asset/Texture/MyGame/UI/ControlGuide/stage_basic_v4.png");
		s.textures.push_back("Asset/Texture/MyGame/UI/ControlGuide/stage_combat_v3.png");
		ListTextures("Asset/Texture/MyGame/Stageview", s.modelTextures);
	}
	if (!s.soundsLoaded)
	{
		s.soundsLoaded = true;
		// メニューの音はシーンの cmp_SoundEmitter の Cue なので、上のシーン音声の先読みで読む。
		return;
	}
	if (s.textureIndex < s.textures.size())
	{
		const std::string& path = s.textures[s.textureIndex++];
		try { (void)AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path)); }
		catch (...) { Debug::LogCaughtExceptionNoThrow("AssetWarmup", "UIテクスチャ先読み"); }
		return;
	}
	if (s.modelTextureIndex < s.modelTextures.size())
	{
		const std::string& path = s.modelTextures[s.modelTextureIndex++];
		try { (void)ECS::cmp_ModelRenderer::LoadTextureFromAssetsCache(path); }
		catch (...) { Debug::LogCaughtExceptionNoThrow("AssetWarmup", "モデル用テクスチャ先読み"); }
	}
}

namespace HRGen_sys_AssetWarmup
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_AssetWarmup);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_AssetWarmup>(); }
}

void Register_sys_AssetWarmup(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_AssetWarmup, 508, &HRGen_sys_AssetWarmup::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_AssetWarmup::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_AssetWarmup::kTypeKey);
		host.Log(message.c_str());
	}
}
