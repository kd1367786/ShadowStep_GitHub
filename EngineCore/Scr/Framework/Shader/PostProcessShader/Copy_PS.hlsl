cbuffer cbPostProcess : register(b0)
{
	float4 Params0;
	// Params1.x: 暗転 0..1（ApplySceneFade）。Params1.y: 最終トーンマップに入る露出（暗転を画面の見た目に合わせる用）。
	float4 Params1;
	float4 ScreenSize;
	// Cinematic look 使用時: rgb = 空気（霧）の色。それ以外では未使用。
	float4 Reserved;
	// Scene grade (3D scene only, applied before 2D/UI is drawn on top).
	// All zero = plain copy. Set by PostProcessShader::SetSceneGradeOverride.
	// Params2: desaturate, darken, vignette, contrast
	// Params3: tint rgb, tint amount
	float4 Params2;
	float4 Params3;
	// Cinematic look (3D scene only). PostProcessShader::FillCinematicCB.
	// Params4: x=enable, y=chromatic aberration (px), z=grain, w=vignette
	// Params5: x=frame seed, y=muted (desaturate), z=split tone, w=black haze
	float4 Params4;
	float4 Params5;
};

Texture2D g_SrcTex : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

float3 ApplySceneGrade(float3 c, float2 uv)
{
	float desaturate = saturate(Params2.x);
	float darken = saturate(Params2.y);
	float vignette = saturate(Params2.z);
	float contrast = clamp(Params2.w, -0.9, 2.0);
	float tintAmount = saturate(Params3.w);

	c = max(c, 0.0);
	float luma = dot(c, kLuma);

	// Drain color toward luminance.
	c = lerp(c, luma.xxx, desaturate);

	// Re-color with the tint while keeping the brightness shape (monochrome-tint look).
	c = lerp(c, luma * Params3.rgb, tintAmount);

	// Contrast around middle grey in linear HDR (power curve keeps it positive).
	c = 0.18 * pow(max(c / 0.18, 0.0), 1.0 + contrast);

	// Darken the whole image.
	c *= 1.0 - darken;

	// Vignette closing in from the screen edges (aspect corrected).
	float aspect = (ScreenSize.y > 0.0) ? ScreenSize.x / ScreenSize.y : 1.0;
	float2 d = (uv - 0.5) * float2(aspect, 1.0);
	float r = length(d);
	c *= 1.0 - vignette * smoothstep(0.20, 0.95, r);

	return c;
}

// 暗転。リニア HDR のまま掛け算すると、強く光る所（草の照り返しなど）だけが暗い中に浮いて残る。
// 以前は Reinhard（c/(1+c)）で近似していたが、実際の最終トーンマップ（PostProcess_PS.hlsl の AgX + ルック）とは
// 曲線が違い、AgX の暗部の沈み込みも強いため、暗転の途中で草だけが先に見えていた。
// ここでは最終トーンマップと同じ AgX の曲線（灰色の明るさ）で「画面に出る明るさ」を求め、それを (1 - fade) 倍にする
// 入力の明るさを逆算して、色はそのまま明るさだけを下げる。どの明るさの所も画面上で同じ割合で黒へ沈む。
static const float kFadeAgxMinEv = -12.47393f;
static const float kFadeAgxMaxEv = 4.026069f;
static const float kFadeLookExposure = 0.90f;      // PostProcess_PS.hlsl の kLookExposure
static const float kFadeLookSlope = 1.04f;         // 同 kLookSlope
static const float kFadeDisplayPower = 1.25f * 2.2f; // 同 kLookPower × 表示ガンマ

float FadeAgxContrast(float x)
{
	float x2 = x * x;
	float x4 = x2 * x2;
	return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f;
}

float3 ApplySceneFade(float3 c, float fade)
{
	if (fade >= 0.9999)
	{
		return float3(0.0, 0.0, 0.0);
	}
	c = max(c, 0.0);
	const float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
	const float exposure = max(Params1.y, 1.0e-4) * kFadeLookExposure;
	if (luma <= 1.0e-8)
	{
		return c * (1.0 - fade);
	}

	// 灰色の明るさを AgX のログ空間（0..1）へ。
	const float range = kFadeAgxMaxEv - kFadeAgxMinEv;
	const float n = saturate((clamp(log2(luma * exposure), kFadeAgxMinEv, kFadeAgxMaxEv) - kFadeAgxMinEv) / range);
	const float g = saturate(FadeAgxContrast(n));
	// 表示の明るさ = (g * slope)^(power*2.2) なので、それを (1-fade) 倍にする g は閉じた式で出る。
	const float gTarget = g * pow(1.0 - fade, 1.0 / kFadeDisplayPower);
	if (gTarget <= 0.0)
	{
		return float3(0.0, 0.0, 0.0);
	}
	// 曲線（単調増加）を二分探索で逆に辿り、目標の g になるログ空間の位置を求める。
	float lo = 0.0;
	float hi = n;
	[unroll]
	for (int i = 0; i < 16; ++i)
	{
		const float mid = 0.5 * (lo + hi);
		if (saturate(FadeAgxContrast(mid)) < gTarget) lo = mid;
		else hi = mid;
	}
	const float nTarget = 0.5 * (lo + hi);
	const float lumaTarget = exp2(nTarget * range + kFadeAgxMinEv) / exposure;
	// ログ空間の下限より暗い所は、曲線の外なので単純に掛け算する。
	const float scale = (n <= 0.0) ? (1.0 - fade) : saturate(lumaTarget / luma);
	return c * scale;
}

// ================= 映画的な空気感（Cinematic look） =================
//
// 参考にした学生作品の紹介映像（荒野のメカ戦・廃墟の夜戦）に共通する要素:
//   - 色が沈み、暗部は青緑・明部は暖色に寄る（ティール＆オレンジ）
//   - 黒が真っ黒にならず、空気の色で乳白色に浮く（遠景と同じ霞が手前にもある）
//   - レンズの色ずれ（画面の隅ほど赤と青がずれる）
//   - フィルムの粒子感と、強めの周辺減光
// どれも 3D シーンだけに掛ける（UI はこの後に描かれる）。入力・出力はリニア HDR。

float Hash12(float2 p)
{
	float3 p3 = frac(float3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return frac((p3.x + p3.y) * p3.z);
}

// 画面の隅ほど赤を外へ・青を内へずらす（樽型の色収差）。中心はずれない。
float3 SampleWithChromaticAberration(float2 uv, float px)
{
	float3 base = g_SrcTex.Sample(g_Sampler, uv).rgb;
	if (px <= 0.01)
	{
		return base;
	}

	float aspect = (ScreenSize.y > 0.0) ? ScreenSize.x / ScreenSize.y : 1.0;
	float2 fromCenter = uv - 0.5;
	float2 dirAspect = fromCenter * float2(aspect, 1.0);
	float r2 = dot(dirAspect, dirAspect);          // 中心 0、隅で約 0.8（16:9）
	float2 dir = (r2 > 1.0e-6) ? normalize(fromCenter) : float2(0.0, 0.0);
	float2 offset = dir * ScreenSize.zw * px * saturate(r2 * 1.25);

	float red = g_SrcTex.Sample(g_Sampler, uv + offset).r;
	float blue = g_SrcTex.Sample(g_Sampler, uv - offset).b;
	return float3(red, base.g, blue);
}

float3 ApplyCinematicGrade(float3 c, float2 uv, float2 pixel)
{
	float muted = saturate(Params5.y);
	float splitTone = saturate(Params5.z);
	float blackHaze = max(Params5.w, 0.0);
	float grain = max(Params4.z, 0.0);
	float vignette = saturate(Params4.w);
	float3 hazeColor = max(Reserved.rgb, 0.0);

	c = max(c, 0.0);

	// 1) 黒を空気の色へ持ち上げる。暗い所ほど効き、明るい所には影響しない。
	float luma = dot(c, kLuma);
	float hazeMask = 1.0 - smoothstep(0.0, 0.12, luma);
	c += hazeColor * blackHaze * (0.35 + 0.65 * hazeMask);

	// 2) 彩度を沈める。ただし強く光る所（エフェクト・発光）は色を残して浮かせる。
	luma = dot(c, kLuma);
	float keepGlow = smoothstep(1.0, 4.0, luma);
	c = lerp(c, luma.xxx, muted * (1.0 - keepGlow));

	// 3) スプリットトーン。中間グレー(0.18)を境に、暗部は青緑・明部は暖色へ。輝度は保つ。
	float ev = log2(max(luma, 1.0e-5) / 0.18);
	float shadowW = saturate(-ev / 4.0);
	float highW = saturate(ev / 3.0);
	float3 toneMul = 1.0
		+ float3(-0.10, 0.02, 0.12) * shadowW * splitTone
		+ float3(0.10, 0.03, -0.09) * highW * splitTone;
	float3 toned = c * toneMul;
	float tonedLuma = dot(toned, kLuma);
	c = (tonedLuma > 1.0e-6) ? toned * (luma / tonedLuma) : c;

	// 4) 周辺減光（最終パスの弱い減光に加えて、シーンだけ少し強く絞る）。
	float aspect = (ScreenSize.y > 0.0) ? ScreenSize.x / ScreenSize.y : 1.0;
	float2 d = (uv - 0.5) * float2(aspect, 1.0);
	float r = length(d);
	c *= 1.0 - vignette * smoothstep(0.30, 1.05, r);

	// 5) フィルムグレイン。中間調で最も強く、白飛び・真っ黒の所では弱い。毎フレーム動かす。
	if (grain > 0.0001)
	{
		float seed = Params5.x;
		float n0 = Hash12(pixel + float2(seed * 17.13, seed * 7.31));
		float n1 = Hash12(pixel * 1.37 + float2(seed * 3.77, seed * 11.9));
		float n = (n0 + n1) - 1.0; // 三角分布 -1..1
		float l = dot(c, kLuma);
		float tonal = l / (l + 0.18);              // 0..1 の知覚的な明るさ
		float response = 4.0 * tonal * (1.0 - tonal); // 中間調で 1
		c *= max(1.0 + n * grain * (0.35 + 0.65 * response), 0.0);
	}

	return max(c, 0.0);
}

float4 main(PSInput input) : SV_TARGET
{
	bool cinematic = Params4.x > 0.5;

	float4 c = g_SrcTex.Sample(g_Sampler, input.UV);
	if (cinematic)
	{
		c.rgb = SampleWithChromaticAberration(input.UV, Params4.y);
	}

	if (Params2.x + Params2.y + Params2.z + abs(Params2.w) + Params3.w > 0.0001)
	{
		c.rgb = ApplySceneGrade(c.rgb, input.UV);
	}

	if (cinematic)
	{
		c.rgb = ApplyCinematicGrade(c.rgb, input.UV, input.Pos.xy);
	}

	// 暗転は最後に掛ける（空気の色で黒を持ち上げた後でも、完全な黒まで落とせるように）。
	float fade = saturate(Params1.x);
	if (fade > 0.0001)
	{
		c.rgb = ApplySceneFade(c.rgb, fade);
	}
	return c;
}
