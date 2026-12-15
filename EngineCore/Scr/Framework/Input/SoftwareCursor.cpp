#include "SoftwareCursor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include <imgui.h>

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Input/Key.h"
#include "Framework/Input/Mouse.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	constexpr const char* kCursorTexturePath = "Asset/Texture/UI/Cursor/cursor_arrow.png";
	// 画像の中の矢印の先（Asset/Texture/UI/Cursor/make_cursor.py の HOT_X / HOT_Y ÷ 128）。
	constexpr float kHotspotU = 14.0f / 128.0f;
	constexpr float kHotspotV = 10.0f / 128.0f;
	// 1080p で描く大きさ（画像全体の一辺、ピクセル）。
	constexpr float kBaseSize = 52.0f;

	constexpr float kAppearSeconds = 0.20f;
	constexpr float kVanishSeconds = 0.60f;
	constexpr int kVanishParticles = 14;
	constexpr int kVanishSparkles = 5;

	// 現れる演出: 光の粒が矢印へ吸い込まれて集まり、輪が縮んで、最後にぱっと光って矢印が出る。
	constexpr float kAppearFxSeconds = 0.50f;
	constexpr float kAppearGather = 0.24f;   // 粒が集まりきるまで
	constexpr int kAppearParticles = 12;
	constexpr int kAppearSparkles = 4;

	constexpr float kPi = 3.14159265f;

	struct Particle
	{
		float angle, speed, radius, hueMix, delay;
	};

	struct Vanish
	{
		ImVec2 tip;       // 消え始めた時の矢印の先
		float size = 0.0f;
		float age = 0.0f;
		float pressScale = 1.0f;
		Particle particles[kVanishParticles]{};
		ImVec2 sparkle[kVanishSparkles]{};
		float sparkleDelay[kVanishSparkles]{};
	};

	struct State
	{
		bool enabled = true;
		bool loadTried = false;
		std::shared_ptr<Texture> texture;

		bool visible = false;
		float appearTime = 0.0f;
		float pressAmount = 0.0f; // 左クリック中の沈み込み（0..1）
		ImVec2 lastTip{ 0.0f, 0.0f };
		float lastSize = kBaseSize;
		bool lastInArea = false;

		std::vector<Vanish> vanishes;

		// 現れる演出（矢印について動く）。
		bool appearFx = false;
		float appearFxAge = 0.0f;
		Particle appearParticles[kAppearParticles]{};
		ImVec2 appearSparkle[kAppearSparkles]{};
		std::uint32_t seed = 0x9E3779B9u;
	};

	State& S()
	{
		static State s;
		return s;
	}

	float Rand01(State& s)
	{
		s.seed = s.seed * 1664525u + 1013904223u;
		return static_cast<float>((s.seed >> 8) & 0xFFFFu) / 65535.0f;
	}

	float Sat(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
	float EaseOutCubic(float t) { t = Sat(t); const float u = 1.0f - t; return 1.0f - u * u * u; }
	float EaseInCubic(float t) { t = Sat(t); return t * t * t; }
	float EaseOutBack(float t)
	{
		t = Sat(t);
		const float c1 = 1.70158f, c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}

	ImU32 Col(float r, float g, float b, float a)
	{
		return IM_COL32(static_cast<int>(Sat(r) * 255.0f), static_cast<int>(Sat(g) * 255.0f),
			static_cast<int>(Sat(b) * 255.0f), static_cast<int>(Sat(a) * 255.0f));
	}

	ImTextureID TextureId(const State& s)
	{
		return s.texture ? static_cast<ImTextureID>(s.texture->GetSrvGpuHandle().ptr) : ImTextureID{};
	}

	// 画像を pivot（画像内の 0..1 の位置）を中心に scale / rotation して、pivot を screen の at に置いて描く。
	void DrawCursorImage(ImDrawList* dl, const State& s, ImVec2 at, float size, float pivotU, float pivotV,
		float scale, float rotation, ImU32 tint)
	{
		if (!s.texture || scale <= 0.001f) return;
		const float w = size * scale;
		const float c = std::cos(rotation), sn = std::sin(rotation);
		const auto corner = [&](float u, float v)
		{
			const float lx = (u - pivotU) * w;
			const float ly = (v - pivotV) * w;
			return ImVec2(at.x + lx * c - ly * sn, at.y + lx * sn + ly * c);
		};
		dl->AddImageQuad(TextureId(s), corner(0, 0), corner(1, 0), corner(1, 1), corner(0, 1),
			ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), tint);
	}

	// 4 方向に光る小さな星（きらめき）。
	void DrawSparkle(ImDrawList* dl, ImVec2 p, float len, ImU32 col, float thick)
	{
		dl->AddLine(ImVec2(p.x - len, p.y), ImVec2(p.x + len, p.y), col, thick);
		dl->AddLine(ImVec2(p.x, p.y - len), ImVec2(p.x, p.y + len), col, thick);
		dl->AddCircleFilled(p, thick * 1.1f, col, 8);
	}

	void SpawnVanish(State& s)
	{
		Vanish v;
		v.tip = s.lastTip;
		v.size = s.lastSize;
		v.pressScale = 1.0f - 0.12f * s.pressAmount;
		for (int i = 0; i < kVanishParticles; ++i)
		{
			Particle& p = v.particles[i];
			p.angle = (static_cast<float>(i) + Rand01(s) * 0.8f) / static_cast<float>(kVanishParticles) * 2.0f * kPi;
			p.speed = 70.0f + Rand01(s) * 95.0f;
			p.radius = 2.2f + Rand01(s) * 2.4f;
			p.hueMix = Rand01(s);
			p.delay = Rand01(s) * 0.06f;
		}
		for (int i = 0; i < kVanishSparkles; ++i)
		{
			const float a = Rand01(s) * 2.0f * kPi;
			const float r = 10.0f + Rand01(s) * 22.0f;
			v.sparkle[i] = ImVec2(std::cos(a) * r, std::sin(a) * r);
			v.sparkleDelay[i] = 0.04f + Rand01(s) * 0.18f;
		}
		s.vanishes.push_back(v);
		if (s.vanishes.size() > 6) s.vanishes.erase(s.vanishes.begin());
	}

	// 消える演出: 矢印が回りながら小さくなって浮き上がり、光の輪が広がり、紫と白の粒が散って昇っていく。
	void DrawVanish(ImDrawList* dl, const State& s, const Vanish& v)
	{
		const float t = v.age;
		const float scale = v.size / kBaseSize; // 演出の大きさは画面の大きさに合わせる
		// 画像の中心（矢印の見た目の中心あたり）
		const ImVec2 center(v.tip.x + (0.38f - kHotspotU) * v.size * 0.8f, v.tip.y + (0.48f - kHotspotV) * v.size * 0.8f);

		// 1) 矢印そのもの: 0.32 秒で縮んで消える
		{
			const float k = Sat(t / 0.32f);
			const float shrink = 1.0f - EaseInCubic(k);
			const float rise = EaseOutCubic(k) * 14.0f * scale;
			const float flash = 1.0f - Sat(t / 0.12f); // 最初だけ白く光る
			const float alpha = 1.0f - k * k;
			const ImU32 tint = Col(1.0f, 1.0f, 1.0f, alpha);
			DrawCursorImage(dl, s, ImVec2(center.x, center.y - rise), v.size * 0.8f, 0.38f, 0.48f,
				shrink * v.pressScale * (1.0f + 0.12f * flash), -0.65f * EaseOutCubic(k), tint);
			if (flash > 0.0f)
				dl->AddCircleFilled(ImVec2(center.x, center.y - rise), (8.0f + 14.0f * (1.0f - flash)) * scale,
					Col(0.85f, 0.80f, 1.0f, 0.45f * flash), 24);
		}

		// 2) 広がる光の輪
		{
			const float k = Sat(t / 0.42f);
			const float r = (5.0f + 30.0f * EaseOutCubic(k)) * scale;
			const float a = (1.0f - k) * 0.85f;
			if (a > 0.003f)
			{
				dl->AddCircle(center, r, Col(0.82f, 0.76f, 1.0f, a), 40, (3.2f * (1.0f - k) + 0.6f) * scale);
				dl->AddCircle(center, r * 0.62f, Col(0.62f, 0.48f, 1.0f, a * 0.5f), 32, (1.6f * (1.0f - k) + 0.4f) * scale);
			}
		}

		// 3) 散って昇る粒（幽霊の煙のように、速度は落ちて上へ流れる）
		for (const Particle& p : v.particles)
		{
			const float lt = t - p.delay;
			if (lt <= 0.0f) continue;
			const float k = Sat(lt / (kVanishSeconds - p.delay));
			const float travel = p.speed * (1.0f - std::exp(-lt * 5.0f)) / 5.0f;
			const float rise = 46.0f * lt * lt;
			const ImVec2 pos(center.x + std::cos(p.angle) * travel * scale,
				center.y + std::sin(p.angle) * travel * scale - rise * scale);
			const float a = std::pow(1.0f - k, 1.4f);
			const float rad = p.radius * (1.0f - 0.7f * k) * scale;
			const float r = 0.72f + 0.28f * p.hueMix, g = 0.60f + 0.40f * p.hueMix;
			dl->AddCircleFilled(pos, rad * 2.2f, Col(r, g, 1.0f, a * 0.22f), 12); // にじみ
			dl->AddCircleFilled(pos, rad, Col(r, g, 1.0f, a), 12);
		}

		// 4) きらめき
		for (int i = 0; i < kVanishSparkles; ++i)
		{
			const float lt = t - v.sparkleDelay[i];
			if (lt <= 0.0f || lt > 0.30f) continue;
			const float k = lt / 0.30f;
			const float tw = std::sin(k * kPi);
			const ImVec2 pos(center.x + v.sparkle[i].x * scale, center.y + v.sparkle[i].y * scale - 10.0f * k * scale);
			DrawSparkle(dl, pos, (3.0f + 4.0f * tw) * scale, Col(1.0f, 1.0f, 1.0f, tw * 0.9f), 1.3f * scale);
		}
	}

	void SpawnAppear(State& s)
	{
		s.appearFx = true;
		s.appearFxAge = 0.0f;
		for (int i = 0; i < kAppearParticles; ++i)
		{
			Particle& p = s.appearParticles[i];
			p.angle = (static_cast<float>(i) + Rand01(s) * 0.7f) / static_cast<float>(kAppearParticles) * 2.0f * kPi;
			p.speed = 30.0f + Rand01(s) * 18.0f;   // ここでは「集まり始める距離」
			p.radius = 2.0f + Rand01(s) * 2.0f;
			p.hueMix = Rand01(s);
			p.delay = Rand01(s) * 0.05f;
		}
		for (int i = 0; i < kAppearSparkles; ++i)
		{
			const float a = (static_cast<float>(i) + 0.5f) / static_cast<float>(kAppearSparkles) * 2.0f * kPi + Rand01(s) * 0.6f;
			const float r = 12.0f + Rand01(s) * 10.0f;
			s.appearSparkle[i] = ImVec2(std::cos(a) * r, std::sin(a) * r);
		}
	}

	void DrawAppear(ImDrawList* dl, const State& s, ImVec2 tip, float size)
	{
		const float t = s.appearFxAge;
		const float scale = size / kBaseSize;
		const ImVec2 center(tip.x + (0.38f - kHotspotU) * size * 0.8f, tip.y + (0.48f - kHotspotV) * size * 0.8f);

		// 1) 外から縮んでくる輪
		{
			const float k = Sat(t / kAppearGather);
			const float r = (36.0f - 30.0f * EaseInCubic(k)) * scale;
			const float a = std::sin(k * kPi) * 0.85f;
			if (a > 0.003f)
			{
				dl->AddCircle(center, r, Col(0.80f, 0.74f, 1.0f, a), 40, (0.8f + 2.4f * k) * scale);
				dl->AddCircle(center, r * 1.35f, Col(0.60f, 0.46f, 1.0f, a * 0.35f), 40, 1.0f * scale);
			}
		}

		// 2) 渦を巻きながら集まってくる粒（少し尾を引く）
		for (const Particle& p : s.appearParticles)
		{
			const float lt = t - p.delay;
			if (lt <= 0.0f) continue;
			const float k = Sat(lt / (kAppearGather - p.delay));
			if (k >= 1.0f) continue;
			const float a = Sat(k * 4.0f) * (1.0f - EaseInCubic(k));
			const float col_r = 0.72f + 0.28f * p.hueMix, col_g = 0.60f + 0.40f * p.hueMix;
			for (int trail = 0; trail < 3; ++trail)
			{
				const float tk = Sat(k - 0.06f * static_cast<float>(trail));
				const float dist = p.speed * (1.0f - EaseInCubic(tk)) * scale;
				const float ang = p.angle + 1.1f * tk; // 渦
				const ImVec2 pos(center.x + std::cos(ang) * dist, center.y + std::sin(ang) * dist);
				const float fade = 1.0f - 0.35f * static_cast<float>(trail);
				const float rad = p.radius * (1.0f - 0.25f * static_cast<float>(trail)) * scale;
				if (trail == 0) dl->AddCircleFilled(pos, rad * 2.2f, Col(col_r, col_g, 1.0f, a * 0.22f), 12);
				dl->AddCircleFilled(pos, rad, Col(col_r, col_g, 1.0f, a * fade), 12);
			}
		}

		// 3) 集まりきった瞬間の光ときらめき
		{
			const float lt = t - kAppearGather * 0.85f;
			if (lt > 0.0f)
			{
				const float k = Sat(lt / 0.22f);
				const float a = (1.0f - k);
				dl->AddCircleFilled(center, (6.0f + 16.0f * EaseOutCubic(k)) * scale, Col(0.90f, 0.86f, 1.0f, 0.55f * a), 24);
				dl->AddCircle(center, (6.0f + 22.0f * EaseOutCubic(k)) * scale, Col(1.0f, 1.0f, 1.0f, 0.7f * a), 32, 1.6f * scale);
				for (int i = 0; i < kAppearSparkles; ++i)
				{
					const float tw = std::sin(Sat(lt / 0.26f) * kPi);
					if (tw <= 0.0f) continue;
					const ImVec2 pos(center.x + s.appearSparkle[i].x * scale * (0.6f + 0.6f * k),
						center.y + s.appearSparkle[i].y * scale * (0.6f + 0.6f * k));
					DrawSparkle(dl, pos, (2.5f + 4.0f * tw) * scale, Col(1.0f, 1.0f, 1.0f, tw * 0.9f), 1.2f * scale);
				}
			}
		}
	}

	// 専用カーソルを出してよい場所にマウスがあるか。出す時の画面の大きさ（高さ）も返す。
	bool ResolveArea(ImVec2 mouse, float& outAreaHeight)
	{
		outAreaHeight = 1080.0f;
		if (EditorRuntimeState::IsEditorUiVisible())
		{
			// エディタ表示中は、Play 中に Game ウィンドウの上にある時だけ（エディタの操作は OS のカーソル）。
			if (!EditorRuntimeState::IsPlayMode()) return false;
			const EditorRuntimeState::GameViewport vp = EditorRuntimeState::GetGameViewport();
			if (!vp.IsValid() || !vp.hovered) return false;
			outAreaHeight = vp.height;
			return mouse.x >= vp.x && mouse.y >= vp.y && mouse.x < vp.x + vp.width && mouse.y < vp.y + vp.height;
		}
		const ImGuiViewport* mv = ImGui::GetMainViewport();
		if (!mv) return false;
		outAreaHeight = mv->Size.y;
		return mouse.x >= mv->Pos.x && mouse.y >= mv->Pos.y && mouse.x < mv->Pos.x + mv->Size.x && mouse.y < mv->Pos.y + mv->Size.y;
	}
}

namespace SoftwareCursor
{
	void SetEnabled(bool enabled)
	{
		S().enabled = enabled;
	}

	bool IsEnabled()
	{
		return S().enabled;
	}

	void Update()
	{
		State& s = S();
		if (!s.enabled || s.loadTried) return;
		s.loadTried = true;
		try
		{
			s.texture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(kCursorTexturePath));
		}
		catch (...)
		{
			s.texture.reset();
		}
		if (!s.texture)
		{
			Debug::Logger::Instance().Warn("SoftwareCursor", "Cursor texture not found: %s（OS のカーソルを使います）", kCursorTexturePath);
		}
	}

	void DrawImGui()
	{
		if (!ImGui::GetCurrentContext()) return;
		State& s = S();
		ImGuiIO& io = ImGui::GetIO();
		const float dt = std::clamp(io.DeltaTime, 0.0f, 0.1f);

		const ImVec2 mouse = io.MousePos;
		const bool mouseValid = ImGui::IsMousePosValid(&mouse);
		float areaHeight = 1080.0f;
		const bool inArea = mouseValid && ResolveArea(mouse, areaHeight);
		const float size = kBaseSize * std::clamp(areaHeight / 1080.0f, 0.7f, 2.0f);

		const bool want = s.enabled && s.texture && inArea
			&& MOUSE.IsCursorRequestedVisible()
			&& !MOUSE.IsRelativeMouseMode()
			&& !KEY.IsGamepadActive();

		if (want && !s.visible)
		{
			s.visible = true;
			s.appearTime = 0.0f;
			// ゲーム画面の外から入ってきただけの時は演出なしで出す（消える時と同じ考え方）。
			if (s.lastInArea)
			{
				SpawnAppear(s);
				// 粒が集まってから矢印が弾んで出るよう、少し遅らせる。
				s.appearTime = -kAppearGather * 0.75f;
			}
			else
			{
				s.appearFx = false;
			}
		}
		else if (!want && s.visible)
		{
			s.visible = false;
			// ゲーム画面の外へ出ただけの時は演出なしで OS のカーソルへ戻す。
			if (inArea && s.lastInArea) SpawnVanish(s);
		}
		s.lastInArea = inArea;
		MOUSE.SetSoftwareCursorActive(s.visible);

		ImDrawList* dl = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
		if (!dl) return;

		// 消えていく演出
		for (Vanish& v : s.vanishes)
		{
			v.age += dt;
			DrawVanish(dl, s, v);
		}
		s.vanishes.erase(std::remove_if(s.vanishes.begin(), s.vanishes.end(),
			[](const Vanish& v) { return v.age >= kVanishSeconds; }), s.vanishes.end());

		if (!s.visible)
		{
			s.appearFx = false;
			return;
		}

		const ImVec2 tip(std::floor(mouse.x) + 0.5f, std::floor(mouse.y) + 0.5f);
		if (s.appearFx)
		{
			s.appearFxAge += dt;
			DrawAppear(dl, s, tip, size);
			if (s.appearFxAge >= kAppearFxSeconds) s.appearFx = false;
		}

		// 出てくる時は矢印の先を中心に、少し弾んで大きくなる。
		s.appearTime += dt;
		const float appear = EaseOutBack(s.appearTime / kAppearSeconds);
		if (s.appearTime <= 0.0f)
		{
			s.lastTip = tip;
			s.lastSize = size;
			return; // 粒が集まりきるまでは矢印を出さない
		}
		const float appearAlpha = Sat(s.appearTime / (kAppearSeconds * 0.6f));
		// 左クリック中は少し沈む。
		const float pressTarget = io.MouseDown[0] ? 1.0f : 0.0f;
		s.pressAmount += (pressTarget - s.pressAmount) * Sat(dt * 24.0f);
		const float scale = (0.55f + 0.45f * appear) * (1.0f - 0.12f * s.pressAmount);
		const float bright = 1.0f - 0.10f * s.pressAmount;

		DrawCursorImage(dl, s, tip, size, kHotspotU, kHotspotV, scale, 0.0f, Col(bright, bright, 1.0f, appearAlpha));
		s.lastTip = tip;
		s.lastSize = size;
	}
}
