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

float3 Rec709ToRec2020(float3 c)
{
	return float3(
		0.6274040 * c.r + 0.3292820 * c.g + 0.0433136 * c.b,
		0.0690970 * c.r + 0.9195400 * c.g + 0.0113612 * c.b,
		0.0163916 * c.r + 0.0880132 * c.g + 0.8955950 * c.b);
}

float3 LinearNitsToPQ(float3 nits)
{
	float3 x = max(nits / 10000.0, 0.0);

	const float m1 = 2610.0 / 16384.0;
	const float m2 = 2523.0 / 32.0;
	const float c1 = 3424.0 / 4096.0;
	const float c2 = 2413.0 / 128.0;
	const float c3 = 2392.0 / 128.0;

	float3 xm1 = pow(x, m1);
	return pow((c1 + c2 * xm1) / (1.0 + c3 * xm1), m2);
}

// --- 出力量子化前のディザ（バンディング対策）---
// HDR10 は 10bit PQ。SDR より段数は多いが、PQ は暗部の刻みが細かいぶん
// 空や霧の緩いグラデーションでは依然として縞が見える。丸める直前に散らす。
float InterleavedGradientNoise(float2 pixel)
{
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// 一様乱数の差をとって [-1,1] の三角分布にする。
float TriangularDither(float2 pixel)
{
	float n0 = InterleavedGradientNoise(pixel);
	float n1 = InterleavedGradientNoise(pixel + float2(37.0, 17.0));
	return n0 - n1;
}

// lsb には出力ビット深度 1 段分（10bit なら 1/1023）を渡す。0 で無効。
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
	float sdrWhiteNits = (Params1.x > 1.0) ? Params1.x : 200.0;
	float peakNits = (Params1.y > sdrWhiteNits) ? Params1.y : 1000.0;

	float3 scene = max(col * exposure, 0.0);
	scene = ApplyColorGradingLinear(scene);

	float3 base = ACESFilm(scene);
	base = ApplyColorGradeLut2D(base);

	float luminance = dot(scene, REC709_LUMA);
	float highlight = saturate((luminance - 1.0) / 3.0);
	float outNits = lerp(sdrWhiteNits, peakNits, highlight);

	float3 nits = min(base * outNits, float3(peakNits, peakNits, peakNits));
	nits = Rec709ToRec2020(nits);

	// PQ へ変換した後＝実際に 10bit へ丸められる空間でディザを足す。
	// Params1.z = 出力 1LSB 分の大きさ。
	float3 pq = LinearNitsToPQ(nits);
	pq = ApplyOutputDither(pq, input.Pos.xy, Params1.z);
	return float4(saturate(pq), 1.0);
}
