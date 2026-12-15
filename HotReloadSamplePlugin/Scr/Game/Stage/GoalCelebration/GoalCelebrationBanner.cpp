#include "Pch.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationBanner.h"
#include <imgui_internal.h>
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Render/sys_RenderString2D.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCoffin.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"

namespace GoalCelebrationRuntime
{
	namespace
	{
	ImFont* DefaultFont()
	{
		if (!ImGui::GetCurrentContext()) return nullptr;
		ImGuiIO& io = ImGui::GetIO();
		if (io.FontDefault) return io.FontDefault;
		if (io.Fonts && io.Fonts->Fonts.Size > 0) return io.Fonts->Fonts[0];
		return nullptr;
	}

	// UTF-8 を一文字ずつに分ける。
	int SplitUtf8(const std::string& text, std::string* out, unsigned int* codepoints, int capacity)
	{
		int count = 0;
		const char* c = text.c_str();
		const char* end = c + text.size();
		while (c < end && count < capacity)
		{
			unsigned int codepoint = 0;
			const int len = ImTextCharFromUtf8(&codepoint, c, end);
			if (len <= 0) break;
			out[count].assign(c, c + len);
			codepoints[count] = codepoint;
			++count;
			c += len;
		}
		return count;
	}
	}

	void MeasureTitle(Runtime& s)
	{
		if (s.titleMeasured) return;
		const float bake = RuntimeFontManager::GetRuntimeBakeSize(128.0f);
		ImFontBaked* baked = nullptr;
		ImFont* candidates[2] = { s.font, DefaultFont() };
		for (ImFont* font : candidates)
		{
			if (!font) continue;
			ImFontBaked* b = font->GetFontBaked(bake);
			const ImFontGlyph* probe = b ? b->FindGlyphNoFallback(static_cast<ImWchar>('S')) : nullptr;
			if (probe && probe->AdvanceX > 0.0f) { baked = b; break; }
		}
		for (int i = 0; i < s.glyphCount; ++i)
		{
			float advance = 0.62f;
			if (baked)
			{
				if (const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(s.glyphCodepoints[i])))
					advance = g->AdvanceX / (std::max)(baked->Size, 1.0f);
			}
			else if (s.glyphCodepoints[i] == ' ')
			{
				advance = 0.3f;
			}
			s.glyphAdvance[i] = advance; // フォントサイズ 1 あたり
		}
		s.titleMeasured = baked != nullptr || s.fontFailed;
	}
	namespace
	{

	struct GlyphState
	{
		float x = 0.0f, y = 0.0f; // 文字の中心
		float size = 0.0f;
		float alpha = 0.0f;
		float hit = 0.0f;       // 押し付けた瞬間の光
		float highlight = 0.0f; // 左から右へ走る光
	};

	struct BannerLayout
	{
		float width = 0.0f, height = 0.0f, unit = 1.0f;
		float cy = 0.0f, bandHalfH = 0.0f, open = 0.0f, lineOpen = 0.0f;
		float titleSize = 0.0f, titleWidth = 0.0f, fade = 1.0f;
		GlyphState glyphs[Runtime::kMaxGlyphs];
		float subX = 0.0f, subY = 0.0f, subSize = 0.0f, subAlpha = 0.0f;
	};

	bool ComputeBannerLayout(const Runtime& s, BannerLayout& out)
	{
		const float local = s.t - kBannerStart;
		if (local < 0.0f || !s.params.showBanner) return false;

		out.width = Sprite2DCanvas::Width();
		out.height = Sprite2DCanvas::Height();
		out.unit = out.height / 1080.0f;
		const float u = out.unit;

		// 画面の下 1/4 あたり。中央のプレイヤーと重ならないようにする。
		out.cy = -0.25f * out.height;
		out.open = EaseOutCubic(local / 0.45f);
		out.lineOpen = EaseOutCubic((local - 0.10f) / 0.55f);
		out.bandHalfH = 92.0f * u;
		// 棺桶に入る間は、ふたと中が見えるよう文字を消していく。
		out.fade = 1.0f;
		if (s.coffinEnabled)
		{
			out.fade = 1.0f - SmoothStep((s.t - s.params.durationSeconds) / (kBannerFadeOut * CoffinTimeScale(s)));
			if (out.fade <= 0.001f) return false;
		}

		out.titleSize = 118.0f * u;
		const float tracking = out.titleSize * 0.07f;
		float total = 0.0f;
		for (int i = 0; i < s.glyphCount; ++i) total += s.glyphAdvance[i] * out.titleSize;
		if (s.glyphCount > 1) total += tracking * static_cast<float>(s.glyphCount - 1);
		out.titleWidth = total;

		const float titleCy = out.cy + out.bandHalfH * 0.14f;
		const float shimmer = (local - 0.95f) / 0.75f; // -..1 を左から右へ
		float x = -total * 0.5f;
		for (int i = 0; i < s.glyphCount; ++i)
		{
			GlyphState& g = out.glyphs[i];
			const float w = s.glyphAdvance[i] * out.titleSize;
			const float appear = local - 0.10f - 0.045f * static_cast<float>(i);
			g.x = x + w * 0.5f;
			g.y = titleCy;
			g.alpha = appear > 0.0f ? Sat(appear / 0.10f) : 0.0f;
			// 大きく浮いた状態から押し付けられ、少し沈んでから戻る。
			const float stamp = 1.8f - 0.8f * EaseOutBack(appear / 0.30f);
			g.size = out.titleSize * stamp;
			g.hit = appear > 0.0f ? std::exp(-(std::max)(appear - 0.16f, 0.0f) * 8.0f) * Sat(appear / 0.16f) : 0.0f;
			const float n = (static_cast<float>(i) + 0.5f) / static_cast<float>((std::max)(s.glyphCount, 1));
			const float d = (n - shimmer) * 5.0f;
			g.highlight = appear > 0.3f ? std::exp(-d * d) : 0.0f;
			x += w + tracking;
		}

		const float subLocal = local - 0.55f;
		out.subSize = 32.0f * u;
		out.subAlpha = subLocal > 0.0f ? Sat(subLocal / 0.35f) : 0.0f;
		out.subX = 0.0f;
		out.subY = out.cy - out.bandHalfH * 0.60f - (1.0f - EaseOutCubic(subLocal / 0.35f)) * 12.0f * u;
		return true;
	}

	constexpr int kTitleLayer = 950; // 他の UI より手前

	ECS::cmp_StringRender* MakeText(ECS::World& world, ECS::Entity& out, const std::string& text, const std::string& fontPath, int layer)
	{
		out = world.Create();
		auto* sr = world.Emplace<ECS::cmp_StringRender>(out);
		if (!sr)
		{
			world.Destroy(out);
			out = {};
			return nullptr;
		}
		sr->text = text;
		sr->fontPath = fontPath;
		sr->useFixedScreenPosition = true;
		sr->pivot = { 0.5f, 0.5f };
		sr->layer = layer;
		sr->displayAlpha = 0.0f;
		// 押印で毎フレーム大きさが変わるので、Bake は 128px に固定して四角形の拡縮で大きさを変える。
		sr->highQualityLargeText = false;
		return sr;
	}
	}

	void CreateBannerEntities(ECS::World& world, Runtime& s)
	{
		if (s.bannerCreated || !s.params.showBanner) return;
		s.bannerCreated = true;
		s.glyphCount = SplitUtf8(s.params.title, s.glyphText, s.glyphCodepoints, Runtime::kMaxGlyphs);
		for (int i = 0; i < s.glyphCount; ++i)
		{
			if (s.glyphCodepoints[i] == ' ') continue;
			for (int k = 0; k < Runtime::kOutlineDirs; ++k)
				MakeText(world, s.glyphOutline[i][k], s.glyphText[i], s.params.fontPath, kTitleLayer);
			if (auto* sr = MakeText(world, s.glyphFill[i], s.glyphText[i], s.params.fontPath, kTitleLayer + 1))
			{
				sr->gradient = true;
				sr->gradientAngleDeg = 90.0f;
				sr->shadow = true;
			}
		}
		if (!s.subtitle.empty())
		{
			if (auto* sr = MakeText(world, s.subtitleEntity, s.subtitle, s.params.fontPath, kTitleLayer + 1))
			{
				sr->shadow = true;
				sr->color = { 0.94f, 0.96f, 1.0f, 1.0f };
			}
		}
	}
	void DestroyBannerEntities(ECS::World& world, Runtime& s)
	{
		auto kill = [&](ECS::Entity& e)
		{
			if (IsAlive(world, e)) world.Destroy(e);
			e = {};
		};
		for (int i = 0; i < Runtime::kMaxGlyphs; ++i)
		{
			kill(s.glyphFill[i]);
			for (int k = 0; k < Runtime::kOutlineDirs; ++k) kill(s.glyphOutline[i][k]);
		}
		kill(s.subtitleEntity);
	}
	namespace
	{

	DirectX::XMFLOAT4 LerpColor(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
	{
		return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t), Lerp(a.w, b.w, t) };
	}

	// クリア演出のノードは「この Entity だけ動かす（Run Only）」で他の Entity の Update を止めている。
	// 文字 Entity も止まると sys_RenderString2D が文字をアトラスへ載せず描かれないので、例外として動かす。
	void AllowBannerDuringGlobalStop(ECS::World& world, const Runtime& s)
	{
		const ECS::SystemPhaseMask phases = ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
			ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
		auto allow = [&](ECS::Entity e) { if (IsAlive(world, e)) world.AllowEntityDuringGlobalStop(e, phases); };
		for (int i = 0; i < s.glyphCount; ++i)
		{
			allow(s.glyphFill[i]);
			for (int k = 0; k < Runtime::kOutlineDirs; ++k) allow(s.glyphOutline[i][k]);
		}
		allow(s.subtitleEntity);
	}
	}

	void UpdateBannerEntities(ECS::World& world, const Runtime& s)
	{
		AllowBannerDuringGlobalStop(world, s);
		BannerLayout layout;
		const bool visible = ComputeBannerLayout(s, layout);
		const float u = layout.unit;
		static const float kDirs[Runtime::kOutlineDirs][2] = {
			{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 0.71f, 0.71f }, { -0.71f, 0.71f }, { 0.71f, -0.71f }, { -0.71f, -0.71f } };

		for (int i = 0; i < s.glyphCount; ++i)
		{
			const GlyphState& g = layout.glyphs[i];
			const float alpha = visible ? g.alpha * layout.fade : 0.0f;
			if (auto* sr = IsAlive(world, s.glyphFill[i]) ? world.Get<ECS::cmp_StringRender>(s.glyphFill[i]) : nullptr)
			{
				const float white = (std::max)(g.highlight, g.hit * 0.85f);
				sr->fixedScreenPosition = { g.x, g.y };
				sr->fontSize = (std::max)(g.size, 1.0f);
				sr->displayAlpha = alpha;
				// 上は淡い金、下は濃い橙。光が当たると白に寄る。
				sr->gradientLeft = LerpColor({ 1.0f, 0.96f, 0.72f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f }, white);
				sr->gradientRight = LerpColor({ 1.0f, 0.60f, 0.16f, 1.0f }, { 1.0f, 0.92f, 0.70f, 1.0f }, white);
				sr->shadowOffset = { 4.0f * u, 7.0f * u };
				sr->shadowColor = { 0.0f, 0.0f, 0.0f, 0.55f };
			}
			const float outlinePx = 4.0f * u * (g.size / (std::max)(layout.titleSize, 1.0f));
			for (int k = 0; k < Runtime::kOutlineDirs; ++k)
			{
				auto* sr = IsAlive(world, s.glyphOutline[i][k]) ? world.Get<ECS::cmp_StringRender>(s.glyphOutline[i][k]) : nullptr;
				if (!sr) continue;
				sr->fixedScreenPosition = { g.x + kDirs[k][0] * outlinePx, g.y + kDirs[k][1] * outlinePx };
				sr->fontSize = (std::max)(g.size, 1.0f);
				sr->displayAlpha = alpha;
				sr->color = { 0.20f, 0.07f, 0.02f, 1.0f };
			}
		}
		if (auto* sr = IsAlive(world, s.subtitleEntity) ? world.Get<ECS::cmp_StringRender>(s.subtitleEntity) : nullptr)
		{
			sr->fixedScreenPosition = { layout.subX, layout.subY };
			sr->fontSize = (std::max)(layout.subSize, 1.0f);
			sr->displayAlpha = visible ? layout.subAlpha * layout.fade : 0.0f;
			sr->shadowOffset = { 2.0f * u, 3.0f * u };
			sr->shadowColor = { 0.0f, 0.0f, 0.0f, 0.7f };
		}
	}
	namespace
	{

	// ---- 帯・線・きらめき用の画像（sys_GimmickFx と同じ2D素材） ----
	enum BannerTex { BTexGlow, BTexRing, BTexSparkle, BTexCount };
	struct BannerTextures
	{
		std::shared_ptr<Texture> tex[BTexCount];
		bool tried = false;
	};

	BannerTextures& Textures()
	{
		static BannerTextures textures;
		return textures;
	}
	}

	void LoadBannerTextures()
	{
		BannerTextures& t = Textures();
		if (t.tried) return;
		t.tried = true;
		static const char* kPaths[BTexCount] = {
			"Asset/Texture/MyGame/Effect/Fx2D_Glow.png",
			"Asset/Texture/MyGame/Effect/Fx2D_Ring.png",
			"Asset/Texture/MyGame/Effect/Fx2D_Sparkle.png",
		};
		for (int i = 0; i < BTexCount; ++i)
		{
			try { t.tex[i] = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(kPaths[i])); }
			catch (...) { t.tex[i].reset(); }
		}
	}
	namespace
	{

	void DrawQuad(SpriteShader& sprite, BannerTex which, float x, float y, float w, float h, float rotation, const DirectX::XMFLOAT4& color)
	{
		const Texture* tex = Textures().tex[which].get();
		if (!tex || w <= 0.5f || h <= 0.5f || color.w <= 1.0e-3f) return;
		const DirectX::XMFLOAT4 rect(0.0f, 0.0f, w, h);
		const DirectX::XMFLOAT4 uv(0.0f, 0.0f, 1.0f, 1.0f);
		const DirectX::XMMATRIX world = DirectX::XMMatrixRotationZ(rotation) * DirectX::XMMatrixTranslation(x, y, 0.0f);
		sprite.DrawRegionVfx(*tex, &rect, &uv, &color, world, false);
	}
	}

	bool BannerDrawable(ECS::World& world)
	{
		const Runtime& s = State();
		if ((!s.active && !s.finished) || s.world != &world || !s.params.showBanner) return false;
		return s.sceneSerial == SceneManager::Instance().GetSceneChangeSerial();
	}
	void DrawBannerBackdrop(const Runtime& s)
	{
		BannerLayout l;
		if (!ComputeBannerLayout(s, l)) return;
		SpriteShader& sprite = ShaderManager::Instance().Sprite2D();
		const float u = l.unit;

		// 丸いぼかし画像を横長に伸ばす。高さを帯の 2.5 倍にすると、線の間はほぼ一様に暗く、外側は柔らかく消える。
		const float bandW = l.width * 1.7f * l.open;
		// 2D パスは HDR の途中に描くので、明るい空の上では薄い黒が効きにくい。濃いめにする。
		DrawQuad(sprite, BTexGlow, 0.0f, l.cy, bandW, l.bandHalfH * 5.0f, 0.0f, { 0.0f, 0.01f, 0.03f, 0.92f * l.fade });

		// 帯が開く瞬間、中心から横長の衝撃の輪が広がって消える（帯の「バン」という出だし）。
		const float local = s.t - kBannerStart;
		if (local >= 0.0f && local < 0.65f)
		{
			const float k = local / 0.65f;
			const float grow = EaseOutCubic(k);
			const float a = (1.0f - k) * (1.0f - k);
			DrawQuad(sprite, BTexRing, 0.0f, l.cy, Lerp(l.titleSize, l.width * 0.95f, grow), Lerp(l.titleSize * 0.5f, l.bandHalfH * 4.2f, grow), 0.0f,
				{ 1.0f, 0.80f, 0.42f, 0.55f * a * l.fade });
			DrawQuad(sprite, BTexGlow, 0.0f, l.cy, Lerp(l.titleSize * 2.0f, l.width * 0.7f, grow), l.bandHalfH * 3.0f, 0.0f,
				{ 1.0f, 0.85f, 0.55f, 0.35f * a * l.fade });
		}

		const float lineW = l.width * 1.1f * l.lineOpen;
		for (const float sign : { 1.0f, -1.0f })
		{
			const float y = l.cy + sign * l.bandHalfH;
			DrawQuad(sprite, BTexGlow, 0.0f, y, lineW, 18.0f * u, 0.0f, { 1.0f, 0.72f, 0.30f, 0.30f * l.fade });
			DrawQuad(sprite, BTexGlow, 0.0f, y, lineW, 4.0f * u, 0.0f, { 1.0f, 0.86f, 0.52f, 1.0f * l.fade });
		}

		// 押した文字の後ろで、柔らかい光がふっと灯って消える。
		// （以前は一文字ごとに大きな輪を広げていたが、隣の文字の輪と重なって文字が読みにくくなっていた）
		for (int i = 0; i < s.glyphCount; ++i)
		{
			const GlyphState& g = l.glyphs[i];
			if (g.hit <= 0.01f || s.glyphCodepoints[i] == ' ') continue;
			DrawQuad(sprite, BTexGlow, g.x, g.y, l.titleSize * 1.5f, l.titleSize * 1.5f, 0.0f, { 1.0f, 0.62f, 0.20f, 0.40f * g.hit * l.fade });
		}
		// 文字が揃った後、帯の中を一筋の光が左から右へ流れる。
		const float sweep = (s.t - kBannerStart - 0.95f) / 0.75f;
		if (sweep > -0.2f && sweep < 1.2f)
		{
			const float x = (sweep - 0.5f) * (l.titleWidth + 4.0f * l.titleSize);
			const float a = std::sin(kPi * Sat((sweep + 0.2f) / 1.4f));
			DrawQuad(sprite, BTexGlow, x, l.cy, l.titleSize * 1.2f, l.bandHalfH * 1.9f, 0.0f, { 1.0f, 0.86f, 0.56f, 0.30f * a * l.fade });
			DrawQuad(sprite, BTexGlow, x, l.cy, l.titleSize * 0.25f, l.bandHalfH * 1.7f, 0.0f, { 1.0f, 0.97f, 0.86f, 0.45f * a * l.fade });
		}
	}
	void DrawBannerForeground(const Runtime& s)
	{
		BannerLayout l;
		if (!ComputeBannerLayout(s, l)) return;
		SpriteShader& sprite = ShaderManager::Instance().Sprite2D();
		const float u = l.unit;

		// 金の線の両端で、星の光が回りながら走ってくる（線が伸びるのに合わせて外へ）。
		const float lineHalf = 0.5f * l.width * 1.1f * l.lineOpen * 0.82f;
		if (l.lineOpen > 0.02f)
		{
			const float pulse = 0.85f + 0.15f * std::sin(s.t * 7.0f);
			for (const float sx : { 1.0f, -1.0f })
			{
				for (const float sy : { 1.0f, -1.0f })
				{
					const float x = sx * lineHalf;
					const float y = l.cy + sy * l.bandHalfH;
					DrawQuad(sprite, BTexGlow, x, y, 70.0f * u, 70.0f * u, 0.0f, { 1.0f, 0.75f, 0.35f, 0.45f * l.fade });
					DrawQuad(sprite, BTexSparkle, x, y, 54.0f * u * pulse, 54.0f * u * pulse, sx * sy * s.t * 1.6f, { 1.0f, 0.96f, 0.82f, 0.95f * l.fade });
				}
			}
		}

		// 帯の上下の線に沿って、小さな星がぽつぽつ瞬く。位置は番号と時間の区切りから決めるので、毎フレーム同じ並び。
		if (l.lineOpen > 0.6f)
		{
			constexpr int kTwinkles = 12;
			constexpr float kCycle = 0.9f;
			for (int i = 0; i < kTwinkles; ++i)
			{
				const float phase = static_cast<float>(i) * 0.37f;
				const float tt = (s.t + phase) / kCycle;
				const float slot = std::floor(tt);
				const float k = tt - slot;
				const float h = std::sin((slot + 1.0f) * 12.9898f + static_cast<float>(i) * 78.233f) * 43758.5453f;
				const float rnd = h - std::floor(h);
				const float x = (rnd * 2.0f - 1.0f) * lineHalf;
				const float y = l.cy + ((i & 1) ? 1.0f : -1.0f) * l.bandHalfH * (1.0f + 0.25f * (rnd - 0.5f));
				const float a = std::sin(kPi * k);
				const float size = (18.0f + 22.0f * rnd) * u * a;
				DrawQuad(sprite, BTexSparkle, x, y, size, size, rnd * 3.0f, { 1.0f, 0.93f, 0.75f, 0.85f * a * l.fade });
			}
		}

		for (int i = 0; i < s.glyphCount; ++i)
		{
			const GlyphState& g = l.glyphs[i];
			if (g.highlight < 0.25f || s.glyphCodepoints[i] == ' ') continue;
			const float size = l.titleSize * 0.75f * g.highlight;
			const float wx = g.x + s.glyphAdvance[i] * l.titleSize * 0.32f;
			const float wy = g.y + l.titleSize * 0.30f;
			DrawQuad(sprite, BTexSparkle, wx, wy, size, size, s.t * 2.0f, { 1.0f, 1.0f, 0.92f, g.alpha * g.highlight * l.fade });
		}
	}
	void EnsureFont(Runtime& s)
	{
		if (!s.params.showBanner || s.fontFailed || !ImGui::GetCurrentContext()) return;
		bool failed = false;
		const float bake = RuntimeFontManager::GetRuntimeBakeSize(128.0f);
		s.font = RuntimeFontManager::Instance().RequestFont(s.params.fontPath, bake, &failed);
		if (failed)
		{
			s.fontFailed = true;
			s.font = nullptr;
			return;
		}
		// 初めて使うフォントは pending に入る。Update フェーズは ImGui::NewFrame() より前なので、
		// ここで確定させてから取り直す（sys_RenderString2D と同じ手順）。
		if (RuntimeFontManager::Instance().GetPendingFontCount() > 0)
		{
			RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();
			s.font = RuntimeFontManager::Instance().RequestFont(s.params.fontPath, bake, &failed);
		}
	}
}
