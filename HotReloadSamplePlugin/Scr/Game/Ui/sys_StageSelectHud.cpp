#include "Pch.h"
#include "Scr/Game/Ui/sys_StageSelectHud.h"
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
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

// =====================================================================
// sys_StageSelectHud
// =====================================================================
namespace
{
	// ワールドごとの色（UI のアクセントと、背景 cmp_PersonaBackdrop の配色）。
	struct WorldPalette
	{
		Color ui;
		Color back, stripe, halftone, accent;
	};

	WorldPalette PaletteForWorld(int worldIndex)
	{
		static const WorldPalette palettes[] = {
			// 1: 紫の夜
			{ { 0.63f, 0.50f, 1.00f, 1.0f }, { 0.045f, 0.018f, 0.085f, 1.0f }, { 0.36f, 0.10f, 0.62f, 1.0f }, { 0.13f, 0.045f, 0.22f, 1.0f }, { 0.58f, 0.30f, 0.92f, 1.0f } },
			// 2: 青緑の海
			{ { 0.40f, 0.86f, 0.95f, 1.0f }, { 0.012f, 0.050f, 0.070f, 1.0f }, { 0.06f, 0.42f, 0.55f, 1.0f }, { 0.03f, 0.14f, 0.18f, 1.0f }, { 0.25f, 0.80f, 0.90f, 1.0f } },
			// 3: 燃える夕暮れ
			{ { 1.00f, 0.62f, 0.35f, 1.0f }, { 0.080f, 0.030f, 0.020f, 1.0f }, { 0.62f, 0.22f, 0.08f, 1.0f }, { 0.20f, 0.07f, 0.04f, 1.0f }, { 1.00f, 0.50f, 0.20f, 1.0f } },
			// 4: 若葉
			{ { 0.55f, 0.95f, 0.55f, 1.0f }, { 0.020f, 0.060f, 0.025f, 1.0f }, { 0.18f, 0.50f, 0.16f, 1.0f }, { 0.06f, 0.16f, 0.06f, 1.0f }, { 0.45f, 0.90f, 0.35f, 1.0f } },
		};
		const int n = static_cast<int>(sizeof(palettes) / sizeof(palettes[0]));
		return palettes[((std::max)(worldIndex, 1) - 1) % n];
	}


	// 切り替え演出の帯（cmp_SpriteRenderer の Entity。文字や鎖と同じ並びの中で、高いレイヤーに置く）。
	constexpr int kWipeSpriteLayer = 880;

	// 「ステージ 1-3 開放！」: 鎖が砕けた瞬間に弾むように出て、少し残って消える。
	void BuildUnlockBanner(Builder& b, StageSelectRuntime& s, const cmp_StageSelectCarousel& carousel, float a)
	{
		const float bt = carousel.runtimeUnlockBannerTime;
		if (bt < 0.0f || carousel.runtimeUnlockBanner.empty()) return;
		constexpr float kShow = 2.8f;
		const float pop = std::clamp(bt / 0.32f, 0.0f, 1.0f);
		const float overshoot = 1.0f + 0.18f * std::sin(pop * kPi) * (1.0f - pop * 0.5f);
		const float fadeOut = std::clamp((kShow - bt) / 0.6f, 0.0f, 1.0f);
		const float alpha = a * EaseOutCubic(pop) * fadeOut;
		if (alpha <= 0.002f) return;

		const Color gold{ 1.0f, 0.82f, 0.38f, 1.0f };
		const float cx = 0.0f, cy = 250.0f;
		const float size = 64.0f * overshoot;
		const float w = MeasureText(b.canvas().titleFont, carousel.runtimeUnlockBanner.c_str(), size) + 150.0f;
		// 光の輪が広がって消える
		const float ring = EaseOutCubic(std::clamp(bt / 0.9f, 0.0f, 1.0f));
		b.Quad(T_SoftGlow, cx, cy, 420.0f + 900.0f * ring, 220.0f + 300.0f * ring, WithAlpha(gold, 0.55f * (1.0f - ring) * a), 160.0f);
		b.Quad(T_SoftGlow, cx, cy, w + 160.0f, 190.0f, WithAlpha(gold, 0.40f * alpha), 90.0f);
		b.Quad(T_Pill, cx, cy, w, 108.0f * (0.85f + 0.15f * overshoot), Color{ 0.06f, 0.04f, 0.10f, 0.86f * alpha }, 54.0f);
		b.Quad(T_PillBorder, cx, cy, w, 108.0f * (0.85f + 0.15f * overshoot), WithAlpha(gold, 0.95f * alpha), 54.0f);
		const float sparkle = 0.5f + 0.5f * std::sin(s.time * 9.0f);
		b.Quad(T_Diamond, cx - w * 0.5f + 40.0f, cy, 22.0f, 22.0f, WithAlpha(gold, alpha * (0.6f + 0.4f * sparkle)));
		b.Quad(T_Diamond, cx + w * 0.5f - 40.0f, cy, 22.0f, 22.0f, WithAlpha(gold, alpha * (1.0f - 0.4f * sparkle)));
		TextStyle ts; ts.size = size; ts.title = true; ts.pivotX = 0.5f; ts.shadow = true; ts.color = { 1.0f, 0.95f, 0.80f, 1.0f };
		b.Text("ss_unlock_banner", carousel.runtimeUnlockBanner.c_str(), cx, cy + 4.0f, ts, alpha);
		if (carousel.runtimeUnlockWorld > 0)
		{
			TextStyle hs; hs.size = 24.0f; hs.title = true; hs.pivotX = 0.5f; hs.shadow = true; hs.color = { 0.96f, 0.94f, 1.0f, 1.0f };
			b.Text("ss_unlock_hint", "Q / E でワールドを切り替え", cx, cy - 86.0f, hs, alpha);
		}
	}

	void BuildStageSelectHud(Builder& b, StageSelectRuntime& s, const cmp_StageSelectCarousel& carousel, float a)
	{
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const Color accent = s.uiColor;
		const Color highlight = MixColor(style.highlightColor, s.uiColor, 0.35f);
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		const int worldIndex = (std::max)(s.shownWorld, 1);
		const int worldCount = (std::max)(carousel.runtimeWorldCount, 1);
		const int stageCount = carousel.EntryCountSafe();
		const int selected = std::clamp(carousel.runtimeSelectedIndex, 0, stageCount - 1);

		// ---- 下を少し暗くして文字を読みやすく（上は既存の曲線の帯が見出しになっている） ----
		b.Quad(T_GradientV, 0.0f, -vh * 0.5f + 190.0f, vw, 380.0f, Color{ 0.0f, 0.0f, 0.02f, 0.70f * a });

		// ---- 右下: ワールドの切り替え ----
		{
			const float cx = 600.0f, cy = -330.0f;
			char world[32];
			std::snprintf(world, sizeof(world), "ワールド %d", worldIndex);
			TextStyle ws; ws.size = 44.0f; ws.title = true; ws.pivotX = 0.5f; ws.shadow = true;
			b.Quad(T_SoftGlow, cx, cy, 520.0f, 170.0f, WithAlpha(accent, 0.35f * a), 70.0f);
			b.Quad(T_Pill, cx, cy + 4.0f, 400.0f, 76.0f, Color{ 0.05f, 0.04f, 0.10f, 0.75f * a }, 38.0f);
			b.Quad(T_PillBorder, cx, cy + 4.0f, 400.0f, 76.0f, WithAlpha(accent, 0.8f * a), 38.0f);
			b.Text("ss_world", world, cx, cy + 6.0f, ws, a);
			const bool locked = carousel.runtimeWorldLocked;
			if (worldCount > 1)
			{
				const float bob = std::sin(s.time * 3.0f) * 4.0f;
				b.Quad(T_Chevron, cx - 170.0f - bob, cy + 4.0f, 28.0f, 28.0f, WithAlpha(highlight, a), 0.0f, kPi);
				b.Quad(T_Chevron, cx + 170.0f + bob, cy + 4.0f, 28.0f, 28.0f, WithAlpha(highlight, a));
				const bool pad = IsPadUi();
				// パッドの肩ボタンの絵はキーキャップより横に長い。内側の端をそろえ、E 側は右端の位置をずらす。
				BuildKeyHints(b, { { { pad ? "@LB" : "Q" }, "" } }, cx - 222.0f, cy + 4.0f, a, "ss_kq");
				BuildKeyHints(b, { { { pad ? "@RB" : "E" }, "" } }, cx + (pad ? 300.0f : 262.0f), cy + 4.0f, a, "ss_ke");
			}
			// ワールドの並び（今いるワールドは大きく光る。未開放は暗い）
			for (int w = 1; w <= worldCount; ++w)
			{
				const float x = cx + (static_cast<float>(w) - (worldCount + 1) * 0.5f) * 34.0f;
				const bool current = w == worldIndex;
				if (current)
				{
					b.Quad(T_SoftGlow, x, cy - 50.0f, 56.0f, 56.0f, WithAlpha(accent, 0.6f * a), 26.0f);
					b.Quad(T_Diamond, x, cy - 50.0f, 20.0f, 20.0f, WithAlpha(highlight, a));
				}
				else
				{
					b.Quad(T_Diamond, x, cy - 50.0f, 13.0f, 13.0f, Color{ 0.55f, 0.52f, 0.68f, 0.7f * a });
				}
			}
			if (locked)
			{
				TextStyle ls; ls.size = 24.0f; ls.title = true; ls.pivotX = 0.5f; ls.color = { 1.0f, 0.86f, 0.72f, 1.0f };
				char need[64];
				std::snprintf(need, sizeof(need), "ワールド%d をクリアすると開放", worldIndex - 1);
				const float needW = MeasureText(b.canvas().titleFont, need, 24.0f) + 70.0f;
				b.Quad(T_Pill, cx, cy + 84.0f, needW, 46.0f, Color{ 0.08f, 0.04f, 0.06f, 0.85f * a }, 23.0f);
				b.Quad(T_PillBorder, cx, cy + 84.0f, needW, 46.0f, Color{ 1.0f, 0.65f, 0.45f, 0.8f * a }, 23.0f);
				b.Quad(T_Diamond, cx - needW * 0.5f + 24.0f, cy + 84.0f, 14.0f, 14.0f, Color{ 1.0f, 0.65f, 0.45f, a });
				b.Text("ss_wlock", need, cx + 8.0f, cy + 86.0f, ls, a * (0.8f + 0.2f * std::sin(s.time * 3.0f)));
			}
		}

		// ---- 左下: 選んでいるステージの情報 ----
		{
			const float appear = EaseOutCubic((s.time - s.selectTime) / 0.3f);
			const float slide = (1.0f - appear) * -40.0f;
			const float x0 = -860.0f + slide, y0 = -250.0f;
			const bool cleared = carousel.runtimeStageCleared[static_cast<size_t>(selected)];
			const bool unlocked = carousel.IsEntrySelectable(selected);
			// 文字の下地。水晶にかぶらない幅に収め、草の上でも読めるよう少し濃くする。
			b.Quad(T_SoftGlow, x0 + 230.0f, y0 - 40.0f, 720.0f, 330.0f, Color{ 0.0f, 0.0f, 0.03f, 0.68f * a }, 110.0f);

			char stageLabel[48];
			std::snprintf(stageLabel, sizeof(stageLabel), "ステージ %d-%d", worldIndex, selected + 1);
			char worldLabel[32];
			std::snprintf(worldLabel, sizeof(worldLabel), "WORLD %d", worldIndex);
			TextStyle wl; wl.size = 18.0f; wl.title = true; wl.color = WithAlpha(highlight, 0.9f);
			b.Text("ss_card_world", Spaced(worldLabel), x0, y0 + 50.0f, wl, a * appear);
			TextStyle st; st.size = 60.0f; st.title = true; st.shadow = true;
			b.Text("ss_card_stage", stageLabel, x0, y0, st, a * appear);
			b.Quad(T_LineFade, x0 + 260.0f, y0 - 44.0f, 520.0f * appear, 2.0f, WithAlpha(accent, 0.85f * a));

			// 状態のしるし
			const char* status = !unlocked ? "ロック中" : (cleared ? "クリア済み" : "未クリア");
			const Color chip = !unlocked ? Color{ 0.45f, 0.43f, 0.52f, 1.0f }
				: (cleared ? Color{ 1.0f, 0.80f, 0.35f, 1.0f } : accent);
			TextStyle cs; cs.size = 24.0f; cs.title = true; cs.pivotX = 0.5f;
			cs.color = !unlocked ? Color{ 0.85f, 0.84f, 0.90f, 1.0f } : Color{ 0.06f, 0.04f, 0.10f, 1.0f };
			const float chipW = MeasureText(b.canvas().titleFont, status, 24.0f) + 56.0f;
			const float chipX = x0 + chipW * 0.5f, chipY = y0 - 84.0f;
			if (cleared && unlocked) b.Quad(T_SoftGlow, chipX, chipY, chipW + 60.0f, 90.0f, WithAlpha(chip, 0.45f * a), 40.0f);
			b.Quad(T_Pill, chipX, chipY, chipW, 44.0f, WithAlpha(chip, (unlocked ? 0.95f : 0.55f) * a * appear), 22.0f);
			b.Text("ss_card_status", status, chipX, chipY + 2.0f, cs, a * appear);
			if (!unlocked)
			{
				TextStyle hs; hs.size = 23.0f; hs.title = true; hs.shadow = true; hs.color = { 0.96f, 0.94f, 1.0f, 1.0f };
				const char* why = carousel.runtimeWorldLocked ? "このワールドはまだ開いていません" : "1つ前のステージをクリアすると開放";
				b.Text("ss_card_why", why, chipX + chipW * 0.5f + 20.0f, chipY + 2.0f, hs, a * appear);
			}

			// ワールドの進み具合
			int clearedCount = 0;
			for (int i = 0; i < stageCount; ++i) if (carousel.runtimeStageCleared[static_cast<size_t>(i)]) ++clearedCount;
			char progress[48];
			std::snprintf(progress, sizeof(progress), "クリア %d / %d", clearedCount, stageCount);
			TextStyle ps; ps.size = 22.0f; ps.title = true; ps.color = { 0.90f, 0.88f, 0.98f, 1.0f };
			b.Text("ss_card_progress", progress, x0, y0 - 140.0f, ps, a);
			const float pipX = x0 + MeasureText(b.canvas().titleFont, progress, 22.0f) + 30.0f;
			for (int i = 0; i < stageCount; ++i)
			{
				const bool c = carousel.runtimeStageCleared[static_cast<size_t>(i)];
				const bool cur = i == selected;
				const float px = pipX + 30.0f * i;
				const Color pc = c ? Color{ 1.0f, 0.80f, 0.35f, 1.0f } : Color{ 0.55f, 0.52f, 0.68f, 1.0f };
				if (cur) b.Quad(T_SoftGlow, px, y0 - 140.0f, 50.0f, 50.0f, WithAlpha(accent, 0.55f * a), 22.0f);
				b.Quad(T_Diamond, px, y0 - 140.0f, cur ? 18.0f : 13.0f, cur ? 18.0f : 13.0f, WithAlpha(pc, (c || cur ? 1.0f : 0.6f) * a));
			}
		}

		// ---- 右下: 操作説明 ----
		b.Quad(T_LineFade, 0.0f, -452.0f, 1760.0f, 2.0f, WithAlpha(accent, 0.45f * a));
		const bool pad = IsPadUi();
		std::vector<KeyHint> hints = { { pad ? std::vector<const char*>{ "@DPAD_LR" } : std::vector<const char*>{ "←", "→" }, "ステージ" } };
		if (worldCount > 1) hints.push_back({ pad ? std::vector<const char*>{ "@LB", "@RB" } : std::vector<const char*>{ "Q", "E" }, "ワールド" });
		hints.push_back({ { pad ? "@A" : "Enter" }, "決定" });
		// 左のゴーストとのふれあい（PersonaGhostBrain）
		if (s.ghostHint) hints.push_back({ { pad ? "@Y" : "クリック" }, "ふれあう" });
		hints.push_back({ { pad ? "@MENU" : "Esc" }, "タイトルへ" });
		BuildKeyHints(b, hints, 880.0f, -490.0f, a, "ss_hint");
	}

	// 仮想画面（1920×1080、中心が原点）の板を、画像エンティティへ書き込む。
	void SetWipeSprite(ECS::World& world, StageSelectRuntime& s, int index, float x, float y, float w, float h, const Color& color, float rotation)
	{
		ECS::Entity& e = s.wipeSprites[static_cast<size_t>(index)];
		auto* sr = (e.IsValid() && world.IsAlive(e)) ? world.Get<ECS::cmp_SpriteRenderer>(e) : nullptr;
		if (!sr)
		{
			if (!s.whiteTexture)
			{
				try { s.whiteTexture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath("Asset/Texture/white.png")); }
				catch (...)
				{
					static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
					Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_StageSelectHud", "ステージ選択用の白画像読み込み");
				}
				if (!s.whiteTexture) return;
			}
			e = world.Create();
			sr = world.Emplace<ECS::cmp_SpriteRenderer>(e);
			if (!sr) { world.Destroy(e); e = {}; return; }
			sr->texture = s.whiteTexture;
			sr->layer = kWipeSpriteLayer + index;
		}
		const float scale = CurrentScreen().scale;
		sr->enabled = color.w > 0.002f;
		sr->hasRect = true;
		uint32_t tw = 1, th = 1;
		s.whiteTexture->GetSize(tw, th);
		sr->rect = { 0.0f, 0.0f, static_cast<float>(tw), static_cast<float>(th) };
		sr->color = ToLinear(color);
		sr->world = DirectX::XMMatrixScaling(w * scale / static_cast<float>(tw), h * scale / static_cast<float>(th), 1.0f) *
			DirectX::XMMatrixRotationZ(rotation) * DirectX::XMMatrixTranslation(x * scale, y * scale, 0.0f);
	}

	void HideWipeSprites(ECS::World& world, StageSelectRuntime& s)
	{
		for (ECS::Entity e : s.wipeSprites)
			if (auto* sr = (e.IsValid() && world.IsAlive(e)) ? world.Get<ECS::cmp_SpriteRenderer>(e) : nullptr) sr->enabled = false;
	}

	// ワールド切り替えの影（cmp_PersonaBackdrop）を使うか。使う時は帯の演出を出さない。
	// flood には影が画面を覆った量（0..1）が入る。演出中でなければ 0。
	bool FindWorldSwitchShadow(ECS::World& world, float& flood)
	{
		bool found = false;
		flood = 0.0f;
		world.ViewAll<ECS::cmp_PersonaBackdrop>([&](ECS::Entity, ECS::cmp_PersonaBackdrop& bd)
			{
				if (found || !bd.enabled || !bd.worldSwitchShadow) return;
				found = true;
				flood = bd.runtimeFloodActive ? bd.runtimeFloodAmount : 0.0f;
			});
		return found;
	}

	// 影が画面を覆う間、上の帯（ステージ名の曲線UI）も一緒に沈める。
	// 帯だけ影の上に残ると、影の画面に白い枠が浮いて見えるため。
	void FadeTopBandForShadow(ECS::World& world, StageSelectRuntime& s, float amount)
	{
		amount = Sat(amount);
		if (amount <= 0.0001f && !s.bandFaded) return;
		world.ViewAll<ECS::cmp_CurvedUi2D>([&](ECS::Entity e, ECS::cmp_CurvedUi2D&)
			{
				if (auto* sr = world.Get<ECS::cmp_SpriteRenderer>(e))
				{
					auto it = s.bandBaseAlpha.find(e.index);
					if (it == s.bandBaseAlpha.end()) it = s.bandBaseAlpha.emplace(e.index, sr->color.w).first;
					sr->color.w = it->second * (1.0f - amount);
				}
				if (auto* text = world.Get<ECS::cmp_StringRender>(e))
				{
					text->displayAlpha = 1.0f - amount;
				}
			});
		s.bandFaded = amount > 0.0001f;
		if (!s.bandFaded) s.bandBaseAlpha.clear();
	}

	// ワールド切り替えの演出。画面を斜めの帯が横切り、真ん中でワールド名を大きく出す。
	// 背景に影の演出（cmp_PersonaBackdrop）がある時は、帯は出さずに影の上へワールド名だけを出す。
	void BuildWorldSwitchWipe(Builder& b, ECS::World& world, StageSelectRuntime& s, const cmp_StageSelectCarousel& carousel)
	{
		const float t = carousel.runtimeWorldSwitchTime;
		float flood = 0.0f;
		const bool shadowSwitch = FindWorldSwitchShadow(world, flood);
		FadeTopBandForShadow(world, s, (shadowSwitch && t >= 0.0f) ? flood : 0.0f);
		if (t < 0.0f) { HideWipeSprites(world, s); return; }

		if (shadowSwitch)
		{
			HideWipeSprites(world, s);
			// 影が画面を覆い切る直前から、名前が影の底から浮かんでくる。
			const float textA = Sat((flood - 0.72f) / 0.28f);
			if (textA <= 0.002f) return;
			const int shownWorld = carousel.runtimeWorldRequest > 0 ? carousel.runtimeWorldRequest : s.shownWorld;
			const Color c = PaletteForWorld(shownWorld).ui;
			const float rise = (1.0f - EaseOutCubic(textA)) * -36.0f;
			char name[32];
			std::snprintf(name, sizeof(name), "ワールド %d", shownWorld);
			char en[32];
			std::snprintf(en, sizeof(en), "WORLD %d", shownWorld);
			TextStyle big; big.size = 96.0f; big.title = true; big.pivotX = 0.5f; big.shadow = true; big.layerOffset = 60;
			b.Text("ss_wipe_jp", name, 0.0f, 20.0f + rise, big, textA);
			TextStyle es; es.size = 22.0f; es.title = true; es.pivotX = 0.5f; es.color = WithAlpha(c, 1.0f); es.layerOffset = 60;
			b.Text("ss_wipe_en", Spaced(en), 0.0f, -56.0f + rise * 0.6f, es, textA);
			return;
		}

		constexpr float kSwap = cmp_StageSelectCarousel::kWorldSwapAt, kEnd = cmp_StageSelectCarousel::kWorldSwitchSeconds;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		const float dir = carousel.runtimeWorldSwitchDir >= 0 ? 1.0f : -1.0f;
		// 覆う量: 0 → 1（差し替え）→ 0
		const float cover = t < kSwap ? EaseInOutSine(t / kSwap) : 1.0f - EaseInOutSine((t - kSwap) / (kEnd - kSwap));
		const int shown = carousel.runtimeWorldRequest > 0 ? carousel.runtimeWorldRequest : s.shownWorld;
		const Color c = PaletteForWorld(shown).ui;
		const Color back = PaletteForWorld(shown).back;

		// 斜めの帯を3枚、ずらして流す
		const float travel = t < kSwap ? (1.0f - EaseInOutSine(t / kSwap)) : -EaseInOutSine((t - kSwap) / (kEnd - kSwap));
		for (int i = 0; i < 3; ++i)
		{
			const float lag = 0.12f * static_cast<float>(i);
			const float x = dir * (travel * (vw * 1.6f) + lag * vw * (t < kSwap ? 1.0f : -1.0f));
			const Color tint = MixColor(back, c, 0.28f);
			const Color col = i == 1 ? WithAlpha(c, 0.9f) : WithAlpha(tint, 0.97f);
			SetWipeSprite(world, s, i, x, 0.0f, vw * 1.25f, vh * 2.2f, col, -0.35f * dir);
		}
		SetWipeSprite(world, s, 3, 0.0f, 0.0f, vw, vh, WithAlpha(MixColor(back, c, 0.18f), 0.92f * cover), 0.0f);

		// ワールド名
		const float textA = Sat((cover - 0.55f) / 0.45f);
		if (textA > 0.002f)
		{
			char world[32];
			std::snprintf(world, sizeof(world), "ワールド %d", shown);
			char en[32];
			std::snprintf(en, sizeof(en), "WORLD %d", shown);
			TextStyle big; big.size = 96.0f; big.title = true; big.pivotX = 0.5f; big.shadow = true; big.layerOffset = 60;
			b.Text("ss_wipe_jp", world, 0.0f, 20.0f, big, textA);
			TextStyle es; es.size = 22.0f; es.title = true; es.pivotX = 0.5f; es.color = WithAlpha(c, 1.0f); es.layerOffset = 60;
			b.Text("ss_wipe_en", Spaced(en), 0.0f, -56.0f, es, textA);
		}
	}
}

void ECS::sys_StageSelectHud::Update(ECS::World& world, float dt)
{
	(void)dt;
	StageSelectRuntime& s = StageSelectState();
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;

	ECS::Entity carouselEntity{};
	cmp_StageSelectCarousel* carousel = nullptr;
	world.ViewAll<cmp_StageSelectCarousel>([&](ECS::Entity e, cmp_StageSelectCarousel& c)
		{
			if (!carousel && c.enabled && c.worldSwitchEnabled) { carousel = &c; carouselEntity = e; }
		});

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial || !carousel)
	{
		if (!carousel)
		{
			if (s.world == &world) { HideAllTexts(world, s.canvas); s.canvas.quads.clear(); }
			return;
		}
		s = StageSelectRuntime{};
		s.world = &world;
		s.sceneSerial = serial;
	}
	if (carousel->runtimeWorldIndex <= 0) return; // カルーセルがまだワールドを決めていない
	if (s.shownWorld == 0)
	{
		s.shownWorld = carousel->runtimeWorldIndex;
		s.uiColor = PaletteForWorld(s.shownWorld).ui;
	}

	EnsureCanvasResources(s.canvas, PauseStyle().textureFolder, "");
	const float step = RealDeltaSeconds(s.last);
	SceneManager& manager = SceneManager::Instance();
	const bool switchingScene = manager.IsSwitching();
	if (!switchingScene) s.time += step;
	const bool editing = EditorRuntimeState::IsEditorUiVisible() && !EditorRuntimeState::IsPlayMode();

	// ---- 音: ステージを動かした / ワールドを切り替え始めた / 決定した ----
	const ECS::cmp_TitleMenu& style = PauseStyle();
	const bool switching = carousel->runtimeWorldSwitchTime >= 0.0f;
	if (switching && !s.wasSwitching) PlaySe(UiSignals::Decide);
	s.wasSwitching = switching;
	if (carousel->runtimeSelectedIndex != s.lastSelected)
	{
		if (s.lastSelected >= 0 && !switching) PlaySe(UiSignals::Cursor);
		s.lastSelected = carousel->runtimeSelectedIndex;
		s.selectTime = s.time;
	}
	// 開放の演出で鎖が砕けた
	if (carousel->runtimeUnlockSerial != s.lastUnlockSerial)
	{
		s.lastUnlockSerial = carousel->runtimeUnlockSerial;
		PlaySe(UiSignals::StageUnlocked);
	}
	const bool suspended = carousel->runtimeLayoutSuspended; // 決定してドームが広がっている
	if (suspended && !s.wasSuspended) PlaySe(UiSignals::Decide);
	s.wasSuspended = suspended;

	// 画面に出すワールドは、切り替え演出が画面を覆ってから変える。
	if (!switching || carousel->runtimeWorldRequest == 0)
	{
		if (s.shownWorld != carousel->runtimeWorldIndex) s.selectTime = s.time;
		s.shownWorld = carousel->runtimeWorldIndex;
	}

	// ---- 背景の配色をワールドの色へ寄せる ----
	const WorldPalette pal = PaletteForWorld(s.shownWorld);
	const float k = 1.0f - std::exp(-step * 6.0f);
	s.uiColor = MixColor(s.uiColor, pal.ui, k);
	// 上の白い帯のステージ名も、ワールドの色（濃いめ）にする。どのワールドでも同じ赤紫だと浮いて見えるため。
	{
		const Color target{ pal.stripe.x * 0.80f, pal.stripe.y * 0.80f, pal.stripe.z * 0.80f, 1.0f };
		s.nameColor = s.nameColorSet ? MixColor(s.nameColor, target, k) : target;
		s.nameColorSet = true;
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
		{
			for (auto& object : scene->GetECSGameObjects())
			{
				if (!object.IsAlive()) continue;
				const std::string& name = object.GetName();
				if (std::find(carousel->nameEntityNames.begin(), carousel->nameEntityNames.end(), name) == carousel->nameEntityNames.end()) continue;
				if (auto* text = object.TryGet<ECS::cmp_StringRender>())
				{
					const Color linear = ToLinear(s.nameColor);
					text->color = { linear.x, linear.y, linear.z, text->color.w };
				}
			}
		}
	}
	s.ghostHint = false;
	world.ViewAll<ECS::cmp_PersonaBackdrop>([&](ECS::Entity, ECS::cmp_PersonaBackdrop& bd)
		{
			if (bd.enabled && bd.cutInEnabled && bd.interactionEnabled && bd.showInteractionHint)
			{
				s.ghostHint = true;
			}
			bd.backColor = MixColor(bd.backColor, pal.back, k);
			bd.stripeColor = MixColor(bd.stripeColor, pal.stripe, k);
			bd.halftoneColor = MixColor(bd.halftoneColor, pal.halftone, k);
			bd.accentColor = MixColor(bd.accentColor, pal.accent, k);
		});

	// Esc はポーズ（sys_PauseMenu。ゲームに戻る / 設定 / タイトルへ戻る）が受け持つ。
	// 以前はここで Esc を受けて、確かめずにそのままタイトルへ戻っていた。
	s.pauseAllowed = !s.leaving && !switchingScene && !suspended && !switching && !editing;

	// ---- 表示 ----
	const bool visible = !editing && !suspended && !s.leaving && !switching;
	s.alpha = Approach(s.alpha, visible ? 1.0f : 0.0f, step, visible ? 5.0f : 22.0f);
	Builder b(s.canvas, world);
	if (s.alpha > 0.002f) BuildStageSelectHud(b, s, *carousel, s.alpha);
	if (s.alpha > 0.002f) BuildUnlockBanner(b, s, *carousel, s.alpha);
	if (!editing) BuildWorldSwitchWipe(b, world, s, *carousel);
	else HideWipeSprites(world, s);
	b.Finish();
}

void ECS::sys_StageSelectHud::DrawSprite2D(ECS::World& world)
{
	StageSelectRuntime& s = StageSelectState();
	if (s.world != &world || s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	DrawCanvas(s.canvas);
}

namespace HRGen_sys_StageSelectHud
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageSelectHud);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_StageSelectHud>(); }
}

void Register_sys_StageSelectHud(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectHud, 508, &HRGen_sys_StageSelectHud::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageSelectHud::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageSelectHud::kTypeKey);
		host.Log(message.c_str());
	}
}
