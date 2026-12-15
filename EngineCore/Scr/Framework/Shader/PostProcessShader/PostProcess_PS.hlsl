cbuffer cbPostProcess : register(b0)
{
	float4 Params0;
	float4 Params1;
	float4 ScreenSize;
	float4 Reserved;
	float4 Params2;
	float4 Params3;
	float4 Params4;
	float4 Params5;
};

Texture2D g_SrcTex : register(t0);
Texture2D g_ColorGradeLut : register(t1);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

static const float3 REC709_LUMA = float3(0.2126, 0.7152, 0.0722);

float3 ApplyFXAA(Texture2D tex, SamplerState samp, float2 uv, float2 rcpFrame)
{
	static const float FXAA_SPAN_MAX = 8.0;
	static const float FXAA_REDUCE_MUL = 1.0 / 8.0;
	static const float FXAA_REDUCE_MIN = 1.0 / 128.0;

	float3 rgbNW = tex.Sample(samp, uv + float2(-1, -1) * rcpFrame).rgb;
	float3 rgbNE = tex.Sample(samp, uv + float2(1, -1) * rcpFrame).rgb;
	float3 rgbSW = tex.Sample(samp, uv + float2(-1, 1) * rcpFrame).rgb;
	float3 rgbSE = tex.Sample(samp, uv + float2(1, 1) * rcpFrame).rgb;
	float3 rgbM = tex.Sample(samp, uv).rgb;

	float lumaNW = dot(rgbNW, REC709_LUMA);
	float lumaNE = dot(rgbNE, REC709_LUMA);
	float lumaSW = dot(rgbSW, REC709_LUMA);
	float lumaSE = dot(rgbSE, REC709_LUMA);
	float lumaM = dot(rgbM, REC709_LUMA);

	float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
	float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));

	float2 dir;
	dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
	dir.y = ((lumaNW + lumaSW) - (lumaNE + lumaSE));

	float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * FXAA_REDUCE_MUL), FXAA_REDUCE_MIN);
	float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
	dir = min(float2(FXAA_SPAN_MAX, FXAA_SPAN_MAX),
		  max(float2(-FXAA_SPAN_MAX, -FXAA_SPAN_MAX), dir * rcpDirMin)) * rcpFrame;

	float3 rgbA = 0.5 * (
		tex.Sample(samp, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
		tex.Sample(samp, uv + dir * (2.0 / 3.0 - 0.5)).rgb);

	float3 rgbB = rgbA * 0.5 + 0.25 * (
		tex.Sample(samp, uv + dir * -0.5).rgb +
		tex.Sample(samp, uv + dir * 0.5).rgb);

	float lumaB = dot(rgbB, REC709_LUMA);
	return (lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB;
}

float3 LiftShadows(float3 color, float shadowLift, float shadowThreshold)
{
	shadowLift = max(shadowLift, 0.0);
	if (shadowLift <= 0.0001)
	{
		return color;
	}

	shadowThreshold = max(shadowThreshold, 0.0001);
	float luma = dot(max(color, 0.0), REC709_LUMA);
	float shadowMask = 1.0 - smoothstep(0.0, shadowThreshold, luma);
	return max(color + shadowLift * shadowMask, 0.0);
}

float3 ApplyTemperatureTint(float3 color, float temperature, float tint)
{
	temperature = clamp(temperature, -1.0, 1.0);
	tint = clamp(tint, -1.0, 1.0);

	float3 balance = float3(
		1.0 + temperature * 0.12 + max(tint, 0.0) * 0.05,
		1.0 + max(-tint, 0.0) * 0.10 - max(tint, 0.0) * 0.06,
		1.0 - temperature * 0.12 + max(tint, 0.0) * 0.05);

	return color * max(balance, float3(0.05, 0.05, 0.05));
}

float3 ApplyColorGradingLinear(float3 color)
{
	float shadowLift = Reserved.x;
	float shadowThreshold = (Reserved.y > 0.0001) ? Reserved.y : 0.30;
	float saturation = max(Reserved.z, 0.0);
	float contrast = max(Reserved.w, 0.0);
	float temperature = Params2.x;
	float tint = Params2.y;
	float3 lift = Params3.rgb;
	float3 gamma = max(Params4.rgb, float3(0.05, 0.05, 0.05));
	float3 gain = max(Params5.rgb, float3(0.0, 0.0, 0.0));

	color = LiftShadows(color, shadowLift, shadowThreshold);
	color = ApplyTemperatureTint(color, temperature, tint);

	color = max(color + lift, 0.0);
	color = pow(max(color, 0.0), 1.0 / gamma);
	color = max(color * gain, 0.0);

	float luma = dot(max(color, 0.0), REC709_LUMA);
	color = lerp(float3(luma, luma, luma), color, saturation);
	color = (color - 0.18) * contrast + 0.18;

	return max(color, 0.0);
}

float3 ApplyColorGradeLut2D(float3 color01)
{
	float intensity = saturate(Params2.z);
	float lutSize = Params2.w;
	if (intensity <= 0.0001 || lutSize < 2.0)
	{
		return color01;
	}

	float3 c = saturate(color01);
	float size = lutSize;
	float maxIndex = size - 1.0;
	float sliceAreaWidth = size * size;

	float blue = c.b * maxIndex;
	float slice0 = floor(blue);
	float slice1 = min(slice0 + 1.0, maxIndex);
	float blendB = blue - slice0;

	float u0 = (slice0 * size + c.r * maxIndex + 0.5) / sliceAreaWidth;
	float u1 = (slice1 * size + c.r * maxIndex + 0.5) / sliceAreaWidth;
	float v = (c.g * maxIndex + 0.5) / size;

	float3 lut0 = g_ColorGradeLut.SampleLevel(g_Sampler, float2(u0, v), 0.0).rgb;
	float3 lut1 = g_ColorGradeLut.SampleLevel(g_Sampler, float2(u1, v), 0.0).rgb;
	float3 lutColor = lerp(lut0, lut1, blendB);

	return lerp(color01, saturate(lutColor), intensity);
}

float3 ACESFilm(float3 x)
{
	const float a = 2.51;
	const float b = 0.03;
	const float c = 2.43;
	const float d = 0.59;
	const float e = 0.14;
	return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// ================= 写実寄りの絵作り =================
//
// 以前は ACES の近似式（Narkowicz）だけで、中間調が明るく持ち上がり、彩度の高い色が
// 蛍光色のように飛ぶため、「ゲームっぽく明るい・平板」な絵になっていた。
// ここでは実写・映画寄りのゲーム（NieR:Automata など）の絵に近づけるため:
//   1. 全体の露出を少し下げる（kLookExposure）。
//   2. AgX トーンマップ: 明るい所ほど色が白へ抜け、フィルムのように色が転ばない。
//   3. ルック: 中間調を沈めて明暗の差を広げ（kLookPower）、AgX で薄くなった彩度を少し戻す。
//   4. 暗部はわずかに青く冷たく、明部はわずかに暖かく（スプリットトーン）。
//   5. 画面の四隅をわずかに落とす（周辺減光）。視線が中央へ集まり、奥行きが出る。
// kTonemapMode = 0 にすると以前の ACES に戻る（比較用）。

static const int   kTonemapMode   = 1;     // 0 = ACES（旧）, 1 = AgX + 写実ルック
static const float kLookExposure  = 0.90f; // 露出の倍率。小さいほど全体が暗い
static const float kLookPower     = 1.25f; // 1 より大きいほど中間調が沈み、明暗がはっきりする
static const float kLookSlope     = 1.04f; // 明部の伸び
static const float kLookSaturation = 1.12f; // AgX で薄くなった彩度の戻し量
static const float kSplitToneAmount = 0.06f; // 暗部の青・明部の暖色の強さ
static const float kVignetteAmount  = 0.22f; // 四隅の暗さ

float3 AgxContrastApprox(float3 x)
{
	float3 x2 = x * x;
	float3 x4 = x2 * x2;
	return 15.5f * x4 * x2
		- 40.14f * x4 * x
		+ 31.96f * x4
		- 6.868f * x2 * x
		+ 0.4298f * x2
		+ 0.1191f * x
		- 0.00232f;
}

// 入力: シーンのリニア HDR。出力: AgX のログ空間を曲線へ通した値（0..1, ガンマ空間）。
float3 AgxBase(float3 color)
{
	const float3x3 agxMat = float3x3(
		0.842479062253094f, 0.0423282422610123f, 0.0423756549057051f,
		0.0784335999999992f, 0.878468636469772f, 0.0784336f,
		0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f);
	const float minEv = -12.47393f;
	const float maxEv = 4.026069f;
	color = mul(max(color, 1.0e-10f), agxMat);
	color = clamp(log2(max(color, 1.0e-10f)), minEv, maxEv);
	color = (color - minEv) / (maxEv - minEv);
	return saturate(AgxContrastApprox(color));
}

float3 AgxLook(float3 c)
{
	c = pow(max(c * kLookSlope, 0.0f), kLookPower);
	float luma = dot(c, REC709_LUMA);
	return max(lerp(luma.xxx, c, kLookSaturation), 0.0f);
}

// AgX のガンマ空間 → 表示用リニア。
float3 AgxEotf(float3 c)
{
	const float3x3 agxMatInv = float3x3(
		1.19687900512017f, -0.0528968517574562f, -0.0529716355144438f,
		-0.0980208811401368f, 1.15190312990417f, -0.0980434501171241f,
		-0.0990297440797205f, -0.0989611768448433f, 1.15107367264116f);
	c = mul(c, agxMatInv);
	return saturate(pow(max(c, 0.0f), 2.2f));
}

float3 AgxFilmic(float3 hdr)
{
	return AgxEotf(AgxLook(AgxBase(hdr)));
}

// 暗部を冷たく、明部を暖かく。輝度は保ったまま色味だけ寄せる。
float3 ApplySplitTone(float3 c)
{
	float luma = dot(c, REC709_LUMA);
	float shadowW = 1.0f - smoothstep(0.0f, 0.35f, luma);
	float highW = smoothstep(0.45f, 1.0f, luma);
	float3 tint = float3(-0.35f, -0.05f, 0.40f) * shadowW + float3(0.30f, 0.08f, -0.30f) * highW;
	float3 toned = max(c * (1.0f + tint * kSplitToneAmount), 0.0f);
	float tonedLuma = dot(toned, REC709_LUMA);
	return (tonedLuma > 1.0e-5f) ? toned * (luma / tonedLuma) : c;
}

float ComputeVignette(float2 uv)
{
	float2 p = uv * 2.0f - 1.0f;
	p.x *= ScreenSize.x / max(ScreenSize.y, 1.0f) * 0.5625f; // 16:9 を基準に縦横比を補正
	float r2 = dot(p, p);
	return lerp(1.0f, smoothstep(2.1f, 0.35f, r2), kVignetteAmount);
}

float3 LinearToSRGB(float3 c)
{
	c = max(c, 0.0);
	float3 low = c * 12.92;
	float3 high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
	return lerp(high, low, step(c, float3(0.0031308, 0.0031308, 0.0031308)));
}

// --- 出力量子化前のディザ（バンディング対策）---
// 空・フォグ・暗部のようなゆるいグラデーションは、8bit / 10bit へ丸める段階で縞になる。
// 丸める直前に 1LSB 幅のノイズを足すと、縞が目に付きにくい粒状感へ置き換わる。
float InterleavedGradientNoise(float2 pixel)
{
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// 一様乱数の差をとって [-1,1] の三角分布にする。
// 一様分布のままだと平均が偏り、暗部がわずかに持ち上がる。
float TriangularDither(float2 pixel)
{
	float n0 = InterleavedGradientNoise(pixel);
	float n1 = InterleavedGradientNoise(pixel + float2(37.0, 17.0));
	return n0 - n1;
}

// lsb には出力ビット深度 1 段分（8bit なら 1/255）を渡す。0 で無効。
float3 ApplyOutputDither(float3 col, float2 pixel, float lsb)
{
	// 分岐なしで書く。lsb = 0 ならそのまま返るのと同じ。
	return col + TriangularDither(pixel) * max(lsb, 0.0);
}

float4 main(PSInput input) : SV_TARGET
{
	float2 rcpFrame = ScreenSize.zw;

	float3 col = (Params0.y > 0.5)
		? ApplyFXAA(g_SrcTex, g_Sampler, input.UV, rcpFrame)
		: g_SrcTex.Sample(g_Sampler, input.UV).rgb;

	float exposure = max(Params0.x, 0.0);

	col = max(col * exposure, 0.0);
	col = ApplyColorGradingLinear(col);
	if (kTonemapMode == 1)
	{
		col = AgxFilmic(col * kLookExposure);
		col = ApplySplitTone(col);
		col *= ComputeVignette(input.UV);
	}
	else
	{
		col = ACESFilm(col);
	}
	col = ApplyColorGradeLut2D(col);

	col = LinearToSRGB(col);
	// ディザは「実際に丸められる空間」で足す必要があるので、sRGB 変換の後に置く。
	// Params1.z = 出力 1LSB 分の大きさ（C++ 側がバックバッファ形式から決める）。
	col = ApplyOutputDither(col, input.Pos.xy, Params1.z);
	return float4(saturate(col), 1.0);
}
