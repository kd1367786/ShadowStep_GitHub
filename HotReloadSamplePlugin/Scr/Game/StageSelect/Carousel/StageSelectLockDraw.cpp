#include "Pch.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"

using namespace StageSelectSignals;

namespace StageSelectRuntime
{
	std::shared_ptr<Texture> LoadLockTexture(const std::string& path)
	{
		static std::unordered_map<std::string, std::shared_ptr<Texture>> cache;
		if (path.empty()) return nullptr;
		if (const auto it = cache.find(path); it != cache.end()) return it->second;
		std::shared_ptr<Texture> tex;
		try { tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path)); }
		catch (...) { tex.reset(); }
		cache[path] = tex;
		return tex;
	}
	namespace
	{

	const Texture* ResolveSpriteTexture(const ECS::cmp_SpriteRenderer& sr, DirectX::XMFLOAT4& outRect)
	{
		const Texture* tex = sr.texture.get();
		std::shared_ptr<Texture> loaded;
		if (!tex)
		{
			loaded = LoadLockTexture(sr.texturePath);
			tex = loaded.get();
		}
		if (!tex) return nullptr;
		if (!sr.GetEffectiveRect(outRect)) return nullptr;
		if (!sr.texture && !sr.hasRect)
		{
			uint32_t w = 0, h = 0;
			tex->GetSize(w, h);
			if (w > 0 && h > 0) outRect = { 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h) };
		}
		return tex;
	}


	float EaseOutCubic01(float t) { t = Sat01(t); const float u = 1.0f - t; return 1.0f - u * u * u; }

	DirectX::XMFLOAT4 MixColor4(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
	{
		t = Sat01(t);
		return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t };
	}

	DirectX::XMFLOAT4 WithAlpha(const DirectX::XMFLOAT4& c, float alpha)
	{
		return { c.x, c.y, c.z, c.w * Sat01(alpha) };
	}

	void DrawAt(SpriteShader& sprite, const Texture& tex, const DirectX::XMFLOAT4& rect,
		const DirectX::XMMATRIX& world, float dx, float dy, const DirectX::XMFLOAT4& color)
	{
		if (color.w <= 0.002f) return;
		const DirectX::XMMATRIX m = world * DirectX::XMMatrixTranslation(dx, dy, 0.0f);
		sprite.Draw(tex, &rect, &color, m);
	}

	// 暗い縁取り（8方向にずらした影絵）を敷いてから本体を重ねる。
	// 白い素材を色で染めているだけなので、縁取りが無いと背景の色と溶けて見分けにくい。
	void DrawOutlined(SpriteShader& sprite, const Texture& tex, const DirectX::XMFLOAT4& rect,
		const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& fill, const DirectX::XMFLOAT4& outline, float px)
	{
		static const float kDirs[8][2] = {
			{ 1.0f, 0.0f }, { -1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, -1.0f },
			{ 0.71f, 0.71f }, { -0.71f, 0.71f }, { 0.71f, -0.71f }, { -0.71f, -0.71f } };
		if (px > 0.01f && outline.w > 0.002f)
		{
			for (const auto& d : kDirs) DrawAt(sprite, tex, rect, world, d[0] * px, d[1] * px, outline);
		}
		DrawAt(sprite, tex, rect, world, 0.0f, 0.0f, fill);
	}

	enum LockFxTex { LTexGlow, LTexRing, LTexSparkle, LTexCount };

	const Texture* LockFxTexture(LockFxTex which)
	{
		static const char* kPaths[LTexCount] = {
			"Asset/Texture/MyGame/Effect/Fx2D_Glow.png",
			"Asset/Texture/MyGame/Effect/Fx2D_Ring.png",
			"Asset/Texture/MyGame/Effect/Fx2D_Sparkle.png",
		};
		return LoadLockTexture(kPaths[which]).get();
	}

	void DrawFxQuad(SpriteShader& sprite, LockFxTex which, float x, float y, float w, float h, float rotation,
		const DirectX::XMFLOAT4& color)
	{
		const Texture* tex = LockFxTexture(which);
		if (!tex || w <= 0.5f || h <= 0.5f || color.w <= 0.002f) return;
		const DirectX::XMFLOAT4 rect(0.0f, 0.0f, w, h);
		const DirectX::XMMATRIX m = DirectX::XMMatrixRotationZ(rotation) * DirectX::XMMatrixTranslation(x, y, 0.0f);
		sprite.Draw(*tex, &rect, &color, m);
	}

	struct LockDrawItem
	{
		const Texture* tex = nullptr;
		DirectX::XMFLOAT4 rect{};
		DirectX::XMFLOAT4X4 world{};
		DirectX::XMFLOAT4 fill{};
		float alpha = 0.0f;
	};

	void DrawItemAt(SpriteShader& sprite, const LockDrawItem& it, float dx, float dy, const DirectX::XMFLOAT4& color)
	{
		DrawAt(sprite, *it.tex, it.rect, DirectX::XMLoadFloat4x4(&it.world), dx, dy, color);
	}

	void DrawItemOutlined(SpriteShader& sprite, const LockDrawItem& it, const DirectX::XMFLOAT4& outline, float px)
	{
		DrawOutlined(sprite, *it.tex, it.rect, DirectX::XMLoadFloat4x4(&it.world), it.fill, outline, px);
	}

	// 鎖のリンクを、飛び込み・波打ち・光の流れを付けた描画物にする。
	void BuildChainItems(ECS::World& world, const cmp_StageSelectCarousel& carousel, const LockRig& rig,
		const DirectX::XMMATRIX& screenShake, float presence, float denied, std::vector<LockDrawItem>& out)
	{
		const float p = carousel.runtimeLockProgress;
		const bool closing = carousel.runtimeLockClosing;
		const float time = carousel.runtimeLockTime;
		const DirectX::XMFLOAT4 chainColor = ToLinear4(carousel.lockChainColor);
		float centerX = 0.0f, centerY = 0.0f;
		const bool hasCenter = EntityCanvasPosition(world, rig.root, centerX, centerY);
		const bool useFade = hasCenter && carousel.lockChainFadeEnd > carousel.lockChainFadeStart + 1.0f;

		for (size_t c = 0; c < rig.chains.size(); ++c)
		{
			const LockChain& chain = rig.chains[c];
			const auto* parentTr = world.IsAlive(chain.parent) ? world.Get<ECS::TransformComponent>(chain.parent) : nullptr;
			if (!parentTr) continue;
			const DirectX::XMMATRIX parentWorld = static_cast<DirectX::XMMATRIX>(parentTr->world);

			const float slide = carousel.ResolveChainSlide(static_cast<int>(c));
			// 施錠: 少し行き過ぎてから噛み合う。解除: 素直に引き戻す。
			const float placed = closing
				? cmp_StageSelectCarousel::EaseBackOut01(slide, 1.15f)
				: cmp_StageSelectCarousel::SmoothStep01(slide);
			// 画面の外から入るだけの距離（鎖の長さ＋余白）。
			const float travel = chain.maxAbsX * 1.7f + 420.0f;
			const float along = chain.entrySign * travel * (1.0f - placed);
			const float whip = closing ? (1.0f - slide) * (1.0f - slide) : 0.0f;
			const float linkAlpha = carousel.lockChainAlpha * presence * Sat01(slide * 5.0f);
			if (linkAlpha <= 0.002f) continue;

			// 施錠しきった後、鎖の上を光が通り過ぎる（入ってきた端から反対の端へ）。
			float glintPos = -10.0f;
			if (carousel.lockGlintPeriod > 0.01f && p >= 0.999f)
			{
				const float phase = std::fmod(time + 0.35f * static_cast<float>(c), carousel.lockGlintPeriod) / carousel.lockGlintPeriod;
				glintPos = -0.3f + phase * 2.4f; // 0..1 の外側も通るので、光は端で途切れずに抜けていく
			}

			for (const LockLink& link : chain.links)
			{
				const auto* tr = world.Get<ECS::TransformComponent>(link.entity);
				const auto* sr = world.Get<ECS::cmp_SpriteRenderer>(link.entity);
				if (!tr || !sr) continue;
				LockDrawItem item{};
				item.tex = ResolveSpriteTexture(*sr, item.rect);
				if (!item.tex) continue;

				// 飛び込む途中は鎖が波打ち、止まると真っ直ぐになる。決定を拒まれた時は細かく震える。
				float perp = std::sin(link.localX * 0.010f + slide * 9.0f) * 46.0f * whip;
				perp += std::sin(time * 70.0f + link.localX * 0.05f) * 5.0f * denied;

				const DirectX::XMMATRIX local = static_cast<DirectX::XMMATRIX>(tr->transform.GetLocalMatrixSM());
				const DirectX::XMMATRIX m = sr->world * local * DirectX::XMMatrixTranslation(along, perp, 0.0f) * parentWorld * screenShake;
				DirectX::XMStoreFloat4x4(&item.world, m);

				const float n = chain.maxAbsX > 0.001f ? link.localX / chain.maxAbsX : 0.0f; // -1..1
				const float fromEntry = 0.5f - 0.5f * n * chain.entrySign; // 入ってきた端=0、反対の端=1
				const float d = (fromEntry - glintPos) * 4.0f;
				const float glint = std::exp(-d * d);
				// 錠前から離れたリンクほど薄くする（飛び込み中の位置で測るので、入ってくる鎖も遠くでは淡い）。
				float fade = 1.0f;
				if (useFade)
				{
					const float dx = item.world._41 - centerX;
					const float dy = item.world._42 - centerY;
					const float d = std::sqrt(dx * dx + dy * dy);
					fade = 1.0f - cmp_StageSelectCarousel::SmoothStep01(
						(d - carousel.lockChainFadeStart) / (carousel.lockChainFadeEnd - carousel.lockChainFadeStart));
				}
				const float alpha = linkAlpha * fade;
				if (alpha <= 0.002f) continue;
				item.fill = MixColor4(chainColor, DirectX::XMFLOAT4{ 1.0f, 1.0f, 1.0f, chainColor.w }, 0.85f * glint);
				item.fill.w *= alpha;
				item.alpha = alpha;
				out.push_back(item);
			}
		}
	}



	// ---- 鎖のリンク（巻き付け用） ----
	// 曲線に沿わせる鎖は、リンク1個ずつを並べないと継ぎ目が切れたり角度がずれたりする。
	// そこで「正面を向いた輪」と「真横を向いた輪」の2枚を作り、交互に少しずつ重ねて並べる（本物の鎖の組み方）。
	// 絵柄は既存の鎖・錠前と合わせて、太い暗い縁取り＋段階的な金属の陰影にする。白っぽい灰色で作り、色は描く時に掛ける。
	struct ChainLinkTextures
	{
		std::unique_ptr<Texture> face;
		std::unique_ptr<Texture> edge;
	};

	constexpr uint32_t kLinkTexW = 160;
	constexpr uint32_t kLinkFaceH = 96;
	constexpr uint32_t kLinkEdgeH = 48;

	void BuildLinkImage(bool face, std::vector<uint8_t>& rgba, uint32_t& outW, uint32_t& outH)
	{
		constexpr int kSS = 4; // 縁をなめらかにするための細分化
		const uint32_t W = kLinkTexW;
		const uint32_t H = face ? kLinkFaceH : kLinkEdgeH;
		// 輪の中心線（角の丸い長方形）と、管の太さ。
		const float a = face ? 30.0f : 59.0f;   // 直線部分の半分の長さ
		const float rc = face ? 29.0f : 0.0f;   // 端の丸みの半径（中心線）
		const float tw = face ? 12.5f : 13.0f;  // 管の半分の太さ
		const float outline = 3.2f;
		const float lx = -0.45f, ly = 0.62f, lz = 0.64f;
		const float ll = std::sqrt(lx * lx + ly * ly + lz * lz);

		rgba.assign(static_cast<size_t>(W) * H * 4, 0);
		for (uint32_t py = 0; py < H; ++py)
		{
			for (uint32_t px = 0; px < W; ++px)
			{
				float sumA = 0.0f, sumC = 0.0f;
				for (int sy = 0; sy < kSS; ++sy)
				{
					for (int sx = 0; sx < kSS; ++sx)
					{
						const float x = (static_cast<float>(px) + (sx + 0.5f) / kSS) - W * 0.5f;
						const float y = -((static_cast<float>(py) + (sy + 0.5f) / kSS) - H * 0.5f);
						const float cx = std::clamp(x, -a, a);
						const float dx = x - cx, dy = y;
						const float dist = std::sqrt(dx * dx + dy * dy) + 1.0e-6f;
						// 管の断面の位置（-1..1）。正面の輪は中心線からの距離、横向きの輪は棒の中心からの距離。
						const float u = face ? (dist - rc) / tw : dist / tw;
						if (std::fabs(u) > 1.0f) continue;
						const float nz = std::sqrt((std::max)(0.0f, 1.0f - u * u));
						const float nx = dx / dist * u;
						const float ny = dy / dist * u;
						const float d = (std::max)(0.0f, (nx * lx + ny * ly + nz * lz) / ll);
						// 段階的な陰影（イラスト調）。
						float tone = d > 0.93f ? 1.0f : d > 0.62f ? 0.86f : d > 0.30f ? 0.66f : 0.46f;
						bool dark = std::fabs(u) * tw > tw - outline;
						// 真横の輪は上下2本の線が重なって見えるので、真ん中に細い筋を入れる。
						if (!face && std::fabs(y) < 1.2f && std::fabs(x) < a - tw * 0.4f) dark = true;
						if (dark) tone = 0.10f;
						sumA += 1.0f;
						sumC += tone;
					}
				}
				const float alpha = sumA / static_cast<float>(kSS * kSS);
				const float c = sumA > 0.0f ? sumC / sumA : 0.0f;
				const size_t o = (static_cast<size_t>(py) * W + px) * 4;
				const uint8_t v = static_cast<uint8_t>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
				rgba[o + 0] = v;
				rgba[o + 1] = v;
				rgba[o + 2] = v;
				rgba[o + 3] = static_cast<uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
			}
		}
		outW = W;
		outH = H;
	}

	ChainLinkTextures& LinkTextures()
	{
		static ChainLinkTextures t;
		return t;
	}
	}

	void EnsureLinkTextures()
	{
		ChainLinkTextures& t = LinkTextures();
		for (int k = 0; k < 2; ++k)
		{
			std::unique_ptr<Texture>& slot = (k == 0) ? t.face : t.edge;
			if (slot) continue;
			std::vector<uint8_t> rgba;
			uint32_t w = 0, h = 0;
			BuildLinkImage(k == 0, rgba, w, h);
			auto tex = std::make_unique<Texture>();
			if (tex->CreateFromRGBA8Mipmapped(rgba.data(), w, h, Texture::ColorSpace::SRGB)) slot = std::move(tex);
		}
	}
	namespace
	{

	// ---- 水晶に巻き付ける鎖 ----
	// 鎖は球面上の「傾いた大円」に沿って並べる。正面を通る大円は画面では直線になってしまうので、
	// 円の面を少し奥へ倒して、鎖が弧を描いて球を回り込むように見せる。
	// 2本を左右対称の傾きで置くと、正面のやや下で交差する。錠前はそこへ吊る。
	struct WrapCircle
	{
		// 球のローカル（x右・y上・z手前、半径1）。P(θ) = sinθ U + cosθ V
		DirectX::XMFLOAT3 u{};
		DirectX::XMFLOAT3 v{};
	};

	// 円の面を奥へ倒す量（rad）。大きいほど弧が強く曲がるが、交差点が下へずれて下寄りに見える。
	// 錠前が水晶のほぼ中央に来るよう、曲がりは控えめにする。
	constexpr float kWrapBackTilt = 0.10f;

	WrapCircle MakeWrapCircle(float tiltRadians)
	{
		// U: 画面上で鎖が伸びる向き。V: 円の正面側の点（奥へ倒して、少し下へずらす）。
		const float c = std::cos(tiltRadians);
		const float sn = std::sin(tiltRadians);
		const float cb = std::cos(kWrapBackTilt);
		const float sb = std::sin(kWrapBackTilt);
		WrapCircle w{};
		w.u = { c, sn, 0.0f };
		// 画面内でUに直交する向き（上向き側）を n0 として、正面の点を -n0 側（下）へ倒す。
		const float n0x = -sn;
		const float n0y = c;
		w.v = { -n0x * sb, -n0y * sb, cb };
		return w;
	}

	DirectX::XMFLOAT3 WrapPoint(const WrapCircle& w, float theta)
	{
		const float s = std::sin(theta);
		const float c = std::cos(theta);
		return { w.u.x * s + w.v.x * c, w.u.y * s + w.v.y * c, w.u.z * s + w.v.z * c };
	}

	DirectX::XMFLOAT3 WrapTangent(const WrapCircle& w, float theta)
	{
		const float s = std::sin(theta);
		const float c = std::cos(theta);
		return { w.u.x * c - w.v.x * s, w.u.y * c - w.v.y * s, w.u.z * c - w.v.z * s };
	}

	// 2本の鎖が正面で交わる点（球のローカル、半径1）。左右対称なので x=0 の点を探す。
	DirectX::XMFLOAT3 WrapCrossPoint(const cmp_StageSelectCarousel& carousel)
	{
		const WrapCircle w = MakeWrapCircle(DirectX::XMConvertToRadians(carousel.lockWrapTiltDegrees));
		// x(θ) = u.x sinθ + v.x cosθ = 0 → tanθ = -v.x / u.x
		const float theta = std::atan2(-w.v.x, w.u.x);
		DirectX::XMFLOAT3 p = WrapPoint(w, theta);
		if (p.z < 0.0f) p = WrapPoint(w, theta + 3.14159265f);
		return p;
	}
	}

	void LockWrapCrossCanvas(const cmp_StageSelectCarousel& carousel, const CrystalCanvasAnchor& anchor, float& x, float& y)
	{
		const DirectX::XMFLOAT3 p = WrapCrossPoint(carousel);
		const float r = anchor.radius * 1.03f;
		x = anchor.x + p.x * r;
		y = anchor.y + p.y * r;
	}
	namespace
	{

	struct WrappedLink
	{
		LockDrawItem item;
		float depth = 0.0f; // 手前ほど大きい。奥から順に描く。
	};

	// 表面に描く範囲の端。これより縁へ寄ると、リンクが輪郭の外へはみ出す。
	constexpr float kWrapFacingMin = 0.24f;

	// 鎖2本に共通の寸法 (球の半径を1とした弧の長さで測る)。
	struct WrapChainLayout
	{
		float sphereR = 0.0f;
		float step = 0.0f;       // 隣のリンクとの間隔
		float linkScale = 0.0f;  // テクスチャ1pxあたりの大きさ
		float thetaEdge = 0.0f;
		float chainLength = 0.0f;
		float headStart = 0.0f;
		float headFinal = 0.0f;
		int linkCount = 0;
	};

	// 鎖1本ぶんの、このフレームの状態。
	struct WrapChainState
	{
		WrapCircle circle{};
		float sgn = 1.0f;
		float slide = 0.0f;
		float moving = 0.0f;   // 動いている間だけ尾を波打たせる
		float head = 0.0f;
		float linkAlpha = 0.0f;
		float glintPos = -10.0f;
		float jitter = 0.0f;
		DirectX::XMFLOAT3 joinPos{};
		float joinDirX = 0.0f;
		float joinDirY = 0.0f;
	};

	// リンク1個の画面上の置き方。
	struct WrapLinkPose
	{
		float px = 0.0f, py = 0.0f, angle = 0.0f, shorten = 1.0f, depth = 0.0f, shade = 1.0f, alphaMul = 1.0f, glintWeight = 1.0f;
	};

	WrapChainLayout MakeWrapChainLayout(const cmp_StageSelectCarousel& carousel, const CrystalCanvasAnchor& anchor)
	{
		WrapChainLayout layout;
		// 締まった瞬間は鎖が球へ食い込むように少しだけ縮める。鎖は球の表面より少し外側に乗せる（太さの分）。
		const float squeeze = 1.0f - 0.03f * carousel.runtimeLockShake;
		layout.sphereR = anchor.radius * 1.04f * squeeze;
		// リンク1個の長さと、隣のリンクとの間隔（輪の穴に次の輪が通る分だけ重ねる）。
		const float linkLength = anchor.radius * carousel.lockWrapSegmentRatio;
		layout.step = linkLength * 0.62f / layout.sphereR;
		layout.linkScale = linkLength / static_cast<float>(kLinkTexW);
		layout.thetaEdge = std::acos(kWrapFacingMin / std::cos(kWrapBackTilt));
		const float hiddenTail = 0.45f;
		layout.chainLength = layout.thetaEdge * 2.0f + hiddenTail;
		// 巻き付き終えた時に最後のリンクがちょうど表面の端に来るよう、端数は切り捨てる（余ると外へ突き出る）。
		layout.linkCount = (std::max)(2, static_cast<int>(std::floor(layout.chainLength / (std::max)(layout.step, 0.02f))) + 1);
		layout.headStart = layout.thetaEdge + 0.05f;
		layout.headFinal = -layout.thetaEdge - hiddenTail;
		return layout;
	}

	// 1本目は右上から、2本目は左上から入ってくる。2本目は大円を逆向きにたどって左右対称にする。
	// 見えない (まだ出ていない) 時は false。
	bool MakeWrapChainState(const cmp_StageSelectCarousel& carousel, const WrapChainLayout& layout, size_t chainIndex, float presence, float denied,
		WrapChainState& chain)
	{
		const float tilt = DirectX::XMConvertToRadians(carousel.lockWrapTiltDegrees);
		const float time = carousel.runtimeLockTime;
		chain.sgn = (chainIndex == 0) ? 1.0f : -1.0f;
		chain.circle = MakeWrapCircle((chainIndex == 0) ? tilt : -tilt);
		chain.slide = carousel.ResolveChainSlide(static_cast<int>(chainIndex));
		// 施錠: 加速して巻き付き、最後に少し行き過ぎてから締まる。解除: 素直にほどける。
		const float placed = carousel.runtimeLockClosing
			? cmp_StageSelectCarousel::EaseBackOut01(cmp_StageSelectCarousel::SmoothStep01(chain.slide), 1.2f)
			: cmp_StageSelectCarousel::SmoothStep01(chain.slide);
		chain.head = layout.headStart + (layout.headFinal - layout.headStart) * placed;
		chain.linkAlpha = carousel.lockChainAlpha * presence * Sat01(chain.slide * 6.0f);
		if (chain.linkAlpha <= 0.002f) return false;
		chain.moving = 1.0f - Sat01(chain.slide);

		chain.glintPos = -10.0f;
		if (carousel.lockGlintPeriod > 0.01f && carousel.runtimeLockProgress >= 0.999f)
		{
			const float phase = std::fmod(time + 0.35f * static_cast<float>(chainIndex), carousel.lockGlintPeriod) / carousel.lockGlintPeriod;
			chain.glintPos = -0.3f + phase * 2.4f;
		}
		// 拒否された時の震え（球の表面に沿って細かく揺する）。
		chain.jitter = std::sin(time * 70.0f + static_cast<float>(chainIndex) * 1.7f) * 0.035f * denied;

		// 表面と尾のつなぎ目（入ってくる側の端）。尾はここから接線の向きへまっすぐ伸びるので角が立たない。
		chain.joinPos = WrapPoint(chain.circle, chain.sgn * layout.thetaEdge);
		const DirectX::XMFLOAT3 joinTan = WrapTangent(chain.circle, chain.sgn * layout.thetaEdge);
		chain.joinDirX = joinTan.x * chain.sgn;
		chain.joinDirY = joinTan.y * chain.sgn;
		const float joinLen = std::sqrt(chain.joinDirX * chain.joinDirX + chain.joinDirY * chain.joinDirY);
		if (joinLen < 1.0e-4f) return false;
		chain.joinDirX /= joinLen;
		chain.joinDirY /= joinLen;
		return true;
	}

	// 球の表面 (大円の上) のリンク。裏へ回った所は見えないので false。
	bool PoseWrapLinkOnSphere(const WrapChainLayout& layout, const WrapChainState& chain, const CrystalCanvasAnchor& anchor, float sPos,
		DirectX::FXMVECTOR lightDir, WrapLinkPose& pose)
	{
		const float theta = chain.sgn * sPos;
		const DirectX::XMFLOAT3 pos = WrapPoint(chain.circle, theta);
		if (pos.z <= kWrapFacingMin) return false;
		// 縁は輪郭の手前で薄くして消す。入ってくる側の縁は、尾とつながっている間は消さない（巻き付き終わったら他と同じく薄くする）。
		const float edgeFade = cmp_StageSelectCarousel::SmoothStep01((pos.z - kWrapFacingMin) / 0.20f);
		pose.alphaMul = (sPos > 0.0f) ? (edgeFade + (1.0f - edgeFade) * chain.moving) : edgeFade;

		const DirectX::XMFLOAT3 tan = WrapTangent(chain.circle, theta);
		const float tx = tan.x * chain.sgn, ty = tan.y * chain.sgn;
		const float tanLen = std::sqrt(tx * tx + ty * ty);
		if (tanLen < 1.0e-4f) return false;
		pose.angle = std::atan2(ty, tx);
		// 縁へ回り込むほど、鎖の進む向きにだけ縮んで見える（太さはそのまま）。
		pose.shorten = (std::max)(tanLen, 0.25f);
		pose.px = anchor.x + pos.x * layout.sphereR;
		pose.py = anchor.y + pos.y * layout.sphereR;
		pose.depth = pos.z;
		const float diffuse = (std::max)(0.0f, DirectX::XMVectorGetX(DirectX::XMVector3Dot(DirectX::XMVectorSet(pos.x, pos.y, pos.z, 0.0f), lightDir)));
		// 暗いガラスの上で沈まないよう、陰は控えめにして明るめに保つ。
		pose.shade = 0.80f + 0.32f * diffuse;
		pose.glintWeight = pos.z;
		return true;
	}

	// まだ巻き付いていない部分。縁から接線の向きへまっすぐ伸び、遠い所ほど薄い（画面の外から来る）。
	void PoseWrapLinkInTail(const WrapChainLayout& layout, const WrapChainState& chain, const CrystalCanvasAnchor& anchor, float sPos, float time,
		WrapLinkPose& pose)
	{
		const float d = (sPos - layout.thetaEdge) * layout.sphereR;
		const float phase = d / anchor.radius * 3.2f - time * 16.0f;
		const float waveAmount = chain.moving * Sat01(d / (anchor.radius * 0.6f));
		const float wave = std::sin(phase) * anchor.radius * 0.10f * waveAmount;
		const float waveSlope = std::cos(phase) * 0.32f * waveAmount;
		pose.px = anchor.x + chain.joinPos.x * layout.sphereR + chain.joinDirX * d - chain.joinDirY * wave;
		pose.py = anchor.y + chain.joinPos.y * layout.sphereR + chain.joinDirY * d + chain.joinDirX * wave;
		pose.angle = std::atan2(chain.joinDirY, chain.joinDirX) + waveSlope;
		pose.depth = 1.5f;
		pose.shade = 1.0f;
		pose.alphaMul = 1.0f - cmp_StageSelectCarousel::SmoothStep01((d - anchor.radius * 1.6f) / (anchor.radius * 1.2f));
		// 締まる間際の行き過ぎで外側へ戻った分は見せない。巻き付き終えたら外側には何も残さない。
		pose.alphaMul *= 1.0f - cmp_StageSelectCarousel::SmoothStep01((chain.slide - 0.85f) / 0.15f);
		pose.glintWeight = 0.0f;
	}

	// 鎖の巻き付き。鎖1本を「長さの決まった列」として扱い、その列を球の表面へ送り込む。
	//   s : 列の上の位置（球の半径を1とした弧の長さ）。s が大きいほど入ってくる側。
	//   s <= θc        … 球の表面（大円の上）。θc より奥は輪郭の外へはみ出すので描かない。
	//   s >  θc        … 球へ引っかかる手前の「まだ巻き付いていない部分」。
	//                    球の縁から接線の向きへまっすぐ伸び、画面の外から飛んで来るように見せる。
	// 施錠では列が入ってくる側から送り込まれ、表面を回り込んで反対側の裏へ抜ける。
	// 解除は同じ動きの逆再生で、鎖がほどけて外へ抜けていく。
	void BuildWrappedChainItems(ECS::World& world, const cmp_StageSelectCarousel& carousel, const LockRig& rig, const CrystalCanvasAnchor& anchor,
		const DirectX::XMMATRIX& screenShake, float presence, float denied, std::vector<LockDrawItem>& out)
	{
		(void)world;
		ChainLinkTextures& linkTex = LinkTextures();
		if (!linkTex.face || !linkTex.edge) return;

		const float time = carousel.runtimeLockTime;
		const DirectX::XMFLOAT4 chainColor = ToLinear4(carousel.lockChainColor);
		const WrapChainLayout layout = MakeWrapChainLayout(carousel, anchor);
		// 光は左上から当たる。球の面の向きで明暗を付けて、球に沿って光が回るようにする。
		const DirectX::XMVECTOR lightDir = DirectX::XMVector3Normalize(DirectX::XMVectorSet(-0.45f, 0.55f, 0.70f, 0.0f));

		std::vector<WrappedLink> links;
		const size_t chainCount = (std::min)((std::max)(rig.chains.size(), static_cast<size_t>(2)), static_cast<size_t>(2));
		for (size_t c = 0; c < chainCount; ++c)
		{
			WrapChainState chain;
			if (!MakeWrapChainState(carousel, layout, c, presence, denied, chain)) continue;

			for (int i = 0; i < layout.linkCount; ++i)
			{
				// 正面の輪と横向きの輪を交互に並べる。番号で決めるので、動いても入れ替わらない。
				const bool faceLink = (i % 2) == 0;
				const float sPos = chain.head + static_cast<float>(i) * layout.step + chain.jitter;
				WrapLinkPose pose;
				if (sPos <= layout.thetaEdge)
				{
					if (!PoseWrapLinkOnSphere(layout, chain, anchor, sPos, lightDir, pose)) continue;
				}
				else
				{
					PoseWrapLinkInTail(layout, chain, anchor, sPos, time, pose);
				}
				const float alpha = chain.linkAlpha * pose.alphaMul;
				if (alpha <= 0.002f) continue;

				LockDrawItem item{};
				item.tex = faceLink ? linkTex.face.get() : linkTex.edge.get();
				item.rect = { 0.0f, 0.0f, static_cast<float>(kLinkTexW), static_cast<float>(faceLink ? kLinkFaceH : kLinkEdgeH) };
				const DirectX::XMMATRIX m =
					DirectX::XMMatrixScaling(layout.linkScale * pose.shorten, layout.linkScale, 1.0f) *
					DirectX::XMMatrixRotationZ(pose.angle) *
					DirectX::XMMatrixTranslation(pose.px, pose.py, 0.0f) *
					screenShake;
				DirectX::XMStoreFloat4x4(&item.world, m);

				const float n = (sPos - layout.headFinal) / (std::max)(layout.chainLength, 0.01f); // 0..1（巻き付いた後の並び）
				const float gd = (n - chain.glintPos) * 4.0f;
				const float glint = std::exp(-gd * gd) * pose.glintWeight;
				DirectX::XMFLOAT4 fill{ chainColor.x * pose.shade, chainColor.y * pose.shade, chainColor.z * pose.shade, chainColor.w };
				fill = MixColor4(fill, DirectX::XMFLOAT4{ 1.0f, 1.0f, 1.0f, chainColor.w }, 0.75f * glint);
				fill.w *= alpha;
				item.fill = fill;
				item.alpha = alpha;
				// 奥から順に描く。同じ所では横向きの輪を先に描き、正面の輪の穴から覗くようにする。
				// 2本目の鎖は交差点で1本目の上を通す。
				links.push_back({ item, pose.depth + static_cast<float>(c) * 0.02f + (faceLink ? 0.005f : 0.0f) });
			}
		}

		std::sort(links.begin(), links.end(), [](const WrappedLink& a, const WrappedLink& b) { return a.depth < b.depth; });
		out.reserve(out.size() + links.size());
		for (const WrappedLink& l : links) out.push_back(l.item);
	}

	struct PadlockDraw
	{
		LockDrawItem item{};
		float centerX = 0.0f, centerY = 0.0f, halfWidth = 0.0f;
		bool valid = false;
	};

	// 錠前: 落下 → 着地の反動 → 吊られた揺れ。解除では弾けて消える。
	PadlockDraw BuildPadlock(ECS::World& world, const cmp_StageSelectCarousel& carousel, const LockRig& rig,
		const DirectX::XMMATRIX& screenShake, float presence, float denied, const CrystalCanvasAnchor* anchor = nullptr)
	{
		PadlockDraw out{};
		const auto* padTr = rig.padlock.IsValid() ? world.Get<ECS::TransformComponent>(rig.padlock) : nullptr;
		const auto* padSr = rig.padlock.IsValid() ? world.Get<ECS::cmp_SpriteRenderer>(rig.padlock) : nullptr;
		const auto* parentTr = (padTr && padTr->hasParent && world.IsAlive(padTr->parent))
			? world.Get<ECS::TransformComponent>(padTr->parent) : nullptr;
		const bool wrapped = anchor && anchor->valid;
		if (!padTr || !padSr || (!parentTr && !wrapped)) return out;

		LockDrawItem& item = out.item;
		item.tex = ResolveSpriteTexture(*padSr, item.rect);
		const float drop = carousel.ResolvePadlockDrop();
		if (!item.tex || drop <= 0.001f) return out;

		const float time = carousel.runtimeLockTime;
		float offX = 0.0f, offY = 0.0f, scale = 1.0f, rot = 0.0f, alpha = 1.0f;
		// ResolvePadlockDrop() の中で着地する位置（cmp_StageSelectCarousel::kPadlockLandAt と同じ点）。
		constexpr float kLand = 0.62f;
		if (carousel.runtimeLockClosing)
		{
			if (drop < kLand)
			{
				// 上から加速しながら落ちてくる。少し傾いて大きめ → 着地で正位置。
				const float u = drop / kLand;
				offY = 230.0f * (1.0f - u * u);
				scale = 1.30f - 0.30f * u;
				rot = -0.35f * (1.0f - u);
			}
			else
			{
				// 着地の反動: 小さく跳ねて、揺れが収まる。
				const float u = (drop - kLand) / (1.0f - kLand);
				const float decay = 1.0f - u;
				offY = std::sin(u * 3.14159f) * 18.0f * decay;
				scale = 1.0f + 0.10f * std::sin(u * 3.14159f * 2.5f) * decay;
				// 鎖に掛かっている時は、着地の勢いで振り子のように左右へ振れてから収まる。
				rot = (wrapped ? 0.28f * decay : 0.10f) * std::sin(u * 3.14159f * 3.0f) * decay;
			}
			alpha = Sat01(drop * 6.0f);
		}
		else
		{
			// 解除: 錠前が弾けて膨らみながら消える。
			const float gone = 1.0f - drop;
			scale = 1.0f + 0.55f * EaseOutCubic01(gone);
			offY = 50.0f * EaseOutCubic01(gone);
			rot = 0.45f * gone;
			alpha = drop * drop;
		}

		// 施錠中は吊られているようにゆっくり揺れる。決定を拒まれると激しく揺さぶられる。
		if (carousel.runtimeLockProgress >= 0.999f) rot += std::sin(time * 1.9f) * 0.045f;
		offX += std::sin(time * 55.0f) * 16.0f * denied;
		rot += std::sin(time * 41.0f) * 0.20f * denied;

		// 回転の中心。鎖に掛ける時は、鎖が乗っているつるの内側の上端（＝吊られている点）にする。
		// 素材のつるの穴は上から18〜42%の所にあり、鎖の太さの分だけ内側の上端より下を鎖の中心が通る。
		const float pivotY = item.rect.y + item.rect.w * (wrapped ? 0.27f : 0.42f);
		const DirectX::XMMATRIX texAnim =
			DirectX::XMMatrixTranslation(0.0f, -pivotY, 0.0f) *
			DirectX::XMMatrixScaling(scale, scale, 1.0f) *
			DirectX::XMMatrixRotationZ(rot) *
			DirectX::XMMatrixTranslation(0.0f, pivotY, 0.0f);
		DirectX::XMMATRIX m;
		if (wrapped)
		{
			// 2本の鎖の交差点がつるの穴を通るように吊る（吊られている点＝交差点）。
			// 大きさは水晶の画面上の半径に合わせる。
			float crossX = 0.0f, crossY = 0.0f;
			LockWrapCrossCanvas(carousel, *anchor, crossX, crossY);
			const float k = (anchor->radius * carousel.lockWrapPadlockRatio) / (std::max)(item.rect.w, 1.0f);
			// 落下や反動の量は、シーン配置の大きさ（約250px）を基準に水晶の大きさへ合わせる。
			const float motion = anchor->radius / 250.0f;
			m = texAnim * DirectX::XMMatrixScaling(k, k, 1.0f) *
				DirectX::XMMatrixTranslation(crossX + offX * motion, crossY - pivotY * k + offY * motion, 0.0f) *
				screenShake;
		}
		else
		{
			const DirectX::XMMATRIX local = static_cast<DirectX::XMMATRIX>(padTr->transform.GetLocalMatrixSM());
			m = texAnim * padSr->world * local *
				DirectX::XMMatrixTranslation(offX, offY, 0.0f) *
				static_cast<DirectX::XMMATRIX>(parentTr->world) * screenShake;
		}
		DirectX::XMStoreFloat4x4(&item.world, m);

		DirectX::XMFLOAT3 center{};
		DirectX::XMStoreFloat3(&center, DirectX::XMVector3TransformCoord(
			DirectX::XMVectorSet(item.rect.x, item.rect.y, 0.0f, 1.0f), m));
		DirectX::XMFLOAT3 edge{};
		DirectX::XMStoreFloat3(&edge, DirectX::XMVector3TransformCoord(
			DirectX::XMVectorSet(item.rect.x + item.rect.z * 0.5f, item.rect.y, 0.0f, 1.0f), m));
		out.centerX = center.x;
		out.centerY = center.y;
		out.halfWidth = std::sqrt((edge.x - center.x) * (edge.x - center.x) + (edge.y - center.y) * (edge.y - center.y));

		item.alpha = alpha * carousel.lockPadlockAlpha * presence;
		const float flash = carousel.runtimeLockFlash;
		DirectX::XMFLOAT4 fill = ToLinear4(carousel.lockPadlockColor);
		// 決定を拒まれた時は赤く点滅。着地の瞬間は白く光る。
		fill = MixColor4(fill, ToLinear4(carousel.lockDeniedColor), denied * (0.55f + 0.45f * std::sin(time * 34.0f)));
		fill = MixColor4(fill, DirectX::XMFLOAT4{ 1.0f, 1.0f, 0.95f, fill.w }, flash * 0.75f);
		fill.w *= item.alpha;
		item.fill = fill;
		out.valid = item.alpha > 0.002f;
		return out;
	}
	}

	void DrawLockFx(ECS::World& world, const cmp_StageSelectCarousel& carousel)
	{
		LockFxShared& shared = LockSharedFor(world);
		SpriteShader& sprite = ShaderManager::Instance().Sprite2D();

		const float presence = Sat01(carousel.runtimeLockPresence);
		const float time = carousel.runtimeLockTime;
		const LockRig rig = (carousel.runtimeLockProgress > 0.001f && presence > 0.001f) ? BuildLockRig(world, carousel) : LockRig{};

		if (rig.valid)
		{
			// ---- 全体の揺れ（着地・決定拒否） ----
			const float shake = carousel.runtimeLockShake * carousel.runtimeLockShake;
			const float denied = Sat01(carousel.runtimeLockDenied / 0.5f);
			const float shakeX = std::sin(time * 91.0f) * 9.0f * shake + std::sin(time * 63.0f) * 7.0f * denied;
			const float shakeY = std::cos(time * 77.0f) * 7.0f * shake;
			const DirectX::XMMATRIX screenShake = DirectX::XMMatrixTranslation(shakeX, shakeY, 0.0f);

			const DirectX::XMFLOAT4 outline = ToLinear4(carousel.lockOutlineColor);
			const DirectX::XMFLOAT4 glowColor = ToLinear4(carousel.lockGlowColor);
			const float outlinePx = carousel.lockOutlinePixels;
			const float shadowX = carousel.lockShadowOffsetX;
			const float shadowY = carousel.lockShadowOffsetY;
			const DirectX::XMFLOAT4 shadowBase{ 0.0f, 0.0f, 0.0f, carousel.lockShadowAlpha };
			const float flash = carousel.runtimeLockFlash;

			const CrystalCanvasAnchor anchor = ResolveSelectedCrystalAnchor(world, carousel);
			std::vector<LockDrawItem> chainItems;
			if (anchor.valid) BuildWrappedChainItems(world, carousel, rig, anchor, screenShake, presence, denied, chainItems);
			else BuildChainItems(world, carousel, rig, screenShake, presence, denied, chainItems);
			const PadlockDraw pad = BuildPadlock(world, carousel, rig, screenShake, presence, denied, &anchor);

			// 1) 錠前の後ろの光。鎖より奥に置き、鎖の輪郭は濁らせない。
			if (pad.valid)
			{
				const float pulse = 0.5f + 0.5f * std::sin(time * 2.4f);
				// 水晶に巻き付けている時は、大きな光を敷くとガラスの上で濁ったシミに見えるので小さく控えめにする。
				const float glowScale = anchor.valid ? 3.0f : 5.2f;
				const float glowAlpha = anchor.valid ? 0.45f : 1.0f;
				const float size = pad.halfWidth * glowScale;
				DrawFxQuad(sprite, LTexGlow, pad.centerX, pad.centerY, size, size, 0.0f,
					WithAlpha(glowColor, pad.item.alpha * glowAlpha * (0.28f + 0.12f * pulse + 0.55f * flash)));
			}

			// 2) 落ち影を先に全部敷く（鎖どうしが重なっても影が上に乗らないように）。
			for (const LockDrawItem& it : chainItems) DrawItemAt(sprite, it, shadowX, shadowY, WithAlpha(shadowBase, it.alpha));
			if (pad.valid) DrawItemAt(sprite, pad.item, shadowX, shadowY, WithAlpha(shadowBase, pad.item.alpha));

			// 3) 鎖は1リンクずつ「縁取り→本体」。後から来た鎖が前の鎖の上を通って見える。
			// 巻き付けのリンクは絵に縁取りが入っているので、足す縁取りはごく細くする。
			const float chainOutlinePx = anchor.valid ? outlinePx * 0.35f : outlinePx;
			for (const LockDrawItem& it : chainItems) DrawItemOutlined(sprite, it, WithAlpha(outline, it.alpha), chainOutlinePx);

			// 4) 鎖が噛み合った瞬間の閃光（交差点）。錠前が落ちてくる前の一瞬だけ。
			float rootX = 0.0f, rootY = 0.0f;
			bool hasRoot = EntityCanvasPosition(world, rig.root, rootX, rootY);
			if (anchor.valid) { LockWrapCrossCanvas(carousel, anchor, rootX, rootY); hasRoot = true; }
			if (flash > 0.01f && carousel.ResolvePadlockDrop() < 0.2f && hasRoot)
			{
				const float size = 120.0f + 360.0f * flash;
				DrawFxQuad(sprite, LTexGlow, rootX + shakeX, rootY + shakeY, size, size, 0.0f,
					DirectX::XMFLOAT4{ 1.0f, 0.97f, 0.88f, 0.75f * flash * presence });
			}

			// 4.5) 鎖に吊った錠前が水晶の表面へ落とす柔らかい影。これが無いと錠前だけ浮いて見える。
			if (anchor.valid && pad.valid)
			{
				const float r = anchor.radius;
				DrawFxQuad(sprite, LTexGlow, pad.centerX + r * 0.06f, pad.centerY - r * 0.09f,
					pad.halfWidth * 2.7f, pad.halfWidth * 2.4f, 0.0f,
					DirectX::XMFLOAT4{ 0.0f, 0.0f, 0.02f, 0.55f * pad.item.alpha });
			}

			// 5) 錠前と、着地で広がる輪。
			if (pad.valid)
			{
				DrawItemOutlined(sprite, pad.item, WithAlpha(outline, pad.item.alpha), outlinePx + 1.0f);
				if (flash > 0.01f && carousel.ResolvePadlockDrop() >= 0.6f)
				{
					const float size = pad.halfWidth * (1.2f + 4.0f * EaseOutCubic01(1.0f - flash));
					DrawFxQuad(sprite, LTexRing, pad.centerX, pad.centerY, size, size, 0.0f,
						WithAlpha(glowColor, 0.85f * flash * presence));
				}
			}
		}

		// ---- 火花 ----
		for (const LockSpark& s : shared.sparks)
		{
			const float life = Sat01(s.life / (std::max)(s.maxLife, 0.01f));
			const float size = s.size * (0.4f + 0.6f * life);
			DrawFxQuad(sprite, LTexSparkle, s.x, s.y, size, size, s.spin * (1.0f - life),
				MixColor4(DirectX::XMFLOAT4{ 1.0f, 0.62f, 0.20f, 0.0f }, DirectX::XMFLOAT4{ 1.0f, 0.96f, 0.80f, 1.0f }, life));
		}
	}
}
