#include "Pch.h"
#include "Scr/Game/Presentation/sys_GimmickFx.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "Framework/Platform/Win32PathUtils.h"

#include "Scr/Game/Stage/GoalCelebrationFx.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_ChainUnlockZone.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Presentation/MoverMotiveFxShared.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include <imgui.h>
#include <imgui_stdlib.h>
#include "Scr/Game/Gimmick/cmp_SolarCell.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Common/Particle/ScreenParticleSystem.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Scene/SceneManager.h"

#include <bitset>

namespace
{
	using DirectX::XMFLOAT3;
	using DirectX::XMFLOAT4;

	// 粒の上限。超えたら古い粒から消す。
	constexpr size_t kMaxParticles = 2000; // 演出を重ねたぶん増やす
	// GPU パーティクルのプールの大きさ。GPUでは粒が多くても軽いので、CPU版より多く持てる。
	constexpr uint32_t kMaxGpuParticles = 8192;
	// カメラからこれより遠いギミックは、続けて出す粒（漂う光など）を出さない。
	constexpr float kAmbientMaxDistance = 60.0f;
	// 2Dの単位。粒の大きさ・動く量は「1 = 1080p の画面で 100px」で書く。
	constexpr float kPixelsPerUnit = 100.0f;
	// この距離にあるギミックの粒が、ちょうど書いた大きさになる。近いと少し大きく、遠いと小さく。
	constexpr float kReferenceDepth = 12.0f;
	// 地面に広がる輪は、縦をつぶした楕円で描く。
	constexpr float kFlatSquash = 0.38f;

	// 使う画像。木の時計と同じ2Dの絵柄（白い面 + 暗い縁取り + 上側のハイライト）。
	// 面は白なので色は描く時に掛ける。縁取りは暗いまま残るので、明るい空や地面の上でも形が読める。
	enum Tex : int
	{
		TexSparkle = 0, // 4本の光のきらめき
		TexGlint,       // 小さなきらめき
		TexDot,         // 粒
		TexRing,        // 輪
		TexSmoke,       // 煙のかたまり（まるい雲）
		TexGlow,        // ふちのぼけた光（下地にだけ薄く使う）
		TexTwirl,       // 渦
		TexLeaf,        // 葉
		TexImpact,      // 弾けた瞬間の放射状の線
		TexRays,        // 後光（回転する太い光の筋）
		TexStreak,      // 流れ星の筋（速度の向きへ伸ばす）
		// ---- ギミックごとの絵柄（同じ形を使い回さず、何が起きたかが形でわかるように） ----
		TexKeyIcon,     // 鍵: 小さな鍵
		TexKeyhole,     // 鍵: 鍵穴の紋章
		TexGem,         // 鍵: 宝石のきらめき
		TexChainLink,   // 鎖: 鎖の輪
		TexChainBroken, // 鎖: 切れた鎖の輪
		TexMetalShard,  // 鎖: 金属の破片
		TexSpark,       // 鎖: 火花（速度の向きへ伸ばす）
		TexMagicCircle, // 解放ゾーン: 魔法陣
		TexRune0,       // 解放ゾーン: ルーン文字 x3
		TexRune1,
		TexRune2,
		TexSun,         // 日向装置: 太陽の紋章
		TexFlareHex,    // 日向装置: レンズの光の六角形
		TexMoon,        // 日向装置（日陰）: 三日月
		TexSprout,      // 木: 双葉
		TexPetal,       // 木: 花びら
		TexSeed,        // 木: 綿毛
		TexDryLeaf,     // 木: 枯れ葉
		TexStar,        // ゴール: 星
		TexConfetti,    // ゴール: 紙吹雪
		TexStreamer,    // ゴール: 紙テープ
		TexCount,
	};

	// 絵柄は Vfx2（光は「芯 + やわらかな光の暈」、物は縁取りなしの陰影）。生成: Docs/ModelScripts/gen_gimmick_vfx2_textures.py
	const char* kTexturePaths[TexCount] = {
		"Asset/Texture/MyGame/Effect/Vfx2/Sparkle.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Glint.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Dot.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Ring.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Smoke.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Glow.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Twirl.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Leaf.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Impact.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Rays.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Streak.png",
		"Asset/Texture/MyGame/Effect/Vfx2/KeyIcon.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Keyhole.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Gem.png",
		"Asset/Texture/MyGame/Effect/Vfx2/ChainLink.png",
		"Asset/Texture/MyGame/Effect/Vfx2/ChainBroken.png",
		"Asset/Texture/MyGame/Effect/Vfx2/MetalShard.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Spark.png",
		"Asset/Texture/MyGame/Effect/Vfx2/MagicCircle.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Rune0.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Rune1.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Rune2.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Sun.png",
		"Asset/Texture/MyGame/Effect/Vfx2/FlareHex.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Moon.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Sprout.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Petal.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Seed.png",
		"Asset/Texture/MyGame/Effect/Vfx2/DryLeaf.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Star.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Confetti.png",
		"Asset/Texture/MyGame/Effect/Vfx2/Streamer.png",
	};

	// 以前の絵柄（白い面 + 暗い縁取り）。歯車の演出はこちらのまま残す。最初の 11 種だけ対応する。
	constexpr int kLegacyTexCount = TexStreak + 1;
	const char* kLegacyTexturePaths[kLegacyTexCount] = {
		"Asset/Texture/MyGame/Effect/Fx2D_Sparkle.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Glint.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Dot.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Ring.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Puff.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Glow.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Swirl.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Leaf.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Impact.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Rays.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Streak.png",
	};

	// 光の絵柄は加算で描く（下の絵を塗りつぶさず光だけを足す）。物（煙・葉・鎖・紙吹雪）は通常のアルファで描く。
	bool IsSolidTexture(int tex)
	{
		switch (tex)
		{
		case TexSmoke: case TexLeaf: case TexSprout: case TexPetal: case TexDryLeaf:
		case TexConfetti: case TexStreamer: case TexChainLink: case TexChainBroken: case TexMetalShard:
			return true;
		default:
			return false;
		}
	}

	// ---- 演出ごとの色（sys_GameFeel と揃えてある） ----
	const XMFLOAT3 kGold{ 1.00f, 0.80f, 0.40f };
	const XMFLOAT3 kWarm{ 1.00f, 0.72f, 0.32f };
	const XMFLOAT3 kShadeBlue{ 0.55f, 0.66f, 0.85f };
	const XMFLOAT3 kLeafGreen{ 0.45f, 0.92f, 0.38f };
	const XMFLOAT3 kSparkGreen{ 0.70f, 1.00f, 0.62f };
	const XMFLOAT3 kLeafBrown{ 0.72f, 0.46f, 0.20f };
	const XMFLOAT3 kDust{ 0.62f, 0.56f, 0.48f };
	const XMFLOAT3 kSparkOrange{ 1.00f, 0.55f, 0.18f }; // 鎖の火花
	const XMFLOAT3 kMetal{ 0.80f, 0.82f, 0.88f };       // 鎖の破片
	const XMFLOAT3 kPetalPink{ 1.00f, 0.70f, 0.84f };   // 育ち切った木の花びら
	const XMFLOAT3 kMoonWhite{ 0.82f, 0.88f, 1.00f };   // 日陰の装置の月

	// 木の色の組。同じ「緑」でも、若葉・深緑・黄緑・新芽の黄が混ざると植物らしく見える。
	const XMFLOAT3 kLeafPalette[] = {
		XMFLOAT3(0.45f, 0.92f, 0.38f), // 若葉
		XMFLOAT3(0.26f, 0.72f, 0.34f), // 深緑
		XMFLOAT3(0.72f, 0.94f, 0.30f), // 黄緑
		XMFLOAT3(0.95f, 0.86f, 0.36f), // 新芽の黄（少なめ）
	};
	const float kLeafWeights[] = { 0.40f, 0.25f, 0.25f, 0.10f };
	// 満開の花びら。桃を主に、白・藤・薄紅。
	const XMFLOAT3 kPetalPalette[] = {
		XMFLOAT3(1.00f, 0.70f, 0.84f),
		XMFLOAT3(1.00f, 0.93f, 0.96f),
		XMFLOAT3(0.86f, 0.66f, 1.00f),
		XMFLOAT3(1.00f, 0.56f, 0.66f),
	};
	const float kPetalWeights[] = { 0.40f, 0.25f, 0.20f, 0.15f };
	// 枯れ葉。茶だけでなく、錆色・黄土・くすんだ焦げ茶。
	const XMFLOAT3 kDryPalette[] = {
		XMFLOAT3(0.72f, 0.46f, 0.20f),
		XMFLOAT3(0.80f, 0.34f, 0.16f),
		XMFLOAT3(0.86f, 0.64f, 0.24f),
		XMFLOAT3(0.50f, 0.36f, 0.24f),
	};
	const float kDryWeights[] = { 0.35f, 0.25f, 0.25f, 0.15f };
	// 育つ時の光。若葉色を主に、金の木漏れ日と、水辺のような青緑を混ぜる。
	const XMFLOAT3 kSunDapple{ 1.00f, 0.88f, 0.48f };
	const XMFLOAT3 kAqua{ 0.50f, 1.00f, 0.86f };

	// ---- 3Dの光（ワールドに置く、奥行きのある光） ----
	// 2Dの粒（画面の手前に描く絵柄）と組み合わせて使う。こちらは Unlit パスで深度テストして描くので、
	// 壁の向こうでは隠れ、地面の輪は正しい遠近で寝る。形は毎フレーム CPU で板ポリゴンを組む。
	enum Tex3D : int
	{
		Tex3DBeam = 0, // 断面がやわらかく光る帯（V方向の中央が明るい）。輪・柱・螺旋・弧に使う
		Tex3DGlow,     // ふちのぼけた丸い光。ワールドに置く光の玉（ビルボード）に使う
		Tex3DCount,
	};

	const char* kTexture3DPaths[Tex3DCount] = {
		"Asset/Texture/MyGame/Effect/DeviceLinkBeam.png",
		"Asset/Texture/MyGame/Effect/Fx2D_Glow.png",
	};

	enum class Kind3D : int
	{
		Ring,      // 輪（axis が法線。地面なら上向き、傾ければジャイロのような輪）
		Disc,      // 寝た円盤の光（中心が明るく外へ薄れる）
		Cylinder,  // 光の幕・光の柱（下が明るく上へ消える）
		Helix,     // 螺旋に巻き上がる光の帯
		Arc,       // center から target への山なりの光の帯
		RimArc,    // 歯車の外周をなぞる光跡（先が明るく尾が消える）
		Ribbon,    // 任意の点列をなぞる帯（鍵の光跡）
		Billboard, // カメラを向く光の玉
	};

	struct Shape3D
	{
		Kind3D kind = Kind3D::Ring;
		XMFLOAT3 center{};
		XMFLOAT3 axis{ 0.0f, 1.0f, 0.0f };
		XMFLOAT3 move{};           // 寿命の間に center がこれだけ動く（ease-out）
		XMFLOAT3 target{};         // Arc の終点
		float radius0 = 1.0f, radius1 = 1.0f;
		float width0 = 0.1f, width1 = 0.1f;
		float height0 = 1.0f, height1 = 1.0f;
		float turns = 1.5f;        // Helix の巻き数
		int strands = 2;           // Helix の本数
		float spin = 0.0f;         // Helix の回転（rad/秒）
		float phase = 0.0f;        // Helix の開始角 / RimArc の先端の角度
		float sweep = 1.0f;        // RimArc の長さ（rad。符号は尾の向き）
		float arch = 1.0f;         // Arc の山の高さ
		float bands = 0.0f;        // Cylinder / Helix の光の縞の数
		float scroll = 0.0f;       // 縞の流れる速さ（/秒。符号が向き）
		XMFLOAT3 color{ 1.0f, 1.0f, 1.0f };
		float alpha = 1.0f;
		float boost = 1.6f;        // HDR の明るさ（Bloom に拾わせる）
		float age = 0.0f;
		float life = 1.0f;
		float delay = 0.0f;
		float fadeIn = 0.08f;
		bool oneFrame = false;     // このフレームだけ描く（状態が続いている間の光）
		bool reveal = false;       // 帯を始点から終点へ描き進め、追いかけて消す
		float hueJitter = 0.0f;    // この形だけの色相のずれ（度）。同じ演出の輪が全部同じ色にならないように
		float driftScale = 1.0f;   // 隣の色相へ流れる量の倍率（帯の先・柱の上・寿命の終わりほど流れる）
		std::vector<XMFLOAT3> points; // Ribbon の点列
		std::vector<float> pointAlpha;
	};

	// 1フレームに組む頂点の上限。超えた形は描かない。
	constexpr size_t kMaxShapes3D = 480;
	constexpr size_t kMaxVertices3D = 24576;
	constexpr size_t kMaxIndices3D = 98304;

	// 粒。アンカー（ワールド位置）に貼り付き、画面の上を2Dで動く。
	// offset / velocity / size は2Dの単位（1 = 1080p で 100px、kReferenceDepth の距離での大きさ）。
	// 中身は共通部品の ScreenParticle（Scr/Common/Particle）。classic は歯車の火花（以前の絵柄）の印。
	// 動かす・描くのは CPU版（CpuScreenParticleSystem）か GPU版（GpuScreenParticleSystem）で、設定で切り替える。
	using Particle = ScreenParticle;

	struct Settings
	{
		bool enabled = true;
		float intensity = 1.0f;   // 粒の数の倍率
		float sizeScale = 1.0f;
		bool keyFx = true;
		bool chainFx = true;
		bool unlockZoneFx = true;
		bool solarFx = true;
		bool moverFx = true;
		bool treeFx = true;
		bool fx3D = true;         // 3Dの光（輪・柱・螺旋・光跡）
		float intensity3D = 1.0f; // 3Dの光の濃さ
		bool gpuParticles = true; // 粒を GPU パーティクル（Compute Shader）で動かす。OFF なら CPU パーティクル
		// 色の揺らぎ。1粒ずつ色相・彩度・明るさを少しずらし、光の粒は寿命の間に隣の色相へ移ろわせる。
		// 0 で以前の単色のまま。
		float colorVariety = 1.0f;
	};

	Settings& GetSettings()
	{
		static Settings settings;
		return settings;
	}

	float Saturate(float v)
	{
		return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
	}

	XMFLOAT4 WithAlpha(const XMFLOAT3& c, float a, float boost = 1.0f)
	{
		return XMFLOAT4(c.x * boost, c.y * boost, c.z * boost, a);
	}

	XMFLOAT3 Add(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x + b.x, a.y + b.y, a.z + b.z); }
	XMFLOAT3 Scale(const XMFLOAT3& a, float s) { return XMFLOAT3(a.x * s, a.y * s, a.z * s); }
	XMFLOAT3 Lerp3(const XMFLOAT3& a, const XMFLOAT3& b, float t)
	{
		return XMFLOAT3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
	}

	// ---- 色相の操作 ----
	// 1色をそのまま薄くして消すだけだと、どの演出も「色の付いた板」に見える。
	// 実際の炎や光は、芯が白っぽく、冷えるにつれて隣の色相へ流れていく（金 → 珊瑚、若葉 → 青緑）。
	// HDR（1 を超える値）のまま扱えるよう、明るさ v は上限を設けない。
	struct Hsv { float h = 0.0f, s = 0.0f, v = 0.0f; }; // h は 0..1

	Hsv ToHsv(const XMFLOAT3& c)
	{
		const float mx = (std::max)({ c.x, c.y, c.z });
		const float mn = (std::min)({ c.x, c.y, c.z });
		Hsv o{};
		o.v = mx;
		if (!(mx > 1.0e-5f)) return o;
		const float d = mx - mn;
		o.s = d / mx;
		if (d < 1.0e-5f) return o;
		float h;
		if (mx == c.x) h = (c.y - c.z) / d;
		else if (mx == c.y) h = 2.0f + (c.z - c.x) / d;
		else h = 4.0f + (c.x - c.y) / d;
		h /= 6.0f;
		o.h = h - std::floor(h);
		return o;
	}

	XMFLOAT3 FromHsv(const Hsv& in)
	{
		const float h = (in.h - std::floor(in.h)) * 6.0f;
		const float s = std::clamp(in.s, 0.0f, 1.0f);
		const float v = (std::max)(in.v, 0.0f);
		const int i = static_cast<int>(h) % 6;
		const float f = h - std::floor(h);
		const float p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
		switch (i)
		{
		case 0: return XMFLOAT3(v, t, p);
		case 1: return XMFLOAT3(q, v, p);
		case 2: return XMFLOAT3(p, v, t);
		case 3: return XMFLOAT3(p, q, v);
		case 4: return XMFLOAT3(t, p, v);
		default: return XMFLOAT3(v, p, q);
		}
	}

	XMFLOAT3 ShiftHue(const XMFLOAT3& c, float degrees, float satMul = 1.0f, float valMul = 1.0f)
	{
		Hsv h = ToHsv(c);
		h.h += degrees / 360.0f;
		h.s *= satMul;
		h.v *= valMul;
		return FromHsv(h);
	}

	// その色が冷えていく先（度）。暖色は赤〜桃へ、緑は青緑へ、青は菫へ流れる。無彩色は動かさない。
	float DriftDegrees(const XMFLOAT3& c)
	{
		const Hsv h = ToHsv(c);
		if (h.s < 0.12f) return 0.0f;
		const float deg = h.h * 360.0f;
		if (deg < 25.0f) return -22.0f;   // 赤・朱 → 紅
		if (deg < 70.0f) return -30.0f;   // 金・橙 → 珊瑚
		if (deg < 160.0f) return 34.0f;   // 若葉 → 青緑
		if (deg < 200.0f) return 30.0f;   // 水色 → 青
		if (deg < 260.0f) return 36.0f;   // 青 → 菫
		if (deg < 330.0f) return 28.0f;   // 菫 → 桃
		return 22.0f;                      // 桃 → 紅
	}

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return false;
		}
	}

	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_GimmickFx", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	uint64_t KeyOf(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	XMFLOAT3 WorldPositionOf(ECS::World& world, ECS::Entity e)
	{
		if (const auto* tr = world.Get<ECS::TransformComponent>(e))
		{
			const Math::Vector3 p = tr->world.Translation();
			return XMFLOAT3(p.x, p.y, p.z);
		}
		return XMFLOAT3(0.0f, 0.0f, 0.0f);
	}

	XMFLOAT3 TransformPoint(const Math::Matrix& m, const XMFLOAT3& p)
	{
		XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(
			DirectX::XMLoadFloat3(&p), static_cast<DirectX::XMMATRIX>(m)));
		return out;
	}

	bool CameraPosition(XMFLOAT3& out)
	{
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return false;
		const auto& m = camera->GetCameraMatrix();
		out = XMFLOAT3(m._41, m._42, m._43);
		return true;
	}

	// モデルの境界（AABB）をワールドへ置いた時の、底の中心・上端・横の半径。
	struct ModelFootprint
	{
		XMFLOAT3 bottomCenter{};
		float top = 0.0f;
		float radius = 0.5f;
		float rawRadius = 0.0f; // 最小値で抑える前の横の半径
		bool valid = false;
	};

	ModelFootprint ResolveFootprint(ECS::World& world, ECS::Entity e)
	{
		ModelFootprint fp{};
		const auto* tr = world.Get<ECS::TransformComponent>(e);
		if (!tr) return fp;
		const Math::Vector3 origin = tr->world.Translation();
		fp.bottomCenter = XMFLOAT3(origin.x, origin.y, origin.z);
		fp.top = origin.y + 1.0f;

		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
		if (!renderer) return fp;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return fp;

		const XMFLOAT3 c = data->GetBoundsCenter();
		const XMFLOAT3 h = data->GetBoundsExtents();
		float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f, minZ = 1e9f, maxZ = -1e9f;
		for (int i = 0; i < 8; ++i)
		{
			const XMFLOAT3 corner(
				c.x + ((i & 1) ? h.x : -h.x),
				c.y + ((i & 2) ? h.y : -h.y),
				c.z + ((i & 4) ? h.z : -h.z));
			const XMFLOAT3 w = TransformPoint(tr->world, corner);
			minX = (std::min)(minX, w.x); maxX = (std::max)(maxX, w.x);
			minY = (std::min)(minY, w.y); maxY = (std::max)(maxY, w.y);
			minZ = (std::min)(minZ, w.z); maxZ = (std::max)(maxZ, w.z);
		}
		if (!std::isfinite(minY) || !std::isfinite(maxY)) return fp;
		fp.bottomCenter = XMFLOAT3((minX + maxX) * 0.5f, minY, (minZ + maxZ) * 0.5f);
		fp.top = maxY;
		fp.rawRadius = 0.5f * (std::max)(maxX - minX, maxZ - minZ);
		fp.radius = (std::max)(0.2f, fp.rawRadius);
		fp.valid = true;
		return fp;
	}

	// ---- ゴール演出の依頼（GoalCelebrationFx.h） ----
	struct GoalFxRequests
	{
		std::vector<XMFLOAT3> impacts;
		std::vector<std::pair<XMFLOAT3, XMFLOAT3>> landings; // ground, chest
		std::vector<XMFLOAT3> finales;
		bool trailPending = false;
		XMFLOAT3 trailAt{};
		bool showerActive = false;
		XMFLOAT3 showerCenter{};
	};

	GoalFxRequests& GoalRequests()
	{
		static GoalFxRequests requests;
		return requests;
	}

	// 紙吹雪の色。ゴールの金を主役に、白・水色・桃・若葉を混ぜて華やかにする。
	const XMFLOAT3 kConfettiColors[] = {
		XMFLOAT3(1.00f, 0.80f, 0.40f),
		XMFLOAT3(1.00f, 0.96f, 0.86f),
		XMFLOAT3(0.55f, 0.90f, 1.00f),
		XMFLOAT3(1.00f, 0.58f, 0.78f),
		XMFLOAT3(0.70f, 1.00f, 0.62f),
	};

	void DeferRelease(std::shared_ptr<void> resource)
	{
		if (!resource) return;
		try
		{
			auto& device = Dx12Device::Instance();
			if (device.GetDevice()) device.DeferSharedRelease(std::move(resource), Dx12Device::GetFrameCount());
		}
		catch (...)
		{
			// 意図的に回復: GPU資源解放中の例外は終了処理へ伝播させない。
		}
	}
}

// =====================================================================
// Impl
// =====================================================================
class ECS::sys_GimmickFx::Impl
{
public:
	// このフレームに出した粒（まだ CPU / GPU のどちらにも渡していない）。
	// 出した直後に particles.back() などで書き換えられるよう、いったんここに溜めてから Simulate で渡す。
	std::vector<Particle> particles;
	// 粒を動かして描く本体。設定（gpuParticles）でどちらか片方だけを使う。
	CpuScreenParticleSystem cpuParticles{ kMaxParticles };
	GpuScreenParticleSystem gpuParticles{ kMaxGpuParticles };
	bool usingGpuParticles = false;
	std::bitset<512> usedDrawKeys;  // 一度でも出した絵柄。使わない画像は読み込まず、描画パスも作らない
	std::vector<ScreenParticleDrawPass> drawPasses;
	std::mt19937 rng{ 20260929u };
	float time = 0.0f;
	bool wasActive = false;
	float presentationAlpha = 1.0f; // 演出が画面を覆っている間は 0 へ（PresentationRuntime）

	std::array<std::shared_ptr<Texture>, TexCount> textures{};
	std::array<bool, TexCount> textureFailed{};
	std::array<std::shared_ptr<Texture>, kLegacyTexCount> legacyTextures{};
	std::array<bool, kLegacyTexCount> legacyTextureFailed{};
	bool spawnClassic = false; // true の間に出した粒は以前の絵柄で描く（歯車）

	// ---- 3Dの光 ----
	std::vector<Shape3D> shapes3D;
	struct MeshBuild
	{
		std::vector<SimpleVertex> vertices;
		std::vector<uint32_t> indices;
	};
	std::array<MeshBuild, Tex3DCount> meshBuild{};
	std::array<std::shared_ptr<Polygon3D>, Tex3DCount> polygons3D{};
	std::array<bool, Tex3DCount> meshReady{};
	std::array<std::shared_ptr<Texture>, Tex3DCount> textures3D{};
	std::array<bool, Tex3DCount> texture3DFailed{};
	XMFLOAT3 eye{};
	XMFLOAT3 camRight{ 1.0f, 0.0f, 0.0f };
	XMFLOAT3 camUp{ 0.0f, 1.0f, 0.0f };

	// ---- 前フレームの状態。変わった瞬間だけ演出を出すために覚えておく ----
	struct KeyPrev
	{
		int state = 0; float twinkleTimer = 0.0f; float trailTimer = 0.0f; XMFLOAT3 lastPos{}; float haloTimer = 0.0f;
		// 持っている間の3Dの光跡。新しい点ほど後ろ。
		std::vector<XMFLOAT3> trail;
		std::vector<float> trailAge;
		float trailSample = 0.0f;
	};
	struct ChainPrev { int state = 0; float shake = 0.0f; float glintTimer = 0.0f; };
	struct ZonePrev
	{
		int state = 0; float denied = 0.0f; float moteTimer = 0.0f; float runeTimer = 0.0f;
		float mistTimer = 0.0f;   // 3Dのもや（ワールドに置く光の霧）
		float mist2DTimer = 0.0f; // 2Dのもや（煙の絵柄）
	};
	struct SolarPrev
	{
		bool on = false;
		float moteTimer = 0.0f;
		float haloTimer = 0.0f;
		float rippleTimer = 0.0f;
		float glintTimer = 0.0f;
		float warm = 0.0f; // 点いてからの光の育ち 0..1（点いた直後に光の筋がいきなり全開にならないように）
	};
	struct MoverPrev { bool moving = false; float dustTimer = 0.0f; };
	struct WallPrev { XMFLOAT3 lastPos{}; bool moving = false; float stillTime = 0.0f; float dustTimer = 0.0f; };
	struct TreePrev
	{
		uint32_t swaps = 0; int displayed = -1; float progress = 0.0f; float moteTimer = 0.0f; float leafTimer = 0.0f;
		// モデルが入れ替わった時の形（ノードから演出を出す時に使う）。0=育った 1=枯れた 2=戻った
		int swapKind = 0;
		ModelFootprint swapShape{};
		float swapPreviousTop = 0.0f;
		bool swapReachedFull = false;
		float swapAge = 1.0e9f;      // 入れ替わってからの秒数
		bool fxRequested = false;    // ノードの合図が入れ替わりより先に来た
		float fxRequestAge = 0.0f;
	};
	std::unordered_map<uint64_t, KeyPrev> keys;
	std::unordered_map<uint64_t, ChainPrev> chains;
	std::unordered_map<uint64_t, ZonePrev> zones;
	std::unordered_map<uint64_t, SolarPrev> solars;
	std::unordered_map<uint64_t, MoverPrev> movers;
	std::unordered_map<uint64_t, WallPrev> wallPositions;
	std::unordered_map<uint64_t, TreePrev> trees;
	// 歯車の火花・送風機の風の輪を出す間隔。キーは本体と部品の並び順から作る。
	std::unordered_map<uint64_t, float> gearTimers;
	std::unordered_map<uint64_t, float> windTimers;

	~Impl()
	{
		for (auto& texture : textures) DeferRelease(std::shared_ptr<void>(texture));
		for (auto& texture : textures3D) DeferRelease(std::shared_ptr<void>(texture));
		for (auto& polygon : polygons3D) DeferRelease(std::shared_ptr<void>(polygon));
	}

	void ClearParticles()
	{
		particles.clear();
		cpuParticles.Clear();
		gpuParticles.Clear();
	}

	void Clear()
	{
		ClearParticles();
		shapes3D.clear();
		meshReady.fill(false);
		keys.clear();
		chains.clear();
		zones.clear();
		solars.clear();
		movers.clear();
		wallPositions.clear();
		trees.clear();
		gearTimers.clear();
		windTimers.clear();
	}

	// ---------------- 乱数 ----------------
	float Rand(float lo, float hi)
	{
		std::uniform_real_distribution<float> d(lo, hi);
		return d(rng);
	}

	// 重み付きで色の組から1色選ぶ。
	template <size_t N>
	const XMFLOAT3& Pick(const XMFLOAT3 (&colors)[N], const float (&weights)[N])
	{
		float total = 0.0f;
		for (float w : weights) total += w;
		float r = Rand(0.0f, total);
		for (size_t i = 0; i < N; ++i)
		{
			if (r < weights[i]) return colors[i];
			r -= weights[i];
		}
		return colors[N - 1];
	}

	XMFLOAT3 RandomDirection(float upBias)
	{
		// 上向きへ寄せた単位ベクトル（ワールド）。upBias 0 で全方向、1 で真上寄り。
		const float theta = Rand(0.0f, DirectX::XM_2PI);
		const float y = Rand(-1.0f + 2.0f * Saturate(upBias), 1.0f);
		const float r = std::sqrt((std::max)(0.0f, 1.0f - y * y));
		return XMFLOAT3(std::cos(theta) * r, y, std::sin(theta) * r);
	}

	// 画面上の方向。upBias 0 で全方向、1 に近いほど上へ寄る。
	XMFLOAT2 RandomDirection2D(float upBias)
	{
		const float theta = Rand(0.0f, DirectX::XM_2PI);
		float x = std::cos(theta);
		float y = std::sin(theta);
		const float b = Saturate(upBias);
		y = y * (1.0f - b) + b * (0.35f + 0.65f * std::fabs(y));
		const float len = (std::max)(std::sqrt(x * x + y * y), 1.0e-4f);
		return XMFLOAT2(x / len, y / len);
	}

	int Count(float base)
	{
		const float n = base * (std::max)(GetSettings().intensity, 0.0f);
		return (std::max)(0, static_cast<int>(std::round(n)));
	}

	Particle& Spawn()
	{
		if (particles.size() >= kMaxParticles) particles.erase(particles.begin());
		particles.emplace_back();
		Particle& p = particles.back();
		p.rotation = Rand(0.0f, DirectX::XM_2PI);
		p.classic = spawnClassic;
		return p;
	}

	// ---------------- 部品 ----------------
	// 放射状に飛び散る粒。
	void Burst(int tex, int count, const XMFLOAT3& at, float radius, float speedMin, float speedMax,
		float upBias, float gravity, float lifeMin, float lifeMax, float size0, float size1,
		const XMFLOAT3& color, float boost)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(upBias);
			const float start = Rand(0.0f, radius);
			const float speed = Rand(speedMin, speedMax);
			p.anchor = at;
			p.offset = XMFLOAT2(dir.x * start, dir.y * start);
			p.velocity = XMFLOAT2(dir.x * speed, dir.y * speed);
			p.gravity = gravity;
			p.drag = 1.6f;
			p.life = Rand(lifeMin, lifeMax);
			p.size0 = size0 * Rand(0.75f, 1.2f);
			p.size1 = size1;
			p.spin = Rand(-3.0f, 3.0f);
			p.color0 = WithAlpha(color, 1.0f, boost);
			p.color1 = WithAlpha(color, 0.0f, boost);
			p.texture = tex;
		}
	}

	// 1つの大きな光（閃き・輪）。
	void Single(int tex, const XMFLOAT3& at, float size0, float size1, float life,
		const XMFLOAT3& color, float alpha, float boost, bool flat = false)
	{
		Particle& p = Spawn();
		p.anchor = at;
		p.life = life;
		p.size0 = size0;
		p.size1 = size1;
		p.spin = flat ? 0.0f : Rand(-0.6f, 0.6f);
		if (flat) p.rotation = 0.0f;
		p.color0 = WithAlpha(color, alpha, boost);
		p.color1 = WithAlpha(color, 0.0f, boost);
		p.texture = tex;
		p.flat = flat;
		p.fadeIn = 0.02f;
	}

	// ゆっくり立ちのぼる粒。出どころはギミックのまわり（ワールド）に散らし、画面の上へ昇らせる。
	void Rising(int tex, const XMFLOAT3& at, float radius, float speed, float life, float size,
		const XMFLOAT3& color, float alpha, float boost)
	{
		Particle& p = Spawn();
		const float a = Rand(0.0f, DirectX::XM_2PI);
		const float r = std::sqrt(Rand(0.0f, 1.0f)) * radius;
		p.anchor = XMFLOAT3(at.x + std::cos(a) * r, at.y + Rand(-0.1f, 0.2f), at.z + std::sin(a) * r);
		p.velocity = XMFLOAT2(Rand(-0.08f, 0.08f), speed * Rand(0.7f, 1.3f));
		p.gravity = 0.0f;
		p.drag = 0.2f;
		p.life = life * Rand(0.8f, 1.2f);
		p.size0 = size * Rand(0.7f, 1.2f);
		p.size1 = size * 0.2f;
		p.spin = Rand(-1.0f, 1.0f);
		p.color0 = WithAlpha(color, alpha, boost);
		p.color1 = WithAlpha(color, 0.0f, boost);
		p.texture = tex;
		p.fadeIn = 0.25f;
	}

	// ひらひら落ちる葉。
	void FallingLeaf(const XMFLOAT3& at, float spreadRadius, const XMFLOAT3& color, float size, float outward, int tex = TexLeaf)
	{
		Particle& p = Spawn();
		const float a = Rand(0.0f, DirectX::XM_2PI);
		const float r = std::sqrt(Rand(0.0f, 1.0f)) * spreadRadius;
		p.anchor = XMFLOAT3(at.x + std::cos(a) * r, at.y + Rand(-0.3f, 0.3f), at.z + std::sin(a) * r);
		const float side = Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
		p.velocity = XMFLOAT2(side * outward * Rand(0.3f, 1.0f), Rand(0.2f, 1.2f));
		p.gravity = 1.1f;
		p.drag = 2.2f;
		p.life = Rand(1.4f, 2.4f);
		p.size0 = size * Rand(0.8f, 1.2f);
		p.size1 = size * 0.8f;
		p.spin = Rand(-4.0f, 4.0f);
		p.color0 = WithAlpha(color, 1.0f);
		p.color1 = WithAlpha(color, 0.0f);
		p.texture = tex;
		p.swayAmplitude = Rand(0.4f, 0.9f);
		p.swayFrequency = Rand(1.5f, 2.6f);
		p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
		p.fadeIn = 0.05f;
	}

	// 後光。弾けた瞬間の後ろで、回りながら大きく広がって消える。
	void Rays(const XMFLOAT3& at, float size0, float size1, float life, const XMFLOAT3& color, float alpha, float spin, float boost = 1.3f)
	{
		Particle& p = Spawn();
		p.anchor = at;
		p.life = life;
		p.size0 = size0;
		p.size1 = size1;
		p.spin = spin;
		p.color0 = WithAlpha(color, alpha, boost);
		p.color1 = WithAlpha(color, 0.0f, boost);
		p.texture = TexRays;
		p.fadeIn = 0.06f;
	}

	// 流れ星の筋。四方へ勢いよく飛び、動く向きに伸びる。
	void Streaks(const XMFLOAT3& at, int count, float speedMin, float speedMax, float upBias, float gravity,
		float size, const XMFLOAT3& color, float boost = 1.5f, int tex = TexStreak)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(upBias);
			const float speed = Rand(speedMin, speedMax);
			p.anchor = at;
			p.offset = XMFLOAT2(dir.x * 0.15f, dir.y * 0.15f);
			p.velocity = XMFLOAT2(dir.x * speed, dir.y * speed);
			p.gravity = gravity;
			p.drag = 2.4f;
			p.life = Rand(0.45f, 0.75f);
			p.size0 = size * Rand(0.8f, 1.2f);
			p.size1 = size * 0.3f;
			p.color0 = WithAlpha(color, 1.0f, boost);
			p.color1 = WithAlpha(color, 0.0f, boost);
			p.texture = tex;
			p.alignToVelocity = true;
			p.stretch = 0.35f;
			p.fadeIn = 0.02f;
		}
	}

	// 余韻のきらめき。少し遅れて、もう一度まわりで瞬く。
	void Echo(const XMFLOAT3& at, int count, float radius, float delayMin, float delayMax, float size, const XMFLOAT3& color)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.0f);
			const float r = Rand(radius * 0.4f, radius);
			p.anchor = at;
			p.offset = XMFLOAT2(dir.x * r, dir.y * r);
			p.velocity = XMFLOAT2(dir.x * 0.3f, 0.25f);
			p.life = Rand(0.35f, 0.6f);
			p.delay = Rand(delayMin, delayMax);
			p.size0 = size * Rand(0.4f, 0.7f);
			p.size1 = size * Rand(1.0f, 1.4f);
			p.spin = Rand(-2.0f, 2.0f);
			p.color0 = WithAlpha(color, 1.0f, 1.8f);
			p.color1 = WithAlpha(color, 0.0f, 1.8f);
			p.texture = Rand(0.0f, 1.0f) < 0.4f ? TexSparkle : TexGlint;
			p.fadeIn = 0.15f;
		}
	}

	// 形のある破片（鎖の輪・宝石・紙吹雪など）。飛び散って、くるくる裏返りながら落ちる。
	void Pieces(int tex, int count, const XMFLOAT3& at, float radius, float speedMin, float speedMax, float upBias,
		float gravity, float lifeMin, float lifeMax, float size, const XMFLOAT3& color, float boost, float flipMax, float spinMax)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(upBias);
			const float start = Rand(0.0f, radius);
			const float speed = Rand(speedMin, speedMax);
			p.anchor = at;
			p.offset = XMFLOAT2(dir.x * start, dir.y * start);
			p.velocity = XMFLOAT2(dir.x * speed, dir.y * speed);
			p.gravity = gravity;
			p.drag = 1.4f;
			p.life = Rand(lifeMin, lifeMax);
			p.size0 = size * Rand(0.75f, 1.2f);
			p.size1 = p.size0 * 0.7f; // 形が読めるよう、最後まであまり縮めない
			p.spin = Rand(-spinMax, spinMax);
			p.flip = flipMax > 0.0f ? Rand(flipMax * 0.4f, flipMax) : 0.0f;
			p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
			p.color0 = WithAlpha(color, 1.0f, boost);
			p.color1 = WithAlpha(color, 0.0f, boost);
			p.texture = tex;
			p.fadeIn = 0.03f;
		}
	}

	// 1つの紋章（鍵穴・太陽・魔法陣など）。ぽんと大きく出て、少し浮きながら薄れる。
	Particle& Emblem(int tex, const XMFLOAT3& at, float size0, float size1, float life, const XMFLOAT3& color,
		float alpha, float boost, float spin, float rise)
	{
		Particle& p = Spawn();
		p.anchor = at;
		p.life = life;
		p.size0 = size0;
		p.size1 = size1;
		p.rotation = 0.0f;
		p.spin = spin;
		p.velocity = XMFLOAT2(0.0f, rise);
		p.drag = 1.2f;
		p.color0 = WithAlpha(color, alpha, boost);
		p.color1 = WithAlpha(color, 0.0f, boost);
		p.texture = tex;
		p.fadeIn = 0.04f;
		return p;
	}

	// 遅れて瞬く余韻。絵柄を選べる版（鍵なら宝石、木なら綿毛…）。
	void EchoOf(int tex, const XMFLOAT3& at, int count, float radius, float delayMin, float delayMax, float size, const XMFLOAT3& color)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.0f);
			const float r = Rand(radius * 0.4f, radius);
			p.anchor = at;
			p.offset = XMFLOAT2(dir.x * r, dir.y * r);
			p.velocity = XMFLOAT2(dir.x * 0.3f, 0.25f);
			p.life = Rand(0.35f, 0.6f);
			p.delay = Rand(delayMin, delayMax);
			p.size0 = size * Rand(0.4f, 0.7f);
			p.size1 = size * Rand(1.0f, 1.3f);
			p.spin = Rand(-2.0f, 2.0f);
			p.color0 = WithAlpha(color, 1.0f, 1.7f);
			p.color1 = WithAlpha(color, 0.0f, 1.7f);
			p.texture = tex;
			p.fadeIn = 0.15f;
		}
	}

	// 渦を巻いて広がる光。接線方向と外向きの速度を混ぜ、減速しながら回り込むように散る。
	void Spiral(int tex, const XMFLOAT3& at, int count, float radius, float speed, float size, const XMFLOAT3& color, float boost, float turnSign)
	{
		const int n = Count(static_cast<float>(count));
		const float base = Rand(0.0f, DirectX::XM_2PI);
		for (int i = 0; i < n; ++i)
		{
			Particle& p = Spawn();
			const float a = base + DirectX::XM_2PI * static_cast<float>(i) / static_cast<float>((std::max)(n, 1));
			const float c = std::cos(a), sn = std::sin(a);
			p.anchor = at;
			p.offset = XMFLOAT2(c * radius, sn * radius);
			const float v = speed * Rand(0.85f, 1.15f);
			// 外向き 0.55 + 接線 1.0
			p.velocity = XMFLOAT2((c * 0.55f - sn * turnSign) * v, (sn * 0.55f + c * turnSign) * v);
			p.drag = 2.4f;
			p.life = Rand(0.75f, 1.05f);
			p.delay = 0.03f * static_cast<float>(i % 4);
			p.size0 = size * Rand(0.8f, 1.15f);
			p.size1 = size * 0.25f;
			p.spin = Rand(-3.0f, 3.0f);
			p.color0 = WithAlpha(color, 1.0f, boost);
			p.color1 = WithAlpha(color, 0.0f, boost);
			p.texture = tex;
			p.fadeIn = 0.08f;
		}
	}

	// 余韻にしばらく漂う光の粒（蛍のように揺れながら、ゆっくり昇って消える）。
	void Motes(int tex, const XMFLOAT3& at, int count, float radius, float size, const XMFLOAT3& color, float boost, float lifeMax = 1.9f)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.2f);
			const float r = Rand(radius * 0.3f, radius);
			p.anchor = at;
			p.offset = XMFLOAT2(dir.x * r, dir.y * r * 0.7f);
			p.velocity = XMFLOAT2(Rand(-0.15f, 0.15f), Rand(0.25f, 0.6f));
			p.drag = 0.4f;
			p.life = Rand(lifeMax * 0.6f, lifeMax);
			p.delay = Rand(0.15f, 0.7f);
			p.size0 = size * Rand(0.7f, 1.2f);
			p.size1 = size * 0.4f;
			p.spin = Rand(-1.0f, 1.0f);
			p.swayAmplitude = Rand(0.15f, 0.35f);
			p.swayFrequency = Rand(1.2f, 2.2f);
			p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
			p.color0 = WithAlpha(color, 1.0f, boost);
			p.color1 = WithAlpha(color, 0.0f, boost);
			p.texture = tex;
			p.fadeIn = 0.25f;
		}
	}

	// どのギミックにも重ねる「厚み」の層。形はギミックごとの accent に任せ、ここでは光の量感だけを足す。
	//   奥のやわらかな光 → 広がる細い光の輪 → 渦を巻いて散る光 → 遅れて瞬く第2波 → しばらく漂う光の粒
	// どれも加算の光なので、モデルの上に重なっても形は隠れない。
	void Flourish(const XMFLOAT3& at, float radius, const XMFLOAT3& color, int accentTex, const XMFLOAT3& accentColor, float strength = 1.0f)
	{
		const float k = std::clamp(strength, 0.3f, 2.0f);
		const XMFLOAT3 white(1.0f, 0.97f, 0.90f);
		Single(TexGlow, at, radius * 0.8f, radius * 3.6f, 0.9f, color, 0.38f * k, 1.6f);
		Single(TexRing, at, radius * 0.3f, radius * 3.0f, 0.55f, color, 0.85f, 1.7f);
		{
			Particle& thin = Spawn();
			thin.anchor = at;
			thin.life = 0.75f;
			thin.delay = 0.10f;
			thin.size0 = radius * 0.5f;
			thin.size1 = radius * 4.2f;
			thin.color0 = WithAlpha(white, 0.55f, 1.5f);
			thin.color1 = WithAlpha(white, 0.0f, 1.5f);
			thin.texture = TexRing;
			thin.fadeIn = 0.02f;
		}
		Spiral(TexGlint, at, static_cast<int>(12 * k), radius * 0.25f, 3.2f, 0.26f, accentColor, 1.8f, Rand(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f);
		Spiral(TexDot, at, static_cast<int>(10 * k), radius * 0.35f, 2.2f, 0.14f, white, 1.6f, 1.0f);
		EchoOf(accentTex, at, static_cast<int>(10 * k), radius * 2.2f, 0.35f, 0.95f, 0.34f, accentColor);
		EchoOf(TexSparkle, at, static_cast<int>(4 * k), radius * 1.8f, 0.5f, 1.1f, 0.55f, white);
		Motes(TexDot, at, static_cast<int>(14 * k), radius * 1.8f, 0.14f, accentColor, 1.7f);
	}

	// 2重の輪。2つ目は少し遅れて、より大きく広がる。
	void DoubleRing(const XMFLOAT3& at, float size, float life, const XMFLOAT3& color, bool flat)
	{
		if (flat && Enabled3D())
		{
			// 地面に広がる輪は3Dで寝かせて描く（2Dの楕円より遠近が正しく、壁の向こうでは隠れる）。
			// 太い芯の輪と、少し遅れて大きく広がる細い輪、足元のやわらかな光の3層。
			GroundRing3D(at, size * 0.15f, size * 1.35f, size * 0.28f, size * 0.05f, life, color, 0.95f, 2.2f);
			GroundRing3D(at, size * 0.25f, size * 2.0f, size * 0.12f, size * 0.03f, life * 1.25f, color, 0.75f, 2.0f, life * 0.22f);
			Disc3D(at, size * 0.4f, size * 1.2f, life * 0.8f, color, 0.45f, 1.6f);
			return;
		}
		Single(TexRing, at, size * 0.2f, size * 2.6f, life, color, 1.0f, 1.4f, flat);
		Particle& second = Spawn();
		second.anchor = at;
		second.life = life * 1.2f;
		second.delay = life * 0.25f;
		second.size0 = size * 0.3f;
		second.size1 = size * 3.8f;
		second.rotation = 0.0f;
		second.color0 = WithAlpha(color, 0.8f, 1.3f);
		second.color1 = WithAlpha(color, 0.0f, 1.3f);
		second.texture = TexRing;
		second.flat = flat;
		second.fadeIn = 0.02f;
	}

	// 煙のかたまり。横へ広がりながら昇る。
	void Puff(const XMFLOAT3& at, float radius, int count, const XMFLOAT3& color, float alpha, float size, float rise)
	{
		for (int i = 0; i < Count(static_cast<float>(count)); ++i)
		{
			Particle& p = Spawn();
			const float side = Rand(-1.0f, 1.0f);
			p.anchor = at;
			p.offset = XMFLOAT2(side * radius, Rand(-0.05f, 0.1f));
			p.velocity = XMFLOAT2(side * Rand(0.2f, 0.9f), rise * Rand(0.5f, 1.2f));
			p.gravity = -0.05f;
			p.drag = 1.8f;
			p.life = Rand(0.55f, 0.9f);
			// 2Dの煙は、ぽんと出てから縮んで消える（ぼやけて広がる煙だと絵柄が揃わない）。
			p.size0 = size * Rand(0.7f, 1.0f);
			p.size1 = size * 0.08f;
			p.spin = Rand(-0.6f, 0.6f);
			p.color0 = WithAlpha(color, (std::min)(1.0f, alpha * 2.0f));
			p.color1 = WithAlpha(color, 0.0f);
			p.texture = TexSmoke;
			p.fadeIn = 0.05f;
		}
	}

	// ---------------- 3Dの光: 部品 ----------------
	bool Enabled3D() const { return GetSettings().fx3D && GetSettings().intensity3D > 0.0f; }

	Shape3D& Spawn3D(Kind3D kind)
	{
		if (shapes3D.size() >= kMaxShapes3D) shapes3D.erase(shapes3D.begin());
		shapes3D.emplace_back();
		Shape3D& s = shapes3D.back();
		s.kind = kind;
		s.hueJitter = Rand(-9.0f, 9.0f);
		s.driftScale = Rand(0.6f, 1.2f);
		return s;
	}

	// 輪。radius は中心線の半径、width は帯の太さ（m）。
	Shape3D& Ring3D(const XMFLOAT3& center, const XMFLOAT3& normal, float r0, float r1, float w0, float w1,
		float life, const XMFLOAT3& color, float alpha, float boost = 1.8f, float delay = 0.0f)
	{
		Shape3D& s = Spawn3D(Kind3D::Ring);
		s.center = center;
		s.axis = normal;
		s.radius0 = r0; s.radius1 = r1;
		s.width0 = w0; s.width1 = w1;
		s.life = life; s.delay = delay;
		s.color = color; s.alpha = alpha; s.boost = boost;
		s.fadeIn = 0.04f;
		return s;
	}

	Shape3D& GroundRing3D(const XMFLOAT3& ground, float r0, float r1, float w0, float w1,
		float life, const XMFLOAT3& color, float alpha, float boost = 1.8f, float delay = 0.0f)
	{
		return Ring3D(XMFLOAT3(ground.x, ground.y + 0.04f, ground.z), XMFLOAT3(0.0f, 1.0f, 0.0f),
			r0, r1, w0, w1, life, color, alpha, boost, delay);
	}

	Shape3D& Disc3D(const XMFLOAT3& ground, float r0, float r1, float life, const XMFLOAT3& color, float alpha, float boost = 1.5f)
	{
		Shape3D& s = Spawn3D(Kind3D::Disc);
		s.center = XMFLOAT3(ground.x, ground.y + 0.03f, ground.z);
		s.radius0 = r0; s.radius1 = r1;
		s.life = life;
		s.color = color; s.alpha = alpha; s.boost = boost;
		return s;
	}

	// 光の柱・光の幕。下が明るく上へ消える。bands > 0 なら縞が scroll の速さで昇る。
	Shape3D& Pillar3D(const XMFLOAT3& ground, float r0, float r1, float h0, float h1, float life,
		const XMFLOAT3& color, float alpha, float boost = 2.0f, float bands = 0.0f, float scroll = 0.0f)
	{
		Shape3D& s = Spawn3D(Kind3D::Cylinder);
		s.center = ground;
		s.radius0 = r0; s.radius1 = r1;
		s.height0 = h0; s.height1 = h1;
		s.life = life;
		s.color = color; s.alpha = alpha; s.boost = boost;
		s.bands = bands; s.scroll = scroll;
		s.fadeIn = 0.05f;
		return s;
	}

	Shape3D& Helix3D(const XMFLOAT3& base, const XMFLOAT3& axis, float r0, float r1, float h0, float h1,
		float turns, int strands, float width, float life, const XMFLOAT3& color, float alpha, float spin, bool reveal)
	{
		Shape3D& s = Spawn3D(Kind3D::Helix);
		s.center = base;
		s.axis = axis;
		s.radius0 = r0; s.radius1 = r1;
		s.height0 = h0; s.height1 = h1;
		s.width0 = width; s.width1 = width;
		s.turns = turns;
		s.strands = (std::max)(1, strands);
		s.spin = spin;
		s.phase = Rand(0.0f, DirectX::XM_2PI);
		s.life = life;
		s.color = color; s.alpha = alpha; s.boost = 2.0f;
		s.reveal = reveal;
		s.fadeIn = reveal ? 0.0f : 0.1f;
		return s;
	}

	Shape3D& Arc3D(const XMFLOAT3& from, const XMFLOAT3& to, float arch, float width, float life,
		const XMFLOAT3& color, float alpha, float delay = 0.0f)
	{
		Shape3D& s = Spawn3D(Kind3D::Arc);
		s.center = from;
		s.target = to;
		s.arch = arch;
		s.width0 = width; s.width1 = width * 0.6f;
		s.life = life; s.delay = delay;
		s.color = color; s.alpha = alpha; s.boost = 2.2f;
		s.reveal = true;
		s.fadeIn = 0.0f;
		return s;
	}

	Shape3D& Glow3D(const XMFLOAT3& at, float size0, float size1, float life, const XMFLOAT3& color, float alpha,
		float boost = 1.8f, float delay = 0.0f)
	{
		Shape3D& s = Spawn3D(Kind3D::Billboard);
		s.center = at;
		s.radius0 = size0; s.radius1 = size1;
		s.life = life; s.delay = delay;
		s.color = color; s.alpha = alpha; s.boost = boost;
		s.fadeIn = 0.03f;
		return s;
	}

	// このフレームだけ描く形にする（状態が続いている間、毎フレーム出し直す光）。
	static Shape3D& OneFrame(Shape3D& s)
	{
		s.oneFrame = true;
		s.life = 1.0f;
		s.delay = 0.0f;
		return s;
	}

	// ---------------- 3Dの光: 組み立て ----------------
	static DirectX::XMVECTOR V3(const XMFLOAT3& v) { return DirectX::XMLoadFloat3(&v); }

	static void AxisBasis(const XMFLOAT3& axisIn, DirectX::XMVECTOR& x, DirectX::XMVECTOR& y, DirectX::XMVECTOR& z)
	{
		using namespace DirectX;
		y = XMLoadFloat3(&axisIn);
		const float len = XMVectorGetX(XMVector3Length(y));
		y = (std::isfinite(len) && len > 1.0e-5f) ? XMVectorScale(y, 1.0f / len) : XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const XMVECTOR ref = std::fabs(XMVectorGetY(y)) < 0.9f ? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f) : XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
		x = XMVector3Normalize(XMVector3Cross(y, ref));
		z = XMVector3Cross(x, y);
	}

	static bool Room(const MeshBuild& m, size_t vertices, size_t indices)
	{
		return m.vertices.size() + vertices <= kMaxVertices3D && m.indices.size() + indices <= kMaxIndices3D;
	}

	static uint32_t AddVertex(MeshBuild& m, DirectX::FXMVECTOR p, float u, float v, const XMFLOAT3& rgb, float a)
	{
		SimpleVertex vertex{};
		DirectX::XMFLOAT3 pos{};
		DirectX::XMStoreFloat3(&pos, p);
		vertex.position = { pos.x, pos.y, pos.z };
		vertex.normal = { 0.0f, 1.0f, 0.0f };
		vertex.color = { rgb.x, rgb.y, rgb.z, std::clamp(a, 0.0f, 1.0f) };
		vertex.texcoord = { u, v };
		m.vertices.push_back(vertex);
		return static_cast<uint32_t>(m.vertices.size() - 1);
	}

	static void AddQuad(MeshBuild& m, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
	{
		m.indices.insert(m.indices.end(), { a, b, c, a, c, d });
	}

	// カメラを向く帯。点ごとの半幅と濃さで形を付ける。V 方向が帯の断面（中央が明るい）。
	void BuildRibbon(MeshBuild& m, const std::vector<DirectX::XMVECTOR>& pts, const std::vector<float>& halfWidth,
		const std::vector<float>& alpha, const XMFLOAT3& rgbHead, const XMFLOAT3& rgbTail)
	{
		using namespace DirectX;
		const size_t n = pts.size();
		if (n < 2 || !Room(m, n * 2, (n - 1) * 6)) return;
		const XMVECTOR eyeV = V3(eye);
		const uint32_t base = static_cast<uint32_t>(m.vertices.size());
		for (size_t i = 0; i < n; ++i)
		{
			const XMVECTOR prev = pts[i > 0 ? i - 1 : 0];
			const XMVECTOR next = pts[i + 1 < n ? i + 1 : n - 1];
			XMVECTOR tangent = XMVectorSubtract(next, prev);
			if (XMVectorGetX(XMVector3LengthSq(tangent)) < 1.0e-10f) tangent = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
			XMVECTOR side = XMVector3Cross(tangent, XMVectorSubtract(eyeV, pts[i]));
			if (XMVectorGetX(XMVector3LengthSq(side)) < 1.0e-10f) side = XMVector3Cross(tangent, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
			if (XMVectorGetX(XMVector3LengthSq(side)) < 1.0e-10f) side = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
			side = XMVector3Normalize(side);
			const float u = static_cast<float>(i) / static_cast<float>(n - 1);
			const XMFLOAT3 rgb = Lerp3(rgbHead, rgbTail, u);
			AddVertex(m, XMVectorSubtract(pts[i], XMVectorScale(side, halfWidth[i])), u, 0.0f, rgb, alpha[i]);
			AddVertex(m, XMVectorAdd(pts[i], XMVectorScale(side, halfWidth[i])), u, 1.0f, rgb, alpha[i]);
		}
		for (size_t i = 0; i + 1 < n; ++i)
		{
			const uint32_t a = base + static_cast<uint32_t>(i) * 2u;
			AddQuad(m, a, a + 1u, a + 3u, a + 2u);
		}
	}

	// 帯を描き進めて追いかけて消す時の、u（0..1）ごとの濃さ。
	static float RevealMask(float u, float t)
	{
		const float head = Saturate(t / 0.45f) * 1.1f;
		const float tail = Saturate((t - 0.30f) / 0.70f) * 1.1f;
		const float soft = 0.08f;
		const float front = Saturate((head - u) / soft);
		const float back = Saturate((u - tail) / soft);
		// 先端ほど明るくして「走っている」ように見せる。
		const float headGlow = 0.55f + 0.45f * Saturate(1.0f - (head - u) / 0.35f);
		return front * back * headGlow;
	}

	void BuildShape(const Shape3D& s)
	{
		using namespace DirectX;
		const float t = s.oneFrame ? 0.0f : Saturate(s.age / (std::max)(s.life, 1.0e-3f));
		const float e = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
		const float fadeIn = (s.oneFrame || s.fadeIn <= 0.0f) ? 1.0f : Saturate(t / s.fadeIn);
		const float fadeOut = (s.oneFrame || s.reveal) ? 1.0f : 1.0f - t * t;
		const float a = s.alpha * fadeIn * fadeOut * presentationAlpha * GetSettings().intensity3D;
		if (a <= 1.0e-3f) return;

		const float radius = s.radius0 + (s.radius1 - s.radius0) * e;
		const float width = s.width0 + (s.width1 - s.width0) * e;
		const float height = s.height0 + (s.height1 - s.height0) * e;
		const XMVECTOR center = XMVectorAdd(V3(s.center), XMVectorScale(V3(s.move), e));
		// 色: 形ごとに少し色相をずらし、寿命が進むほど・帯の先ほど隣の色相へ流す。
		// 毎フレーム出し直す形（oneFrame）は乱数を使うとちらつくので、時間と場所でゆっくり揺らす。
		const float variety = std::clamp(GetSettings().colorVariety, 0.0f, 2.0f);
		XMFLOAT3 baseColor = s.color;
		float drift = 0.0f;
		if (variety > 0.0f)
		{
			const float jitter = s.oneFrame
				? 8.0f * std::sin(time * 0.9f + s.center.x * 0.7f + s.center.z * 0.5f)
				: s.hueJitter;
			baseColor = ShiftHue(baseColor, jitter * variety);
			drift = DriftDegrees(s.color) * (s.oneFrame ? 1.0f : s.driftScale) * variety;
		}
		const XMFLOAT3 rgb = Scale(drift != 0.0f ? ShiftHue(baseColor, drift * e * 0.7f) : baseColor, s.boost);
		// 帯の先・柱の上・輪の反対側に使う、流れた先の色。
		const XMFLOAT3 rgbFar = Scale(drift != 0.0f ? ShiftHue(baseColor, drift * (0.75f + 0.5f * e), 1.08f) : baseColor, s.boost);

		switch (s.kind)
		{
		case Kind3D::Ring:
		{
			MeshBuild& m = meshBuild[Tex3DBeam];
			if (radius <= 1.0e-3f) return;
			const int segs = std::clamp(static_cast<int>(radius * 28.0f), 24, 96);
			if (!Room(m, static_cast<size_t>(segs + 1) * 2u, static_cast<size_t>(segs) * 6u)) return;
			XMVECTOR x, y, z;
			AxisBasis(s.axis, x, y, z);
			const float inner = (std::max)(0.0f, radius - width * 0.5f);
			const float outer = radius + width * 0.5f;
			const uint32_t base = static_cast<uint32_t>(m.vertices.size());
			for (int k = 0; k <= segs; ++k)
			{
				const float phi = XM_2PI * static_cast<float>(k) / static_cast<float>(segs);
				const XMVECTOR dir = XMVectorAdd(XMVectorScale(x, std::cos(phi)), XMVectorScale(z, std::sin(phi)));
				const float u = static_cast<float>(k) / static_cast<float>(segs);
				// 輪の周に沿って、元の色と流れた先の色がゆっくり回る（虹色にはしない。隣の色相まで）。
				const float swirl = 0.5f + 0.5f * std::sin(phi * 2.0f + s.hueJitter + time * 0.8f);
				const XMFLOAT3 c = Lerp3(rgb, rgbFar, swirl);
				AddVertex(m, XMVectorAdd(center, XMVectorScale(dir, inner)), u, 0.0f, c, a);
				AddVertex(m, XMVectorAdd(center, XMVectorScale(dir, outer)), u, 1.0f, c, a);
			}
			for (int k = 0; k < segs; ++k)
			{
				const uint32_t i0 = base + static_cast<uint32_t>(k) * 2u;
				AddQuad(m, i0, i0 + 1u, i0 + 3u, i0 + 2u);
			}
			return;
		}
		case Kind3D::Disc:
		{
			MeshBuild& m = meshBuild[Tex3DBeam];
			if (radius <= 1.0e-3f) return;
			const int segs = std::clamp(static_cast<int>(radius * 20.0f), 20, 64);
			if (!Room(m, static_cast<size_t>(segs) + 2u, static_cast<size_t>(segs) * 3u)) return;
			// 中心を帯の芯（V=0.5）、外周を帯の縁（V=0）にすると、中心から外へなめらかに薄れる。
			const uint32_t c = AddVertex(m, center, 0.5f, 0.5f, rgb, a);
			for (int k = 0; k <= segs; ++k)
			{
				const float phi = XM_2PI * static_cast<float>(k) / static_cast<float>(segs);
				AddVertex(m, XMVectorAdd(center, XMVectorSet(std::cos(phi) * radius, 0.0f, std::sin(phi) * radius, 0.0f)),
					static_cast<float>(k) / static_cast<float>(segs), 0.0f, rgbFar, a);
			}
			for (int k = 0; k < segs; ++k)
			{
				m.indices.insert(m.indices.end(), { c, c + 1u + static_cast<uint32_t>(k), c + 2u + static_cast<uint32_t>(k) });
			}
			return;
		}
		case Kind3D::Cylinder:
		{
			MeshBuild& m = meshBuild[Tex3DBeam];
			if (radius <= 1.0e-3f || height <= 1.0e-3f) return;
			const int segs = std::clamp(static_cast<int>(radius * 18.0f), 20, 64);
			const int rows = s.bands > 0.0f ? 14 : 6;
			if (!Room(m, static_cast<size_t>(segs + 1) * static_cast<size_t>(rows + 1), static_cast<size_t>(segs * rows) * 6u)) return;
			const XMVECTOR eyeV = V3(eye);
			// 軸は斜めにもできる（日向装置へ差し込む陽の光の筋など）。
			XMVECTOR bx, by, bz;
			AxisBasis(s.axis, bx, by, bz);
			const uint32_t base = static_cast<uint32_t>(m.vertices.size());
			for (int r = 0; r <= rows; ++r)
			{
				const float h01 = static_cast<float>(r) / static_cast<float>(rows);
				// 下が明るく上へ消える。根元はほんの少しだけ立ち上げて、地面との境目を硬くしない。
				float profile = std::pow(1.0f - h01, 1.6f) * Saturate(h01 / 0.04f + 0.35f);
				if (s.bands > 0.0f)
				{
					const float wave = 0.5f + 0.5f * std::sin(DirectX::XM_2PI * (h01 * s.bands - time * s.scroll));
					profile *= 0.55f + 0.45f * wave * wave;
				}
				for (int k = 0; k <= segs; ++k)
				{
					const float phi = XM_2PI * static_cast<float>(k) / static_cast<float>(segs);
					const XMVECTOR dir = XMVectorAdd(XMVectorScale(bx, std::cos(phi)), XMVectorScale(bz, std::sin(phi)));
					const XMVECTOR p = XMVectorAdd(center, XMVectorAdd(XMVectorScale(dir, radius), XMVectorScale(by, height * h01)));
					// 幕を斜めから見る縁ほど明るく（光の層が厚く見える所）。
					const XMVECTOR view = XMVector3Normalize(XMVectorSubtract(eyeV, p));
					const float facing = std::fabs(XMVectorGetX(XMVector3Dot(dir, view)));
					const float rim = 1.0f - 0.55f * facing;
					AddVertex(m, p, static_cast<float>(k) / static_cast<float>(segs), 0.5f, Lerp3(rgb, rgbFar, h01), a * profile * rim);
				}
			}
			const uint32_t stride = static_cast<uint32_t>(segs + 1);
			for (int r = 0; r < rows; ++r)
			{
				for (int k = 0; k < segs; ++k)
				{
					const uint32_t i0 = base + static_cast<uint32_t>(r) * stride + static_cast<uint32_t>(k);
					AddQuad(m, i0, i0 + 1u, i0 + 1u + stride, i0 + stride);
				}
			}
			return;
		}
		case Kind3D::Helix:
		{
			if (radius <= 1.0e-3f || height <= 1.0e-3f) return;
			XMVECTOR x, y, z;
			AxisBasis(s.axis, x, y, z);
			constexpr int kPoints = 40;
			std::vector<XMVECTOR> pts(kPoints);
			std::vector<float> hw(kPoints), al(kPoints);
			const float spinAngle = s.spin * (s.oneFrame ? time : s.age);
			for (int strand = 0; strand < s.strands; ++strand)
			{
				const float offset = s.phase + DirectX::XM_2PI * static_cast<float>(strand) / static_cast<float>(s.strands);
				for (int i = 0; i < kPoints; ++i)
				{
					const float u = static_cast<float>(i) / static_cast<float>(kPoints - 1);
					const float ang = offset + spinAngle + DirectX::XM_2PI * s.turns * u;
					const float rr = radius * (1.0f - 0.35f * u);
					pts[i] = XMVectorAdd(center, XMVectorAdd(XMVectorScale(y, height * u),
						XMVectorAdd(XMVectorScale(x, std::cos(ang) * rr), XMVectorScale(z, std::sin(ang) * rr))));
					const float taper = Saturate(u / 0.08f) * Saturate((1.0f - u) / 0.15f);
					float mask = 1.0f;
					if (s.reveal)
					{
						mask = RevealMask(u, t);
					}
					else if (s.bands > 0.0f)
					{
						// 光の塊が帯に沿って流れる（scroll の符号で昇る・下がる）。
						const float wave = 0.5f + 0.5f * std::cos(DirectX::XM_2PI * (u * s.bands - time * s.scroll));
						mask = 0.25f + 0.75f * wave * wave * wave;
					}
					hw[i] = width * 0.5f * (0.4f + 0.6f * taper);
					al[i] = a * taper * mask;
				}
				// 本数ごとに色の流れを逆にして、2色の帯がより合わさって昇るように見せる。
				if (strand % 2 == 0) BuildRibbon(meshBuild[Tex3DBeam], pts, hw, al, rgb, rgbFar);
				else BuildRibbon(meshBuild[Tex3DBeam], pts, hw, al, rgbFar, rgb);
			}
			return;
		}
		case Kind3D::Arc:
		{
			constexpr int kPoints = 28;
			const XMVECTOR from = center;
			const XMVECTOR to = V3(s.target);
			const XMVECTOR control = XMVectorAdd(XMVectorScale(XMVectorAdd(from, to), 0.5f), XMVectorSet(0.0f, s.arch * 2.0f, 0.0f, 0.0f));
			std::vector<XMVECTOR> pts(kPoints);
			std::vector<float> hw(kPoints), al(kPoints);
			for (int i = 0; i < kPoints; ++i)
			{
				const float u = static_cast<float>(i) / static_cast<float>(kPoints - 1);
				const float v = 1.0f - u;
				pts[i] = XMVectorAdd(XMVectorAdd(XMVectorScale(from, v * v), XMVectorScale(control, 2.0f * u * v)), XMVectorScale(to, u * u));
				const float mask = s.reveal ? RevealMask(u, t) : 1.0f;
				hw[i] = width * 0.5f * (0.6f + 0.4f * mask);
				al[i] = a * mask;
			}
			BuildRibbon(meshBuild[Tex3DBeam], pts, hw, al, rgb, rgbFar);
			return;
		}
		case Kind3D::RimArc:
		{
			if (radius <= 1.0e-3f) return;
			XMVECTOR x, y, z;
			AxisBasis(s.axis, x, y, z);
			constexpr int kPoints = 16;
			std::vector<XMVECTOR> pts(kPoints);
			std::vector<float> hw(kPoints), al(kPoints);
			for (int i = 0; i < kPoints; ++i)
			{
				const float u = static_cast<float>(i) / static_cast<float>(kPoints - 1); // 0 = 先端, 1 = 尾
				const float ang = s.phase - s.sweep * u;
				pts[i] = XMVectorAdd(center, XMVectorAdd(XMVectorScale(x, std::cos(ang) * radius), XMVectorScale(z, -std::sin(ang) * radius)));
				const float tail = (1.0f - u);
				hw[i] = width * 0.5f * (0.35f + 0.65f * tail);
				al[i] = a * tail * tail * Saturate(u / 0.06f + 0.4f);
			}
			BuildRibbon(meshBuild[Tex3DBeam], pts, hw, al, rgb, rgbFar);
			return;
		}
		case Kind3D::Ribbon:
		{
			const size_t n = s.points.size();
			if (n < 2) return;
			std::vector<XMVECTOR> pts(n);
			std::vector<float> hw(n), al(n);
			for (size_t i = 0; i < n; ++i)
			{
				pts[i] = V3(s.points[i]);
				const float k = i < s.pointAlpha.size() ? s.pointAlpha[i] : 1.0f;
				hw[i] = width * 0.5f * (0.3f + 0.7f * k);
				al[i] = a * k;
			}
			BuildRibbon(meshBuild[Tex3DBeam], pts, hw, al, rgb, rgbFar);
			return;
		}
		case Kind3D::Billboard:
		{
			MeshBuild& m = meshBuild[Tex3DGlow];
			if (radius <= 1.0e-3f || !Room(m, 4, 6)) return;
			const XMVECTOR right = XMVectorScale(V3(camRight), radius * 0.5f);
			const XMVECTOR up = XMVectorScale(V3(camUp), radius * 0.5f);
			const uint32_t i0 = AddVertex(m, XMVectorSubtract(XMVectorSubtract(center, right), up), 0.0f, 1.0f, rgb, a);
			AddVertex(m, XMVectorSubtract(XMVectorAdd(center, right), up), 1.0f, 1.0f, rgb, a);
			AddVertex(m, XMVectorAdd(XMVectorAdd(center, right), up), 1.0f, 0.0f, rgb, a);
			AddVertex(m, XMVectorAdd(XMVectorSubtract(center, right), up), 0.0f, 0.0f, rgb, a);
			AddQuad(m, i0, i0 + 1u, i0 + 2u, i0 + 3u);
			return;
		}
		}
	}

	Texture* EnsureTexture3D(int index)
	{
		if (index < 0 || index >= Tex3DCount) return nullptr;
		const size_t i = static_cast<size_t>(index);
		if (textures3D[i]) return textures3D[i].get();
		if (texture3DFailed[i]) return nullptr;
		try
		{
			auto texture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(kTexture3DPaths[index]));
			if (!texture)
			{
				texture3DFailed[i] = true;
				return nullptr;
			}
			textures3D[i] = texture;
			return texture.get();
		}
		catch (...)
		{
			texture3DFailed[i] = true;
			return nullptr;
		}
	}

	// 毎フレーム1回、全部の形から頂点を組んで GPU の動的メッシュへ書く。Draw では描くだけ。
	void BuildMeshes3D()
	{
		meshReady.fill(false);
		for (auto& m : meshBuild)
		{
			m.vertices.clear();
			m.indices.clear();
		}
		if (shapes3D.empty() || presentationAlpha <= 0.002f || !Enabled3D()) return;

		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return;
		const auto& cm = camera->GetCameraMatrix();
		eye = XMFLOAT3(cm._41, cm._42, cm._43);
		camRight = XMFLOAT3(cm._11, cm._12, cm._13);
		camUp = XMFLOAT3(cm._21, cm._22, cm._23);

		for (const Shape3D& s : shapes3D)
		{
			if (s.delay > 0.0f) continue;
			BuildShape(s);
		}

		for (int tex = 0; tex < Tex3DCount; ++tex)
		{
			MeshBuild& m = meshBuild[static_cast<size_t>(tex)];
			if (m.indices.empty()) continue;
			if (!EnsureTexture3D(tex)) continue;
			auto& polygon = polygons3D[static_cast<size_t>(tex)];
			try
			{
				if (!polygon) polygon = std::make_shared<Polygon3D>();
				if (!polygon->HasDynamicCustomMesh() && !polygon->CreateDynamicCustomMesh(kMaxVertices3D, kMaxIndices3D))
				{
					continue;
				}
				meshReady[static_cast<size_t>(tex)] = polygon->UpdateDynamicCustomMesh(m.vertices, m.indices);
			}
			catch (...)
			{
				meshReady[static_cast<size_t>(tex)] = false;
			}
		}
	}

	bool HasMeshes3D() const
	{
		for (bool ready : meshReady)
		{
			if (ready) return true;
		}
		return false;
	}

	void Draw3D()
	{
		auto& shader = ShaderManager::Instance().Standard();
		if (shader.IsShadowPass() || shader.IsVelocityPass()) return;
		for (int tex = 0; tex < Tex3DCount; ++tex)
		{
			const size_t i = static_cast<size_t>(tex);
			if (!meshReady[i] || !polygons3D[i] || !textures3D[i]) continue;
			polygons3D[i]->SetExternalTexture(textures3D[i].get());
			// UnlitTrail（アルファブレンド・深度テストあり・深度書き込みなし）。頂点はワールド座標なので world は単位行列。
			shader.DrawVfxFlipbook(*polygons3D[i], DirectX::XMMatrixIdentity(), XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f),
				DirectX::XMFLOAT2(1.0f, 1.0f), DirectX::XMFLOAT2(0.0f, 0.0f), false, 0, 0.0f);
		}
	}

	void Simulate3D(float dt)
	{
		for (Shape3D& s : shapes3D)
		{
			if (s.oneFrame) continue;
			if (s.delay > 0.0f)
			{
				s.delay -= dt;
				continue;
			}
			s.age += dt;
		}
		shapes3D.erase(std::remove_if(shapes3D.begin(), shapes3D.end(),
			[](const Shape3D& s) { return !s.oneFrame && s.age >= s.life; }), shapes3D.end());
	}

	// 前のフレームに出した「このフレームだけ」の形を捨てる。観察の前に呼ぶ。
	void BeginFrame3D()
	{
		shapes3D.erase(std::remove_if(shapes3D.begin(), shapes3D.end(),
			[](const Shape3D& s) { return s.oneFrame; }), shapes3D.end());
	}

	// ---------------- ギミックごとの演出 ----------------
	// 鍵を拾った（宝物を手に入れた）:
	// 背後に鍵穴の紋章がぽんと開き、拾った鍵そのものがくるりと回って空へ昇る。
	// まわりへは宝石が裏返りながらこぼれ、小さな鍵も一緒に弾ける。余韻は宝石のきらめき。
	void FxKeyPickup(const XMFLOAT3& at, const XMFLOAT3& color)
	{
		const XMFLOAT3 white(1.0f, 0.97f, 0.88f);
		Single(TexGlow, at, 0.8f, 2.4f, 0.40f, color, 0.55f, 1.7f);
		Emblem(TexKeyhole, at, 0.5f, 1.9f, 0.60f, color, 0.85f, 1.6f, 0.0f, 0.35f);
		// 拾った鍵: 大きく出て、回りながら上へ抜けて小さくなる。
		Particle& key = Emblem(TexKeyIcon, at, 1.3f, 0.35f, 0.75f, white, 1.0f, 1.9f, 7.5f, 3.2f);
		key.drag = 0.9f;
		key.fadeIn = 0.02f;
		DoubleRing(at, 0.8f, 0.45f, color, false);
		Pieces(TexGem, 12, at, 0.2f, 2.2f, 5.0f, 0.35f, 4.5f, 0.7f, 1.1f, 0.30f, color, 1.7f, 9.0f, 1.5f);
		Pieces(TexKeyIcon, 5, at, 0.2f, 2.0f, 4.0f, 0.5f, 4.0f, 0.6f, 0.9f, 0.28f, color, 1.5f, 0.0f, 6.0f);
		Burst(TexGlint, 10, at, 0.2f, 2.0f, 4.5f, 0.3f, 1.5f, 0.4f, 0.7f, 0.22f, 0.0f, white, 1.8f);
		EchoOf(TexGem, at, 8, 1.4f, 0.3f, 0.7f, 0.42f, color);
		Flourish(at, 0.9f, color, TexGem, color, 1.0f);
		// 宝石が光の粒と一緒に、しばらく漂ってきらめく。
		Motes(TexGem, at, 6, 1.4f, 0.22f, color, 1.6f, 1.6f);

		if (Enabled3D())
		{
			// 3D: 鍵から光の柱が立ち、向きの違う3本の輪がジャイロのように広がる。奥行きのある閃光を足元まで落とす。
			Pillar3D(XMFLOAT3(at.x, at.y - 0.6f, at.z), 0.45f, 0.15f, 0.6f, 4.5f, 0.7f, color, 0.85f, 2.4f, 3.0f, 2.5f);
			for (int i = 0; i < 3; ++i)
			{
				const float tilt = 0.5f + 0.35f * static_cast<float>(i);
				const float yaw = Rand(0.0f, DirectX::XM_2PI);
				const XMFLOAT3 normal(std::sin(tilt) * std::cos(yaw), std::cos(tilt), std::sin(tilt) * std::sin(yaw));
				Ring3D(at, normal, 0.15f, 1.3f + 0.35f * static_cast<float>(i), 0.14f, 0.03f, 0.55f + 0.1f * static_cast<float>(i),
					color, 0.9f, 2.2f, 0.04f * static_cast<float>(i));
			}
			Glow3D(at, 0.6f, 3.0f, 0.35f, color, 0.9f, 2.4f);
			Glow3D(at, 0.3f, 1.2f, 0.6f, XMFLOAT3(1.0f, 1.0f, 1.0f), 0.8f, 2.0f);
		}
	}

	// 鎖が外れた: 箱の大きさに合わせて、後光・2重の輪・流れ星・破片が弾け、土煙が立ち、余韻が瞬く。
	void FxChainUnlock(const XMFLOAT3& center, float size, const XMFLOAT3& groundAt, const XMFLOAT3& color)
	{
		// 鎖が「ちぎれる」: 白熱の閃きから、切れた鎖の輪と金属片が重さを持って弾け飛び、
		// オレンジの火花が筋を引いて落ちる。最後は土煙。光のきらめきは使わず、金属の手触りにする。
		const float s = std::clamp(size, 0.6f, 2.2f);
		const XMFLOAT3 hot(1.0f, 0.86f, 0.62f);
		Single(TexGlow, center, s * 0.8f, s * 2.4f, 0.30f, kSparkOrange, 0.6f, 1.9f);
		Single(TexImpact, center, s * 0.8f, s * 1.9f, 0.20f, hot, 1.0f, 1.4f);
		DoubleRing(groundAt, s * 1.2f, 0.7f, color, true);
		Pieces(TexChainBroken, 6, center, s * 0.3f, 3.0f, 6.0f, 0.45f, 9.0f, 0.8f, 1.2f, s * 0.42f, kMetal, 1.15f, 0.0f, 8.0f);
		Pieces(TexChainLink, 6, center, s * 0.3f, 2.5f, 5.0f, 0.5f, 9.0f, 0.8f, 1.2f, s * 0.36f, kMetal, 1.1f, 10.0f, 4.0f);
		Pieces(TexMetalShard, 14, center, s * 0.4f, 3.5f, 7.5f, 0.25f, 10.0f, 0.5f, 0.9f, s * 0.22f, kMetal, 1.2f, 0.0f, 12.0f);
		Streaks(center, 24, 7.0f, 11.0f, 0.35f, 9.0f, 0.42f, kSparkOrange, 2.0f, TexSpark);
		// 少し遅れて、2度目の細かい火花がはじける（ちぎれた余韻）。
		for (int i = 0; i < Count(14.0f); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.4f);
			const float v = Rand(4.0f, 7.0f);
			p.anchor = center;
			p.offset = XMFLOAT2(dir.x * s * 0.3f, dir.y * s * 0.3f);
			p.velocity = XMFLOAT2(dir.x * v, dir.y * v);
			p.gravity = 9.0f;
			p.drag = 2.6f;
			p.life = Rand(0.35f, 0.55f);
			p.delay = Rand(0.12f, 0.3f);
			p.size0 = 0.30f;
			p.size1 = 0.08f;
			p.color0 = WithAlpha(XMFLOAT3(1.0f, 0.82f, 0.45f), 1.0f, 2.0f);
			p.color1 = WithAlpha(kSparkOrange, 0.0f, 1.6f);
			p.texture = TexSpark;
			p.alignToVelocity = true;
			p.stretch = 0.35f;
			p.fadeIn = 0.02f;
		}
		// 赤く焼けた火の粉が、ゆっくり落ちながら冷めていく。
		for (int i = 0; i < Count(16.0f); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.6f);
			const float v = Rand(1.0f, 3.0f);
			p.anchor = center;
			p.velocity = XMFLOAT2(dir.x * v, dir.y * v);
			p.gravity = 1.6f;
			p.drag = 1.8f;
			p.life = Rand(0.9f, 1.5f);
			p.delay = Rand(0.0f, 0.25f);
			p.size0 = Rand(0.10f, 0.16f);
			p.size1 = 0.04f;
			p.swayAmplitude = Rand(0.1f, 0.25f);
			p.swayFrequency = Rand(2.0f, 3.5f);
			p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
			p.color0 = WithAlpha(XMFLOAT3(1.0f, 0.75f, 0.35f), 1.0f, 2.2f);
			p.color1 = WithAlpha(XMFLOAT3(1.0f, 0.30f, 0.10f), 0.0f, 1.4f);
			p.texture = TexDot;
		}
		// 切れた鎖の破片に、金属の照り返しが一瞬走る。
		Burst(TexGlint, 10, center, s * 0.5f, 2.0f, 5.0f, 0.3f, 6.0f, 0.4f, 0.7f, 0.24f, 0.0f, XMFLOAT3(1.0f, 0.98f, 0.92f), 1.9f);
		Flourish(center, s * 0.9f, color, TexGlint, kSparkOrange, 0.8f);
		Puff(groundAt, s * 0.7f, 12, kDust, 0.45f, s * 1.0f, 0.7f);

		if (Enabled3D())
		{
			// 3D: 箱の足元から光の柱が昇り、箱の中心で閃光が広がる。
			Pillar3D(groundAt, s * 1.1f, s * 0.6f, s * 0.6f, s * 4.0f, 0.8f, color, 0.7f, 2.2f, 4.0f, 3.0f);
			Glow3D(center, s * 1.0f, s * 4.0f, 0.45f, color, 0.85f, 2.4f);
			for (int i = 0; i < 2; ++i)
			{
				const float yaw = Rand(0.0f, DirectX::XM_2PI);
				const XMFLOAT3 normal(std::sin(0.9f) * std::cos(yaw), std::cos(0.9f), std::sin(0.9f) * std::sin(yaw));
				Ring3D(center, normal, s * 0.3f, s * 2.4f, s * 0.2f, s * 0.04f, 0.6f, color, 0.8f, 2.2f, 0.05f * static_cast<float>(i));
			}
		}
	}

	// 鍵が足りないまま近づいた: 灰色の小さな土煙で「開かない」を伝える。
	void FxChainDenied(const XMFLOAT3& at, float size)
	{
		// 鎖の輪がガチャッと揺れて、鈍い火花が少し散るだけ（開かない）。
		Particle& link = Emblem(TexChainLink, at, 0.55f, 0.5f, 0.35f, XMFLOAT3(1.0f, 0.55f, 0.45f), 0.9f, 1.2f, 0.0f, 0.0f);
		link.rotation = 0.35f;
		link.spin = -2.0f;
		Puff(at, (std::max)(0.3f, size * 0.3f), 4, kDust, 0.35f, 0.6f, 0.3f);
		Streaks(at, 5, 2.5f, 4.0f, 0.3f, 8.0f, 0.22f, XMFLOAT3(0.75f, 0.55f, 0.45f), 1.1f, TexSpark);
		if (Enabled3D())
		{
			// 3D: 箱のまわりで輪が縮んで「閉じたまま」を伝える。
			Ring3D(at, XMFLOAT3(0.0f, 1.0f, 0.0f), size * 1.6f, size * 0.9f, 0.10f, 0.04f, 0.3f, XMFLOAT3(1.0f, 0.35f, 0.25f), 0.8f, 1.8f);
		}
	}

	// 解放ゾーンが起動した: 足元の円から光の柱が立ち、輪が広がって、
	// 光の粒が円から鎖へ向かって走る（どの鎖を外したのかが目で追える）。
	void FxZoneActivate(const XMFLOAT3& ground, float radius, const XMFLOAT3& chainAt, bool hasChain, const XMFLOAT3& color)
	{
		const float r = std::clamp(radius, 0.4f, 3.0f);
		const XMFLOAT3 chest(ground.x, ground.y + 0.9f, ground.z);
		// 足元に魔法陣が回りながら開き、陣からルーン文字が浮かび上がる。胸の高さにも小さな陣が立つ。
		Single(TexGlow, chest, r * 0.7f, r * 2.0f, 0.45f, color, 0.5f, 1.7f);
		{
			Particle& circle = Emblem(TexMagicCircle, XMFLOAT3(ground.x, ground.y + 0.04f, ground.z), r * 1.2f, r * 2.9f, 1.1f, color, 1.0f, 1.8f, 0.9f, 0.0f);
			circle.flat = true;
			circle.drag = 0.0f;
		}
		Emblem(TexMagicCircle, chest, r * 0.4f, r * 1.6f, 0.7f, color, 0.8f, 1.7f, -1.6f, 0.0f);
		DoubleRing(ground, r * 1.0f, 0.6f, color, true);
		static const int kRunes[3] = { TexRune0, TexRune1, TexRune2 };
		for (int i = 0; i < Count(16.0f); ++i)
		{
			Rising(kRunes[i % 3], ground, r * 0.9f, 2.2f, 1.1f, 0.30f, color, 1.0f, 1.8f);
		}
		// ルーンが陣のまわりを渦を巻いて舞い上がり、少し遅れて2つ目の陣が逆回りに開く。
		Spiral(kRunes[1], chest, 8, r * 0.4f, 2.6f, 0.30f, color, 1.8f, 1.0f);
		{
			Particle& second = Emblem(TexMagicCircle, XMFLOAT3(ground.x, ground.y + 0.06f, ground.z), r * 0.8f, r * 2.2f, 0.9f, color, 0.7f, 1.7f, -1.4f, 0.0f);
			second.flat = true;
			second.drag = 0.0f;
			second.delay = 0.25f;
		}
		for (int i = 0; i < Count(14.0f); ++i) Rising(TexDot, ground, r * 1.0f, 2.8f, 1.3f, 0.14f, color, 1.0f, 1.8f);
		Flourish(chest, r * 0.7f, color, kRunes[2], color, 0.9f);

		if (Enabled3D())
		{
			// 3D: 円から光の柱が噴き上がり（太い柱が細く高く伸びる）、地面を衝撃波が走る。
			Pillar3D(ground, r * 0.95f, r * 0.35f, 0.4f, 7.0f, 0.95f, color, 0.85f, 2.4f, 5.0f, 3.5f);
			Pillar3D(ground, r * 1.0f, r * 1.25f, 1.2f, 0.2f, 0.6f, XMFLOAT3(1.0f, 1.0f, 1.0f), 0.5f, 2.0f);
			GroundRing3D(ground, r * 0.9f, r * 2.6f, 0.45f, 0.06f, 0.7f, color, 0.9f, 2.4f);
			Helix3D(ground, XMFLOAT3(0.0f, 1.0f, 0.0f), r * 0.9f, r * 0.5f, 0.5f, 4.5f, 1.5f, 3, 0.16f, 0.9f, color, 0.95f, 3.0f, true);
			Glow3D(chest, r * 0.8f, r * 3.2f, 0.4f, color, 0.8f, 2.2f);
		}

		if (!hasChain) return;
		if (Enabled3D())
		{
			// 3D: 円から鎖まで光の弧が走る。先端が鎖へ届く頃に鎖が弾ける。
			Arc3D(chest, chainAt, 1.2f, 0.28f, 0.75f, color, 1.0f);
			Arc3D(chest, chainAt, 0.7f, 0.14f, 0.7f, XMFLOAT3(1.0f, 1.0f, 1.0f), 0.8f, 0.05f);
			Glow3D(chainAt, 0.5f, 2.6f, 0.5f, color, 0.9f, 2.4f, 0.3f);
		}
		// 円の中心から鎖まで、少しずつ遅らせて光を並べる。先頭が鎖へ届く頃に鎖が弾ける。
		constexpr int kSteps = 14;
		for (int i = 1; i <= kSteps; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(kSteps);
			const float arc = std::sin(t * DirectX::XM_PI) * 0.6f; // 少し山なりにして直線の硬さを消す
			Particle& p = Spawn();
			p.anchor = XMFLOAT3(
				chest.x + (chainAt.x - chest.x) * t,
				chest.y + (chainAt.y - chest.y) * t + arc,
				chest.z + (chainAt.z - chest.z) * t);
			p.delay = t * 0.32f;
			p.life = 0.45f;
			p.size0 = 0.55f;
			p.size1 = 0.05f;
			p.spin = Rand(-3.0f, 3.0f);
			p.color0 = WithAlpha(color, 1.0f, 2.0f);
			p.color1 = WithAlpha(color, 0.0f, 2.0f);
			// 円から鎖へ、ルーン文字が列になって走る。
			p.texture = (i % 2 == 0) ? kRunes[(i / 2) % 3] : TexGlint;
			p.size0 = (i % 2 == 0) ? 0.42f : 0.5f;
			p.fadeIn = 0.05f;
		}
	}

	// 解放ゾーンに鍵が足りないまま入った: 円の色を拒否色にした小さな火花と煙で「まだ」を伝える。
	void FxZoneDenied(const XMFLOAT3& ground, float radius, const XMFLOAT3& deniedColor)
	{
		const XMFLOAT3 at(ground.x, ground.y + 0.3f, ground.z);
		// 魔法陣が拒否色で一瞬だけ浮かび、内へしぼんで消える。ルーンが崩れて落ちる。
		{
			Particle& circle = Emblem(TexMagicCircle, XMFLOAT3(ground.x, ground.y + 0.04f, ground.z), radius * 2.0f, radius * 1.1f, 0.40f, deniedColor, 0.85f, 1.4f, -2.5f, 0.0f);
			circle.flat = true;
			circle.drag = 0.0f;
		}
		Pieces(TexRune1, 4, at, radius * 0.4f, 0.4f, 1.0f, 0.7f, 5.0f, 0.4f, 0.6f, 0.24f, deniedColor, 1.2f, 0.0f, 3.0f);
		Puff(at, (std::max)(0.3f, radius * 0.4f), 4, kDust, 0.35f, 0.55f, 0.35f);
		if (Enabled3D())
		{
			// 3D: 円の縁の光の幕が拒否色で一瞬立ち、輪が内へ縮む。
			Pillar3D(ground, radius, radius, 0.9f, 0.5f, 0.35f, deniedColor, 0.7f, 2.0f);
			GroundRing3D(ground, radius * 1.15f, radius * 0.6f, 0.12f, 0.05f, 0.35f, deniedColor, 0.9f, 2.0f);
		}
	}

	// 太陽の方向（シーンから太陽へ向かう単位ベクトル）。sys_SolarCell / sys_Player と同じ取り方。
	// 光の筋を太陽の方から差し込ませるのに使う。地平線より下でも、筋が地面へ潜らないよう少し上へ向ける。
	static XMFLOAT3 SceneToSun()
	{
		const auto& light = ShaderManager::Instance().Standard().GetLightData();
		XMFLOAT3 d(0.0f, 0.0f, 0.0f);
		if (light.lightCount > 0) d = XMFLOAT3(-light.lights[0].position.x, -light.lights[0].position.y, -light.lights[0].position.z);
		if (d.x * d.x + d.y * d.y + d.z * d.z < 1.0e-8f) d = XMFLOAT3(light.skySunDirection.x, light.skySunDirection.y, light.skySunDirection.z);
		if (d.x * d.x + d.y * d.y + d.z * d.z < 1.0e-8f) d = XMFLOAT3(0.35f, 0.72f, -0.45f);
		float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
		d = XMFLOAT3(d.x / len, d.y / len, d.z / len);
		if (d.y < 0.25f)
		{
			d.y = 0.25f;
			len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
			d = XMFLOAT3(d.x / len, d.y / len, d.z / len);
		}
		return d;
	}

	// 日向装置が起動した（日向でON）:
	// 2D: 暖かい光が灯り、後光が回って、光の粒が立ちのぼる。
	// 3D: 太陽の方から光の筋が差し込んで装置に届き、地面に光の輪が広がる。
	//     装置から陽の光が四方へ弧を描いて飛び、光の螺旋が巻き上がる。
	// sunlit=false は「日陰でON」の装置。同じ組み立てを月光のような青白い色で出し、光の筋は出さない。
	void FxSolarOn(const XMFLOAT3& at, const XMFLOAT3& ground, const XMFLOAT3& sun, bool sunlit)
	{
		const XMFLOAT3 main = sunlit ? kWarm : kShadeBlue;
		const XMFLOAT3 accent = sunlit ? kGold : XMFLOAT3(0.75f, 0.82f, 1.0f);
		Single(TexGlow, at, 1.0f, 3.2f, 0.6f, main, 0.7f, 2.0f);
		if (sunlit)
		{
			// 日向: 太陽の紋章がゆっくり回りながら昇り、太陽から装置への線上にレンズの六角形の光が並ぶ。
			// 陽だまりの粒（陽炎）が立ちのぼる。
			Emblem(TexSun, at, 0.8f, 2.6f, 0.9f, accent, 1.0f, 1.8f, 0.6f, 0.25f);
			Single(TexSparkle, at, 1.8f, 0.3f, 0.35f, XMFLOAT3(1.0f, 0.97f, 0.86f), 0.9f, 2.0f);
			const float flareSizes[4] = { 0.55f, 0.32f, 0.75f, 0.24f };
			const float flareSteps[4] = { 0.9f, 1.5f, 2.3f, 3.0f };
			for (int i = 0; i < 4; ++i)
			{
				Particle& flare = Emblem(TexFlareHex, at, flareSizes[i] * 0.6f, flareSizes[i], 0.8f, (i % 2 == 0) ? accent : main, 0.45f, 1.5f, 0.0f, 0.0f);
				// 画面の左下へずらして並べる（太陽の光がレンズに入った時の「ゴースト」）。
				flare.offset = XMFLOAT2(-0.62f * flareSteps[i], -0.42f * flareSteps[i]);
				flare.delay = 0.04f * static_cast<float>(i);
				flare.rotation = 0.26f;
			}
			for (int i = 0; i < Count(20.0f); ++i) Rising(TexDot, at, 0.9f, 2.0f, 1.5f, 0.16f, accent, 0.9f, 1.6f);
			// 太陽の紋章の外に、光の輪が少し遅れてもう1つ回り、陽だまりの粒がしばらく漂う。
			Particle& corona = Emblem(TexSun, at, 1.6f, 3.4f, 1.1f, main, 0.35f, 1.6f, -0.35f, 0.15f);
			corona.delay = 0.15f;
			Flourish(at, 0.9f, main, TexGlint, accent, 1.0f);
		}
		else
		{
			// 日陰: 三日月がふっと浮かび、星くずが静かに降る。
			Emblem(TexMoon, at, 0.7f, 1.8f, 1.0f, kMoonWhite, 1.0f, 1.7f, -0.3f, 0.3f);
			for (int i = 0; i < Count(14.0f); ++i)
			{
				Particle& p = Spawn();
				p.anchor = at;
				p.offset = XMFLOAT2(Rand(-1.4f, 1.4f), Rand(0.6f, 1.6f));
				p.velocity = XMFLOAT2(Rand(-0.1f, 0.1f), Rand(-0.6f, -0.3f));
				p.life = Rand(0.8f, 1.3f);
				p.delay = Rand(0.0f, 0.4f);
				p.size0 = Rand(0.16f, 0.26f);
				p.size1 = p.size0 * 0.3f;
				p.spin = Rand(-1.5f, 1.5f);
				p.color0 = WithAlpha(kMoonWhite, 1.0f, 1.7f);
				p.color1 = WithAlpha(kMoonWhite, 0.0f, 1.7f);
				p.texture = TexGlint;
				p.fadeIn = 0.25f;
			}
			Flourish(at, 0.8f, kShadeBlue, TexSparkle, kMoonWhite, 0.8f);
		}
		if (!Enabled3D())
		{
			DoubleRing(at, 1.1f, 0.6f, main, false);
			return;
		}
		DoubleRing(ground, 1.1f, 0.6f, main, true);

		const XMFLOAT3 up(0.0f, 1.0f, 0.0f);
		if (sunlit)
		{
			// 太陽の方から差し込む光の筋。太く明るく立ってから、細く落ち着く（そのあとは常駐の筋へ引き継ぐ）。
			Shape3D& shaft = Pillar3D(at, 0.15f, 0.42f, 9.0f, 9.0f, 0.9f, kWarm, 0.75f, 2.6f, 7.0f, -2.2f);
			shaft.axis = sun;
			shaft.fadeIn = 0.02f;
			Shape3D& core = Pillar3D(at, 0.05f, 0.14f, 9.0f, 9.0f, 0.6f, XMFLOAT3(1.0f, 0.95f, 0.8f), 0.9f, 3.0f);
			core.axis = sun;
			core.fadeIn = 0.0f;
		}
		else
		{
			// 日陰でON: 装置のまわりへ青白い光の幕が降りる。
			Pillar3D(ground, 0.9f, 0.6f, 2.4f, 0.4f, 0.8f, main, 0.55f, 2.0f, 4.0f, -1.2f);
		}

		// 地面: 衝撃の輪が2重に広がり、足元が一瞬明るくなる。
		GroundRing3D(ground, 0.3f, 2.6f, 0.22f, 0.03f, 0.75f, main, 0.95f, 2.2f);
		GroundRing3D(ground, 0.2f, 1.7f, 0.10f, 0.02f, 0.65f, accent, 0.8f, 2.2f, 0.12f);
		Disc3D(ground, 0.4f, 1.4f, 0.5f, main, 0.55f, 1.8f);

		// 陽の光が装置から8方向へ弧を描いて飛ぶ（太陽の紋章が開くように）。
		const float base = Rand(0.0f, DirectX::XM_2PI);
		for (int k = 0; k < 8; ++k)
		{
			const float ang = base + DirectX::XM_2PI * static_cast<float>(k) / 8.0f;
			const float len = (k % 2 == 0) ? 1.7f : 1.2f;
			const XMFLOAT3 to(at.x + std::cos(ang) * len, ground.y + 0.15f, at.z + std::sin(ang) * len);
			Arc3D(at, to, 0.45f, (k % 2 == 0) ? 0.09f : 0.06f, 0.55f, accent, 0.9f, 0.02f * static_cast<float>(k % 4));
		}
		// 装置の上で、太陽の輪が開く。
		Ring3D(XMFLOAT3(at.x, at.y + 0.25f, at.z), up, 0.2f, 1.0f, 0.12f, 0.02f, 0.6f, accent, 0.9f, 2.4f);
		Ring3D(at, XMFLOAT3(0.0f, 1.0f, 0.0f), 0.3f, 2.2f, 0.25f, 0.04f, 0.6f, main, 0.85f, 2.2f);
		// 根元から光が螺旋に巻き上がる。
		Helix3D(ground, up, 0.75f, 0.25f, 0.5f, 2.6f, 1.6f, 3, 0.07f, 0.9f, accent, 0.85f, 3.0f, true);
		Glow3D(at, 1.0f, 4.0f, 0.5f, main, 0.8f, 2.4f);
	}

	// 日向装置が止まった（日向でONの装置が日陰に入った）:
	// 2D: 青い煙がふっと消える。
	// 3D: 差し込んでいた光の筋が細くしぼんで切れ、地面の光の輪が内へ縮んで消える。
	void FxSolarOff(const XMFLOAT3& at, const XMFLOAT3& ground, const XMFLOAT3& sun, bool wasSunlit)
	{
		// 太陽の紋章が色を失いながら沈んで小さくなり、青い煙がふっと残る。
		Emblem(TexSun, at, 1.4f, 0.3f, 0.6f, XMFLOAT3(0.70f, 0.66f, 0.60f), 0.8f, 1.0f, -1.2f, -0.6f);
		Puff(at, 0.5f, 8, kShadeBlue, 0.45f, 0.9f, 0.5f);
		if (!Enabled3D())
		{
			Single(TexRing, at, 2.4f, 0.2f, 0.45f, kShadeBlue, 0.9f, 1.1f);
			return;
		}
		Single(TexRing, at, 1.6f, 0.2f, 0.35f, kShadeBlue, 0.6f, 1.1f);
		if (wasSunlit)
		{
			Shape3D& shaft = Pillar3D(at, 0.4f, 0.0f, 9.0f, 9.0f, 0.45f, kWarm, 0.5f, 2.0f, 7.0f, 2.5f);
			shaft.axis = sun;
			shaft.fadeIn = 0.0f;
		}
		GroundRing3D(ground, 1.5f, 0.15f, 0.04f, 0.14f, 0.45f, kShadeBlue, 0.85f, 1.8f);
		Disc3D(ground, 1.1f, 0.2f, 0.45f, kShadeBlue, 0.35f, 1.4f);
		Ring3D(XMFLOAT3(at.x, at.y + 0.2f, at.z), XMFLOAT3(0.0f, 1.0f, 0.0f), 0.9f, 0.1f, 0.05f, 0.1f, 0.4f, kShadeBlue, 0.7f, 1.8f);
		Glow3D(at, 1.6f, 0.4f, 0.4f, kShadeBlue, 0.45f, 1.6f);
	}

	// 動いている間の3Dの光。
	// 日向でON: 太陽の方から細い光の筋が差し続け、縞が装置へ降りてくる。足元の光の輪が呼吸し、
	//           2つの光の玉が装置のまわりを回って尾を引く。時々、光の波紋が地面に広がる。
	// 日陰でON: 光の筋の代わりに、青白い光の幕が足元でゆらぐ。
	void Ambient3DSolar(SolarPrev& prev, const XMFLOAT3& at, const XMFLOAT3& ground, const XMFLOAT3& sun, bool sunlit, float dt)
	{
		const XMFLOAT3 main = sunlit ? kWarm : kShadeBlue;
		const XMFLOAT3 accent = sunlit ? kGold : XMFLOAT3(0.75f, 0.82f, 1.0f);
		const XMFLOAT3 up(0.0f, 1.0f, 0.0f);
		const float w = prev.warm;
		const float breathe = 0.85f + 0.15f * std::sin(time * 2.1f);
		if (sunlit)
		{
			Shape3D& shaft = OneFrame(Pillar3D(at, 0.22f, 0.22f, 8.0f, 8.0f, 1.0f, kWarm, 0.20f * w * breathe, 2.1f, 6.0f, -0.7f));
			shaft.axis = sun;
			Shape3D& core = OneFrame(Pillar3D(at, 0.06f, 0.06f, 8.0f, 8.0f, 1.0f, XMFLOAT3(1.0f, 0.93f, 0.75f), 0.28f * w, 2.4f));
			core.axis = sun;
		}
		else
		{
			OneFrame(Pillar3D(ground, 0.7f, 0.7f, 0.7f, 0.7f, 1.0f, main, 0.16f * w * breathe, 1.8f, 3.0f, 0.4f));
		}
		// 足元の光の輪（2重。内側はゆっくり、外側は呼吸する）。
		OneFrame(GroundRing3D(ground, 0.75f + 0.05f * std::sin(time * 2.1f), 0.75f, 0.05f, 0.05f, 1.0f, main, 0.55f * w, 2.0f));
		OneFrame(GroundRing3D(ground, 0.48f, 0.48f, 0.025f, 0.025f, 1.0f, accent, 0.45f * w, 2.0f));
		// 装置のまわりを回る2つの光の玉。
		const float r = 0.62f;
		for (int k = 0; k < 2; ++k)
		{
			const float ang = time * 1.1f + DirectX::XM_PI * static_cast<float>(k);
			const float h = 0.05f + 0.12f * std::sin(time * 1.7f + static_cast<float>(k) * 2.3f);
			const XMFLOAT3 c(at.x, at.y + h, at.z);
			OneFrame(Glow3D(CirclePoint(c, up, r, ang), 0.32f, 0.32f, 1.0f, accent, 0.75f * w, 2.3f));
			RimArc3D(c, up, r, ang, 1.1f, 0.05f, accent, 0.55f * w, 2.1f);
		}
		OneFrame(Glow3D(at, 1.3f * breathe, 1.3f * breathe, 1.0f, main, 0.22f * w, 1.8f));
		// 時々、地面に光の波紋が広がる。
		prev.rippleTimer -= dt;
		if (prev.rippleTimer <= 0.0f)
		{
			prev.rippleTimer = 1.4f;
			GroundRing3D(ground, 0.5f, 1.6f, 0.06f, 0.01f, 1.2f, main, 0.55f * w, 1.9f);
		}
	}

	// 切り替わりを待っている間（日当たりは変わったが、遅延の時間がまだ経っていない）:
	// 足元に輪が描き足されていき、満ちると切り替わる。
	void Ambient3DSolarPending(const XMFLOAT3& ground, float progress, bool towardSunlit)
	{
		const XMFLOAT3 color = towardSunlit ? kGold : kShadeBlue;
		const XMFLOAT3 up(0.0f, 1.0f, 0.0f);
		const XMFLOAT3 c(ground.x, ground.y + 0.05f, ground.z);
		const float sweep = DirectX::XM_2PI * Saturate(progress);
		if (sweep > 0.02f) RimArc3D(c, up, 0.9f, time * 0.5f + sweep, sweep, 0.06f, color, 0.4f + 0.5f * progress, 2.2f);
		OneFrame(Glow3D(CirclePoint(c, up, 0.9f, time * 0.5f + sweep), 0.3f, 0.3f, 1.0f, color, 0.8f, 2.4f));
	}

	// 木が育って形が変わった（縮んで入れ替わった瞬間）: 葉が舞い上がり、若葉色のきらめきが弾ける。

	// 木が育つ演出は光の層が一度に何十枚も重なる。どれも出だしで最大の明るさになると、
	// 画面が1フレームで白っぽく跳ねる。そこで、この演出で出した光はすべて少し時間をかけて灯し、
	// 画面を大きく覆うやわらかな光（グロー・輪・円盤）は量を抑える。
	void FxTreeGrow(const ModelFootprint& fp, bool reachedFull)
	{
		const size_t particlesBefore = particles.size();
		const size_t shapesBefore = shapes3D.size();
		FxTreeGrowBody(fp, reachedFull);
		for (size_t i = particlesBefore; i < particles.size(); ++i)
		{
			Particle& p = particles[i];
			const bool wide = (p.texture == TexGlow || p.texture == TexRing);
			p.fadeIn = (std::max)(p.fadeIn, wide ? 0.22f : 0.12f);
			if (wide)
			{
				p.color0.w *= 0.65f;
				p.color1.w *= 0.65f;
			}
		}
		for (size_t i = shapesBefore; i < shapes3D.size(); ++i)
		{
			Shape3D& s = shapes3D[i];
			if (!s.reveal) s.fadeIn = (std::max)(s.fadeIn, 0.18f);
			if (s.kind == Kind3D::Billboard || s.kind == Kind3D::Disc) s.alpha *= 0.7f;
		}
	}

	void FxTreeGrowBody(const ModelFootprint& fp, bool reachedFull)
	{
		const float r = std::clamp(fp.radius, 0.3f, 1.6f);
		const XMFLOAT3 base = fp.bottomCenter;
		const XMFLOAT3 mid(base.x, base.y + (std::max)(0.4f, (fp.top - base.y) * 0.4f), base.z);
		// 育つ: 根元のまわりから双葉がぴょこぴょこ芽吹き、若葉が舞い上がり、綿毛がふわりと昇る。
		// 育ち切った時は、樹冠から花びらが舞う。
		DoubleRing(XMFLOAT3(base.x, base.y + 0.05f, base.z), r * 1.1f, 0.6f, kSparkGreen, true);
		// 画面の手前に描く2Dの光なので、大きく濃くすると近くで見た時に画面全体が緑にかすむ。控えめにする。
		Single(TexGlow, mid, r * 0.6f, r * 1.7f, 0.45f, kSparkGreen, 0.28f, 1.5f);
		for (int i = 0; i < Count(reachedFull ? 10.0f : 7.0f); ++i)
		{
			Particle& p = Spawn();
			const float a = Rand(0.0f, DirectX::XM_2PI);
			const float rr = Rand(r * 0.6f, r * 1.4f);
			p.anchor = XMFLOAT3(base.x + std::cos(a) * rr, base.y + 0.05f, base.z + std::sin(a) * rr);
			p.velocity = XMFLOAT2(0.0f, Rand(0.5f, 0.9f));
			p.drag = 3.0f;
			p.life = Rand(0.8f, 1.1f);
			p.delay = Rand(0.0f, 0.25f);
			p.size0 = 0.05f;
			p.size1 = Rand(0.36f, 0.48f); // 小さく出て、ぐっと大きく芽吹く
			p.rotation = Rand(-0.25f, 0.25f);
			const XMFLOAT3& sprout = Pick(kLeafPalette, kLeafWeights);
			p.color0 = WithAlpha(sprout, 1.0f, 1.3f);
			p.color1 = WithAlpha(sprout, 0.0f, 1.3f);
			p.texture = TexSprout;
			p.fadeIn = 0.05f;
		}
		for (int i = 0; i < Count(reachedFull ? 24.0f : 16.0f); ++i) FallingLeaf(mid, r * 0.7f, Pick(kLeafPalette, kLeafWeights), 0.32f, 3.0f);
		for (int i = 0; i < Count(reachedFull ? 10.0f : 6.0f); ++i)
		{
			Particle& p = Spawn();
			p.anchor = mid;
			p.offset = XMFLOAT2(Rand(-0.6f, 0.6f), Rand(-0.2f, 0.4f));
			p.velocity = XMFLOAT2(Rand(-0.3f, 0.3f), Rand(0.5f, 0.9f));
			p.gravity = -0.05f;
			p.drag = 0.6f;
			p.life = Rand(1.6f, 2.2f);
			p.size0 = Rand(0.30f, 0.40f);
			p.size1 = p.size0 * 0.8f;
			p.spin = Rand(-0.4f, 0.4f);
			p.swayAmplitude = Rand(0.25f, 0.5f);
			p.swayFrequency = Rand(0.8f, 1.4f);
			p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
			p.color0 = WithAlpha(XMFLOAT3(1.0f, 1.0f, 0.95f), 0.95f, 1.3f);
			p.color1 = WithAlpha(XMFLOAT3(1.0f, 1.0f, 0.95f), 0.0f, 1.3f);
			p.texture = TexSeed;
			p.fadeIn = 0.15f;
		}
		if (reachedFull)
		{
			const float crownY = (std::max)(fp.top - 0.2f, mid.y + 0.4f);
			const XMFLOAT3 crown(base.x, crownY, base.z);
			for (int i = 0; i < Count(22.0f); ++i)
			{
				FallingLeaf(crown, r * 1.1f, Pick(kPetalPalette, kPetalWeights), 0.26f, 2.0f, TexPetal);
				particles.back().flip = Rand(3.0f, 6.0f);
			}
			EchoOf(TexPetal, crown, 5, r * 1.6f, 0.3f, 0.8f, 0.36f, kPetalPink);
			EchoOf(TexPetal, crown, 3, r * 1.6f, 0.3f, 0.8f, 0.34f, kPetalPalette[2]);
		}
		// 若葉色の蛍のような光が、しばらく木のまわりを漂う。
		// 色は若葉色を主に、木漏れ日の金と青緑を少しずつ。
		Motes(TexDot, mid, reachedFull ? 12 : 8, r * 2.0f, 0.15f, kSparkGreen, 1.8f, 2.4f);
		Motes(TexDot, mid, reachedFull ? 6 : 4, r * 2.0f, 0.13f, kSunDapple, 1.8f, 2.4f);
		Motes(TexGlint, mid, reachedFull ? 5 : 3, r * 1.8f, 0.18f, kAqua, 1.7f, 2.2f);
		Flourish(mid, r * 0.6f, kSparkGreen, TexGlint, reachedFull ? kGold : kSparkGreen, reachedFull ? 1.1f : 0.8f);

		// 幹を光が駆け上がる（根元 → 樹冠）。粒を少しずつ遅らせて並べ、光が昇っていくように見せる。
		const float trunkH = (std::max)(0.8f, fp.top - base.y);
		const XMFLOAT3 crownC(base.x, base.y + trunkH * 0.85f, base.z);
		{
			constexpr int kSteps = 10;
			for (int i = 0; i < kSteps; ++i)
			{
				const float t = static_cast<float>(i) / static_cast<float>(kSteps - 1);
				Particle& p = Spawn();
				p.anchor = XMFLOAT3(base.x, base.y + 0.1f + trunkH * 0.8f * t, base.z);
				p.delay = 0.05f + t * 0.35f;
				p.life = 0.45f;
				p.size0 = 0.42f;
				p.size1 = 0.08f;
				p.color0 = WithAlpha(i % 3 == 0 ? XMFLOAT3(1.0f, 1.0f, 0.85f) : kSparkGreen, 1.0f, 2.0f);
				p.color1 = WithAlpha(kSparkGreen, 0.0f, 1.8f);
				p.texture = (i % 3 == 0) ? TexSparkle : TexGlint;
				p.fadeIn = 0.05f;
			}
		}
		// 光が樹冠に届いた所で、若葉が渦を巻いて弾け、樹冠のまわりに光の輪が開く。
		{
			const size_t before = particles.size();
			Spiral(TexLeaf, crownC, reachedFull ? 14 : 10, r * 0.4f, 2.6f, 0.30f, kLeafGreen, 1.2f, 1.0f);
			for (size_t i = before; i < particles.size(); ++i)
			{
				const XMFLOAT3& leaf = Pick(kLeafPalette, kLeafWeights);
				particles[i].color0 = WithAlpha(leaf, particles[i].color0.w, 1.2f);
				particles[i].color1 = WithAlpha(leaf, 0.0f, 1.2f);
				particles[i].delay += 0.4f;
				particles[i].flip = Rand(3.0f, 6.0f);
				particles[i].gravity = 0.6f;
			}
			Particle& crownRing = Emblem(TexRing, crownC, r * 0.4f, r * 3.2f, 0.6f, kSparkGreen, 0.8f, 1.7f, 0.0f, 0.0f);
			crownRing.delay = 0.42f;
			Particle& crownGlow = Emblem(TexGlow, crownC, r * 0.6f, r * 3.0f, 0.8f, reachedFull ? kGold : kSparkGreen, 0.5f, 1.7f, 0.0f, 0.0f);
			crownGlow.delay = 0.40f;
			EchoOf(TexSparkle, crownC, reachedFull ? 8 : 5, r * 1.8f, 0.5f, 1.0f, 0.5f, reachedFull ? kGold : XMFLOAT3(0.9f, 1.0f, 0.8f));
		}

		if (Enabled3D())
		{
			const XMFLOAT3 up(0.0f, 1.0f, 0.0f);
			const float height = trunkH + 0.6f;
			// 1) 根: 足元から地面を這うように、光の根が放射状に伸びる。先端に小さな光が灯る。
			const int roots = reachedFull ? 8 : 6;
			const float rootBase = Rand(0.0f, DirectX::XM_2PI);
			for (int k = 0; k < roots; ++k)
			{
				const float a = rootBase + DirectX::XM_2PI * (static_cast<float>(k) + Rand(-0.2f, 0.2f)) / static_cast<float>(roots);
				const float len = r * Rand(1.4f, 2.3f);
				const XMFLOAT3 from(base.x, base.y + 0.06f, base.z);
				const XMFLOAT3 to(base.x + std::cos(a) * len, base.y + 0.05f, base.z + std::sin(a) * len);
				const XMFLOAT3 rootColor = (k % 3 == 2) ? kAqua : kSparkGreen;
				Arc3D(from, to, 0.08f, 0.07f, 0.65f, rootColor, 0.85f, 0.02f * static_cast<float>(k % 3));
				Glow3D(to, 0.1f, 0.45f, 0.5f, (k % 2 == 0) ? kSunDapple : rootColor, 0.8f, 2.2f, 0.30f);
			}
			Disc3D(base, r * 0.4f, r * 2.0f, 0.9f, kSparkGreen, 0.45f, 1.7f);
			GroundRing3D(base, r * 0.3f, r * 2.6f, 0.16f, 0.03f, 0.7f, kSparkGreen, 0.9f, 2.2f);
			GroundRing3D(base, r * 0.2f, r * 1.8f, 0.08f, 0.02f, 0.6f, XMFLOAT3(0.9f, 1.0f, 0.8f), 0.7f, 2.2f, 0.12f);

			// 2) 幹: 若葉色の光が螺旋に巻き上がり、その内側を縞の光の幕が昇る。
			Helix3D(base, up, r * 1.3f, r * 0.7f, height * 0.6f, height, 2.0f, reachedFull ? 4 : 3,
				0.12f, 1.0f, kSparkGreen, 0.95f, 2.5f, true);
			Pillar3D(base, r * 0.75f, r * 0.55f, height * 0.3f, height, 0.9f, kSparkGreen, 0.35f, 2.0f, 5.0f, 3.0f);

			// 3) 枝: 幹の途中から樹冠の外側へ、光の枝が少し遅れて伸びる。先には蕾の光が灯る。
			const int branches = reachedFull ? 7 : 5;
			const float branchBase = Rand(0.0f, DirectX::XM_2PI);
			const XMFLOAT3 fork(base.x, base.y + trunkH * 0.5f, base.z);
			for (int k = 0; k < branches; ++k)
			{
				const float a = branchBase + DirectX::XM_2PI * static_cast<float>(k) / static_cast<float>(branches);
				const float out = r * Rand(0.9f, 1.4f);
				const XMFLOAT3 tip(base.x + std::cos(a) * out, base.y + trunkH * Rand(0.8f, 1.05f), base.z + std::sin(a) * out);
				const float delay = 0.30f + 0.04f * static_cast<float>(k);
				Arc3D(fork, tip, 0.35f, 0.06f, 0.6f, (k % 3 == 1) ? kAqua : kSparkGreen, 0.8f, delay);
				const XMFLOAT3 bud = reachedFull
					? kPetalPalette[static_cast<size_t>(k) % 4]
					: ((k % 2 == 0) ? kSunDapple : XMFLOAT3(0.85f, 1.0f, 0.7f));
				Glow3D(tip, 0.1f, 0.7f, 0.7f, bud, 0.9f, 2.4f, delay + 0.25f);
			}

			// 4) 樹冠: 光がふくらみ、水平の輪と傾いた輪が開く。
			Glow3D(crownC, r * 0.6f, r * 2.2f, 0.6f, kSparkGreen, 0.45f, 2.0f, 0.38f);
			Ring3D(crownC, up, r * 0.4f, r * 2.2f, 0.10f, 0.02f, 0.65f, kSparkGreen, 0.85f, 2.2f, 0.40f);
			{
				const float yaw = Rand(0.0f, DirectX::XM_2PI);
				const XMFLOAT3 tilt(std::sin(0.7f) * std::cos(yaw), std::cos(0.7f), std::sin(0.7f) * std::sin(yaw));
				Ring3D(crownC, tilt, r * 0.3f, r * 1.7f, 0.07f, 0.02f, 0.6f, kSunDapple, 0.7f, 2.2f, 0.46f);
			}

			if (reachedFull)
			{
				// 育ち切った: 金の柱が立ち、樹冠に金の輪がもう一つ開く。
				Shape3D& pillar = Pillar3D(base, r * 1.2f, r * 0.6f, 0.5f, height + 3.0f, 1.2f, kGold, 0.75f, 2.4f, 4.0f, 3.0f);
				pillar.delay = 0.35f;
				Ring3D(crownC, up, r * 0.6f, r * 3.2f, 0.14f, 0.03f, 0.8f, kGold, 0.9f, 2.4f, 0.55f);
				Glow3D(crownC, r * 0.5f, r * 2.2f, 0.9f, kPetalPink, 0.5f, 2.0f, 0.6f);
			}
		}
	}

	// 木が枯れた: 茶色い葉が樹冠から散り、根元に土煙が立つ。
	void FxTreeWither(const ModelFootprint& fp, float previousTop)
	{
		const float r = std::clamp(fp.radius, 0.3f, 1.6f);
		const XMFLOAT3 base = fp.bottomCenter;
		const float crownY = (std::max)(previousTop, base.y + 1.0f);
		const XMFLOAT3 crown(base.x, base.y + (crownY - base.y) * 0.7f, base.z);
		// 枯れる: 樹冠に残っていた温かな光がふっと消え、命が幹を伝って地面へ沈んでいく。
		// その後、虫食いの枯れ葉が風にあおられて散り、灰色の靄が立ちのぼる。きらきらした光は使わない。
		const XMFLOAT3 amber(0.95f, 0.62f, 0.28f);   // 消えていく命の色（くすんだ琥珀）
		const XMFLOAT3 ash(0.62f, 0.60f, 0.58f);     // 灰色の靄
		const float trunkH = (std::max)(0.8f, crownY - base.y);

		// 最後の光: 樹冠で一度だけ温かく灯り、しぼんで消える。
		Emblem(TexGlow, crown, r * 2.4f, r * 0.4f, 0.7f, amber, 0.45f, 1.5f, 0.0f, -0.3f);
		// 命が幹を下っていく: 光の粒が上から順に、根元へ向かって落ちて暗くなる。
		{
			constexpr int kSteps = 9;
			for (int i = 0; i < kSteps; ++i)
			{
				const float t = static_cast<float>(i) / static_cast<float>(kSteps - 1);
				Particle& p = Spawn();
				p.anchor = XMFLOAT3(base.x, base.y + 0.1f + trunkH * 0.75f * (1.0f - t), base.z);
				p.delay = 0.05f + t * 0.45f;
				p.life = 0.5f;
				p.size0 = 0.30f;
				p.size1 = 0.05f;
				p.velocity = XMFLOAT2(0.0f, -0.4f);
				p.color0 = WithAlpha(amber, 0.9f, 1.5f);
				p.color1 = WithAlpha(XMFLOAT3(0.4f, 0.3f, 0.25f), 0.0f, 1.0f);
				p.texture = TexDot;
				p.fadeIn = 0.1f;
			}
		}
		// 風にあおられて一度外へ飛ばされてから、回りながら落ちる枯れ葉。
		for (int i = 0; i < Count(40.0f); ++i)
		{
			FallingLeaf(crown, r * 1.4f, Pick(kDryPalette, kDryWeights), 0.34f, 2.0f, TexDryLeaf);
			Particle& p = particles.back();
			p.flip = Rand(2.0f, 5.0f);
			p.delay = Rand(0.15f, 0.5f);
			p.velocity.x *= 1.6f; // 突風
		}
		// 細かく砕けた葉のかけらが、少し遅れてぱらぱら落ちる。
		for (int i = 0; i < Count(18.0f); ++i)
		{
			FallingLeaf(crown, r * 1.6f, Pick(kDryPalette, kDryWeights), 0.14f, 1.2f, TexDryLeaf);
			Particle& p = particles.back();
			p.flip = Rand(5.0f, 9.0f);
			p.delay = Rand(0.4f, 0.9f);
			p.gravity = 1.6f;
		}
		// 命が抜けていく灰色の靄。樹冠からゆっくり立ちのぼって薄れる。
		for (int i = 0; i < Count(8.0f); ++i)
		{
			Particle& p = Spawn();
			p.anchor = crown;
			p.offset = XMFLOAT2(Rand(-0.6f, 0.6f) * r, Rand(-0.2f, 0.3f));
			p.velocity = XMFLOAT2(Rand(-0.15f, 0.15f), Rand(0.35f, 0.6f));
			p.drag = 0.5f;
			p.life = Rand(1.4f, 2.0f);
			p.delay = Rand(0.2f, 0.6f);
			p.size0 = Rand(0.5f, 0.8f) * r;
			p.size1 = p.size0 * 1.6f; // 広がりながら薄れる
			p.spin = Rand(-0.3f, 0.3f);
			p.color0 = WithAlpha(ash, 0.35f);
			p.color1 = WithAlpha(ash, 0.0f);
			p.texture = TexSmoke;
			p.fadeIn = 0.3f;
		}
		// 消えかけの火の粉のような粒が、ゆらゆら落ちながら暗くなる。
		for (int i = 0; i < Count(12.0f); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.0f);
			p.anchor = crown;
			p.offset = XMFLOAT2(dir.x * r * 1.2f, dir.y * r * 0.6f);
			p.velocity = XMFLOAT2(Rand(-0.1f, 0.1f), Rand(-0.5f, -0.2f));
			p.drag = 0.6f;
			p.life = Rand(1.0f, 1.6f);
			p.delay = Rand(0.0f, 0.4f);
			p.size0 = Rand(0.10f, 0.15f);
			p.size1 = 0.03f;
			p.swayAmplitude = Rand(0.1f, 0.3f);
			p.swayFrequency = Rand(1.0f, 2.0f);
			p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
			p.color0 = WithAlpha(amber, 0.9f, 1.4f);
			p.color1 = WithAlpha(XMFLOAT3(0.35f, 0.25f, 0.2f), 0.0f, 1.0f);
			p.texture = TexDot;
			p.fadeIn = 0.2f;
		}
		Puff(XMFLOAT3(base.x, base.y + 0.1f, base.z), r * 0.9f, 16, kDust, 0.5f, r * 1.2f, 0.7f);
		DoubleRing(XMFLOAT3(base.x, base.y + 0.05f, base.z), r * 1.2f, 0.7f, kLeafBrown, true);

		if (Enabled3D())
		{
			const XMFLOAT3 up(0.0f, 1.0f, 0.0f);
			// 1) 樹冠の最後の光が、しぼんで消える。
			Glow3D(crown, r * 2.6f, r * 0.3f, 0.6f, amber, 0.55f, 1.6f);
			// 2) 命が沈む: 幹のまわりの光の幕が、上から縮んで地面へ吸い込まれる（縞は下向きに流れる）。
			Pillar3D(base, r * 0.8f, r * 0.5f, trunkH + 0.4f, 0.05f, 0.8f, amber, 0.40f, 1.5f, 4.0f, -2.5f);
			// 3) 螺旋は逆回りに、細くなりながら消える。
			Helix3D(base, up, r * 0.9f, r * 1.3f, trunkH + 0.3f, trunkH * 0.3f, 1.6f, 2, 0.08f, 0.8f, amber, 0.55f, -2.0f, false);
			// 4) 枝先から地面へ、命の光が垂れて落ちる。
			const int drips = 6;
			const float dripBase = Rand(0.0f, DirectX::XM_2PI);
			for (int k = 0; k < drips; ++k)
			{
				const float a = dripBase + DirectX::XM_2PI * static_cast<float>(k) / static_cast<float>(drips);
				const float out = r * Rand(0.8f, 1.3f);
				const XMFLOAT3 from(base.x + std::cos(a) * out * 0.6f, base.y + trunkH * Rand(0.75f, 0.95f), base.z + std::sin(a) * out * 0.6f);
				const XMFLOAT3 to(base.x + std::cos(a) * out, base.y + 0.05f, base.z + std::sin(a) * out);
				Arc3D(from, to, 0.15f, 0.05f, 0.7f, amber, 0.55f, 0.15f + 0.05f * static_cast<float>(k));
			}
			// 5) 地面: 光の輪が外から内へ縮み、根元で消える（命が地中へ戻る）。
			GroundRing3D(base, r * 2.4f, r * 0.2f, 0.04f, 0.12f, 0.8f, amber, 0.6f, 1.6f, 0.3f);
			GroundRing3D(base, r * 1.6f, r * 0.1f, 0.03f, 0.08f, 0.7f, ash, 0.45f, 1.3f, 0.45f);
		}
	}

	// 巻き戻して枯れ木が緑の木へ戻った: 渦を巻く若葉色の光。
	void FxTreeRevive(const ModelFootprint& fp)
	{
		const float r = std::clamp(fp.radius, 0.3f, 1.6f);
		const XMFLOAT3 base = fp.bottomCenter;
		const XMFLOAT3 mid(base.x, base.y + (std::max)(0.5f, (fp.top - base.y) * 0.4f), base.z);
		// 蘇る（巻き戻し）: 渦が逆に巻き、枯れ葉が若葉色に戻りながら吸い込まれ、双葉が芽吹く。
		Single(TexTwirl, mid, r * 3.0f, r * 0.6f, 0.7f, kSparkGreen, 1.0f, 1.7f);
		particles.back().spin = -3.0f;
		for (int i = 0; i < Count(14.0f); ++i)
		{
			Particle& p = Spawn();
			const XMFLOAT2 dir = RandomDirection2D(0.0f);
			const float d = Rand(1.0f, 1.8f) * r;
			p.anchor = mid;
			p.offset = XMFLOAT2(dir.x * d, dir.y * d);
			p.velocity = XMFLOAT2(-dir.x * d * 2.2f, -dir.y * d * 2.2f); // 中心へ吸い込まれる
			p.drag = 1.0f;
			p.life = Rand(0.5f, 0.7f);
			p.size0 = Rand(0.28f, 0.36f);
			p.size1 = 0.08f;
			p.spin = Rand(-6.0f, 6.0f);
			p.color0 = WithAlpha(kLeafBrown, 1.0f);
			p.color1 = WithAlpha(kLeafGreen, 0.0f, 1.3f);
			p.texture = TexDryLeaf;
			p.fadeIn = 0.05f;
		}
		for (int i = 0; i < Count(5.0f); ++i)
		{
			Particle& p = Spawn();
			const float a = Rand(0.0f, DirectX::XM_2PI);
			p.anchor = XMFLOAT3(base.x + std::cos(a) * r, base.y + 0.05f, base.z + std::sin(a) * r);
			p.delay = Rand(0.35f, 0.55f);
			p.velocity = XMFLOAT2(0.0f, 0.6f);
			p.drag = 3.0f;
			p.life = 0.9f;
			p.size0 = 0.05f;
			p.size1 = 0.42f;
			p.rotation = 0.0f;
			p.color0 = WithAlpha(kLeafGreen, 1.0f, 1.3f);
			p.color1 = WithAlpha(kLeafGreen, 0.0f, 1.3f);
			p.texture = TexSprout;
		}
		Motes(TexDot, mid, 14, r * 1.8f, 0.15f, kSparkGreen, 1.8f, 2.2f);
		Flourish(mid, r * 0.7f, kSparkGreen, TexGlint, kSparkGreen, 0.8f);
		if (Enabled3D())
		{
			// 3D: 巻き戻して蘇る時は、螺旋が逆に回りながら樹冠から根元へ降りるように見せる（逆回転＋地面の輪）。
			const float height = (std::max)(1.2f, fp.top - base.y) + 0.4f;
			Helix3D(base, XMFLOAT3(0.0f, 1.0f, 0.0f), r * 0.7f, r * 1.3f, height, height * 0.7f, 2.0f, 3,
				0.13f, 0.9f, kSparkGreen, 0.9f, -3.0f, true);
			DoubleRing(XMFLOAT3(base.x, base.y + 0.05f, base.z), r * 1.0f, 0.6f, kSparkGreen, true);
		}
	}

	// ---------------- 状態が続いている間の3Dの光 ----------------
	// 軸 axis の円周上の点。RimArc と同じ取り方なので、光の玉と光跡がずれない。
	static XMFLOAT3 CirclePoint(const XMFLOAT3& center, const XMFLOAT3& axis, float radius, float angle)
	{
		using namespace DirectX;
		XMVECTOR x, y, z;
		AxisBasis(axis, x, y, z);
		XMFLOAT3 out{};
		XMStoreFloat3(&out, XMVectorAdd(XMLoadFloat3(&center),
			XMVectorAdd(XMVectorScale(x, std::cos(angle) * radius), XMVectorScale(z, -std::sin(angle) * radius))));
		return out;
	}

	Shape3D& RimArc3D(const XMFLOAT3& center, const XMFLOAT3& axis, float radius, float headAngle, float sweep,
		float width, const XMFLOAT3& color, float alpha, float boost = 2.0f)
	{
		Shape3D& s = OneFrame(Spawn3D(Kind3D::RimArc));
		s.center = center;
		s.axis = axis;
		s.radius0 = s.radius1 = radius;
		s.width0 = s.width1 = width;
		s.phase = headAngle;
		s.sweep = sweep;
		s.color = color; s.alpha = alpha; s.boost = boost;
		return s;
	}

	// 置いてある鍵: 上へ伸びる細い光の柱、まわりを回る2本の輪（ジャイロ）、やわらかな光の玉。
	// 遠くからでも「取れる物がここにある」と分かり、壁の向こうでは隠れる。
	void Ambient3DKeyIdle(const XMFLOAT3& pos, const XMFLOAT3& color)
	{
		const float pulse = 0.8f + 0.2f * std::sin(time * 3.2f);
		{
			Shape3D& beam = OneFrame(Spawn3D(Kind3D::Ribbon));
			beam.points = { XMFLOAT3(pos.x, pos.y - 0.15f, pos.z), XMFLOAT3(pos.x, pos.y + 0.35f, pos.z),
				XMFLOAT3(pos.x, pos.y + 1.1f, pos.z), XMFLOAT3(pos.x, pos.y + 2.0f, pos.z), XMFLOAT3(pos.x, pos.y + 2.8f, pos.z) };
			beam.pointAlpha = { 0.0f, 1.0f, 0.65f, 0.25f, 0.0f };
			beam.width0 = beam.width1 = 0.32f;
			beam.color = color; beam.alpha = 0.32f * pulse; beam.boost = 1.8f;
		}
		const float tiltA = 0.55f;
		const float tiltB = 1.05f;
		const float yawA = time * 1.3f;
		const float yawB = -time * 0.9f + 1.7f;
		OneFrame(Ring3D(pos, XMFLOAT3(std::sin(tiltA) * std::cos(yawA), std::cos(tiltA), std::sin(tiltA) * std::sin(yawA)),
			0.42f, 0.42f, 0.035f, 0.035f, 1.0f, color, 0.6f * pulse, 2.0f));
		OneFrame(Ring3D(pos, XMFLOAT3(std::sin(tiltB) * std::cos(yawB), std::cos(tiltB), std::sin(tiltB) * std::sin(yawB)),
			0.52f, 0.52f, 0.025f, 0.025f, 1.0f, color, 0.45f * pulse, 2.0f));
		OneFrame(Glow3D(pos, 1.15f * pulse, 1.15f * pulse, 1.0f, color, 0.32f, 1.8f));
	}

	// 持っている鍵: 動いた跡に3Dの光の帯を引く（壁の陰では隠れる、遠近の付いた光跡）。
	void Ambient3DKeyTrail(KeyPrev& prev, const XMFLOAT3& pos, const XMFLOAT3& color, float dt)
	{
		constexpr float kTrailSeconds = 0.4f;
		for (float& age : prev.trailAge) age += dt;
		while (!prev.trailAge.empty() && prev.trailAge.front() > kTrailSeconds)
		{
			prev.trailAge.erase(prev.trailAge.begin());
			prev.trail.erase(prev.trail.begin());
		}
		prev.trailSample -= dt;
		if (prev.trailSample <= 0.0f)
		{
			prev.trailSample = 0.025f;
			if (prev.trail.empty() ||
				std::fabs(prev.trail.back().x - pos.x) + std::fabs(prev.trail.back().y - pos.y) + std::fabs(prev.trail.back().z - pos.z) > 0.01f)
			{
				prev.trail.push_back(pos);
				prev.trailAge.push_back(0.0f);
			}
		}
		if (prev.trail.size() < 2) return;
		Shape3D& ribbon = OneFrame(Spawn3D(Kind3D::Ribbon));
		ribbon.points = prev.trail;
		ribbon.points.push_back(pos);
		ribbon.pointAlpha.reserve(ribbon.points.size());
		for (float age : prev.trailAge)
		{
			const float k = 1.0f - Saturate(age / kTrailSeconds);
			ribbon.pointAlpha.push_back(k * k);
		}
		ribbon.pointAlpha.push_back(1.0f);
		ribbon.width0 = ribbon.width1 = 0.18f;
		ribbon.color = color; ribbon.alpha = 0.75f; ribbon.boost = 2.0f;
	}

	// 待っている解放ゾーン: 円の縁から光の幕が立ち、縞がゆっくり昇る。3つの光の玉が縁を回り、尾を引く。
	// プレイヤーが入ると幕が高く明るくなり、玉が速く回り、中心に光の柱が溜まっていく。
	//
	// 草むらでは地面の円が草に埋もれるので、草（高さ 0.75m 前後）より上に目印を出す:
	// ・円の中と縁から、光るもやが「もわもわ」と立ちのぼる（深度テストするので草の間から湧いて見える）
	// ・草の上に、円と同じ大きさの輪が浮かんでゆっくり回る
	// ・中心から細い光の柱が高く伸び、遠くからでも方向が分かる
	// 強さは cmp_ChainUnlockZone::m_beaconStrength（0 で目印を出さない）。
	void Ambient3DZone(const cmp_ChainUnlockZone& zone, const XMFLOAT3& ground, const XMFLOAT3& color, ZonePrev& prev, float dt)
	{
		const float vis = Saturate(zone.m_runtimeVisibility);
		if (vis <= 0.01f) return;
		const float act = Saturate(zone.m_runtimeActivation);
		const float r = (std::max)(zone.m_radius, 0.2f);
		const float beacon = (std::max)(0.0f, zone.m_beaconStrength);
		OneFrame(Pillar3D(ground, r, r, 1.0f + 0.9f * act, 1.0f + 0.9f * act, 1.0f, color,
			(0.18f + 0.32f * act) * vis, 1.9f, 3.0f, 0.5f + 1.2f * act));
		if (act > 0.03f)
		{
			OneFrame(Pillar3D(ground, r * 0.28f, r * 0.28f, 3.0f * act, 3.0f * act, 1.0f, color, 0.45f * act * vis, 2.2f, 4.0f, 2.0f));
		}
		const XMFLOAT3 up(0.0f, 1.0f, 0.0f);
		const float speed = 0.55f + 1.8f * act;
		// 縁を回る光の玉。草に隠れないよう草の穂先より少し上を回す。
		const float orbitY = beacon > 0.0f ? 0.85f : 0.14f;
		for (int k = 0; k < 3; ++k)
		{
			const float ang = time * speed + DirectX::XM_2PI * static_cast<float>(k) / 3.0f;
			const float h = orbitY + 0.06f * std::sin(time * 2.0f + static_cast<float>(k) * 2.1f);
			const XMFLOAT3 c(ground.x, ground.y + h, ground.z);
			OneFrame(Glow3D(CirclePoint(c, up, r, ang), 0.38f, 0.38f, 1.0f, color, 0.8f * vis, 2.2f));
			RimArc3D(c, up, r, ang, 0.9f + 0.6f * act, 0.07f, color, 0.6f * vis, 2.0f);
		}
		if (beacon <= 0.0f) return;

		const float pulse = 0.85f + 0.15f * std::sin(time * 2.4f);
		// 草の上に浮かぶ輪。少しだけ傾いてゆっくり首を振り、上下にふわふわ揺れる。
		{
			const float bob = 0.06f * std::sin(time * 1.3f);
			const float tilt = 0.06f;
			const float yaw = time * 0.7f;
			const XMFLOAT3 n(std::sin(tilt) * std::cos(yaw), std::cos(tilt), std::sin(tilt) * std::sin(yaw));
			OneFrame(Ring3D(XMFLOAT3(ground.x, ground.y + 1.05f + bob, ground.z), n, r * 0.95f, r * 0.95f, 0.05f, 0.05f, 1.0f,
				color, (0.40f + 0.30f * act) * pulse * vis * (std::min)(beacon, 1.5f), 2.1f));
			OneFrame(Ring3D(XMFLOAT3(ground.x, ground.y + 1.30f - bob, ground.z), XMFLOAT3(-n.x, n.y, -n.z), r * 0.62f, r * 0.62f,
				0.03f, 0.03f, 1.0f, color, (0.28f + 0.30f * act) * pulse * vis * (std::min)(beacon, 1.5f), 2.1f));
		}
		// 遠くからの目印になる細い光の柱。縞が昇って「ここだ」と呼ぶ。
		OneFrame(Pillar3D(ground, r * 0.10f, r * 0.10f, 4.5f, 4.5f, 1.0f, color,
			(0.16f + 0.20f * act) * vis * (std::min)(beacon, 1.5f), 2.0f, 3.0f, 0.7f));

		// 立ちのぼる光のもや。寿命のある光の玉を、円の中と縁から少しずつ湧かせる。
		// 縁から出る分を多めにして、もやの形でも円の大きさが分かるようにする。
		prev.mistTimer -= dt;
		int spawned = 0;
		while (prev.mistTimer <= 0.0f && spawned < 4)
		{
			++spawned;
			const float rate = (zone.m_runtimePlayerInside ? 2.0f : 1.0f) * (std::min)(beacon, 2.0f) * (0.8f + 0.2f * r);
			prev.mistTimer += Rand(0.10f, 0.18f) / (std::max)(rate, 0.1f);
			const float a = Rand(0.0f, DirectX::XM_2PI);
			const bool rim = Rand(0.0f, 1.0f) < 0.6f;
			const float rr = rim ? r * Rand(0.82f, 1.02f) : r * std::sqrt(Rand(0.0f, 1.0f)) * 0.8f;
			const XMFLOAT3 at(ground.x + std::cos(a) * rr, ground.y + Rand(0.20f, 0.40f), ground.z + std::sin(a) * rr);
			// もやは白みを帯びた円の色。光り過ぎると霧ではなく光の玉に見えるので、明るさは控えめ。
			const XMFLOAT3 mistColor = Lerp3(color, XMFLOAT3(1.0f, 1.0f, 1.0f), Rand(0.25f, 0.5f));
			const float size = Rand(0.55f, 0.85f) * (0.7f + 0.3f * (std::min)(r, 2.0f));
			Shape3D& m = Glow3D(at, size, size * Rand(1.8f, 2.4f), Rand(2.4f, 3.4f), mistColor,
				Rand(0.10f, 0.16f) * (zone.m_runtimePlayerInside ? 1.4f : 1.0f) * vis * (std::min)(beacon, 1.5f), 1.25f);
			const float rise = Rand(1.0f, 1.7f);
			const float sway = Rand(0.05f, 0.25f);
			// 外へ少し広がりながら昇る（中心へ寄ると円の形が崩れる）。
			m.move = XMFLOAT3(std::cos(a) * sway, rise, std::sin(a) * sway);
			m.fadeIn = 0.3f;
		}
		if (prev.mistTimer < -1.0f) prev.mistTimer = 0.0f;
	}

	// 待っている解放ゾーンの2Dのもや: 煙の絵柄が円から湧いて、ふくらみながら昇る。
	// 加えて、草の上に寝た魔法陣の紋章をときどき浮かべる（地面の円が草に埋もれても形で分かる）。
	// 2Dの粒は深度で隠れないため、カメラから見えない所では出さない。
	void Ambient2DZoneMist(const cmp_ChainUnlockZone& zone, const XMFLOAT3& ground, const XMFLOAT3& color, ZonePrev& prev, float dt)
	{
		const float beacon = (std::max)(0.0f, zone.m_beaconStrength);
		if (beacon <= 0.0f) return;
		const float vis = Saturate(zone.m_runtimeVisibility);
		const float r = (std::max)(zone.m_radius, 0.2f);
		const bool inside = zone.m_runtimePlayerInside;

		prev.mist2DTimer -= dt;
		if (prev.mist2DTimer <= 0.0f)
		{
			prev.mist2DTimer = (inside ? Rand(0.10f, 0.16f) : Rand(0.20f, 0.32f)) / (std::min)(beacon, 2.0f);
			const float a = Rand(0.0f, DirectX::XM_2PI);
			const float rr = r * Rand(0.6f, 1.0f);
			const XMFLOAT3 at(ground.x + std::cos(a) * rr, ground.y + Rand(0.45f, 0.7f), ground.z + std::sin(a) * rr);
			if (VisibleFromEye(at))
			{
				Particle& p = Spawn();
				p.anchor = at;
				p.offset = XMFLOAT2(Rand(-0.05f, 0.05f), 0.0f);
				p.velocity = XMFLOAT2(Rand(-0.06f, 0.06f), Rand(0.18f, 0.32f));
				p.gravity = 0.0f;
				p.drag = 0.35f;
				p.life = Rand(1.8f, 2.6f);
				// 煙はふくらみながら薄れる（もわもわ）。
				p.size0 = Rand(0.22f, 0.32f) * (0.8f + 0.2f * r);
				p.size1 = p.size0 * Rand(2.0f, 2.6f);
				p.spin = Rand(-0.35f, 0.35f);
				const XMFLOAT3 tint = Lerp3(color, XMFLOAT3(1.0f, 1.0f, 1.0f), 0.55f);
				const float alpha = (inside ? 0.42f : 0.30f) * vis * (std::min)(beacon, 1.5f);
				p.color0 = WithAlpha(tint, alpha);
				p.color1 = WithAlpha(tint, 0.0f);
				p.texture = TexSmoke;
				p.fadeIn = 0.3f;
			}
		}

		// 草の上に寝た魔法陣。ゆっくり回りながら、ふわっと現れて消える。
		prev.runeTimer -= dt;
		if (prev.runeTimer <= 0.0f)
		{
			prev.runeTimer = inside ? 0.8f : 1.5f;
			const XMFLOAT3 at(ground.x, ground.y + 0.95f, ground.z);
			if (VisibleFromEye(at))
			{
				Particle& rune = Emblem(TexMagicCircle, at, r * 1.75f, r * 2.05f, inside ? 1.2f : 1.9f, color,
					(inside ? 0.45f : 0.30f) * vis * (std::min)(beacon, 1.5f), 1.6f, 0.35f, 0.0f);
				rune.flat = true;
				rune.drag = 0.0f;
				rune.fadeIn = 0.35f;
			}
		}
	}

	// カメラ（eye）から at までの間に、壁・床などの当たり判定が無いか。
	// 2Dの粒は深度で隠れないため、物の裏で出すと透けて見える。出す前にこれで確かめる。
	// at のすぐ手前で止める（at の裏にある本体の面に当たって「隠れている」と判断しないように）。
	bool VisibleFromEye(const XMFLOAT3& at) const
	{
		const float dx = at.x - eye.x, dy = at.y - eye.y, dz = at.z - eye.z;
		const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
		if (!std::isfinite(length)) return false;
		constexpr float kStopShort = 0.05f;
		if (length <= kStopShort) return true;
		const float s = (length - kStopShort) / length;
		const XMFLOAT3 end(eye.x + dx * s, eye.y + dy * s, eye.z + dz * s);
		Physics::RaycastHit hit{};
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const bool blocked = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			eye, end, hit, nullptr, mask, static_cast<uint32_t>(Physics::CollisionType::All));
		return !(blocked && hit.hit);
	}

	// 動く歯車: 外周を光跡がなぞり（速いほど長い）、噛み合う所で火花が散る。
	// 送風機: 風の通り道を螺旋の帯が流れ、風の輪が送風機から本体へ向かって進む。
	void ObserveMotiveParts(float dt)
	{
		if (!GetSettings().moverFx) return;
		const MoverMotiveFxShared::Frame& frame = MoverMotiveFxShared::Current();
		if (!frame.valid) return;
		const XMFLOAT3 spark(1.0f, 0.78f, 0.42f);
		const XMFLOAT3 metal(1.0f, 0.88f, 0.62f);
		const bool use3D = Enabled3D();

		// 歯車の面のうち、カメラ側の面の少し外。本体の中に埋まった中心のままだと壁に隠れる。
		const auto faceOut = [&](const MoverMotiveFxShared::Gear& g) -> XMFLOAT3
		{
			const float side = ((eye.x - g.center.x) * g.axis.x + (eye.y - g.center.y) * g.axis.y + (eye.z - g.center.z) * g.axis.z) >= 0.0f ? 1.0f : -1.0f;
			const float out = 0.15f * g.radius + 0.04f;
			return XMFLOAT3(g.center.x + g.axis.x * side * out, g.center.y + g.axis.y * side * out, g.center.z + g.axis.z * side * out);
		};

		for (size_t i = 0; i < frame.gears.size(); ++i)
		{
			const auto& g = frame.gears[i];
			if (!g.visible) continue;
			const float rimSpeed = std::fabs(g.angularSpeed) * g.radius;
			if (rimSpeed < 0.12f) continue;
			const float k = Saturate((rimSpeed - 0.12f) / 1.4f);
			const float dir = g.angularSpeed >= 0.0f ? 1.0f : -1.0f;
			if (use3D)
			{
				const XMFLOAT3 face = faceOut(g);
				for (int side = 0; side < 2; ++side)
				{
					RimArc3D(face, g.axis, g.radius * 1.03f, g.angle + DirectX::XM_PI * static_cast<float>(side),
						-dir * (0.5f + 1.4f * k), 0.035f + 0.05f * g.radius, metal, (0.25f + 0.45f * k), 2.0f);
				}
			}

			if (!g.pinion) continue;
			// 噛み合う相手（同じ本体の大きな歯車）を探して、歯が当たる所に火花を出す。
			for (const auto& other : frame.gears)
			{
				if (other.owner != g.owner || other.pinion || !other.visible) continue;
				const float dx = other.center.x - g.center.x, dy = other.center.y - g.center.y, dz = other.center.z - g.center.z;
				const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
				const float pitch = (g.radius + other.radius) * 0.92f;
				if (std::fabs(dist - pitch) > pitch * 0.2f) continue;
				const float t = g.radius / (std::max)(g.radius + other.radius, 1.0e-4f);
				const XMFLOAT3 face = faceOut(g);
				const XMFLOAT3 contact(face.x + dx * t, face.y + dy * t, face.z + dz * t);
				const uint64_t key = g.owner * 1315423911ull + static_cast<uint64_t>(i) * 2654435761ull;
				float& timer = gearTimers[key];
				timer -= dt;
				if (timer > 0.0f) break;
				timer = 0.24f - 0.19f * k + Rand(0.0f, 0.05f);
				// 火花は2Dの粒（深度で隠れない）なので、カメラから噛み合う所が見えない時は出さない。
				// 以前は壁や床の裏にある歯車の火花が、物を透かして見えていた。
				if (!VisibleFromEye(contact)) break;
				// 歯車の火花は以前の絵柄のまま（金属的な硬い火花の方が合う）。
				spawnClassic = true;
				Streaks(contact, 3, 2.5f, 4.5f, 0.3f, 5.0f, 0.22f, spark, 1.8f);
				Burst(TexDot, 3, contact, 0.05f, 0.8f, 2.2f, 0.2f, 4.0f, 0.25f, 0.45f, 0.08f, 0.0f, spark, 1.6f);
				spawnClassic = false;
				if (use3D) Glow3D(contact, 0.25f, 0.7f, 0.16f, spark, 0.85f, 2.4f);
				break;
			}
		}

		if (!use3D) return;
		const XMFLOAT3 wind(0.78f, 0.94f, 1.0f);
		for (const auto& w : frame.winds)
		{
			if (!w.visible || w.intensity < 0.05f || w.gap < 0.3f) continue;
			Shape3D& helix = OneFrame(Helix3D(w.fanCenter, w.flowAxis, w.fanRadius * 0.75f, w.fanRadius * 0.75f, w.gap, w.gap,
				(std::max)(0.8f, w.gap * 0.6f), 3, 0.07f, 1.0f, wind, 0.32f * w.intensity, 2.6f * w.flowSign, false));
			helix.phase = static_cast<float>(w.owner % 628ull) * 0.01f;
			helix.bands = 1.5f;
			helix.scroll = 1.3f * w.flowSign;

			float& timer = windTimers[w.owner];
			timer -= dt;
			if (timer <= 0.0f)
			{
				timer = 0.42f - 0.2f * w.intensity;
				const float startU = w.flowSign > 0.0f ? 0.05f : 0.95f;
				const XMFLOAT3 start(w.fanCenter.x + w.flowAxis.x * w.gap * startU, w.fanCenter.y + w.flowAxis.y * w.gap * startU,
					w.fanCenter.z + w.flowAxis.z * w.gap * startU);
				Shape3D& ring = Ring3D(start, w.flowAxis, w.fanRadius * 0.45f, w.fanRadius * 0.95f, 0.09f, 0.02f, 0.85f, wind,
					0.5f * w.intensity, 1.8f);
				const float travel = w.gap * 0.85f * w.flowSign;
				ring.move = XMFLOAT3(w.flowAxis.x * travel, w.flowAxis.y * travel, w.flowAxis.z * travel);
			}
		}
	}

	// 動いていた壁・床が止まった: 足元に土煙の輪と、ずしんと着いた土煙。
	void FxMoverStop(const ModelFootprint& fp)
	{
		Puff(fp.bottomCenter, fp.radius, 6, kDust, 0.45f, (std::max)(0.5f, fp.radius * 0.45f), 0.35f);
		if (Enabled3D())
		{
			GroundRing3D(fp.bottomCenter, fp.radius * 0.7f, fp.radius * 1.7f, 0.3f, 0.05f, 0.5f, kDust, 0.55f, 1.2f);
		}
	}

	void FxMoverStart(const ModelFootprint& fp)
	{
		Puff(fp.bottomCenter, fp.radius, 6, kDust, 0.45f, (std::max)(0.6f, fp.radius * 0.5f), 0.5f);
		if (Enabled3D())
		{
			GroundRing3D(fp.bottomCenter, fp.radius * 0.8f, fp.radius * 1.4f, 0.2f, 0.04f, 0.4f, kDust, 0.4f, 1.2f);
		}
	}

	// ---------------- ノード（Effect.PlayBuiltIn）から出す演出 ----------------
	// ギミックの「何かが起きた瞬間」の演出は、ギミックのイベントを受けたノードから名前で呼ぶ。
	// 位置・色・大きさは、ノードを持つ Entity のギミックの状態から求める。

	XMFLOAT3 KeyColorOf(const cmp_KeyItem& key) const
	{
		return key.m_applyKeyColor ? XMFLOAT3(key.m_keyColor.x, key.m_keyColor.y, key.m_keyColor.z) : kGold;
	}

	void FxKeyUse(const XMFLOAT3& pos, const XMFLOAT3& color, const cmp_KeyItem& key)
	{
						// 使った瞬間: 鍵の場所で光り、吸い込まれる先にもきらめく。
			Single(TexSparkle, pos, 1.0f, 0.1f, 0.35f, color, 1.0f, 1.8f);
			if (key.m_runtimeHasUseTarget)
			{
				Burst(TexGlint, 8, key.m_runtimeUseTargetWorld, 0.2f, 0.8f, 2.0f, 0.3f, 0.0f, 0.4f, 0.8f, 0.25f, 0.0f, color, 1.6f);
				if (Enabled3D())
				{
					// 3D: 鍵から差し込む先へ光の弧が走り、先で光が開く。
					Arc3D(pos, key.m_runtimeUseTargetWorld, 0.6f, 0.2f, 0.55f, color, 1.0f);
					Glow3D(key.m_runtimeUseTargetWorld, 0.3f, 1.8f, 0.45f, color, 0.9f, 2.2f, 0.22f);
				}
			}

	}

	struct ChainShapeInfo { XMFLOAT3 center{}; float size = 0.0f; XMFLOAT3 ground{}; XMFLOAT3 color{}; };
	bool ResolveChainShape(ECS::World& world, ECS::Entity e, ChainShapeInfo& out) const
	{
		const auto* chain = world.Get<cmp_ChainLock>(e);
		const auto* tr = world.Get<ECS::TransformComponent>(e);
		if (!chain || !tr) return false;
		out.center = TransformPoint(tr->world, chain->m_runtimeCenter);
		const XMFLOAT3& h = chain->m_runtimeHalfExtents;
		const XMFLOAT3 worldHalf(
			h.x * chain->m_runtimeWorldScale.x, h.y * chain->m_runtimeWorldScale.y, h.z * chain->m_runtimeWorldScale.z);
		out.size = (std::max)((std::max)(worldHalf.x, worldHalf.y), worldHalf.z);
		out.ground = XMFLOAT3(out.center.x, out.center.y - worldHalf.y + 0.05f, out.center.z);
		const XMFLOAT4 rc = chain->ResolvedColor();
		out.color = XMFLOAT3(rc.x, rc.y, rc.z);
		return true;
	}

	// 解放ゾーン: 置いたゾーンの Entity か、鎖が自動で出す解除スポット（鎖の Entity）。
	const cmp_ChainUnlockZone* ResolveZone(ECS::World& world, ECS::Entity e, XMFLOAT3& center) const
	{
		if (const auto* zone = world.Get<cmp_ChainUnlockZone>(e))
		{
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			const Math::Vector3 p = tr ? tr->world.Translation() : Math::Vector3(0.0f, 0.0f, 0.0f);
			center = zone->m_runtimeCenterValid ? zone->m_runtimeCenter : XMFLOAT3(p.x, p.y, p.z);
			return zone;
		}
		if (const auto* chain = world.Get<cmp_ChainLock>(e))
		{
			if (chain->m_runtimeAutoSpotHost && chain->m_runtimeAutoSpotPlaced)
			{
				center = chain->m_runtimeAutoSpotCenter;
				return &chain->m_runtimeAutoSpot;
			}
		}
		return nullptr;
	}

	void FxZoneActivateAt(ECS::World& world, const cmp_ChainUnlockZone& zone, const XMFLOAT3& center)
	{
		const XMFLOAT3 ground(center.x, center.y + 0.03f, center.z);
		const XMFLOAT3 color(zone.m_color.x, zone.m_color.y, zone.m_color.z);
		// 光の行き先は鎖の箱の中心。鎖が見つからなければ足元だけで弾ける。
		XMFLOAT3 chainAt = ground;
		bool hasChain = false;
		if (zone.m_runtimeTargetFound && world.IsAlive(zone.m_runtimeTarget))
		{
			const auto* chain = world.Get<cmp_ChainLock>(zone.m_runtimeTarget);
			const auto* chainTr = world.Get<ECS::TransformComponent>(zone.m_runtimeTarget);
			if (chain && chainTr)
			{
				chainAt = TransformPoint(chainTr->world, chain->m_runtimeCenter);
				hasChain = true;
			}
		}
		FxZoneActivate(ground, zone.m_radius, chainAt, hasChain, color);
	}

	void PlayTreeSwapFx(const TreePrev& prev)
	{
		if (prev.swapKind == 1) FxTreeWither(prev.swapShape, prev.swapPreviousTop);
		else if (prev.swapKind == 2) FxTreeRevive(prev.swapShape);
		else FxTreeGrow(prev.swapShape, prev.swapReachedFull);
	}

	// name: Effect.PlayBuiltIn ノードで選んだ演出の名前（kBuiltInEffects）。
	void PlayBuiltIn(ECS::World& world, ECS::Entity e, std::string_view name)
	{
		if (!world.IsAlive(e)) return;
		const Settings& cfg = GetSettings();
		if (name == "KeyPickup" || name == "KeyUse")
		{
			const auto* key = world.Get<cmp_KeyItem>(e);
			if (!key || !cfg.keyFx) return;
			const XMFLOAT3 pos = WorldPositionOf(world, e);
			if (name == "KeyPickup") FxKeyPickup(pos, KeyColorOf(*key));
			else FxKeyUse(pos, KeyColorOf(*key), *key);
		}
		else if (name == "ChainUnlock" || name == "ChainDenied")
		{
			ChainShapeInfo c{};
			if (!cfg.chainFx || !ResolveChainShape(world, e, c)) return;
			if (name == "ChainUnlock") FxChainUnlock(c.center, c.size, c.ground, c.color);
			else FxChainDenied(c.center, c.size);
		}
		else if (name == "UnlockZoneActivate" || name == "UnlockZoneDenied")
		{
			XMFLOAT3 center{};
			const cmp_ChainUnlockZone* zone = ResolveZone(world, e, center);
			if (!zone) return;
			if (cfg.unlockZoneFx)
			{
				if (name == "UnlockZoneActivate") FxZoneActivateAt(world, *zone, center);
				else FxZoneDenied(XMFLOAT3(center.x, center.y + 0.03f, center.z), zone->m_radius, zone->m_deniedColor);
			}
			// 鍵が足りない時は、狙っている鎖も震えて光る（ゾーンと鎖が同時に知らせる）。
			if (name == "UnlockZoneDenied" && cfg.chainFx)
			{
				const ECS::Entity chainEntity = world.Has<cmp_ChainLock>(e) ? e
					: (zone->m_runtimeTargetFound ? zone->m_runtimeTarget : ECS::Entity{});
				ChainShapeInfo c{};
				if (chainEntity.IsValid() && world.IsAlive(chainEntity) && ResolveChainShape(world, chainEntity, c))
					FxChainDenied(c.center, c.size);
			}
		}
		else if (name == "SolarOn" || name == "SolarOff")
		{
			const auto* solar = world.Get<cmp_SolarCell>(e);
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!solar || !tr || !cfg.solarFx) return;
			const Math::Vector3 o = tr->world.Translation();
			const XMFLOAT3 at(o.x, o.y + solar->heightOffset + 0.3f, o.z);
			const XMFLOAT3 ground(o.x, o.y + 0.02f, o.z);
			// 「日陰でON」の装置は、ONの時が日陰。見た目は日当たりに合わせる。
			const bool sunlitOn = !solar->invert;
			if (name == "SolarOn") FxSolarOn(at, ground, SceneToSun(), sunlitOn);
			else FxSolarOff(at, ground, SceneToSun(), sunlitOn);
		}
		else if (name == "MoverStart" || name == "MoverStop")
		{
			if (!cfg.moverFx) return;
			const ModelFootprint fp = ResolveFootprint(world, e);
			if (name == "MoverStart") FxMoverStart(fp);
			else FxMoverStop(fp);
		}
		else if (name == "TreeStageChange")
		{
			if (!cfg.treeFx || !world.Has<ECS::cmp_TreeGrowth>(e)) return;
			TreePrev& prev = trees[KeyOf(e)];
			if (prev.swapAge < 0.75f)
			{
				prev.swapAge = 1.0e9f;
				PlayTreeSwapFx(prev);
			}
			else
			{
				prev.fxRequested = true;
				prev.fxRequestAge = 0.0f;
			}
		}
	}

	// ---------------- 観察 ----------------
	void ObserveKeys(ECS::World& world, float dt, const XMFLOAT3& cam, bool hasCam)
	{
		if (!GetSettings().keyFx) return;
		world.View<cmp_KeyItem>([&](ECS::Entity e, cmp_KeyItem& key)
			{
				const int state = static_cast<int>(key.GetState());
				const XMFLOAT3 pos = WorldPositionOf(world, e);
				const XMFLOAT3 color = key.m_applyKeyColor
					? XMFLOAT3(key.m_keyColor.x, key.m_keyColor.y, key.m_keyColor.z) : kGold;
				auto [it, inserted] = keys.try_emplace(KeyOf(e), KeyPrev{ state, 0.0f, 0.0f, pos });
				KeyPrev& prev = it->second;
				// 拾った・使った瞬間の演出はノード（KeyItem.PickedUp / KeyItem.Used → Effect.PlayBuiltIn）から出す。

				const float d2 = hasCam
					? (pos.x - cam.x) * (pos.x - cam.x) + (pos.y - cam.y) * (pos.y - cam.y) + (pos.z - cam.z) * (pos.z - cam.z)
					: 0.0f;
				const bool nearCamera = d2 < kAmbientMaxDistance * kAmbientMaxDistance;

				if (key.m_enabled && nearCamera)
				{
					if (key.IsIdle())
					{
						// 置いてある間: ときどききらめいて、遠くからでも見つけやすくする。
						prev.twinkleTimer -= dt;
						if (prev.twinkleTimer <= 0.0f)
						{
							prev.twinkleTimer = Rand(0.35f, 0.75f);
							const XMFLOAT3 at = Add(pos, Scale(RandomDirection(0.0f), Rand(0.15f, 0.45f)));
							// 宝石がきらっと光る（鍵 = お宝）。
							Single(Rand(0.0f, 1.0f) < 0.5f ? TexGem : TexGlint, at, 0.05f, 0.40f, 0.45f, color, 1.0f, 1.8f);
						}
						if (Rand(0.0f, 1.0f) < dt * 5.0f) Rising(TexDot, pos, 0.3f, 0.6f, 1.0f, 0.1f, color, 0.9f, 1.5f);
						// 背後に鍵穴の紋章をうっすら重ね続ける。遠くからでも「鍵だ」と形で分かる。
						prev.haloTimer -= dt;
						if (prev.haloTimer <= 0.0f)
						{
							prev.haloTimer = 0.45f;
							Particle& emblem = Emblem(TexKeyhole, pos, 0.75f, 0.95f, 1.2f, color, 0.28f, 1.4f, 0.0f, 0.0f);
							emblem.drag = 0.0f;
						}
						if (Enabled3D()) Ambient3DKeyIdle(pos, color);
						prev.trail.clear();
						prev.trailAge.clear();
					}
					else if (key.IsHeld())
					{
						// ついてくる間: 動いた跡に小さな光を残す。
						prev.trailTimer -= dt;
						const float moved = std::sqrt(
							(pos.x - prev.lastPos.x) * (pos.x - prev.lastPos.x) +
							(pos.y - prev.lastPos.y) * (pos.y - prev.lastPos.y) +
							(pos.z - prev.lastPos.z) * (pos.z - prev.lastPos.z));
						if (prev.trailTimer <= 0.0f && moved > 0.01f)
						{
							prev.trailTimer = 0.06f;
							Particle& p = Spawn();
							const XMFLOAT2 jitter = RandomDirection2D(0.0f);
							p.anchor = pos;
							p.offset = XMFLOAT2(jitter.x * 0.08f, jitter.y * 0.08f);
							p.velocity = XMFLOAT2(0.0f, 0.15f);
							p.life = 0.55f;
							p.size0 = 0.14f;
							p.size1 = 0.0f;
							p.color0 = WithAlpha(color, 0.9f, 1.5f);
							p.color1 = WithAlpha(color, 0.0f, 1.5f);
							p.texture = TexDot;
						}
						if (Enabled3D()) Ambient3DKeyTrail(prev, pos, color, dt);
					}
				}
				prev.lastPos = pos;
				prev.state = state;
			});
	}

	void ObserveChains(ECS::World& world, float dt, const XMFLOAT3& cam, bool hasCam)
	{
		if (!GetSettings().chainFx) return;
		world.View<cmp_ChainLock, ECS::TransformComponent>([&](ECS::Entity e, cmp_ChainLock& chain, ECS::TransformComponent& tr)
			{
				const int state = static_cast<int>(chain.GetState());
				auto [it, inserted] = chains.try_emplace(KeyOf(e), ChainPrev{ state, chain.m_runtimeShakeTimer, Rand(0.5f, 1.5f) });
				ChainPrev& prev = it->second;

				const XMFLOAT3 center = TransformPoint(tr.world, chain.m_runtimeCenter);
				const XMFLOAT3& h = chain.m_runtimeHalfExtents;
				const XMFLOAT3 worldHalf(
					h.x * chain.m_runtimeWorldScale.x, h.y * chain.m_runtimeWorldScale.y, h.z * chain.m_runtimeWorldScale.z);
				const float size = (std::max)((std::max)(worldHalf.x, worldHalf.y), worldHalf.z);
				const XMFLOAT3 ground(center.x, center.y - worldHalf.y + 0.05f, center.z);
				const XMFLOAT4 rc = chain.ResolvedColor();
				const XMFLOAT3 color(rc.x, rc.y, rc.z);

				if (!inserted)
				{
					if (prev.state == static_cast<int>(cmp_ChainLock::State::Locked) &&
						state == static_cast<int>(cmp_ChainLock::State::Unlocking))
					{
						// 外れた瞬間の演出はノード（ChainLock.Unlocked → Effect.PlayBuiltIn）から出す。
					}
					// 鍵が足りない時の震えの演出はノード（ChainUnlockZone.Denied → Effect.PlayBuiltIn）から出す。
				}

				// 施錠中: 鎖の表面でときどき光が走る。「今ロックされている」が止まって見えないように。
				if (chain.m_enabled && chain.IsLocked())
				{
					const float d2 = hasCam
						? (center.x - cam.x) * (center.x - cam.x) + (center.y - cam.y) * (center.y - cam.y) + (center.z - cam.z) * (center.z - cam.z)
						: 0.0f;
					if (d2 < kAmbientMaxDistance * kAmbientMaxDistance)
					{
						prev.glintTimer -= dt;
						if (prev.glintTimer <= 0.0f)
						{
							prev.glintTimer = Rand(0.5f, 1.2f);
							// 箱の表面のどこか。ローカルで決めてからワールドへ置く。
							const XMFLOAT3& c = chain.m_runtimeCenter;
							XMFLOAT3 local(c.x + Rand(-h.x, h.x), c.y + Rand(-h.y, h.y), c.z + Rand(-h.z, h.z));
							const int face = static_cast<int>(Rand(0.0f, 2.999f));
							const float sign = Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
							if (face == 0) local.x = c.x + h.x * sign;
							else if (face == 1) local.y = c.y + h.y * sign;
							else local.z = c.z + h.z * sign;
							Single(TexGlint, TransformPoint(tr.world, local), 0.05f, 0.55f, 0.5f, color, 1.0f, 1.7f);
						}
					}
				}

				prev.state = state;
				prev.shake = chain.m_runtimeShakeTimer;
			});
	}

	// 解放ゾーン1つぶん。待機中は円の中から光の粒がゆっくり昇り、起動・拒否の瞬間に弾ける。
	// 置いたゾーンと、鎖が自動で出す解除スポットの両方をここで扱う。
	// 地面の円そのものは RuntimeGroundIndicators（sys_KeyChain）が描く。ここは粒だけ。
	void ObserveUnlockZone(ECS::World& world, uint64_t key, const cmp_ChainUnlockZone& zone,
		const XMFLOAT3& center, float dt, const XMFLOAT3& cam, bool hasCam)
	{
		const int state = static_cast<int>(zone.GetState());
		auto [it, inserted] = zones.try_emplace(key, ZonePrev{ state, zone.m_runtimeDeniedTimer, Rand(0.1f, 0.4f) });
		ZonePrev& prev = it->second;

		const XMFLOAT3 ground(center.x, center.y + 0.03f, center.z);
		const XMFLOAT3 color(zone.m_color.x, zone.m_color.y, zone.m_color.z);

		if (!inserted)
		{
			if (prev.state == static_cast<int>(cmp_ChainUnlockZone::State::Waiting) &&
				state == static_cast<int>(cmp_ChainUnlockZone::State::Activating))
			{
				// 起動した瞬間の演出はノード（ChainUnlockZone.Activated → Effect.PlayBuiltIn）から出す。
			}
			if (zone.m_runtimeDeniedTimer > prev.denied + 0.1f)
			{
				// 鍵が足りない時の演出はノード（ChainUnlockZone.Denied → Effect.PlayBuiltIn）から出す。
			}
		}

		// 待機中: 円の中から光の粒が昇る。「ここで何か起きる」と遠くからでも分かるように。
		if (zone.m_enabled && zone.IsWaiting() && zone.IsVisible())
		{
			const float d2 = hasCam
				? (ground.x - cam.x) * (ground.x - cam.x) + (ground.y - cam.y) * (ground.y - cam.y) + (ground.z - cam.z) * (ground.z - cam.z)
				: 0.0f;
			if (d2 < kAmbientMaxDistance * kAmbientMaxDistance)
			{
				prev.moteTimer -= dt;
				if (prev.moteTimer <= 0.0f)
				{
					// プレイヤーが中にいる時は粒を増やして、反応していることを見せる。
					prev.moteTimer = zone.m_runtimePlayerInside ? Rand(0.05f, 0.12f) : Rand(0.18f, 0.35f);
					Rising(TexDot, ground, zone.m_radius * 0.85f, 0.9f, 1.4f, 0.14f, color, 0.85f, 1.5f);
				}
				Ambient2DZoneMist(zone, ground, color, prev, dt);
				if (Enabled3D()) Ambient3DZone(zone, ground, color, prev, dt);
			}
		}

		prev.state = state;
		prev.denied = zone.m_runtimeDeniedTimer;
	}

	void ObserveUnlockZones(ECS::World& world, float dt, const XMFLOAT3& cam, bool hasCam)
	{
		if (!GetSettings().unlockZoneFx) return;
		world.View<cmp_ChainUnlockZone, ECS::TransformComponent>([&](ECS::Entity e, cmp_ChainUnlockZone& zone, ECS::TransformComponent& tr)
			{
				// 床に合わせた円の中心（ChainUnlockZoneLogic が決める）があればそちらを使う。
				const Math::Vector3 p = tr.world.Translation();
				const XMFLOAT3 center = zone.m_runtimeCenterValid ? zone.m_runtimeCenter : XMFLOAT3(p.x, p.y, p.z);
				ObserveUnlockZone(world, KeyOf(e), zone, center, dt, cam, hasCam);
			});
		// 鎖が自動で出す解除スポット。Entity を持たないので、鎖のキーの最上位ビットを立てて区別する。
		constexpr uint64_t kAutoSpotKeyBit = 1ull << 63;
		world.View<cmp_ChainLock>([&](ECS::Entity e, cmp_ChainLock& chain)
			{
				if (!chain.m_runtimeAutoSpotHost || !chain.m_runtimeAutoSpotPlaced) return;
				ObserveUnlockZone(world, KeyOf(e) | kAutoSpotKeyBit, chain.m_runtimeAutoSpot,
					chain.m_runtimeAutoSpotCenter, dt, cam, hasCam);
			});
	}

	void ObserveSolars(ECS::World& world, float dt, const XMFLOAT3& cam, bool hasCam)
	{
		if (!GetSettings().solarFx) return;
		bool sunResolved = false;
		XMFLOAT3 sun(0.0f, 1.0f, 0.0f);
		const auto sunDir = [&]() -> const XMFLOAT3&
		{
			if (!sunResolved) { sun = SceneToSun(); sunResolved = true; }
			return sun;
		};
		world.View<cmp_SolarCell, ECS::TransformComponent>([&](ECS::Entity e, cmp_SolarCell& solar, ECS::TransformComponent& tr)
			{
				if (!solar.runtimeInitialized) return;
				const Math::Vector3 o = tr.world.Translation();
				const XMFLOAT3 at(o.x, o.y + solar.heightOffset + 0.3f, o.z);
				const XMFLOAT3 ground(o.x, o.y + 0.02f, o.z);
				auto [it, inserted] = solars.try_emplace(KeyOf(e), SolarPrev{ solar.runtimeOn, 0.0f });
				SolarPrev& prev = it->second;
				const bool on = solar.enabled && solar.runtimeOn;
				// 「日陰でON」の装置は、ONの時が日陰。見た目は日当たりに合わせる。
				const bool sunlitOn = !solar.invert;
				if (inserted) prev.warm = on ? 1.0f : 0.0f;
				if (!inserted && on != prev.on)
				{
					// ON / OFF の瞬間の演出はノード（SolarCell.On / Off → Effect.PlayBuiltIn）から出す。
				}
				prev.warm = on ? (std::min)(1.0f, prev.warm + dt / 0.8f) : 0.0f;

				const float d2 = hasCam
					? (at.x - cam.x) * (at.x - cam.x) + (at.y - cam.y) * (at.y - cam.y) + (at.z - cam.z) * (at.z - cam.z)
					: 0.0f;
				const bool inRange = d2 < kAmbientMaxDistance * kAmbientMaxDistance;

				// 切り替わり待ち: 判定は変わったが、遅延の時間がまだ経っていない。
				if (inRange && Enabled3D() && solar.enabled && !solar.runtimeLatched && solar.runtimeRawOn != solar.runtimeOn)
				{
					const float delay = solar.runtimeRawOn ? solar.turnOnDelaySeconds : solar.turnOffDelaySeconds;
					if (delay > 0.05f)
					{
						const bool towardSunlit = solar.runtimeRawOn ? sunlitOn : !sunlitOn;
						Ambient3DSolarPending(ground, Saturate(solar.runtimePendingSeconds / delay), towardSunlit);
					}
				}

				// 動いている間: 光の粒がゆっくり立ちのぼり、後光が回り続ける。
				if (on && inRange)
				{
					const XMFLOAT3 accent = sunlitOn ? kGold : XMFLOAT3(0.75f, 0.82f, 1.0f);
					prev.moteTimer -= dt;
					if (prev.moteTimer <= 0.0f)
					{
						prev.moteTimer = Rand(0.12f, 0.25f);
						Rising(TexDot, XMFLOAT3(at.x, at.y - 0.3f, at.z), 0.6f, 1.1f, 1.4f, 0.14f, accent, 0.9f, 1.6f);
					}
					prev.haloTimer -= dt;
					if (prev.haloTimer <= 0.0f)
					{
						prev.haloTimer = 0.5f;
						// 日向なら太陽、日陰なら三日月の紋章がゆっくり回り続ける。
						Particle& emblem = Emblem(sunlitOn ? TexSun : TexMoon, at, 1.1f, 1.4f, 1.4f, sunlitOn ? accent : kMoonWhite,
							Enabled3D() ? 0.22f : 0.35f, 1.4f, sunlitOn ? 0.4f : 0.0f, 0.0f);
						emblem.drag = 0.0f;
					}
					// 光の筋の中を、きらめきが装置へ降りてくる。
					if (sunlitOn && Enabled3D())
					{
						prev.glintTimer -= dt;
						if (prev.glintTimer <= 0.0f)
						{
							prev.glintTimer = Rand(0.25f, 0.5f);
							const XMFLOAT3& d = sunDir();
							const float k = Rand(1.2f, 3.5f);
							Single(TexGlint, XMFLOAT3(at.x + d.x * k, at.y + d.y * k, at.z + d.z * k), 0.35f, 0.1f, 0.6f, kGold, 0.8f, 1.8f);
						}
						Ambient3DSolar(prev, at, ground, sunDir(), true, dt);
					}
					else if (Enabled3D())
					{
						Ambient3DSolar(prev, at, ground, sunDir(), false, dt);
					}
				}
				prev.on = on;
			});
	}

	void ObserveMovers(ECS::World& world, float dt)
	{
		if (!GetSettings().moverFx) return;
		world.View<cmp_OffsetMover>([&](ECS::Entity e, cmp_OffsetMover& mover)
			{
				auto [it, inserted] = movers.try_emplace(KeyOf(e), MoverPrev{ mover.IsMoving(), 0.0f });
				MoverPrev& prev = it->second;
				// 鎖で止められている間は動いていない扱いにする（指示だけ残っている状態）。
				const bool frozen = cmp_ChainLock::IsGimmickFrozen(world, e);
				const bool moving = mover.IsMoving() && !frozen;
				if (moving)
				{
					// 動いている間: 足元から土煙。動き出しは少し多めに。
					const ModelFootprint fp = ResolveFootprint(world, e);
					// 動き出しの演出はノード（OffsetMover.Started → Effect.PlayBuiltIn）から出す。
					prev.dustTimer -= dt;
					if (prev.dustTimer <= 0.0f)
					{
						prev.dustTimer = 0.09f;
						Puff(fp.bottomCenter, fp.radius, 1, kDust, 0.35f, (std::max)(0.5f, fp.radius * 0.4f), 0.4f);
					}
				}
				else if (prev.moving && !frozen && !inserted)
				{
					// 着いた瞬間の演出はノード（OffsetMover.ReachedEnd / ReachedStart → Effect.PlayBuiltIn）から出す。
				}
				prev.moving = moving;
			});

		// 動く壁（cmp_MovingWall）。状態を持たないので、位置の変化で動き出し・止まりを見る。
		world.View<cmp_MovingWall, ECS::TransformComponent>([&](ECS::Entity e, cmp_MovingWall& wall, ECS::TransformComponent& tr)
			{
				const Math::Vector3 p = tr.world.Translation();
				const XMFLOAT3 pos(p.x, p.y, p.z);
				auto [it, inserted] = wallPositions.try_emplace(KeyOf(e), WallPrev{ pos, false, 0.0f, 0.0f });
				WallPrev& prev = it->second;
				const float dx = pos.x - prev.lastPos.x, dy = pos.y - prev.lastPos.y, dz = pos.z - prev.lastPos.z;
				prev.lastPos = pos;
				if (dt <= 1.0e-5f) return; // 止めている間は判断しない
				const float speed = std::sqrt(dx * dx + dy * dy + dz * dz) / dt;
				const bool frozen = cmp_ChainLock::IsGimmickFrozen(world, e);
				// 速さが少しの間ゼロ付近なら止まった扱い（イージングの折り返しで点滅しないように）。
				if (speed > 0.05f) prev.stillTime = 0.0f;
				else prev.stillTime += dt;
				const bool moving = wall.m_runtimeInitialized && !frozen && (speed > 0.05f || (prev.moving && prev.stillTime < 0.12f));
				if (!inserted)
				{
					// 動き出し・止まりの演出はノード（MovingWall.Started / Stopped → Effect.PlayBuiltIn）から出す。
				}
				if (moving)
				{
					prev.dustTimer -= dt;
					if (prev.dustTimer <= 0.0f)
					{
						prev.dustTimer = 0.16f;
						const ModelFootprint fp = ResolveFootprint(world, e);
						Puff(fp.bottomCenter, fp.radius, 1, kDust, 0.3f, (std::max)(0.5f, fp.radius * 0.4f), 0.4f);
					}
				}
				prev.moving = moving;
			});
	}

	void ObserveTrees(ECS::World& world, float dt, const XMFLOAT3& cam, bool hasCam)
	{
		if (!GetSettings().treeFx) return;
		world.View<ECS::cmp_TreeGrowth>([&](ECS::Entity e, ECS::cmp_TreeGrowth& tree)
			{
				if (!tree.runtimeInitialized) return;
				auto [it, inserted] = trees.try_emplace(KeyOf(e),
					TreePrev{ tree.runtimeStageSwapCount, tree.runtimeDisplayedStage, tree.runtimeProgress, 0.0f, 0.0f });
				TreePrev& prev = it->second;
				prev.swapAge += dt;
				if (prev.fxRequested && (prev.fxRequestAge += dt) > 5.0f) prev.fxRequested = false; // 入れ替わらなかった合図は捨てる
				// 演出の基準は幹（Entityの原点）に置く。モデルのAABBの中心を使うと、
				// 枝が片側へ張り出した枯れ木などで、輪や光の柱が幹から横にずれる。
				// 高さも配置した地面（原点の高さ）に揃え、モデルの底が地面より上下しても輪が浮かないようにする。
				const ModelFootprint rawFp = ResolveFootprint(world, e);
				ModelFootprint fp = rawFp;
				{
					const XMFLOAT3 origin = WorldPositionOf(world, e);
					fp.bottomCenter = origin;
					fp.top = (std::max)(fp.top, origin.y + 0.3f);
				}

				if (!inserted && tree.runtimeStageSwapCount != prev.swaps)
				{
					// 見えているモデルが入れ替わった瞬間（旧モデルが縮みきった所）。
					const int to = tree.runtimeLastSwapStage;
					const bool toWither = tree.IsWitherStage(to);
					const bool fromWither = tree.IsWitherStage(prev.displayed);
					// 前のモデルの背丈（枯れる演出は、消えていく緑の木の樹冠から葉を散らす）。
					const float previousTop = tree.runtimeClockReady
						? tree.runtimeModelTop
						: fp.bottomCenter.y + 2.0f;
					// 入れ替わった瞬間の新モデルは、Pop の倍率でほぼ 0 まで縮んでいる。
					// そのままの大きさで演出を出すと、樹冠の輪や光が「苗の高さ」に固まり、
					// その後 12m 近くまで伸びる木の根元付近に演出がずれて見える。
					// 縮める倍率は原点（根元）を中心に掛かっているので、割り戻せば伸びきった後の背丈・幅になる。
					ModelFootprint shape = fp;
					{
						const float k = tree.UsesPopTransition() ? (std::max)(tree.runtimeTransitionScale, 0.001f) : 1.0f;
						if (rawFp.valid && k < 0.999f)
						{
							// 最小値の補正（半径 0.2m・高さ +0.3m）を掛ける前の値を割り戻す。
							const float rawHeight = (std::max)(0.0f, rawFp.top - fp.bottomCenter.y);
							shape.top = (std::max)(fp.bottomCenter.y + 0.3f, fp.bottomCenter.y + rawHeight / k);
							shape.radius = (std::max)(0.2f, rawFp.rawRadius / k);
						}
					}
					// 演出はノード（TreeGrowth.StageChanged → Effect.PlayBuiltIn「TreeStageChange」）から出す。
					// ノードの合図とモデルの入れ替わりは数フレームずれるので、入れ替わりの形を覚えておき、
					// 合図が先に来ていればここで、後から来ればその時に出す。
					prev.swapKind = toWither ? 1 : (fromWither ? 2 : 0);
					prev.swapShape = shape;
					prev.swapPreviousTop = (std::max)(previousTop, shape.top);
					prev.swapReachedFull = (to == tree.StageCountSafe() - 1);
					prev.swapAge = 0.0f;
					if (prev.fxRequested)
					{
						prev.fxRequested = false;
						PlayTreeSwapFx(prev);
					}
				}

				const float d2 = hasCam
					? (fp.bottomCenter.x - cam.x) * (fp.bottomCenter.x - cam.x) +
					  (fp.bottomCenter.y - cam.y) * (fp.bottomCenter.y - cam.y) +
					  (fp.bottomCenter.z - cam.z) * (fp.bottomCenter.z - cam.z)
					: 0.0f;
				if (d2 < kAmbientMaxDistance * kAmbientMaxDistance)
				{
					const bool frozen = cmp_ChainLock::IsGimmickFrozen(world, e);
					// 育っている間（時間を進めている間）: 根元から若葉色の粒が立ちのぼる。巻き戻し中は吸い込まれるように下がる。
					const float delta = tree.runtimeProgress - prev.progress;
					if (!frozen && std::fabs(delta) > 1.0e-5f && tree.runtimeProgress < 0.999f)
					{
						prev.moteTimer -= dt;
						if (prev.moteTimer <= 0.0f)
						{
							prev.moteTimer = 0.10f;
							Particle& p = Spawn();
							const float a = Rand(0.0f, DirectX::XM_2PI);
							const float r = Rand(0.2f, 1.0f) * fp.radius;
							const float h = Rand(0.0f, (std::max)(0.5f, fp.top - fp.bottomCenter.y));
							p.anchor = XMFLOAT3(fp.bottomCenter.x + std::cos(a) * r, fp.bottomCenter.y + h, fp.bottomCenter.z + std::sin(a) * r);
							p.velocity = XMFLOAT2(0.0f, delta > 0.0f ? 0.9f : -0.9f);
							p.life = 0.9f;
							p.size0 = 0.14f;
							p.size1 = 0.02f;
							const float pickColor = Rand(0.0f, 1.0f);
							const XMFLOAT3 moteColor = pickColor < 0.65f ? kSparkGreen : (pickColor < 0.85f ? kSunDapple : kAqua);
							p.color0 = WithAlpha(moteColor, 0.9f, 1.5f);
							p.color1 = WithAlpha(moteColor, 0.0f, 1.5f);
							p.texture = TexDot;
							p.fadeIn = 0.25f;
						}
						if (Enabled3D())
						{
							// 3D: 育っている間は、幹のまわりを光の帯が螺旋に流れる（巻き戻し中は下へ流れる）。
							const float height = (std::max)(0.8f, fp.top - fp.bottomCenter.y) + 0.3f;
							const float dir = delta > 0.0f ? 1.0f : -1.0f;
							Shape3D& helix = OneFrame(Helix3D(fp.bottomCenter, XMFLOAT3(0.0f, 1.0f, 0.0f),
								fp.radius * 1.1f, fp.radius * 1.1f, height, height, 1.6f, 2, 0.1f, 1.0f, kSparkGreen, 0.55f, dir * 1.6f, false));
							helix.phase = 0.0f;
							helix.bands = 2.0f;
							helix.scroll = dir * 0.9f;
							OneFrame(Disc3D(fp.bottomCenter, fp.radius * 1.6f, fp.radius * 1.6f, 1.0f, kSparkGreen, 0.35f, 1.5f));
						}
					}
					// 枯れ木の間: ときどき枯れ葉が落ちる。
					if (!frozen && tree.IsWitherStage(tree.runtimeDisplayedStage) &&
						tree.runtimeTransitionPhase == static_cast<int>(ECS::cmp_TreeGrowth::TransitionPhase::None))
					{
						prev.leafTimer -= dt;
						if (prev.leafTimer <= 0.0f)
						{
							prev.leafTimer = Rand(0.8f, 1.8f);
							FallingLeaf(XMFLOAT3(fp.bottomCenter.x, fp.top, fp.bottomCenter.z), fp.radius * 0.6f, Pick(kDryPalette, kDryWeights), 0.22f, 0.3f, TexDryLeaf);
						}
					}
				}

				prev.swaps = tree.runtimeStageSwapCount;
				prev.displayed = tree.runtimeDisplayedStage;
				prev.progress = tree.runtimeProgress;
			});
	}

	// ---------------- ゴール演出 ----------------
	float goalTrailTimer = 0.0f;
	float goalConfettiTimer = 0.0f;
	float goalFountainTimer = 0.0f;
	float goalPulseTimer = 0.0f;

	// 触れた瞬間: 短い閃きと放射線、2重の輪が弾け、流れ星ときらめきが四方へ飛ぶ。
	// この粒は画面の最前面に描かれるので、プレイヤーに重なる大きな光は 0.3 秒程度で消す。
	void FxGoalImpact(const XMFLOAT3& at)
	{
		const XMFLOAT3 white(1.0f, 0.97f, 0.90f);
		Single(TexGlow, at, 0.8f, 2.2f, 0.28f, kGold, 0.55f, 1.8f);
		Rays(at, 0.7f, 2.6f, 0.42f, kGold, 0.75f, 1.8f, 1.5f);
		Single(TexImpact, at, 0.7f, 1.8f, 0.20f, white, 0.9f, 1.2f);
		DoubleRing(at, 0.9f, 0.40f, kGold, false);
		Single(TexSparkle, at, 1.8f, 0.2f, 0.30f, white, 1.0f, 2.2f);
		Streaks(at, 22, 7.0f, 11.0f, 0.1f, 2.5f, 0.42f, kGold, 1.7f);
		// ゴールは「星」。回りながら飛ぶ星と、少し遅れて瞬く星で、ほかのギミックと形で区別する。
		Pieces(TexStar, 18, at, 0.3f, 3.0f, 7.0f, 0.2f, 2.0f, 0.6f, 1.0f, 0.30f, kGold, 1.8f, 0.0f, 5.0f);
		Burst(TexGlint, 10, at, 0.3f, 3.5f, 8.0f, 0.15f, 2.0f, 0.5f, 0.9f, 0.22f, 0.0f, white, 1.8f);
		EchoOf(TexStar, at, 12, 2.4f, 0.25f, 0.7f, 0.34f, kGold);
	}

	// ジャンプ中の軌跡: 小さなきらめきを置いていく。
	void FxGoalTrail(const XMFLOAT3& at, float dt)
	{
		goalTrailTimer -= dt;
		if (goalTrailTimer > 0.0f) return;
		goalTrailTimer = 0.025f;
		Burst(TexStar, 1, at, 0.25f, 0.2f, 0.8f, 0.0f, -0.4f, 0.35f, 0.6f, 0.24f, 0.0f, kGold, 1.8f);
		Burst(TexGlint, 1, at, 0.25f, 0.2f, 0.8f, 0.0f, -0.4f, 0.35f, 0.6f, 0.24f, 0.0f, kGold, 1.8f);
		Burst(TexDot, 2, at, 0.3f, 0.1f, 0.5f, 0.0f, -0.2f, 0.4f, 0.7f, 0.12f, 0.0f, XMFLOAT3(1.0f, 0.95f, 0.8f), 1.5f);
	}

	// 着地: 足元に広がる輪と砂ぼこり、まわりへ飛ぶ流れ星と少し遅れて瞬く余韻。
	// 決めポーズを隠さないよう、体に重なる光は短く小さくする。
	void FxGoalLanding(const XMFLOAT3& ground, const XMFLOAT3& chest)
	{
		const XMFLOAT3 groundAt(ground.x, ground.y + 0.03f, ground.z);
		DoubleRing(groundAt, 1.3f, 0.6f, kGold, true);
		Puff(groundAt, 0.45f, 8, kDust, 0.5f, 0.32f, 0.5f);
		Rays(chest, 0.9f, 2.6f, 0.45f, kGold, 0.45f, 1.2f, 1.4f);
		Single(TexSparkle, chest, 1.4f, 0.2f, 0.28f, XMFLOAT3(1.0f, 0.97f, 0.9f), 0.9f, 2.2f);
		Streaks(chest, 16, 6.0f, 9.0f, 0.55f, 3.0f, 0.38f, kGold, 1.6f);
		EchoOf(TexStar, chest, 16, 2.8f, 0.25f, 0.9f, 0.36f, kGold);
	}

	// 地面の輪の外周（annulus）に、ワールドで散らした位置を返す。体の真上に粒を出さないため。
	XMFLOAT3 AroundRing(const XMFLOAT3& center, float innerRadius, float outerRadius, float height)
	{
		const float a = Rand(0.0f, DirectX::XM_2PI);
		const float r = Rand(innerRadius, outerRadius);
		return XMFLOAT3(center.x + std::cos(a) * r, center.y + height, center.z + std::sin(a) * r);
	}

	// 余韻: 足元のまわりから光が立ちのぼり、頭上から紙吹雪が舞い落ち、周囲でときどき瞬く。
	void FxGoalShower(const XMFLOAT3& center, float dt)
	{
		goalFountainTimer -= dt;
		while (goalFountainTimer <= 0.0f)
		{
			goalFountainTimer += 0.045f;
			Particle& p = Spawn();
			p.anchor = AroundRing(center, 0.7f, 1.6f, Rand(0.0f, 0.2f));
			p.velocity = XMFLOAT2(Rand(-0.1f, 0.1f), Rand(1.2f, 2.2f));
			p.drag = 0.3f;
			p.life = Rand(0.9f, 1.4f);
			p.size0 = Rand(0.10f, 0.18f);
			p.size1 = p.size0 * 0.3f;
			p.spin = Rand(-2.0f, 2.0f);
			const XMFLOAT3 color = Rand(0.0f, 1.0f) < 0.65f ? kGold : XMFLOAT3(1.0f, 0.97f, 0.88f);
			p.color0 = WithAlpha(color, 1.0f, 1.7f);
			p.color1 = WithAlpha(color, 0.0f, 1.7f);
			p.texture = Rand(0.0f, 1.0f) < 0.5f ? TexStar : TexGlint;
			p.fadeIn = 0.2f;
		}

		goalConfettiTimer -= dt;
		while (goalConfettiTimer <= 0.0f)
		{
			goalConfettiTimer += 0.022f;
			Particle& p = Spawn();
			p.anchor = AroundRing(center, 0.4f, 3.0f, Rand(1.6f, 2.8f));
			p.velocity = XMFLOAT2(Rand(-0.7f, 0.7f), Rand(-0.2f, 0.8f));
			p.gravity = 1.4f;
			p.drag = 1.3f;
			p.life = Rand(1.6f, 2.4f);
			p.size0 = Rand(0.13f, 0.22f);
			p.size1 = p.size0 * 0.85f;
			p.spin = Rand(-10.0f, 10.0f);
			const XMFLOAT3& c = kConfettiColors[static_cast<size_t>(Rand(0.0f, 4.999f))];
			p.color0 = WithAlpha(c, 1.0f, 1.35f);
			p.color1 = WithAlpha(c, 0.0f, 1.35f);
			// 紙吹雪（四角い紙）と紙テープ。裏返りながら舞う。
			const bool tape = Rand(0.0f, 1.0f) < 0.25f;
			p.texture = tape ? TexStreamer : TexConfetti;
			if (tape) { p.size0 *= 1.5f; p.size1 *= 1.5f; p.spin *= 0.3f; }
			p.flip = Rand(4.0f, 9.0f);
			p.swayAmplitude = Rand(0.3f, 0.8f);
			p.swayFrequency = Rand(1.2f, 2.4f);
			p.swayPhase = Rand(0.0f, DirectX::XM_2PI);
			p.fadeIn = 0.06f;
		}

		// 周囲でときどき大きめに瞬くきらめき。体の外側にだけ出す。
		goalPulseTimer -= dt;
		if (goalPulseTimer <= 0.0f)
		{
			goalPulseTimer = Rand(0.18f, 0.32f);
			const XMFLOAT3 at = AroundRing(center, 1.1f, 2.2f, Rand(0.4f, 2.0f));
			Single(TexStar, at, 0.2f, 0.6f, 0.45f, Rand(0.0f, 1.0f) < 0.7f ? kGold : XMFLOAT3(1.0f, 0.97f, 0.9f), 1.0f, 2.0f);
		}
	}

	// 締め: 足元の光の輪と、まわりへ散るきらめき。feet は足元。
	void FxGoalFinale(const XMFLOAT3& feet)
	{
		const XMFLOAT3 above(feet.x, feet.y + 0.8f, feet.z);
		// 締めは足元の輪を控えめにする。寄ったカメラでは輪が画面下の「STAGE CLEAR」の文字に重なるため。
		DoubleRing(XMFLOAT3(feet.x, feet.y + 0.03f, feet.z), 0.55f, 0.35f, kGold, true);
		Pieces(TexStar, 16, above, 0.6f, 2.5f, 6.0f, 0.3f, 1.0f, 0.6f, 1.1f, 0.26f, kGold, 1.8f, 0.0f, 4.0f);
		Pieces(TexConfetti, 14, above, 0.4f, 2.0f, 4.5f, 0.6f, 2.5f, 0.9f, 1.4f, 0.18f, XMFLOAT3(1.0f, 0.9f, 0.7f), 1.3f, 8.0f, 6.0f);
		EchoOf(TexStar, above, 10, 2.6f, 0.05f, 0.4f, 0.32f, kGold);
	}

	void ObserveGoalCelebration(float dt)
	{
		GoalFxRequests& req = GoalRequests();
		for (const XMFLOAT3& at : req.impacts) FxGoalImpact(at);
		for (const auto& [ground, chest] : req.landings) FxGoalLanding(ground, chest);
		for (const XMFLOAT3& at : req.finales) FxGoalFinale(at);
		req.impacts.clear();
		req.landings.clear();
		req.finales.clear();

		if (req.trailPending)
		{
			FxGoalTrail(req.trailAt, dt);
			req.trailPending = false;
		}
		if (req.showerActive)
		{
			FxGoalShower(req.showerCenter, dt);
		}
		else
		{
			goalConfettiTimer = 0.0f;
			goalFountainTimer = 0.0f;
			goalPulseTimer = 0.0f;
		}
	}

	// ---------------- 色の揺らぎ ----------------
	// 演出側は「この演出はこの色」と1色で書いてある。全部の粒が同じ色だと平たく見えるので、
	// 渡す直前に1粒ずつ色をずらす（同じ演出の中で、少し黄みの粒・少し青みの粒が混ざる）。
	//  - 光の粒（加算）: 出た瞬間は芯が白っぽく、消えるにつれ隣の色相へ流れる（金 → 珊瑚、若葉 → 青緑）。
	//  - 物（葉・紙吹雪・破片）: 色相と明るさだけをばらつかせる。色は移ろわせない（葉が光って見えないように）。
	//  - 白い光: 何割かに淡い色（金・水色・桃・藤）を差す。真っ白な粒ばかりにしない。
	//  - 煙: 明るさだけ。
	// 演出側で始めと終わりの色を別々に指定してある粒（枯れ葉 → 若葉 など）は、移ろいを足さない。
	void Colorize(Particle& p, float variety)
	{
		const XMFLOAT3 c0(p.color0.x, p.color0.y, p.color0.z);
		const XMFLOAT3 c1(p.color1.x, p.color1.y, p.color1.z);
		Hsv h0 = ToHsv(c0);
		Hsv h1 = ToHsv(c1);

		if (p.texture == TexSmoke && !p.classic)
		{
			const float k = 1.0f + Rand(-0.08f, 0.08f) * variety;
			h0.v *= k; h1.v *= k;
			const XMFLOAT3 a = FromHsv(h0), b = FromHsv(h1);
			p.color0 = XMFLOAT4(a.x, a.y, a.z, p.color0.w);
			p.color1 = XMFLOAT4(b.x, b.y, b.z, p.color1.w);
			return;
		}

		const bool solid = IsSolidTexture(p.texture) && !p.classic;
		float hueGap = std::fabs(h0.h - h1.h);
		hueGap = (std::min)(hueGap, 1.0f - hueGap) * 360.0f;
		const bool sameColor = hueGap < 6.0f && std::fabs(h0.s - h1.s) < 0.08f &&
			std::fabs(h0.v - h1.v) <= 0.08f * (std::max)(h0.v, 1.0e-3f);

		if (h0.s < 0.12f && h1.s < 0.12f)
		{
			// 白い光。4割ほどに淡い色を差す。物（金属片など）はそのまま。
			if (solid || Rand(0.0f, 1.0f) > 0.4f * (std::min)(variety, 1.5f)) return;
			static constexpr float kTints[] = { 45.0f / 360.0f, 190.0f / 360.0f, 330.0f / 360.0f, 268.0f / 360.0f };
			const float hue = kTints[static_cast<size_t>(Rand(0.0f, 3.999f))];
			const float sat = Rand(0.14f, 0.30f) * (std::min)(variety, 1.5f);
			h0.h = hue; h0.s = sat;
			h1.h = hue + (sameColor ? Rand(0.03f, 0.08f) : 0.0f); h1.s = sat * 1.3f;
			const XMFLOAT3 a = FromHsv(h0), b = FromHsv(h1);
			p.color0 = XMFLOAT4(a.x, a.y, a.z, p.color0.w);
			p.color1 = XMFLOAT4(b.x, b.y, b.z, p.color1.w);
			return;
		}

		// 1粒ごとのばらつき（始めと終わりに同じだけ掛けるので、演出側の色の流れは崩さない）。
		const float dh = Rand(-1.0f, 1.0f) * (solid ? 13.0f : 15.0f) * variety / 360.0f;
		const float ds = 1.0f + Rand(-0.14f, 0.08f) * variety;
		const float dv = 1.0f + (solid ? Rand(-0.20f, 0.12f) : Rand(-0.08f, 0.08f)) * variety;
		h0.h += dh; h1.h += dh;
		h0.s *= ds; h1.s *= ds;
		h0.v *= dv; h1.v *= dv;

		if (!solid && sameColor)
		{
			// 光は冷えて隣の色相へ流れる。流れる量も1粒ずつ違う。
			const float drift = DriftDegrees(c0) * Rand(0.45f, 1.25f) * variety / 360.0f;
			h1.h += drift;
			h1.s = (std::min)(1.0f, h1.s * 1.12f);
			// 半分ほどの粒は、出た瞬間の芯を白っぽくする（熱い芯 → 色の付いた尾）。
			if (Rand(0.0f, 1.0f) < 0.5f) h0.s *= 1.0f - 0.35f * (std::min)(variety, 1.0f);
		}

		const XMFLOAT3 a = FromHsv(h0), b = FromHsv(h1);
		p.color0 = XMFLOAT4(a.x, a.y, a.z, p.color0.w);
		p.color1 = XMFLOAT4(b.x, b.y, b.z, p.color1.w);
	}

	// ---------------- 動かす ----------------
	// このフレームに出した粒を CPU版 / GPU版へ渡して動かす。
	//  CPU版: ここで動かす（以前と同じ）。
	//  GPU版: 時間だけ進め、実際に動かすのは描く直前の Compute Shader（Draw2D）。
	void Simulate(float dt)
	{
		time += dt;
		const bool wantGpu = GetSettings().gpuParticles && GpuScreenParticleSystem::IsSupported();
		if (wantGpu != usingGpuParticles)
		{
			// 切り替えた瞬間は、もう片方に残った粒を消す（両方で描かないように）。
			cpuParticles.Clear();
			gpuParticles.Clear();
			usingGpuParticles = wantGpu;
		}

		const float variety = std::clamp(GetSettings().colorVariety, 0.0f, 2.0f);
		for (Particle& p : particles)
		{
			if (variety > 0.0f) Colorize(p, variety);
			usedDrawKeys.set(p.DrawKey() & 0x1ffu);
			if (usingGpuParticles) gpuParticles.Add(p);
			else cpuParticles.Add(p);
		}
		particles.clear();

		if (usingGpuParticles) gpuParticles.Advance(dt);
		else cpuParticles.Simulate(dt);
	}

	size_t ParticleCount() const
	{
		return particles.size() + (usingGpuParticles ? gpuParticles.ApproxCount() : cpuParticles.Count());
	}

	// ---------------- 描く ----------------
	Texture* EnsureLegacyTexture(int index)
	{
		if (index < 0 || index >= kLegacyTexCount) return nullptr;
		const size_t i = static_cast<size_t>(index);
		if (legacyTextures[i]) return legacyTextures[i].get();
		if (legacyTextureFailed[i]) return nullptr;
		try
		{
			auto texture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(kLegacyTexturePaths[index]));
			if (!texture) { legacyTextureFailed[i] = true; return nullptr; }
			legacyTextures[i] = texture;
			return texture.get();
		}
		catch (...)
		{
			legacyTextureFailed[i] = true;
			return nullptr;
		}
	}

	Texture* EnsureTexture(int index)
	{
		if (index < 0 || index >= TexCount) return nullptr;
		if (textures[static_cast<size_t>(index)]) return textures[static_cast<size_t>(index)].get();
		if (textureFailed[static_cast<size_t>(index)]) return nullptr;
		try
		{
			auto texture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(kTexturePaths[index]));
			if (!texture)
			{
				textureFailed[static_cast<size_t>(index)] = true;
				return nullptr;
			}
			textures[static_cast<size_t>(index)] = texture;
			return texture.get();
		}
		catch (...)
		{
			textureFailed[static_cast<size_t>(index)] = true;
			return nullptr;
		}
	}

	// 演出の絵を、最初に使う瞬間ではなく先に読んでおく。ビルド直後の初回は画像の変換とキャッシュ書き込みが走り、
	// ゴールに触った瞬間（紙吹雪・光など十数枚を一度に初めて使う）に約1秒固まっていた。
	// 1フレームに budget 枚ずつ読む。全部読み終えたら true。
	int prewarmCursor = 0;
	bool PrewarmTexturesStep(int budget)
	{
		constexpr int kTex2D = static_cast<int>(TexCount);
		constexpr int kTex3D = static_cast<int>(Tex3DCount);
		const int total = kTex2D + kTex3D + kLegacyTexCount;
		while (prewarmCursor < total && budget > 0)
		{
			const int i = prewarmCursor++;
			const bool alreadyLoaded =
				(i < kTex2D) ? (textures[static_cast<size_t>(i)] || textureFailed[static_cast<size_t>(i)]) :
				(i < kTex2D + kTex3D) ? (textures3D[static_cast<size_t>(i - kTex2D)] || texture3DFailed[static_cast<size_t>(i - kTex2D)]) :
				(legacyTextures[static_cast<size_t>(i - kTex2D - kTex3D)] || legacyTextureFailed[static_cast<size_t>(i - kTex2D - kTex3D)]);
			if (alreadyLoaded) continue;
			if (i < kTex2D) EnsureTexture(i);
			else if (i < kTex2D + kTex3D) EnsureTexture3D(i - kTex2D);
			else EnsureLegacyTexture(i - kTex2D - kTex3D);
			--budget;
		}
		return prewarmCursor >= total;
	}

	// Sprite2D パスで、アンカーを画面へ映した所に平らな2Dの絵として描く。
	// 座標は SpriteShader と同じ「画面中心が原点・右と上が正のピクセル」。
	// 画像（と絵柄）ごとに1回のドローコールでまとめて描く（以前は粒1個ごとに1回だった）。
	void Draw2D()
	{
		if (usingGpuParticles ? gpuParticles.ApproxCount() == 0 : cpuParticles.Count() == 0) return;

		ScreenParticleView view{};
		if (!view.BuildFromActiveCamera()) return;
		view.referenceDepth = kReferenceDepth;
		view.sizeScale = (std::max)(GetSettings().sizeScale, 0.01f);
		view.alphaScale = presentationAlpha;
		view.flatSquash = kFlatSquash;

		// 開始演出・ポーズ・ゲームオーバーの間は、演出の上に出さないよう描かない（ゴール演出は覆わない）。
		// GPU版はこの間も粒を動かし続けたいので、描画パスなしで呼ぶ。
		const bool hidden = presentationAlpha <= 0.002f;
		if (hidden && !usingGpuParticles) return;
		if (!hidden) BuildDrawPasses(view);
		const ScreenParticleDrawPass* passes = hidden ? nullptr : drawPasses.data();
		const size_t passCount = hidden ? 0 : drawPasses.size();

		if (usingGpuParticles) gpuParticles.Draw(view, passes, passCount);
		else cpuParticles.Draw(view, passes, passCount);
	}

	// 画像ごとに、奥から手前の順で描画パスを並べる。ぼけた光は一番奥、きらめきは一番手前。
	// 先に「物」（通常のアルファ）を描き、その上に「光」を加算で重ねる。
	// 1周目: 以前の絵柄の粒（歯車）。2周目: 今の絵柄。
	void BuildDrawPasses(const ScreenParticleView& view)
	{
		static constexpr int kDrawOrder[TexCount] = {
			TexSmoke, TexStreamer, TexLeaf, TexDryLeaf, TexPetal, TexSprout, TexConfetti, TexChainLink, TexChainBroken, TexMetalShard,
			TexGlow, TexRays, TexMagicCircle, TexFlareHex, TexRing, TexImpact, TexTwirl, TexStreak, TexSpark, TexSeed,
			TexRune0, TexRune1, TexRune2, TexKeyhole, TexKeyIcon, TexGem, TexSun, TexMoon, TexStar,
			TexDot, TexGlint, TexSparkle,
		};
		// 2Dの粒は画面の手前に描かれ、深度で隠れない。大きいとモデルを覆って何が起きたか見えなくなるので、
		// 全体を小さめにし、近くのギミックでも大きくなりすぎないよう抑える。
		constexpr float k2DScale = 0.78f;
		const float height = view.canvasHeight;

		drawPasses.clear();
		for (int pass = 0; pass < 2; ++pass)
		{
			const bool classicPass = (pass == 0);
			for (const int tex : kDrawOrder)
			{
				if (classicPass && tex >= kLegacyTexCount) continue;
				Particle probe{};
				probe.texture = tex;
				probe.classic = classicPass;
				const uint32_t key = probe.DrawKey();
				if (!usedDrawKeys.test(key & 0x1ffu)) continue;

				Texture* texture = classicPass ? EnsureLegacyTexture(tex) : EnsureTexture(tex);
				if (!texture) continue;

				ScreenParticleDrawPass dp{};
				dp.key = key;
				dp.texture = texture;
				dp.additive = !classicPass && !IsSolidTexture(tex);
				// 近いギミックの粒は少し大きく、遠いと小さく。近くても 1 倍ちょっとで頭打ち
				// （以前は 1.6 倍まで大きくなり、目の前のギミックで画面を覆っていた）。
				dp.style.unitPixels = kPixelsPerUnit * view.uiScale * (classicPass ? 1.0f : k2DScale);
				dp.style.depthScaleMin = classicPass ? 0.35f : 0.30f;
				dp.style.depthScaleMax = classicPass ? 1.6f : 1.15f;
				// 画面の半分を超える大きさの光は、大きいほど薄くし、画面の高さで頭打ちにする。
				// 2Dで HUD の上に重なるため、近くで大きな装置が解除されると画面全体（HUDごと）が金色に塗りつぶされていた。
				dp.style.softLimitPixels = height * (classicPass ? 0.5f : 0.24f);
				dp.style.hardLimitPixels = height * (classicPass ? 0.95f : 0.42f);
				drawPasses.push_back(dp);
			}
		}
	}
};

// =====================================================================
// Effect.PlayBuiltIn ノード
// =====================================================================
namespace
{
	// ノードで選べる演出。name はデータに保存する名前、label はノードエディターに出す名前。
	struct BuiltInEffectInfo { const char* name; const char* label; const char* target; };
	constexpr BuiltInEffectInfo kBuiltInEffects[] = {
		{ "KeyPickup", "鍵を拾った光", "cmp_KeyItem" },
		{ "KeyUse", "鍵を使った光", "cmp_KeyItem" },
		{ "ChainUnlock", "鎖が外れた光", "cmp_ChainLock" },
		{ "ChainDenied", "鎖が震えた光（鍵が足りない）", "cmp_ChainLock" },
		{ "UnlockZoneActivate", "解放ゾーンが起動した光", "cmp_ChainUnlockZone / 自動の解除スポットを持つ cmp_ChainLock" },
		{ "UnlockZoneDenied", "解放ゾーンで鍵が足りない光（狙う鎖も震える）", "cmp_ChainUnlockZone / 自動の解除スポットを持つ cmp_ChainLock" },
		{ "SolarOn", "日向装置が ON になった光", "cmp_SolarCell" },
		{ "SolarOff", "日向装置が OFF になった光", "cmp_SolarCell" },
		{ "MoverStart", "動き出した土煙", "動く物（モデルの足元に出す）" },
		{ "MoverStop", "止まった土煙", "動く物（モデルの足元に出す）" },
		{ "TreeStageChange", "木が育った・枯れた・戻った光（モデルが入れ替わる瞬間に出す）", "cmp_TreeGrowth" },
	};

	struct BuiltInRequest { const ECS::World* world = nullptr; ECS::Entity entity{}; std::string name; };
	std::vector<BuiltInRequest>& BuiltInRequests()
	{
		static std::vector<BuiltInRequest> requests;
		return requests;
	}

	constexpr const char* kBuiltInParamKey = "builtInEffect";

	void ConfigurePlayBuiltIn(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Play Built-in Effect";
		node.SetParam(kBuiltInParamKey, std::string(kBuiltInEffects[0].name));
	}

	void DrawPlayBuiltInInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("ゲームに組み込まれた演出（光・粒・3Dの光）を、このノードを持つECSオブジェクトの位置に出します。"
			"位置・色・大きさはギミックの状態から決まるので、ギミックのイベントの受信ノードからつないでください。");
		const std::string current = node.GetParam(kBuiltInParamKey, std::string{});
		const char* preview = current.c_str();
		for (const auto& info : kBuiltInEffects)
			if (current == info.name) preview = info.label;
		if (ImGui::BeginCombo("演出", preview))
		{
			for (const auto& info : kBuiltInEffects)
			{
				const bool selected = current == info.name;
				if (ImGui::Selectable(info.label, selected))
				{
					node.SetParam(kBuiltInParamKey, std::string(info.name));
					node.title = std::string("Play Built-in Effect: ") + info.label;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		for (const auto& info : kBuiltInEffects)
			if (current == info.name) ImGui::TextDisabled("対象: %s", info.target);
	}

	void ExecutePlayBuiltIn(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world || !context.entity.IsValid()) return;
		std::string name = context.node->GetParam(kBuiltInParamKey, std::string{});
		if (name.empty()) return;
		// 演出は sys_GimmickFx が描画の前（PreDraw）にまとめて出す。
		BuiltInRequests().push_back(BuiltInRequest{ context.world, context.entity, std::move(name) });
	}
}

// =====================================================================
// sys_GimmickFx
// =====================================================================
ECS::sys_GimmickFx::sys_GimmickFx()
	: m_impl(std::make_unique<Impl>())
{
}

ECS::sys_GimmickFx::~sys_GimmickFx() = default;

void ECS::sys_GimmickFx::PreDraw(World& world)
{
	const bool running = ShouldRunGameSimulationSafe() && !world.IsInitializationPass();
	// ノードからの演出の依頼のうち、この World 宛てのものを取り出す。
	std::vector<BuiltInRequest> builtInRequests;
	{
		auto& all = BuiltInRequests();
		for (auto it = all.begin(); it != all.end();)
		{
			if (it->world == &world) { builtInRequests.push_back(std::move(*it)); it = all.erase(it); }
			else ++it;
		}
	}

	if (!running)
	{
		// Edit中は何も出さない。Playを止めた瞬間に粒が残らないよう全部消す。
		if (m_impl->wasActive) m_impl->Clear();
		m_impl->wasActive = false;
		m_impl->meshReady.fill(false);
		return;
	}

	if (!m_impl->wasActive)
	{
		// Play開始直後は「今の状態」を覚えるだけ。初期状態で演出が一斉に出ないように。
		m_impl->Clear();
	}
	m_impl->wasActive = true;
	m_impl->presentationAlpha = PresentationRuntime::GameplayFxAlpha(&world);

	// 演出の絵の先読み。シーン切り替え中（ロード画面の裏）なら、読み終わるまで幕を開けさせない。
	// 遊んでいる最中に呼ばれた時（ホットリロードなど）は待たせず、裏で少しずつ読むだけにする。
	if (!m_impl->PrewarmTexturesStep(4) && SceneManager::Instance().IsSwitching())
		SceneManager::Instance().HoldCurrentScenePresentation(&world, 0.3f);

	if (!GetSettings().enabled)
	{
		m_impl->ClearParticles();
		m_impl->shapes3D.clear();
		m_impl->meshReady.fill(false);
		return;
	}

	// F3 の Editor Play Pause 中は演出も止める。
	const float dt = GamePauseState::IsEditorPlayPaused() ? 0.0f : RealDeltaSeconds();
	XMFLOAT3 cam{};
	const bool hasCam = CameraPosition(cam);

	m_impl->BeginFrame3D();
	m_impl->eye = cam;
	m_impl->ObserveKeys(world, dt, cam, hasCam);
	m_impl->ObserveChains(world, dt, cam, hasCam);
	m_impl->ObserveUnlockZones(world, dt, cam, hasCam);
	m_impl->ObserveSolars(world, dt, cam, hasCam);
	m_impl->ObserveMovers(world, dt);
	m_impl->ObserveMotiveParts(dt);
	m_impl->ObserveTrees(world, dt, cam, hasCam);
	m_impl->ObserveGoalCelebration(dt);
	// ノード（Effect.PlayBuiltIn）から頼まれた演出。木の入れ替わりを観察した後に出す。
	for (const BuiltInRequest& request : builtInRequests) m_impl->PlayBuiltIn(world, request.entity, request.name);
	m_impl->Simulate(dt);
	m_impl->Simulate3D(dt);
	m_impl->BuildMeshes3D();
}

// =====================================================================
// GoalCelebrationFx（ゴール演出からの依頼）
// =====================================================================
namespace GoalCelebrationFx
{
	void RequestImpact(const DirectX::XMFLOAT3& at) { GoalRequests().impacts.push_back(at); }

	void RequestTrail(const DirectX::XMFLOAT3& at)
	{
		GoalRequests().trailPending = true;
		GoalRequests().trailAt = at;
	}

	void RequestLanding(const DirectX::XMFLOAT3& ground, const DirectX::XMFLOAT3& chest)
	{
		GoalRequests().landings.emplace_back(ground, chest);
	}

	void SetShower(bool active, const DirectX::XMFLOAT3& center)
	{
		GoalRequests().showerActive = active;
		GoalRequests().showerCenter = center;
	}

	void RequestFinale(const DirectX::XMFLOAT3& at) { GoalRequests().finales.push_back(at); }

	void Clear() { GoalRequests() = GoalFxRequests{}; }
}

DrawPhase3D ECS::sys_GimmickFx::CollectActiveDrawPhases(World& world)
{
	(void)world;
	return (m_impl->wasActive && GetSettings().enabled && m_impl->HasMeshes3D()) ? DrawPhase3D::Unlit : DrawPhase3D::None;
}

void ECS::sys_GimmickFx::Draw(World& world)
{
	if ((world.GetCurrentDrawPass() & DrawPhase3D::Unlit) == DrawPhase3D::None) return;
	if (!m_impl->wasActive || !GetSettings().enabled) return;
	m_impl->Draw3D();
}

void ECS::sys_GimmickFx::DrawSprite2D(World& world)
{
	(void)world;
	if (!m_impl->wasActive || !GetSettings().enabled) return;
	m_impl->Draw2D();
}

void ECS::sys_GimmickFx::ExportToEditor(World& world)
{
	(void)world;
	if (!ImGui::GetCurrentContext()) return;
	try
	{
		if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	}
	catch (...)
	{
		return;
	}

	// 新しいウィンドウは作らず、sys_GameFeel と同じ「Gameplay Debug Keys」へ追記する。
	if (!ImGui::Begin("ゲームプレイ・デバッグキー###Gameplay Debug Keys"))
	{
		ImGui::End();
		return;
	}

	if (ImGui::CollapsingHeader("Gimmick FX（ワールドのエフェクト）"))
	{
		Settings& cfg = GetSettings();
		ImGui::PushID("GimmickFx");
		ImGui::Checkbox("有効", &cfg.enabled);
		ImGui::DragFloat("粒の数", &cfg.intensity, 0.01f, 0.0f, 3.0f, "x%.2f");
		ImGui::DragFloat("粒の大きさ", &cfg.sizeScale, 0.01f, 0.1f, 3.0f, "x%.2f");
		ImGui::Checkbox("鍵", &cfg.keyFx);
		ImGui::SameLine();
		ImGui::Checkbox("鎖", &cfg.chainFx);
		ImGui::SameLine();
		ImGui::Checkbox("解放ゾーン", &cfg.unlockZoneFx);
		ImGui::SameLine();
		ImGui::Checkbox("日向装置", &cfg.solarFx);
		ImGui::Checkbox("動く壁・扉", &cfg.moverFx);
		ImGui::SameLine();
		ImGui::Checkbox("木", &cfg.treeFx);
		ImGui::Checkbox("3Dの光（輪・柱・螺旋・光跡）", &cfg.fx3D);
		ImGui::DragFloat("3Dの光の濃さ", &cfg.intensity3D, 0.01f, 0.0f, 2.0f, "x%.2f");
		ImGui::DragFloat("色の揺らぎ", &cfg.colorVariety, 0.01f, 0.0f, 2.0f, "x%.2f");
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("1粒・1つの形ごとに色相をずらし、光は消えるにつれ隣の色相へ流す（金→珊瑚、若葉→青緑）。0で単色。");
		}
		ImGui::Checkbox("GPUパーティクルで動かす", &cfg.gpuParticles);
		if (ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			ImGui::TextUnformatted("ON: 粒をGPUのバッファに置き、Compute Shaderで動かす（GpuScreenParticleSystem）。\nOFF: CPUで動かす（CpuScreenParticleSystem）。どちらも画像ごとに1回のドローコールでまとめて描く。");
			ImGui::EndTooltip();
		}
		if (cfg.gpuParticles && !GpuScreenParticleSystem::IsSupported())
		{
			ImGui::SameLine();
			ImGui::TextDisabled("（この環境では使えないためCPUで動かしています）");
		}
		ImGui::Text("粒: %d%s / 3Dの形: %d", static_cast<int>(m_impl->ParticleCount()),
			m_impl->usingGpuParticles ? "（GPU・目安）" : "（CPU）", static_cast<int>(m_impl->shapes3D.size()));
		const ScreenParticleRenderer::Stats& stats = ShaderManager::Instance().ScreenParticles().GetLastFrameStats();
		ImGui::Text("粒の描画（全体・前フレーム）: ドローコール %u / CPUの粒 %u / Dispatch %u / GPUへ出した粒 %u",
			stats.drawCalls, stats.cpuInstances, stats.gpuDispatches, stats.gpuSpawns);
		ImGui::TextDisabled("Play中だけ出ます。設定は保存されません（DLLの再読み込みで既定値へ戻ります）。");
		ImGui::PopID();
	}

	ImGui::End();
}

namespace HRGen_sys_GimmickFx
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_GimmickFx);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_GimmickFx>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_GimmickFx(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// 各ギミック（sys_KeyChain / sys_SolarCell / sys_TreeGrowth など）の後で状態を読む。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GimmickFx, 1020, &HRGen_sys_GimmickFx::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_GimmickFx, &HRGen_sys_GimmickFx::Cmd_Rebuild);

	// ゲームに組み込まれた演出をノードから出す。
	{
		const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
		Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
			"Effect.PlayBuiltIn",
			"Play Built-in Effect",
			"Effect",
			"ゲームに組み込まれた演出（鍵・鎖・解放ゾーン・日向装置・動く物・木の光や粒）を、このECSオブジェクトの位置に出します。",
			40,
			ownerId,
			&ConfigurePlayBuiltIn,
			&DrawPlayBuiltInInspector,
			&ExecutePlayBuiltIn);
	}

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_GimmickFx::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_GimmickFx::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
