#include "Pch.h"
#include "Scr/Game/Ui/GameMenuShared.h"
#include "Framework/Core/Logger.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/Easing.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"

namespace GameMenuUi
{
	namespace
	{
	bool StageSelectPauseAllowed(ECS::World& world);

	}

	float Sat(float v) { return EngineMath::Clamp01Finite(v); }
	float Lerp(float a, float b, float t) { return a + (b - a) * t; }
	float EaseOutCubic(float t) { return EngineMath::EaseOutCubic01Finite(t); }
	float SmoothStepf(float e0, float e1, float x) { const float t = Sat((x - e0) / (e1 - e0)); return t * t * (3.0f - 2.0f * t); }
	float EaseInOutSine(float t) { t = Sat(t); return 0.5f - 0.5f * std::cos(t * kPi); }
	float EaseOutBack(float t)
	{
		return EngineMath::EaseOutBack01Finite(t);
	}
	float Approach(float current, float target, float dt, float speed)
	{
		return current + (target - current) * (1.0f - std::exp(-(std::max)(dt, 0.0f) * speed));
	}
	namespace
	{
	Color Mul(const Color& c, float a) { return { c.x, c.y, c.z, c.w * a }; }
	}

	Color WithAlpha(const Color& c, float a) { return { c.x, c.y, c.z, a }; }
	namespace
	{
	// 2D パスは線形の色空間に描くので、見た目どおりの sRGB の色を線形に直してから渡す（設定画面と同じ）。
	float SrgbToLinear(float c)
	{
		c = Sat(c);
		return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
	}
	}

	Color ToLinear(const Color& c) { return { SrgbToLinear(c.x), SrgbToLinear(c.y), SrgbToLinear(c.z), c.w }; }
	Color MixColor(const Color& a, const Color& b, float t)
	{
		return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t), Lerp(a.w, b.w, t) };
	}
	std::string Spaced(const std::string& text)
	{
		std::string out;
		for (size_t i = 0; i < text.size(); ++i)
		{
			if (i > 0) out += ' ';
			out += text[i];
		}
		return out;
	}
	float RealDeltaSeconds(std::chrono::steady_clock::time_point& last)
	{
		const auto now = std::chrono::steady_clock::now();
		float step = std::chrono::duration<float>(now - last).count();
		last = now;
		if (!std::isfinite(step) || step < 0.0f) step = 0.0f;
		return (std::min)(step, 0.1f);
	}
	namespace
	{

	struct TexInfo { const char* file; float corner; }; // corner: 9-slice の角（画像のピクセル）。0 は引き伸ばし。
	constexpr TexInfo kTexInfo[T_Count] = {
		{ "", 0.0f }, { "panel.png", 32.0f }, { "panel_border.png", 32.0f }, { "pill.png", 64.0f }, { "pill_border.png", 64.0f },
		{ "soft_glow.png", 100.0f }, { "gradient_v.png", 0.0f }, { "line_fade.png", 0.0f },
		{ "vignette.png", 0.0f }, { "circle_glow.png", 0.0f }, { "chevron.png", 0.0f }, { "diamond.png", 0.0f },
		{ "ornament_corner.png", 0.0f }, { "Asset/Texture/UI/Hud/v2/keycap.png", 14.0f }, { "circle.png", 0.0f }, { "", 0.0f },
		// "Asset/" で始まるものは textureFolder ではなくプロジェクト直下からのパス。
		// ゲーム中の HUD（円形ゲージ）の部品。Docs/tools/make_hud_textures.py で作る。
		{ "Asset/Texture/UI/Hud/arc_seg.png", 0.0f }, { "Asset/Texture/UI/Hud/arc_glow.png", 0.0f },
		{ "Asset/Texture/UI/Hud/ring_glow.png", 0.0f }, { "Asset/Texture/UI/Hud/disc.png", 0.0f },
		{ "Asset/Texture/UI/Hud/icon_sun.png", 0.0f }, { "Asset/Texture/UI/Hud/icon_moon.png", 0.0f },
		{ "Asset/Texture/UI/Hud/icon_ghost.png", 0.0f }, { "Asset/Texture/UI/Hud/icon_key.png", 0.0f },
		{ "Asset/Texture/UI/Hud/icon_hourglass.png", 0.0f },
		// 画面下の時間操作の台と、キーの札。Docs/tools/make_time_deck_textures.py で作る。
		{ "Asset/Texture/UI/Hud/deck_wing_l.png", 0.0f }, { "Asset/Texture/UI/Hud/deck_wing_r.png", 0.0f },
		{ "Asset/Texture/UI/Hud/deck_wing_edge_l.png", 0.0f }, { "Asset/Texture/UI/Hud/deck_wing_edge_r.png", 0.0f },
		{ "Asset/Texture/UI/Hud/deck_wing_glow_l.png", 0.0f }, { "Asset/Texture/UI/Hud/deck_wing_glow_r.png", 0.0f },
		{ "Asset/Texture/UI/Hud/deck_medal.png", 0.0f }, { "Asset/Texture/UI/Hud/deck_icon_ff.png", 0.0f },
		{ "Asset/Texture/UI/Hud/key_badge.png", 0.0f }, { "Asset/Texture/UI/Hud/key_badge_rim.png", 0.0f },
		// ゲーム中 HUD（v2）: 板（9-slice、角 20px）・ゲージの中身・印・鍵の穴。
		{ "Asset/Texture/UI/Hud/v2/bar_frame.png", 20.0f }, { "Asset/Texture/UI/Hud/v2/bar_fill.png", 0.0f },
		{ "Asset/Texture/UI/Hud/v2/icon_ghost.png", 0.0f }, { "Asset/Texture/UI/Hud/v2/icon_sun.png", 0.0f },
		{ "Asset/Texture/UI/Hud/v2/icon_moon.png", 0.0f }, { "Asset/Texture/UI/Hud/v2/icon_key.png", 0.0f },
		{ "Asset/Texture/UI/Hud/v2/slot.png", 0.0f },
		{ "Asset/Texture/UI/Hud/v2/disc.png", 0.0f }, { "Asset/Texture/UI/Hud/v2/arc_seg.png", 0.0f },
		{ "Asset/Texture/UI/Hud/v2/icon_hourglass.png", 0.0f }, { "Asset/Texture/UI/Hud/v2/icon_ff.png", 0.0f },
		// パッドのボタンの絵（PadGlyphs::kGlyphs と同じ並び）。Asset/Texture/UI/Pad/make_pad_glyphs.py で作る。
		{ "Asset/Texture/UI/Pad/pad_a.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_b.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_x.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_y.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_lb.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_rb.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_lt.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_rt.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_menu.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_view.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_dpad.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_dpad_ud.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_dpad_lr.png", 0.0f }, { "Asset/Texture/UI/Pad/pad_ls.png", 0.0f },
		{ "Asset/Texture/UI/Pad/pad_rs.png", 0.0f },
	};
	constexpr int kHitItem = 0, kHitYes = 1, kHitNo = 2;
	}

	Screen CurrentScreen()
	{
		Screen s{};
		s.width = Sprite2DCanvas::Width();
		s.height = Sprite2DCanvas::Height();
		s.scale = (std::min)(s.width / 1920.0f, s.height / 1080.0f);
		return s;
	}
	void ScreenExtent(float& vw, float& vh)
	{
		const Screen s = CurrentScreen();
		vw = s.width / s.scale + 4.0f;
		vh = s.height / s.scale + 4.0f;
	}
	bool MouseVirtual(float& outX, float& outY)
	{
		if (!ImGui::GetCurrentContext()) return false;
		float vx = 0.0f, vy = 0.0f, vw = 0.0f, vh = 0.0f;
		if (EditorRuntimeState::IsEditorUiVisible())
		{
			const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
			if (!gameViewport.IsValid()) return false;
			const auto& vp = gameViewport;
			vx = vp.x; vy = vp.y; vw = vp.width; vh = vp.height;
		}
		else
		{
			ImGuiViewport* main = ImGui::GetMainViewport();
			vx = main ? main->Pos.x : 0.0f;
			vy = main ? main->Pos.y : 0.0f;
			vw = main ? main->Size.x : ImGui::GetIO().DisplaySize.x;
			vh = main ? main->Size.y : ImGui::GetIO().DisplaySize.y;
		}
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		if (vw < 2.0f || vh < 2.0f || !std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return false;
		if (mouse.x < vx || mouse.y < vy || mouse.x > vx + vw || mouse.y > vy + vh) return false;
		const Screen s = CurrentScreen();
		const float gx = ((mouse.x - vx) / vw) * s.width - s.width * 0.5f;
		const float gy = s.height * 0.5f - ((mouse.y - vy) / vh) * s.height;
		outX = gx / s.scale;
		outY = gy / s.scale;
		return true;
	}
	namespace
	{

	bool MouseClicked() { return ImGui::GetCurrentContext() && ImGui::IsMouseClicked(ImGuiMouseButton_Left); }

	// マウスが本当に動いたか（OS 上のカーソルが動いた時だけ）。ウィンドウ ⇔ フルスクリーンや大きさの変更では、
	// マウスが止まっていても画面の中での位置が変わるので、それでカーソル下の項目が勝手に選ばれないようにする。
	bool MouseReallyMoved(bool hasMouse, float mouseX, float mouseY, float& lastX, float& lastY)
	{
		static POINT s_lastCursor{ LONG_MIN, LONG_MIN };
		static uint64_t s_lastFrame = 0;
		static bool s_moved = false;
		const uint64_t frame = ImGui::GetCurrentContext() ? static_cast<uint64_t>(ImGui::GetFrameCount()) : 0;
		if (frame != s_lastFrame)
		{
			s_lastFrame = frame;
			POINT cursor{};
			if (::GetCursorPos(&cursor))
			{
				s_moved = s_lastCursor.x != LONG_MIN && (cursor.x != s_lastCursor.x || cursor.y != s_lastCursor.y);
				s_lastCursor = cursor;
			}
			else s_moved = false;
		}
		if (hasMouse) { lastX = mouseX; lastY = mouseY; }
		return hasMouse && s_moved;
	}

	ImFont* RequestFont(const std::string& path)
	{
		if (path.empty() || !ImGui::GetCurrentContext()) return nullptr;
		bool failed = false;
		ImFont* font = RuntimeFontManager::Instance().RequestFont(path, RuntimeFontManager::GetRuntimeBakeSize(128.0f), &failed);
		if (!failed && RuntimeFontManager::Instance().GetPendingFontCount() > 0)
		{
			RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();
			font = RuntimeFontManager::Instance().RequestFont(path, RuntimeFontManager::GetRuntimeBakeSize(128.0f), &failed);
		}
		return failed ? nullptr : font;
	}
	}

	float MeasureText(ImFont* font, const std::string& text, float size)
	{
		if (!font || text.empty()) return size * 0.6f * static_cast<float>(text.size());
		constexpr float kBake = 128.0f;
		ImFontBaked* baked = font->GetFontBaked(kBake);
		if (!baked) return size * 0.6f * static_cast<float>(text.size());
		float width = 0.0f;
		const char* c = text.c_str();
		const char* end = c + text.size();
		while (c < end)
		{
			unsigned int cp = 0;
			const int len = ImTextCharFromUtf8(&cp, c, end);
			if (len <= 0) break;
			c += len;
			if (const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(cp))) width += g->AdvanceX;
		}
		return width * size / kBake;
	}
	void EnsureCanvasResources(Canvas& c, const std::string& textureFolder, const std::string& logoPath)
	{
		if (!c.texturesLoaded)
		{
			c.texturesLoaded = true;
			for (int i = 0; i < T_Count; ++i)
			{
				std::string path;
				if (i == T_White) path = "Asset/Texture/white.png";
				else if (i == T_Logo) path = logoPath;
				else if (std::string(kTexInfo[i].file).rfind("Asset/", 0) == 0) path = kTexInfo[i].file;
				else path = textureFolder + "/" + kTexInfo[i].file;
				if (path.empty()) continue;
				try { c.textures[i] = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path)); }
				catch (...) { c.textures[i].reset(); }
				if (!c.textures[i]) Debug::Logger::Instance().Warn("GameMenu", "Texture not found: %s", path.c_str());
			}
		}
		if (!c.titleFont) c.titleFont = RequestFont(c.titleFontPath);
		if (!c.bodyFont) c.bodyFont = RequestFont(c.bodyFontPath);
	}
	std::vector<Mote> MakeMotes(uint32_t seed, int count)
	{
		std::vector<Mote> motes;
		auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f; };
		for (int i = 0; i < count; ++i)
			motes.push_back({ Lerp(-980.0f, 980.0f, rnd()), Lerp(-600.0f, 600.0f, rnd()), Lerp(12.0f, 34.0f, rnd()),
				Lerp(10.0f, 36.0f, rnd()), rnd() * 6.28f, Lerp(0.10f, 0.34f, rnd()) });
		return motes;
	}
	void HideAllTexts(ECS::World& world, Canvas& c)
	{
		Builder b(c, world);
		b.Finish();
	}
	void DestroyTexts(ECS::World& world, Canvas& c)
	{
		for (auto& [key, slot] : c.texts)
			if (slot.entity.IsValid() && world.IsAlive(slot.entity)) world.Destroy(slot.entity);
		c.texts.clear();
	}
	namespace
	{

	// ---------------------------------------------------------------
	// 描画
	// ---------------------------------------------------------------
	void DrawTexRegion(SpriteShader& sprite, const Texture& tex, float cx, float cy, float w, float h,
		float u0, float v0, float u1, float v1, const Color& color, const DirectX::XMMATRIX& parent)
	{
		if (w <= 0.01f || h <= 0.01f) return;
		const DirectX::XMFLOAT4 rect(0.0f, 0.0f, w, h);
		const DirectX::XMFLOAT4 uv(u0, v0, u1, v1);
		const DirectX::XMMATRIX world = DirectX::XMMatrixTranslation(cx, cy, 0.0f) * parent;
		sprite.DrawRegionVfx(tex, &rect, &uv, &color, world, false);
	}

	void DrawQuad(SpriteShader& sprite, const Canvas& c, const Quad& q, float scale)
	{
		const Texture* tex = c.textures[q.tex].get();
		if (!tex) return;
		const float w = q.w * scale, h = q.h * scale;
		const DirectX::XMMATRIX parent = DirectX::XMMatrixRotationZ(q.rotation) * DirectX::XMMatrixTranslation(q.x * scale, q.y * scale, 0.0f);
		const float texCorner = kTexInfo[q.tex].corner;
		const float corner = (q.corner < 0.0f ? texCorner : q.corner) * scale;
		if (texCorner <= 0.0f || corner <= 0.0f)
		{
			DrawTexRegion(sprite, *tex, 0.0f, 0.0f, w, h, q.u0, q.v0, q.u1, q.v1, ToLinear(q.color), parent);
			return;
		}
		uint32_t tw = 1, th = 1;
		tex->GetSize(tw, th);
		const float cu = texCorner / static_cast<float>((std::max)(tw, 1u));
		const float cv = texCorner / static_cast<float>((std::max)(th, 1u));
		const float cx = (std::min)(corner, w * 0.5f);
		const float cy = (std::min)(corner, h * 0.5f);
		const float xs[4] = { -w * 0.5f, -w * 0.5f + cx, w * 0.5f - cx, w * 0.5f };
		const float ys[4] = { h * 0.5f, h * 0.5f - cy, -h * 0.5f + cy, -h * 0.5f };
		const float us[4] = { 0.0f, cu, 1.0f - cu, 1.0f };
		const float vs[4] = { 0.0f, cv, 1.0f - cv, 1.0f };
		sprite.SetNineSliceSampling(true);
		for (int j = 0; j < 3; ++j)
		{
			for (int i = 0; i < 3; ++i)
			{
				const float x0 = xs[i], x1 = xs[i + 1], y0 = ys[j], y1 = ys[j + 1];
				DrawTexRegion(sprite, *tex, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1 - x0, y0 - y1, us[i], vs[j], us[i + 1], vs[j + 1], ToLinear(q.color), parent);
			}
		}
		sprite.SetNineSliceSampling(false);
	}
	}

	bool IsGameUiHidden()
	{
		static const bool hidden = []()
		{
			wchar_t buf[8]{};
			const DWORD len = ::GetEnvironmentVariableW(L"PROJECT1_NO_GAME_UI", buf, 8);
			return len > 0 && buf[0] != L'0';
		}();
		return hidden;
	}
	void DrawCanvas(const Canvas& c)
	{
		if (c.quads.empty() || IsGameUiHidden()) return;
		SpriteShader& sprite = ShaderManager::Instance().Sprite2D();
		const float scale = CurrentScreen().scale;
		for (const Quad& q : c.quads) DrawQuad(sprite, c, q, scale);
	}
	void PlaySe(const std::string& path, float volume)
	{
		if (path.empty()) return;
		try
		{
			if (auto instance = MyAudio::Instance().Play(path, false))
			{
				instance->SetTimeMixExempt(true); // メニューの音は時間操作で音程を変えない
				instance->SetVolume(volume * UserSettings::AudioCategoryScale(6)); // システム音
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("GameMenu", "メニュー効果音の再生"); }
	}

	void PlaySe(const ::Debug::NodeGraph::ProgramSignalHandle& event)
	{
		// 受け手が無いと音が鳴らないので、配線漏れに気づけるようにログへ出す。
		if (NodeGraphSignalRouting::BroadcastToCurrentScene(event) == 0)
			Debug::Logger::Instance().Warn("GameMenu", "%s を受け取るノードが今のシーンにありません（音が鳴りません）。", event.key);
	}
	namespace
	{

	// ---------------------------------------------------------------
	// 入力
	// ---------------------------------------------------------------
	struct Input
	{
		bool up = false, down = false, left = false, right = false;
		bool confirm = false, back = false, start = false;
	};

	Input ReadInput(float& stickCooldown, float dt)
	{
		Input in{};
		const auto& key = KEY;
		in.up = key.ButtonOne(VK_UP) || key.ButtonOne('W') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_UP);
		in.down = key.ButtonOne(VK_DOWN) || key.ButtonOne('S') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_DOWN);
		in.left = key.ButtonOne(VK_LEFT) || key.ButtonOne('A') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_LEFT);
		in.right = key.ButtonOne(VK_RIGHT) || key.ButtonOne('D') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_RIGHT);
		in.confirm = key.ButtonOne(VK_RETURN) || key.ButtonOne(VK_SPACE) || key.ControllerButtonOne(XINPUT_GAMEPAD_A);
		in.back = key.ButtonOne(VK_ESCAPE) || key.ButtonOne(VK_BACK) || key.ControllerButtonOne(XINPUT_GAMEPAD_B);
		in.start = key.ControllerButtonOne(XINPUT_GAMEPAD_START);

		const float sx = static_cast<float>(key.GetLeftStickX()) / 32767.0f;
		const float sy = static_cast<float>(key.GetLeftStickY()) / 32767.0f;
		stickCooldown -= dt;
		if (std::fabs(sx) < 0.5f && std::fabs(sy) < 0.5f) stickCooldown = 0.0f;
		else if (stickCooldown <= 0.0f)
		{
			if (std::fabs(sy) >= std::fabs(sx)) { (sy > 0.0f ? in.up : in.down) = true; }
			else { (sx > 0.0f ? in.right : in.left) = true; }
			stickCooldown = 0.22f;
		}
		return in;
	}

	const Hit* FindHit(const Canvas& c, float x, float y)
	{
		for (auto it = c.hits.rbegin(); it != c.hits.rend(); ++it)
			if (it->Contains(x, y)) return &*it;
		return nullptr;
	}

	// ---------------------------------------------------------------
	// 共通の部品
	// ---------------------------------------------------------------
	// ゆっくり昇る光の粒。
	void BuildMotes(Builder& b, const std::vector<Mote>& motes, float time, const Color& tint, float alpha)
	{
		for (const auto& m : motes)
		{
			const float y = std::fmod(m.y + time * m.speed + 1200.0f, 1200.0f) - 600.0f;
			const float x = m.x + std::sin(time * 0.4f + m.phase) * 18.0f;
			const float twinkle = 0.6f + 0.4f * std::sin(time * 1.7f + m.phase * 3.0f);
			const float edge = Sat((600.0f - std::fabs(y)) / 160.0f);
			b.Quad(T_CircleGlow, x, y, m.size, m.size, WithAlpha(tint, m.alpha * twinkle * edge * alpha));
		}
	}

	// 四角く巻いた飾りの角つきの枠（設定画面のパネルと同じ）。
	void BuildPanelFrame(Builder& b, const Color& accent, const Color& highlight, float x0, float y0, float x1, float y1, float a)
	{
		b.Rect(T_Panel, x0, y0, x1, y1, Color{ 0.06f, 0.05f, 0.13f, 0.86f * a }, 26.0f);
		b.Rect(T_PanelBorder, x0, y0, x1, y1, WithAlpha(accent, 0.32f * a), 26.0f);
		const float o = 40.0f, inset = 12.0f;
		const Color deco = WithAlpha(highlight, 0.75f * a);
		b.Quad(T_Ornament, x0 + inset + o * 0.5f, y0 - inset - o * 0.5f, o, o, deco, 0.0f, 0.0f);
		b.Quad(T_Ornament, x1 - inset - o * 0.5f, y0 - inset - o * 0.5f, o, o, deco, 0.0f, -kPi * 0.5f);
		b.Quad(T_Ornament, x1 - inset - o * 0.5f, y1 + inset + o * 0.5f, o, o, deco, 0.0f, kPi);
		b.Quad(T_Ornament, x0 + inset + o * 0.5f, y1 + inset + o * 0.5f, o, o, deco, 0.0f, kPi * 0.5f);
	}
	}

	void BuildKeyHints(Builder& b, const std::vector<KeyHint>& hints, float rightX, float y, float a, const std::string& prefix)
	{
		Canvas& c = b.canvas();
		float x = rightX;
		int n = 0;
		for (int h = static_cast<int>(hints.size()) - 1; h >= 0; --h)
		{
			const KeyHint& hint = hints[static_cast<size_t>(h)];
			TextStyle ts; ts.size = 24.0f; ts.pivotX = 1.0f; ts.color = { 0.86f, 0.83f, 0.96f, 1.0f };
			b.Text(prefix + "l" + std::to_string(h), hint.label, x, y + 2.0f, ts, a);
			x -= MeasureText(c.bodyFont, hint.label, 24.0f) + 14.0f;
			for (int k = static_cast<int>(hint.keys.size()) - 1; k >= 0; --k)
			{
				constexpr float kH = 40.0f;
				// パッドのボタン: 色つきの絵をそのまま貼る（キーキャップの板は敷かない）。
				const int glyph = PadGlyphs::Find(hint.keys[static_cast<size_t>(k)]);
				if (glyph >= 0)
				{
					const float gh = kH * PadGlyphs::kHeightScale;
					const float gw = gh * PadGlyphs::kGlyphs[glyph].aspect;
					b.Quad(static_cast<Tex>(T_PadA + glyph), x - gw * 0.5f, y, gw, gh, Color{ 1.0f, 1.0f, 1.0f, a }, 0.0f);
					x -= gw + 6.0f;
					continue;
				}
				const std::string label = hint.keys[static_cast<size_t>(k)];
				const bool isArrow = label == "↑" || label == "↓" || label == "←" || label == "→";
				const float w = isArrow ? kH : (std::max)(kH, MeasureText(c.titleFont, label, 20.0f) + 26.0f);
				const float cx = x - w * 0.5f;
				// 平らなキーの札（v2/keycap、下だけ少し濃い）。色は描く側で掛ける。
				b.Quad(T_Keycap, cx, y, w, kH, Color{ 0.40f, 0.35f, 0.62f, 0.96f * a }, 14.0f);
				if (isArrow)
				{
					float rot = 0.0f;
					if (label == "↑") rot = kPi * 0.5f;
					else if (label == "←") rot = kPi;
					else if (label == "↓") rot = -kPi * 0.5f;
					b.Quad(T_Chevron, cx, y + 2.0f, kH * 0.42f, kH * 0.42f, Mul(kWhite, a), 0.0f, rot);
				}
				else
				{
					TextStyle ks; ks.size = 20.0f; ks.title = true; ks.pivotX = 0.5f; ks.layerOffset = 2;
					b.Text(prefix + "k" + std::to_string(n++), label, cx, y + 3.0f, ks, a);
				}
				x -= w + 6.0f;
			}
			x -= 34.0f;
		}
	}
	namespace
	{

	// 選択中の行（光る板・左右の矢印）と、選ばれていない行。
	void BuildMenuRow(Builder& b, const Color& accent, const Color& highlight, const std::string& key,
		const char* label, const char* english, float cx, float cy, float w, float h, bool selected, bool hover,
		float highlightAmount, float time, float a)
	{
		const float sel = selected ? highlightAmount : 0.0f;
		if (sel > 0.01f)
		{
			b.Quad(T_SoftGlow, cx, cy, w + 110.0f, h + 90.0f, WithAlpha(accent, 0.42f * sel * a), 70.0f);
			b.Quad(T_Pill, cx, cy, w, h, Color{ accent.x * 0.55f, accent.y * 0.42f, accent.z * 0.85f, 0.96f * sel * a }, h * 0.5f);
			// 上半分のつや。角の丸いボタンからはみ出さないよう、内側に収めた丸い形で描く（四角いと角が外へ出る）。
			b.Quad(T_Pill, cx, cy + h * 0.18f, w - 28.0f, h * 0.46f, Color{ 1, 1, 1, 0.10f * sel * a }, h * 0.23f);
			b.Quad(T_PillBorder, cx, cy, w, h, WithAlpha(highlight, 0.9f * sel * a), h * 0.5f);
			// 左右から中央を指す矢印（ゆっくり呼吸する）。
			const float bob = std::sin(time * 4.0f) * 6.0f;
			const float ax = w * 0.5f + 34.0f + bob;
			b.Quad(T_Chevron, cx - ax, cy, 30.0f, 30.0f, WithAlpha(highlight, sel * a));
			b.Quad(T_Chevron, cx + ax, cy, 30.0f, 30.0f, WithAlpha(highlight, sel * a), 0.0f, kPi);
		}
		b.Quad(T_Pill, cx, cy, w, h, Color{ 0.10f, 0.08f, 0.20f, (hover ? 0.70f : 0.52f) * (1.0f - sel) * a }, h * 0.5f);
		b.Quad(T_PillBorder, cx, cy, w, h, WithAlpha(accent, (hover ? 0.55f : 0.25f) * (1.0f - sel) * a), h * 0.5f);

		const Color fg = selected ? kWhite : Color{ 0.80f, 0.76f, 0.93f, 1.0f };
		TextStyle ts; ts.size = 34.0f; ts.title = true; ts.pivotX = 0.5f; ts.color = fg; ts.shadow = selected;
		b.Text(key + "_jp", label, cx, cy + 9.0f, ts, a);
		TextStyle en; en.size = 15.0f; en.title = true; en.pivotX = 0.5f;
		en.color = selected ? WithAlpha(highlight, 0.95f) : Color{ 0.62f, 0.58f, 0.78f, 0.9f };
		b.Text(key + "_en", Spaced(english), cx, cy - 20.0f, en, a);
	}

	// はい / いいえ の確認。
	void BuildDialog(Builder& b, const Color& accent, const Color& highlight, const std::string& title, const std::string& body,
		int choice, float openT, float mouseX, float mouseY, bool hasMouse)
	{
		// すぐに出す（ゆっくり出すと、後ろのメニューや光が透けて重なって見える）。
		const float t = EaseOutCubic(openT / 0.08f);
		const float pop = EaseOutBack(openT / 0.18f);
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);
		b.Quad(T_White, 0, 0, vw, vh, Color{ 0.01f, 0.0f, 0.04f, 0.72f * t });
		const float w = 820.0f * (0.92f + 0.08f * pop), h = 330.0f * (0.92f + 0.08f * pop);
		b.Quad(T_SoftGlow, 0, 0, w + 120.0f, h + 120.0f, WithAlpha(accent, 0.35f * t), 80.0f);
		BuildPanelFrame(b, accent, highlight, -w * 0.5f, h * 0.5f, w * 0.5f, -h * 0.5f, t);

		TextStyle ts; ts.size = 38.0f; ts.title = true; ts.pivotX = 0.5f; ts.layerOffset = 20;
		b.Text("dlg_title", title, 0.0f, 90.0f, ts, t);
		TextStyle bs; bs.size = 25.0f; bs.pivotX = 0.5f; bs.color = { 0.86f, 0.84f, 0.96f, 1.0f }; bs.layerOffset = 20;
		b.Text("dlg_body", body, 0.0f, 34.0f, bs, t);

		const char* labels[2] = { "はい", "いいえ" };
		for (int i = 0; i < 2; ++i)
		{
			const float cx = i == 0 ? -150.0f : 150.0f, cy = -74.0f;
			constexpr float kW = 240.0f, kH = 60.0f;
			const bool hover = hasMouse && std::fabs(mouseX - cx) <= kW * 0.5f && std::fabs(mouseY - cy) <= kH * 0.5f;
			const bool active = choice == i;
			const Color fill = active ? (i == 0 ? Color{ 0.62f, 0.22f, 0.34f, 1.0f } : Color{ accent.x * 0.7f, accent.y * 0.6f, accent.z, 1.0f })
				: Color{ 0.16f, 0.13f, 0.28f, 1.0f };
			if (active) b.Quad(T_SoftGlow, cx, cy, kW + 60.0f, kH + 60.0f, WithAlpha(fill, 0.5f * t), 50.0f);
			b.Quad(T_Pill, cx, cy, kW, kH, Mul(fill, t * (hover || active ? 1.0f : 0.8f)), 30.0f);
			b.Quad(T_PillBorder, cx, cy, kW, kH, WithAlpha(highlight, (active ? 0.9f : 0.3f) * t), 30.0f);
			TextStyle ls; ls.size = 29.0f; ls.title = true; ls.pivotX = 0.5f; ls.layerOffset = 20;
			b.Text(std::string("dlg_btn") + std::to_string(i), labels[i], cx, cy + 2.0f, ls, t);
			b.AddHit(i == 0 ? kHitYes : kHitNo, 0, cx - kW * 0.5f, cy - kH * 0.5f, cx + kW * 0.5f, cy + kH * 0.5f);
		}
	}
	}

	bool RequestSceneChange(const std::string& sceneKey, const std::string& jsonPath, const std::string& flowJsonPath)
	{
		SceneId id{};
		const std::string key = StageProgress::NormalizeSceneKey(sceneKey);
		if (key.empty() || !SceneFactory::Instance().TryFindIdByKey(key, id))
		{
			Debug::Logger::Instance().Warn("GameMenu", "Scene '%s' is not registered.", sceneKey.c_str());
			return false;
		}
		SceneTransitionDesc desc;
		const bool flow = !flowJsonPath.empty();
		desc.flowSceneJsonPath = flowJsonPath;
		desc.drawStandardFadeOverlay = !flow;
		desc.type = SceneTransitionType::FadeBlack;
		desc.fadeOutSeconds = 0.35f;
		desc.minLoadingSeconds = 0.05f;
		desc.fadeInSeconds = 0.35f;
		desc.asyncCpuLoad = true;
		desc.pauseSimulation = true;
		desc.showLoadingBar = false;
		desc.transitionSceneDraw3D = false;
		desc.transitionSceneDraw2D = true;
		desc.keepLoadingSceneThroughFadeIn = true;
		desc.waitForFadeOutSignal = flow;
		desc.waitForLoadingSignal = flow;
		desc.waitForFinishSignal = flow;
		desc.isolateTransitionScene = false;
		SceneManager::Instance().RequestChangeSceneWithJson(id, jsonPath, desc);
		return true;
	}
	bool IsCurrentSceneWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene && &scene->GetECS() == &world;
	}
	namespace
	{

	// =================================================================
	// タイトル
	// =================================================================
	struct TitleItem { const char* label; const char* english; };
	const std::array<TitleItem, 4> kTitleItems = { {
		{ "はじめる", "START" },
		{ "チュートリアル", "TUTORIAL" },
		{ "設定", "SETTINGS" },
		{ "ゲーム終了", "QUIT" },
	} };

	// チュートリアル（sys_TutorialHud）。シーンを読み直しても（日向で消えてやり直しても）進んだ段階から続ける。
	constexpr const char* kTutorialSceneJson = "Data/Stage/scn_Tutorial.json";
	}

	TitleRuntime& TitleState()
	{
		static TitleRuntime state;
		return state;
	}
	namespace
	{

	constexpr float kTitleRowW = 520.0f, kTitleRowH = 74.0f, kTitleRowStride = 94.0f, kTitleMenuTop = -95.0f;
	float TitleRowY(int i) { return kTitleMenuTop - kTitleRowStride * static_cast<float>(i); }

	void TitleCursorSe(TitleRuntime& s, const ECS::cmp_TitleMenu& menu)
	{
		if (s.time - s.lastCursorSound < 0.045f) return;
		s.lastCursorSound = s.time;
		PlaySe(UiSignals::Cursor);
	}

	void TitleSelect(TitleRuntime& s, const ECS::cmp_TitleMenu& menu, int index)
	{
		const int count = static_cast<int>(kTitleItems.size());
		index = ((index % count) + count) % count;
		if (index == s.selected) return;
		s.selected = index;
		TitleCursorSe(s, menu);
	}

	void TitleOpenQuitDialog(TitleRuntime& s, const ECS::cmp_TitleMenu& menu)
	{
		s.dialogOpen = true;
		s.dialogTime = s.time;
		s.dialogChoice = 1;
		PlaySe(UiSignals::Decide);
	}

	void TitleActivate(TitleRuntime& s, const ECS::cmp_TitleMenu& menu, int action)
	{
		switch (action)
		{
		case TA_Start:
		case TA_Tutorial:
		case TA_Settings:
			PlaySe(UiSignals::Decide);
			s.phase = TitleRuntime::Leaving;
			s.phaseTime = 0.0f;
			s.leaveAction = action;
			s.leaveTime = s.time;
			{
				bool ok = false;
				if (action == TA_Start) ok = RequestSceneChange(menu.startSceneKey, menu.startSceneJsonPath, menu.flowJsonPath);
				else if (action == TA_Tutorial) ok = RequestSceneChange("scn_Game", kTutorialSceneJson, menu.flowJsonPath);
				else ok = RequestSceneChange(menu.settingsSceneKey, "", menu.flowJsonPath);
				if (!ok) { s.phase = TitleRuntime::Menu; s.leaveAction = -1; }
				else
				{
					g_titleResumeAtSettings = action == TA_Settings;
					if (action == TA_Tutorial) { g_tutorialStep = 0; g_tutorialFreshStart = true; }
				}
			}
			break;
		case TA_Quit:
			TitleOpenQuitDialog(s, menu);
			break;
		default:
			break;
		}
	}

	void TitleCloseDialog(TitleRuntime& s, const ECS::cmp_TitleMenu& menu, bool accept)
	{
		s.dialogOpen = false;
		PlaySe(UiSignals::Decide);
		if (accept)
		{
			// 画面を暗くしてから終了する。
			s.phase = TitleRuntime::Leaving;
			s.phaseTime = 0.0f;
			s.leaveAction = TA_Quit;
			s.leaveTime = s.time;
		}
	}
	}

	void TitleHandleInput(TitleRuntime& s, const ECS::cmp_TitleMenu& menu, float dt, bool hasMouse, float mouseX, float mouseY)
	{
		const Input in = ReadInput(s.stickCooldown, dt);
		const bool clicked = MouseClicked();
		const bool mouseMoved = MouseReallyMoved(hasMouse, mouseX, mouseY, s.lastMouseX, s.lastMouseY);

		if (s.dialogOpen)
		{
			if (in.left || in.right || in.up || in.down) { s.dialogChoice = 1 - s.dialogChoice; TitleCursorSe(s, menu); }
			if (in.back) { TitleCloseDialog(s, menu, false); return; }
			if (in.confirm) { TitleCloseDialog(s, menu, s.dialogChoice == 0); return; }
			if (hasMouse)
			{
				const Hit* hit = FindHit(s.canvas, mouseX, mouseY);
				if (hit && (hit->type == kHitYes || hit->type == kHitNo))
				{
					const int choice = hit->type == kHitYes ? 0 : 1;
					if (mouseMoved && choice != s.dialogChoice) { s.dialogChoice = choice; TitleCursorSe(s, menu); }
					if (clicked) { TitleCloseDialog(s, menu, choice == 0); return; }
				}
			}
			return;
		}

		if (s.phase == TitleRuntime::Press)
		{
			// ロゴが出きる前の連打は受け付けない。
			if (s.time < 0.9f) return;
			// 「ボタンを押してください」: キーボードのどのキー（Esc も）、マウスのどのボタン、パッドのどのボタン
			// （B・トリガー・スティックを倒すのも含む）でも進む。終了はメニューの「ゲーム終了」から。
			const bool anyInput = KEY.AnyButtonOne() || in.up || in.down || in.left || in.right || in.back;
			if (in.confirm || in.start || clicked || anyInput)
			{
				PlaySe(UiSignals::Decide);
				s.phase = TitleRuntime::Menu;
				s.phaseTime = 0.0f;
				s.selected = 0;
				s.highlightSnap = true;
			}
			return;
		}

		if (s.phase != TitleRuntime::Menu) return;
		if (in.back)
		{
			// メニューから戻る = 終了の確認（カーソルも「ゲーム終了」へ）。
			s.selected = TA_Quit;
			TitleOpenQuitDialog(s, menu);
			return;
		}
		if (in.up) TitleSelect(s, menu, s.selected - 1);
		if (in.down) TitleSelect(s, menu, s.selected + 1);
		if (in.confirm || in.start) { TitleActivate(s, menu, s.selected); return; }

		if (!hasMouse) return;
		const Hit* hit = FindHit(s.canvas, mouseX, mouseY);
		if (hit && hit->type == kHitItem)
		{
			if (mouseMoved && hit->index != s.selected) TitleSelect(s, menu, hit->index);
			if (clicked) TitleActivate(s, menu, hit->index);
		}
	}
	void BuildTitle(Builder& b, TitleRuntime& s, const ECS::cmp_TitleMenu& menu, float dt, float mouseX, float mouseY, bool hasMouse)
	{
		const Color accent = menu.accentColor;
		const Color highlight = menu.highlightColor;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);

		// ---- 背景の演出（3Dの景色の上に重ねる） ----
		const float intro = EaseOutCubic((s.time - 0.1f) / 1.2f);
		// 上下を暗くして、ロゴとメニューを読みやすくする。
		// 下は薄めにして、左下を歩くゴーストと影の道を沈ませない（3D側でも周辺を落としている）。
		b.Quad(T_GradientV, 0, vh * 0.5f - vh * 0.2f, vw, vh * 0.4f, Color{ 0.02f, 0.01f, 0.06f, 0.55f }, -1.0f, kPi);
		b.Quad(T_GradientV, 0, -vh * 0.5f + vh * 0.22f, vw, vh * 0.44f, Color{ 0.02f, 0.01f, 0.06f, 0.62f });
		b.Quad(T_Vignette, 0, 0, vw, vh, Color{ 0.0f, 0.0f, 0.0f, 0.50f });
		BuildMotes(b, s.motes, s.time, Color{ 0.78f, 0.70f, 1.0f, 1.0f }, intro);

		// ---- ロゴ ----
		const float menuT = s.phase == TitleRuntime::Press ? 0.0f : EaseInOutSine(s.phaseTime / 0.6f);
		const Texture* logo = s.canvas.textures[T_Logo].get();
		uint32_t lw = 2172, lh = 724;
		if (logo) logo->GetSize(lw, lh);
		const float aspect = static_cast<float>(lh) / static_cast<float>((std::max)(lw, 1u));
		const float logoAppear = EaseOutBack((s.time - 0.15f) / 1.1f);
		const float logoScale = (0.86f + 0.14f * logoAppear) * Lerp(1.0f, 0.86f, menuT);
		const float logoW = menu.logoWidth * logoScale;
		const float logoY = menu.logoY + Lerp(0.0f, 45.0f, menuT) + std::sin(s.time * 0.9f) * 6.0f;
		const float logoA = Sat((s.time - 0.15f) / 0.9f);
		const float breathe = 0.75f + 0.25f * std::sin(s.time * 1.3f);
		// ロゴの後ろの光は控えめに（3D の景色の上で四角い板に見えないように）。
		b.Quad(T_SoftGlow, 0.0f, logoY - 10.0f, logoW * 1.15f, logoW * aspect * 1.45f, WithAlpha(accent, 0.17f * breathe * logoA), 200.0f);
		// 2D Live のロゴへ渡す値。確認の窓を開いている間は消す（ロゴは窓より手前に描かれるため）。
		s.logoX = 0.0f;
		s.logoY = logoY;
		s.logoW = logoW;
		s.logoH = logoW * aspect;
		s.logoA = s.dialogOpen ? 0.0f : logoA;
		s.logoImageW = static_cast<float>(lw);
		if (!s.logoByPuppet) b.Quad(T_Logo, 0.0f, logoY, logoW, logoW * aspect, Color{ 1, 1, 1, logoA });
		// ロゴの下に細い光の線。
		b.Quad(T_LineFade, 0.0f, logoY - logoW * aspect * 0.5f - 6.0f, logoW * 0.85f * intro, 2.0f, WithAlpha(highlight, 0.65f * logoA));

		// ---- 「ボタンを押してください」 ----
		if (s.phase == TitleRuntime::Press || (s.phase == TitleRuntime::Menu && s.phaseTime < 0.3f))
		{
			const float fadeOut = s.phase == TitleRuntime::Press ? 1.0f : 1.0f - Sat(s.phaseTime / 0.25f);
			const float blink = 0.55f + 0.45f * std::sin(s.time * 2.6f);
			const float pa = Sat((s.time - 1.0f) / 0.6f) * fadeOut;
			const float py = -250.0f;
			// 後ろの3D（ゴーストや草）に文字が埋もれないよう、うっすら暗い下地を敷く。
			b.Quad(T_SoftGlow, 0.0f, py - 8.0f, 980.0f, 170.0f, Color{ 0.01f, 0.0f, 0.04f, 0.55f * pa }, 80.0f);
			TextStyle ts; ts.size = 34.0f; ts.title = true; ts.pivotX = 0.5f; ts.shadow = true;
			b.Text("press_jp", "ボタンを押してください", 0.0f, py + 8.0f, ts, pa * blink);
			TextStyle en; en.size = 17.0f; en.title = true; en.pivotX = 0.5f; en.color = WithAlpha(highlight, 0.85f);
			b.Text("press_en", Spaced("PRESS ANY BUTTON"), 0.0f, py - 30.0f, en, pa * blink);
			const float half = MeasureText(s.canvas.titleFont, "ボタンを押してください", 34.0f) * 0.5f + 46.0f;
			b.Quad(T_Diamond, -half, py, 16.0f, 16.0f, WithAlpha(accent, pa));
			b.Quad(T_Diamond, half, py, 16.0f, 16.0f, WithAlpha(accent, pa));
			b.Quad(T_LineFade, -half - 130.0f, py, 240.0f, 2.0f, WithAlpha(accent, 0.7f * pa));
			b.Quad(T_LineFade, half + 130.0f, py, 240.0f, 2.0f, WithAlpha(accent, 0.7f * pa));
		}

		// ---- メニュー ----
		if (s.phase != TitleRuntime::Press)
		{
			const float leaveFade = s.phase == TitleRuntime::Leaving ? 1.0f - Sat((s.time - s.leaveTime) / 0.3f) : 1.0f;
			// 確認の窓を開いている間は、項目を消す（文字は板より手前に描かれるので、窓の上に透けてしまう）。
			const float dialogFade = s.dialogOpen ? 0.0f : 1.0f;
			const float targetY = TitleRowY(s.selected);
			s.highlightY = s.highlightSnap ? targetY : Approach(s.highlightY, targetY, dt, 18.0f);
			s.highlightSnap = false;
			for (int i = 0; i < static_cast<int>(kTitleItems.size()); ++i)
			{
				const float appear = EaseOutCubic((s.phaseTime - 0.12f - 0.07f * i) / 0.45f);
				const float a = appear * leaveFade * dialogFade;
				const float y = TitleRowY(i);
				const float slide = (1.0f - appear) * 40.0f;
				const bool selected = i == s.selected;
				const bool hover = hasMouse && !s.dialogOpen && std::fabs(mouseX) <= kTitleRowW * 0.5f && std::fabs(mouseY - y) <= kTitleRowH * 0.5f;
				// 選択の光は、選ばれた行に近いほど強い（行の間をすべるように見せる）。
				const float nearSel = Sat(1.0f - std::fabs(s.highlightY - y) / kTitleRowStride);
				BuildMenuRow(b, accent, highlight, "t_item" + std::to_string(i), kTitleItems[static_cast<size_t>(i)].label,
					kTitleItems[static_cast<size_t>(i)].english, 0.0f, y - slide, kTitleRowW, kTitleRowH,
					selected, hover, (std::max)(nearSel, 0.35f), s.time, a);
				if (a > 0.5f) b.AddHit(kHitItem, i, -kTitleRowW * 0.5f, y - kTitleRowH * 0.5f, kTitleRowW * 0.5f, y + kTitleRowH * 0.5f);
			}

			const float fa = EaseOutCubic((s.phaseTime - 0.3f) / 0.4f) * leaveFade;
			b.Quad(T_LineFade, 0.0f, -452.0f, 1760.0f, 2.0f, WithAlpha(accent, 0.45f * fa));
			if (IsPadUi()) BuildKeyHints(b, { { { "@DPAD_UD" }, "選択" }, { { "@A" }, "決定" }, { { "@B" }, "終了" } }, 880.0f, -490.0f, fa, "t_hint");
			else BuildKeyHints(b, { { { "↑", "↓" }, "選択" }, { { "Enter" }, "決定" }, { { "Esc" }, "終了" } }, 880.0f, -490.0f, fa, "t_hint");
		}

		if (s.dialogOpen)
		{
			BuildDialog(b, accent, highlight, "ゲームを終了しますか？", "セーブされていない進み具合は失われます。",
				s.dialogChoice, s.time - s.dialogTime, mouseX, mouseY, hasMouse);
		}

		// ---- 始まりの黒 / 終了時の暗転 ----
		const float introBlack = 1.0f - Sat(s.time / 0.8f);
		const float quitBlack = s.leaveAction == TA_Quit ? Sat((s.time - s.leaveTime) / 0.6f) : 0.0f;
		// 始まりの黒は、景色（3D）を sys_TitleDiorama の暗転で消してもらう（PresentationRuntime の説明を参照）。
		// 黒い板は 2D でもトーンマップ前に重なるため、明るい草の照り返しが黒の中に先に浮いてしまう。
		// 3D 側が掛けていない時（タイトルの景色が無いなど）だけ、これまで通り黒い板で隠す。
		PresentationRuntime::PublishTitleIntroBlack(s.world, introBlack);
		const bool introBySceneFade = PresentationRuntime::IsTitleIntroSceneFadeActive(s.world);
		const float black = (std::max)(introBySceneFade ? 0.0f : introBlack, quitBlack);
		if (black > 0.002f) b.Quad(T_White, 0, 0, vw, vh, Color{ 0.0f, 0.0f, 0.0f, black });
		// 起動時の先読みの間は、右下で小さな印を回す。
		if (!s.started && s.waitTime > 0.3f)
		{
			const float spin = s.waitTime * 3.0f;
			b.Quad(T_Diamond, 880.0f, -490.0f, 18.0f, 18.0f, WithAlpha(menu.highlightColor, 0.8f), 0.0f, spin);
			b.Quad(T_CircleGlow, 880.0f, -490.0f, 40.0f, 40.0f, WithAlpha(menu.accentColor, 0.5f));
		}
	}
	namespace
	{

	std::vector<PauseItem> PauseItems(bool inStage)
	{
		std::vector<PauseItem> items;
		items.push_back({ PA_Resume, "ゲームに戻る", "RESUME" });
		if (inStage)
		{
			items.push_back({ PA_Retry, "ステージをやり直す", "RETRY" });
			items.push_back({ PA_WorldMap, "ステージセレクトへ戻る", "STAGE SELECT" });
		}
		items.push_back({ PA_Settings, "設定", "SETTINGS" });
		items.push_back({ PA_Title, "タイトルへ戻る", "TITLE" });
		return items;
	}
	}

	PauseRuntime& PauseState()
	{
		static PauseRuntime state;
		return state;
	}
	const ECS::cmp_TitleMenu& PauseStyle()
	{
		static const ECS::cmp_TitleMenu style{};
		return style;
	}
	namespace
	{

	constexpr float kPauseRowW = 560.0f, kPauseRowH = 70.0f, kPauseRowStride = 88.0f, kPauseMenuTop = 105.0f;
	float PauseRowY(int i) { return kPauseMenuTop - kPauseRowStride * static_cast<float>(i); }

	void PauseCursorSe(PauseRuntime& s)
	{
		if (s.time - s.lastCursorSound < 0.045f) return;
		s.lastCursorSound = s.time;
		PlaySe(UiSignals::Cursor);
	}
	}

	void ReleaseCursorForMenu()
	{
		// sys_MouseCursor はポーズ中に止まるので、ここでカーソルを解放して見せる。
		MOUSE.SetRelativeMouseMode(false, nullptr);
		::ClipCursor(nullptr);
		MOUSE.SetSystemCursorVisible(true);
	}
	namespace
	{

	void StopGame(PauseRuntime& s)
	{
		if (s.paused) return;
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
			scene->RuntimeStopAllGameUpdates();
		s.prevStopPaused = GamePauseState::IsStopPaused();
		GamePauseState::SetStopPaused(true);
		s.paused = true;
	}

	void ResumeGame(PauseRuntime& s)
	{
		if (!s.paused) return;
		GamePauseState::SetStopPaused(s.prevStopPaused);
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
			scene->RuntimeRestorePreviousGameUpdates();
		s.paused = false;
		// 再開した瞬間にカメラが跳ねないよう、ポーズ中に動かしたマウスの量を捨てる。
		MOUSE.OverrideCurrentFrameDelta(0, 0);
		MOUSE.ClearRelativeMouseDelta();
	}
	}

	void CloseSettingsOverlay(ECS::World& world, PauseRuntime& s)
	{
		if (s.settingsEntity.IsValid() && world.IsAlive(s.settingsEntity)) world.Destroy(s.settingsEntity);
		s.settingsEntity = {};
	}
	void OpenPause(ECS::World& world, PauseRuntime& s)
	{
		(void)world;
		s.context = StageProgress::ResolveCurrent();
		s.items = PauseItems(s.context.IsStage());
		s.open = true;
		s.closing = false;
		s.openTime = s.time;
		s.selected = 0;
		s.highlightSnap = true;
		s.dialogOpen = false;
		s.leaving = false;
		StopGame(s);
		PlaySe(UiSignals::PauseOpen);
	}
	namespace
	{

	void ClosePause(PauseRuntime& s)
	{
		if (!s.open || s.closing) return;
		s.closing = true;
		s.closeTime = s.time;
		ResumeGame(s);
		PlaySe(UiSignals::PauseClose);
	}

	void PauseLeaveTo(PauseRuntime& s, PauseAction action)
	{
		SceneManager& manager = SceneManager::Instance();
		std::string key;
		std::string json;
		switch (action)
		{
		case PA_Retry:
		{
			const SceneId id = manager.GetCurrentSceneId();
			json = manager.GetCurrentSceneJsonPath();
			if (json.empty()) json = manager.GetDefaultSceneJsonPath(id);
			if (const SceneEntry* entry = SceneFactory::Instance().Find(id)) key = entry->key;
			break;
		}
		case PA_WorldMap:
			key = StageProgress::StageSelectSceneKey(s.context.worldIndex);
			json = StageProgress::StageSelectJsonPath(s.context.worldIndex);
			StageProgress::SetLastPlayedStage(s.context.worldIndex, s.context.stageIndex);
			break;
		case PA_Title:
			key = "scn_Title";
			break;
		default:
			return;
		}
		// 止めたまま次のシーンへ持ち越さない。遷移中の停止は SceneManager 側（pauseSimulation）が行う。
		ResumeGame(s);
		// ステージセレクトからタイトルへ引き返す時は、アイリスを使わず黒へのフェードだけにする。
		const bool plainFade = action == PA_Title && !s.context.IsPlayable();
		if (RequestSceneChange(key, json, plainFade ? std::string() : PauseStyle().flowJsonPath))
		{
			s.leaving = true;
			s.closing = true;
			s.closeTime = s.time;
		}
		else
		{
			StopGame(s);
		}
	}

	void PauseActivate(ECS::World& world, PauseRuntime& s, PauseAction action)
	{
		switch (action)
		{
		case PA_Resume:
			ClosePause(s);
			break;
		case PA_Settings:
		{
			PlaySe(UiSignals::Decide);
			s.settingsEntity = world.Create();
			auto* settings = world.Emplace<ECS::cmp_SettingsMenu>(s.settingsEntity);
			if (!settings)
			{
				world.Destroy(s.settingsEntity);
				s.settingsEntity = {};
				break;
			}
			settings->overlay = true;
			world.AllowEntityDuringGlobalStop(s.settingsEntity, kTextPhases);
			break;
		}
		case PA_Retry:
		case PA_WorldMap:
		case PA_Title:
			s.dialogOpen = true;
			s.dialogTime = s.time;
			s.dialogChoice = 1;
			s.dialogAction = action;
			PlaySe(UiSignals::Decide);
			break;
		}
	}
	}

	void PauseHandleInput(ECS::World& world, PauseRuntime& s, float dt, bool hasMouse, float mouseX, float mouseY)
	{
		const Input in = ReadInput(s.stickCooldown, dt);
		const bool clicked = MouseClicked();
		const bool mouseMoved = MouseReallyMoved(hasMouse, mouseX, mouseY, s.lastMouseX, s.lastMouseY);

		if (s.dialogOpen)
		{
			auto close = [&](bool accept)
			{
				s.dialogOpen = false;
				PlaySe(UiSignals::Decide);
				if (accept) PauseLeaveTo(s, s.dialogAction);
			};
			if (in.left || in.right || in.up || in.down) { s.dialogChoice = 1 - s.dialogChoice; PauseCursorSe(s); }
			if (in.back) { close(false); return; }
			if (in.confirm) { close(s.dialogChoice == 0); return; }
			if (hasMouse)
			{
				const Hit* hit = FindHit(s.canvas, mouseX, mouseY);
				if (hit && (hit->type == kHitYes || hit->type == kHitNo))
				{
					const int choice = hit->type == kHitYes ? 0 : 1;
					if (mouseMoved && choice != s.dialogChoice) { s.dialogChoice = choice; PauseCursorSe(s); }
					if (clicked) { close(choice == 0); return; }
				}
			}
			return;
		}

		// 開いた直後の同じキーで閉じないよう、少しだけ待つ。
		if (s.time - s.openTime < 0.12f) return;
		if (in.back || in.start) { ClosePause(s); return; }

		const int count = static_cast<int>(s.items.size());
		auto select = [&](int index)
		{
			index = ((index % count) + count) % count;
			if (index == s.selected) return;
			s.selected = index;
			PauseCursorSe(s);
		};
		if (in.up) select(s.selected - 1);
		if (in.down) select(s.selected + 1);
		if (in.confirm) { PauseActivate(world, s, s.items[static_cast<size_t>(s.selected)].action); return; }

		if (!hasMouse) return;
		const Hit* hit = FindHit(s.canvas, mouseX, mouseY);
		if (hit && hit->type == kHitItem)
		{
			if (mouseMoved && hit->index != s.selected) select(hit->index);
			if (clicked) PauseActivate(world, s, s.items[static_cast<size_t>(hit->index)].action);
		}
	}
	namespace
	{

	std::string PauseLocationLabel(const StageProgress::Context& c, bool english)
	{
		char buf[64];
		if (c.IsStage())
		{
			if (english) std::snprintf(buf, sizeof(buf), "WORLD %d  -  STAGE %d", c.worldIndex, c.stageIndex);
			else std::snprintf(buf, sizeof(buf), "ワールド%d　ステージ%d", c.worldIndex, c.stageIndex);
		}
		else
		{
			if (english) std::snprintf(buf, sizeof(buf), "WORLD %d", c.worldIndex);
			else std::snprintf(buf, sizeof(buf), "ワールド%d", c.worldIndex);
		}
		return buf;
	}
	}

	void BuildPause(Builder& b, PauseRuntime& s, float dt, float mouseX, float mouseY, bool hasMouse)
	{
		const ECS::cmp_TitleMenu& style = PauseStyle();
		const Color accent = style.accentColor;
		const Color highlight = style.highlightColor;
		float vw = 0.0f, vh = 0.0f;
		ScreenExtent(vw, vh);

		const float openA = EaseOutCubic((s.time - s.openTime) / 0.25f);
		const float closeA = s.closing ? 1.0f - Sat((s.time - s.closeTime) / 0.18f) : 1.0f;
		const float a = openA * closeA;
		const float dy = (1.0f - openA) * -26.0f;

		// ---- 背景（止まったゲーム画面を暗く） ----
		b.Quad(T_White, 0, 0, vw, vh, Color{ 0.02f, 0.015f, 0.06f, 0.58f * a });
		b.Quad(T_GradientV, 0, -vh * 0.25f, vw, vh * 0.5f, Color{ 0.0f, 0.0f, 0.02f, 0.45f * a });
		b.Quad(T_Vignette, 0, 0, vw, vh, Color{ 0.0f, 0.0f, 0.0f, 0.7f * a });

		// ---- 見出し ----
		TextStyle title; title.size = 70.0f; title.title = true; title.pivotX = 0.5f; title.shadow = true;
		b.Text("p_title", "ポーズ", 0.0f, 360.0f + dy, title, a);
		TextStyle sub; sub.size = 22.0f; sub.title = true; sub.pivotX = 0.5f; sub.color = WithAlpha(highlight, 0.8f);
		b.Text("p_sub", Spaced("PAUSE"), 0.0f, 300.0f + dy, sub, a);
		const std::string where = PauseLocationLabel(s.context, false);
		TextStyle loc; loc.size = 27.0f; loc.title = true; loc.pivotX = 0.5f; loc.color = { 0.92f, 0.90f, 1.0f, 1.0f };
		b.Text("p_loc", where, 0.0f, 238.0f + dy, loc, a);
		const float half = MeasureText(b.canvas().titleFont, where, 27.0f) * 0.5f + 34.0f;
		b.Quad(T_Diamond, -half, 236.0f + dy, 14.0f, 14.0f, WithAlpha(accent, a));
		b.Quad(T_Diamond, half, 236.0f + dy, 14.0f, 14.0f, WithAlpha(accent, a));
		b.Quad(T_LineFade, -half - 150.0f, 236.0f + dy, 270.0f, 2.0f, WithAlpha(accent, 0.7f * a));
		b.Quad(T_LineFade, half + 150.0f, 236.0f + dy, 270.0f, 2.0f, WithAlpha(accent, 0.7f * a));

		// ---- 項目 ----
		const int count = static_cast<int>(s.items.size());
		const float panelTop = kPauseMenuTop + 70.0f + dy;
		const float panelBottom = PauseRowY(count - 1) - 70.0f + dy;
		BuildPanelFrame(b, accent, highlight, -kPauseRowW * 0.5f - 90.0f, panelTop, kPauseRowW * 0.5f + 90.0f, panelBottom, a);

		// 確認の窓を開いている間は、項目を消す（文字は板より手前に描かれるので、窓の上に透けてしまう）。
		const float dialogFade = s.dialogOpen ? 0.0f : 1.0f;
		const float targetY = PauseRowY(s.selected);
		s.highlightY = s.highlightSnap ? targetY : Approach(s.highlightY, targetY, dt, 18.0f);
		s.highlightSnap = false;
		for (int i = 0; i < count; ++i)
		{
			const float appear = EaseOutCubic((s.time - s.openTime - 0.04f * i) / 0.3f);
			const float y = PauseRowY(i) + dy;
			const bool selected = i == s.selected;
			const bool hover = hasMouse && !s.dialogOpen && std::fabs(mouseX) <= kPauseRowW * 0.5f && std::fabs(mouseY - y) <= kPauseRowH * 0.5f;
			const float nearSel = Sat(1.0f - std::fabs(s.highlightY - PauseRowY(i)) / kPauseRowStride);
			const PauseItem& item = s.items[static_cast<size_t>(i)];
			BuildMenuRow(b, accent, highlight, "p_item" + std::to_string(i), item.label, item.english,
				(1.0f - appear) * -30.0f, y, kPauseRowW, kPauseRowH, selected, hover, (std::max)(nearSel, 0.35f), s.time, a * appear * dialogFade);
			b.AddHit(kHitItem, i, -kPauseRowW * 0.5f, y - kPauseRowH * 0.5f, kPauseRowW * 0.5f, y + kPauseRowH * 0.5f);
		}

		b.Quad(T_LineFade, 0.0f, -452.0f, 1760.0f, 2.0f, WithAlpha(accent, 0.45f * a));
		if (IsPadUi()) BuildKeyHints(b, { { { "@DPAD_UD" }, "選択" }, { { "@A" }, "決定" }, { { "@B" }, "ゲームに戻る" } }, 880.0f, -490.0f, a, "p_hint");
		else BuildKeyHints(b, { { { "↑", "↓" }, "選択" }, { { "Enter" }, "決定" }, { { "Esc" }, "ゲームに戻る" } }, 880.0f, -490.0f, a, "p_hint");

		if (s.dialogOpen)
		{
			const char* titleText = "タイトルへ戻りますか？";
			const char* bodyText = s.context.IsStage() ? "このステージの進み具合は失われます。" : "ワールドでの現在位置は保存されません。";
			if (s.dialogAction == PA_Retry) { titleText = "ステージをやり直しますか？"; bodyText = "最初からもう一度挑戦します。"; }
			else if (s.dialogAction == PA_WorldMap) { titleText = "ステージセレクトへ戻りますか？"; bodyText = "このステージの進み具合は失われます。"; }
			BuildDialog(b, accent, highlight, titleText, bodyText, s.dialogChoice, s.time - s.dialogTime, mouseX, mouseY, hasMouse);
		}
	}
	bool CanOpenPause(ECS::World& world)
	{
		SceneManager& manager = SceneManager::Instance();
		if (manager.IsSwitching() || manager.ShouldBlockInputForWorld(&world)) return false;
		if (EditorRuntimeState::IsEditorUiVisible() && !EditorRuntimeState::IsPlayMode()) return false;
		BaseScene* scene = manager.GetCurrentScene();
		if (!scene || scene->IsGameplaySimulationStopped()) return false;
		if (GamePauseState::IsGameplayStopped() || GamePauseState::IsAnyGameplayInputCaptured()) return false;

		const StageProgress::Context context = StageProgress::ResolveCurrent();
		// ステージ・チュートリアルに加えて、ステージセレクトでも開く（以前は Esc で何も聞かずにタイトルへ戻っていた）。
		if (!context.HasWorld() && !StageSelectPauseAllowed(world)) return false;

		bool otherMenu = false;
		world.View<ECS::cmp_SettingsMenu>([&](ECS::Entity, ECS::cmp_SettingsMenu& m) { if (m.enabled) otherMenu = true; });
		world.View<ECS::cmp_TitleMenu>([&](ECS::Entity, ECS::cmp_TitleMenu& m) { if (m.enabled) otherMenu = true; });
		return !otherMenu;
	}
	void PrepareTextsWhilePaused(ECS::World& world)
	{
		// ゲーム時間が止まっている間は sys_RenderString2D の Update（文字の準備）が走らないので代わりに行う。
		const GamePauseState::TimeFlowMode mode = GamePauseState::GetTimeFlowMode();
		if (GamePauseState::IsStopPaused() || mode == GamePauseState::TimeFlowMode::Paused || mode == GamePauseState::TimeFlowMode::Rewind)
			ECS::sys_RenderString2D::PrepareStringRenderResources(world);
	}
	IntroRuntime& IntroState()
	{
		static IntroRuntime state;
		return state;
	}
	RetryHandoff& RetryHandoffState()
	{
		static RetryHandoff handoff;
		return handoff;
	}
	void NoteRetryHandoff(const StageProgress::Context& context)
	{
		RetryHandoff& h = RetryHandoffState();
		h.pending = true;
		h.worldIndex = context.worldIndex;
		h.stageIndex = context.stageIndex;
		h.when = std::chrono::steady_clock::now();
	}
	int CountStagesInWorld(int worldIndex)
	{
		int count = 0;
		for (int stage = 1; stage <= 16; ++stage)
		{
			std::error_code ec;
			if (!std::filesystem::exists(Win32PathUtils::Utf8ToFsPath(StageProgress::StageJsonPath(worldIndex, stage)), ec) || ec) break;
			count = stage;
		}
		return count;
	}
	std::vector<std::string> SplitUtf8Chars(const std::string& text)
	{
		std::vector<std::string> out;
		const char* c = text.c_str();
		const char* end = c + text.size();
		while (c < end)
		{
			unsigned int cp = 0;
			const int len = ImTextCharFromUtf8(&cp, c, end);
			if (len <= 0) break;
			out.emplace_back(c, c + len);
			c += len;
		}
		return out;
	}
	void HudArc(Builder& b, float cx, float cy, float r, float fromDeg, float toDeg, float thick, const Color& color, Tex tex)
	{
		if (toDeg < fromDeg) std::swap(fromDeg, toDeg);
		const float span = (std::min)(toDeg - fromDeg, 360.0f);
		if (span < 0.2f || color.w <= 0.002f || r <= 0.5f || thick <= 0.1f) return;
		const int segs = (std::max)(1, static_cast<int>(std::ceil(r * span * kDeg / 7.0f)));
		const float step = span / static_cast<float>(segs);
		const float segLen = r * step * kDeg + 1.0f;
		for (int i = 0; i < segs; ++i)
		{
			const float rad = (fromDeg + step * (static_cast<float>(i) + 0.5f)) * kDeg;
			b.Quad(tex, cx + std::sin(rad) * r, cy + std::cos(rad) * r, segLen, thick, color, -1.0f, -rad);
		}
	}
	float MeasureKeyHints(const Canvas& c, const std::vector<KeyHint>& hints)
	{
		float width = 0.0f;
		for (size_t h = 0; h < hints.size(); ++h)
		{
			const KeyHint& hint = hints[h];
			width += MeasureText(c.bodyFont, hint.label, 24.0f) + 14.0f;
			for (const char* key : hint.keys)
			{
				const int glyph = PadGlyphs::Find(key);
				if (glyph >= 0)
				{
					width += 40.0f * PadGlyphs::kHeightScale * PadGlyphs::kGlyphs[glyph].aspect + 6.0f;
					continue;
				}
				const std::string label = key;
				const bool isArrow = label == "↑" || label == "↓" || label == "←" || label == "→";
				width += (isArrow ? 40.0f : (std::max)(40.0f, MeasureText(c.titleFont, label, 20.0f) + 26.0f)) + 6.0f;
			}
			if (h + 1 < hints.size()) width += 34.0f;
		}
		return width - 6.0f;
	}
	void BuildArc(Builder& b, float cx, float cy, float radius, float fromDeg, float toDeg, float thickness, const Color& color)
	{
		HudArc(b, cx, cy, radius, fromDeg, toDeg, thickness, color);
	}
	WarmupRuntime& WarmupState()
	{
		static WarmupRuntime state;
		return state;
	}
	bool IsGlyphWarmupDone()
	{
		const WarmupRuntime& s = WarmupState();
		return s.glyphScale > 0.0f && s.glyphJobIndex >= s.glyphJobs.size() && s.glyphLive.empty() &&
			s.listed && s.soundsLoaded && s.textureIndex >= s.textures.size() && s.modelTextureIndex >= s.modelTextures.size();
	}
	StageSelectRuntime& StageSelectState()
	{
		static StageSelectRuntime state;
		return state;
	}
	namespace
	{


	bool StageSelectPauseAllowed(ECS::World& world)
	{
		const StageSelectRuntime& s = StageSelectState();
		return s.world == &world && s.sceneSerial == SceneManager::Instance().GetSceneChangeSerial() && s.pauseAllowed;
	}
	}
}

// メニューのイベントを NodeGraph のイベント一覧へ出す。
namespace
{
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_registerUiCursor(GameMenuUi::UiSignals::Cursor);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_registerUiDecide(GameMenuUi::UiSignals::Decide);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_registerUiPauseOpen(GameMenuUi::UiSignals::PauseOpen);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_registerUiPauseClose(GameMenuUi::UiSignals::PauseClose);
	const ::Debug::NodeGraph::ProgramSignalAutoRegister g_registerUiStageUnlocked(GameMenuUi::UiSignals::StageUnlocked);
}
