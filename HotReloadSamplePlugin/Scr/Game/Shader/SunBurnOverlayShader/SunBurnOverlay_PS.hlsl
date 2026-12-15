cbuffer cbHotReloadFullscreen : register(b0)
{
	// data0: intensity, gauge, time, edgeWidth
	float4 g_Data0;
	// data1: centerClear, noiseScale, flickerSpeed, crackStrength
	float4 g_Data1;
	// data2: heat/cold strength, pulseStrength, alphaScale, aspect
	float4 g_Data2;
	// data3: night warning progress, danger progress, state(0/1/2), indicator opacity
	float4 g_Data3;
	// data4: indicator scale, indicator Y, combined hazard, sun/night blend
	float4 g_Data4;
	float4 g_BurnColor;
	float4 g_CoreColor;
	float4 g_DarkColor;
	float4 g_NightEdgeColor;
	float4 g_NightCoreColor;
	float4 g_NightDarkColor;
};

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float Hash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

float Noise(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	float a = Hash21(i);
	float b = Hash21(i + float2(1.0f, 0.0f));
	float c = Hash21(i + float2(0.0f, 1.0f));
	float d = Hash21(i + float2(1.0f, 1.0f));
	float2 u = f * f * (3.0f - 2.0f * f);
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm(float2 p)
{
	float v = 0.0f;
	float a = 0.5f;
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		v += Noise(p) * a;
		p = p * 2.07f + 17.17f;
		a *= 0.5f;
	}
	return v;
}

float SdRoundBox(float2 p, float2 halfSize, float radius)
{
	float2 q = abs(p) - halfSize + radius;
	return min(max(q.x, q.y), 0.0f) + length(max(q, 0.0f)) - radius;
}

float SdfMask(float distanceValue)
{
	float aa = max(fwidth(distanceValue), 0.00035f);
	return 1.0f - smoothstep(-aa, aa, distanceValue);
}

float CircleMask(float2 p, float radius)
{
	return SdfMask(length(p) - radius);
}

float4 main(PSInput input) : SV_TARGET
{
	float intensity = saturate(g_Data0.x);
	if (intensity <= 0.001f) discard;

	float gauge = saturate(g_Data0.y);
	float time = g_Data0.z;
	float edgeWidth = clamp(g_Data0.w, 0.02f, 0.95f);
	float centerClear = saturate(g_Data1.x);
	float noiseScale = max(g_Data1.y, 1.0f);
	float flickerSpeed = max(g_Data1.z, 0.0f);
	float crackStrength = max(g_Data1.w, 0.0f);
	float flowStrength = max(g_Data2.x, 0.0f);
	float pulseStrength = max(g_Data2.y, 0.0f);
	float alphaScale = max(g_Data2.z, 0.0f);
	float aspect = max(g_Data2.w, 0.01f);
	float warningProgress = saturate(g_Data3.x);
	float dangerProgress = saturate(g_Data3.y);
	float nightState = clamp(g_Data3.z, 0.0f, 2.0f);
	float indicatorOpacity = saturate(g_Data3.w);
	float indicatorScale = clamp(g_Data4.x, 0.50f, 2.0f);
	float indicatorY = clamp(g_Data4.y, 0.04f, 0.35f);
	float combinedHazard = saturate(g_Data4.z);
	float nightBlend = saturate(g_Data4.w);
	float indicatorEnabled = step(0.0001f, indicatorOpacity);

	float2 uv = saturate(input.UV);
	float2 centered = uv - 0.5f;
	float2 aspectCentered = float2(centered.x * aspect, centered.y);

	// 画面端ほど強く、中央は操作やステージ確認のため残す。
	float edgeRect = max(abs(centered.x) * 2.0f, abs(centered.y) * 2.0f);
	float edgeStart = saturate(centerClear);
	float edgeEnd = saturate(centerClear + edgeWidth);
	edgeEnd = max(edgeEnd, edgeStart + 0.001f);
	float edgeMask = smoothstep(edgeStart, edgeEnd, edgeRect);
	edgeMask = saturate(edgeMask * smoothstep(0.15f, 1.0f, edgeRect));

	float n = Fbm(uv * noiseScale + float2(time * 0.23f, -time * 0.17f));
	float n2 = Fbm(uv * (noiseScale * 2.15f) + float2(-time * 0.51f, time * 0.29f));

	// ---------------- 日向: 焼け・熱揺らぎ・焦げ割れ ----------------
	float crackA = 1.0f - smoothstep(0.012f, 0.085f, abs(n - 0.56f));
	float crackB = 1.0f - smoothstep(0.010f, 0.075f, abs(n2 - 0.48f));
	float crack = saturate(max(crackA, crackB) * crackStrength * (0.25f + gauge * 0.95f));

	float heatWave = sin((aspectCentered.y * 74.0f + aspectCentered.x * 31.0f)
		+ time * (6.0f + flickerSpeed * 0.5f) + n * 7.0f);
	float heat = saturate(0.5f + 0.5f * heatWave) * flowStrength;
	float sunFlicker = 0.86f + 0.14f * sin(time * flickerSpeed + n * 8.0f);
	float sunPulse = 1.0f + pulseStrength * 0.18f * sin(time * (2.5f + flickerSpeed * 0.12f));

	float hotCore = saturate(heat * 0.55f + n2 * 0.35f + gauge * 0.25f);
	float3 sunBurn = lerp(g_BurnColor.rgb, g_CoreColor.rgb, hotCore);
	float3 sunScorch = g_DarkColor.rgb * (1.0f + gauge * 0.75f);
	float3 sunColor = lerp(sunBurn, sunScorch, saturate(crack * 0.85f));

	float sunAlpha = edgeMask * intensity * alphaScale * sunPulse * sunFlicker;
	sunAlpha *= (0.72f + heat * 0.20f + gauge * 0.28f + crack * 0.35f);
	sunAlpha = saturate(sunAlpha);

	// ---------------- 夜: 中央を塞がない、薄い画面端の冷気 ----------------
	float coldN = Fbm(uv * (noiseScale * 0.62f) + float2(-time * 0.055f, time * 0.075f));
	float coldN2 = Fbm(uv * (noiseScale * 1.18f) + float2(time * 0.085f, -time * 0.060f));

	float radial = length(aspectCentered);
	float nightEdgeStart = max(edgeStart, lerp(0.68f, 0.58f, gauge));
	float nightEdgeEnd = min(1.0f, max(nightEdgeStart + 0.12f, edgeEnd));
	float nightEdgeMask = smoothstep(nightEdgeStart, nightEdgeEnd, edgeRect);

	// 線模様は薄くし、録画のように画面全体が白い網目で覆われるのを防ぐ。
	float veinA = 1.0f - smoothstep(0.018f, 0.085f, abs(coldN - 0.52f));
	float veinB = 1.0f - smoothstep(0.016f, 0.075f, abs(coldN2 - 0.56f));
	float coldVeins = saturate(max(veinA, veinB) * crackStrength * (0.12f + gauge * 0.30f));

	float inwardWave = 0.5f + 0.5f * sin(
		radial * 28.0f
		- time * (1.2f + flickerSpeed * 0.08f)
		+ coldN * 4.0f);
	float coldFlow = saturate(inwardWave * 0.34f + coldN2 * 0.28f) * flowStrength;

	float nightBreath = 0.5f + 0.5f * sin(time * (1.6f + flickerSpeed * 0.06f) + coldN * 3.0f);
	float nightPulse = 1.0f + pulseStrength * (0.035f + gauge * 0.075f)
		* sin(time * (2.1f + flickerSpeed * 0.04f) + coldN2 * 3.5f);

	float coldCore = saturate(coldFlow * 0.28f + coldN2 * 0.20f + gauge * 0.25f);
	float3 nightBase = lerp(g_NightDarkColor.rgb, g_NightEdgeColor.rgb, 0.42f + coldCore * 0.38f);
	float3 nightColor = lerp(nightBase, g_NightCoreColor.rgb, coldCore * 0.30f);
	nightColor = lerp(nightColor, g_NightDarkColor.rgb, coldVeins * 0.36f);

	// Warning/Dangerとも画面端だけ。中央へ足すinnerWarningは廃止する。
	float nightAlpha = nightEdgeMask * intensity * alphaScale * nightPulse;
	nightAlpha *= (0.30f + gauge * 0.32f + coldFlow * 0.12f + coldVeins * 0.10f);
	nightAlpha *= (0.88f + nightBreath * 0.12f);
	nightAlpha = min(saturate(nightAlpha), 0.58f);

	// 補色の赤橙と青を通常のlerpで混ぜると、中間値が灰白色になりやすい。
	// 切替中は色相を直接混ぜず、優勢側を選びながら一度だけ暗くする。
	float hazardSide = step(0.5f, nightBlend);
	float transitionCenter = 1.0f - abs(nightBlend * 2.0f - 1.0f);
	float3 color = lerp(sunColor, nightColor, hazardSide);
	float alpha = lerp(sunAlpha, nightAlpha, hazardSide);
	alpha *= lerp(1.0f, 0.64f, saturate(transitionCenter));

	// 日向ダメージと夜ダメージが重なった場合は、同じ画素へ赤と青を
	// 合成しない。斜め方向で領域を分け、双方を同時に示しながら
	// 画面全体が白くなることを防ぐ。ノイズは境界を僅かに揺らすだけにする。
	if (combinedHazard > 0.001f)
	{
		float splitAxis = aspectCentered.x - aspectCentered.y * 0.58f + (n - 0.5f) * 0.055f;
		float nightSide = step(0.0f, splitAxis);
		float splitSeam = 1.0f - smoothstep(0.0f, 0.030f, abs(splitAxis));

		float combinedSunAlpha = min(sunAlpha, 0.46f) * (1.0f - nightSide);
		float combinedNightAlpha = min(nightAlpha, 0.46f) * nightSide;
		float combinedAlpha = max(combinedSunAlpha, combinedNightAlpha);
		combinedAlpha *= lerp(1.0f, 0.62f, splitSeam);

		float3 combinedColor = lerp(sunColor, nightColor, nightSide);
		// HDR上でも白飛びしないよう、重複時だけ輝度上限を設ける。
		float combinedLuma = dot(combinedColor, float3(0.2126f, 0.7152f, 0.0722f));
		combinedColor *= min(1.0f, 0.48f / max(combinedLuma, 0.0001f));
		combinedColor *= 0.78f;

		color = lerp(color, combinedColor, combinedHazard);
		alpha = lerp(alpha, min(combinedAlpha, 0.46f), combinedHazard);
	}

	// 画面端の夜演出だけを抑える。上部インジケーターはこの後で合成し、
	// 明るさと可読性を夜Blendの強さに左右されないようにする。
	float energy = lerp(0.75f + intensity * 0.55f, 0.50f + intensity * 0.22f, nightBlend);
	energy = lerp(energy, min(energy, 0.82f), combinedHazard);
	color *= energy;
	alpha = lerp(alpha, min(alpha, 0.58f), nightBlend);
	alpha = lerp(alpha, min(alpha, 0.46f), combinedHazard);

	// ---------------- 夜接近インジケーター ----------------
	// 画面上部中央へ、Warning中は三日月+接近ゲージ、Danger中は
	// 感嘆符+消失ゲージを表示する。テクスチャやフォントへ依存しないため、
	// Sceneごとの追加画像がなくても常に同じ見え方になる。
	float indicatorActive = indicatorEnabled * step(0.5f, nightState);
	if (indicatorActive > 0.001f)
	{
		float dangerState = step(1.5f, nightState);
		float phaseProgress = lerp(warningProgress, dangerProgress, dangerState);
		float2 indicatorP = float2((uv.x - 0.5f) * aspect, uv.y - indicatorY) / indicatorScale;

		float2 iconP = indicatorP;
		float outerCircle = CircleMask(iconP, 0.027f);
		float innerCircle = CircleMask(iconP - float2(0.010f, -0.004f), 0.023f);
		float crescent = saturate(outerCircle - innerCircle);
		float ring = saturate(outerCircle - CircleMask(iconP, 0.020f));
		float exclamationStem = SdfMask(SdRoundBox(iconP - float2(0.0f, -0.004f), float2(0.0038f, 0.0105f), 0.0036f));
		float exclamationDot = CircleMask(iconP - float2(0.0f, 0.0145f), 0.0043f);
		float dangerIcon = max(ring * 0.78f, max(exclamationStem, exclamationDot));
		float iconMask = lerp(crescent, dangerIcon, dangerState);

		float2 barP = indicatorP - float2(0.0f, 0.042f);
		float barOuter = SdfMask(SdRoundBox(barP, float2(0.145f, 0.0100f), 0.0090f));
		float barInner = SdfMask(SdRoundBox(barP, float2(0.137f, 0.0055f), 0.0050f));
		float fillEdge = lerp(-0.137f, 0.137f, phaseProgress);
		float fillMask = barInner * (1.0f - smoothstep(fillEdge - 0.003f, fillEdge + 0.003f, barP.x));

		// 6分割の小さな切れ目で、残り距離/危険進行が瞬時に読み取れるようにする。
		float segmentCoord = (barP.x + 0.137f) / (0.274f / 6.0f);
		float segmentDistance = abs(frac(segmentCoord) - 0.5f);
		float segmentGap = 1.0f - smoothstep(0.455f, 0.495f, segmentDistance);
		fillMask *= segmentGap;

		float entryPulse = 0.88f + 0.12f * sin(time * lerp(3.2f, 7.0f, dangerState));
		float urgentPulse = lerp(1.0f, 0.82f + 0.18f * sin(time * 11.0f), dangerState * phaseProgress);
		float3 indicatorBase = lerp(g_NightEdgeColor.rgb, g_NightCoreColor.rgb, 0.48f + phaseProgress * 0.38f);
		// 危険時も白へ寄せず、青の彩度を維持する。重複危険時は
		// ごく僅かに紫へ寄せ、日向と夜の同時発生を区別する。
		float3 indicatorDanger = lerp(g_NightCoreColor.rgb, float3(0.34f, 0.57f, 0.96f), 0.30f + phaseProgress * 0.45f);
		float3 combinedIndicator = lerp(indicatorDanger, float3(0.58f, 0.30f, 0.82f), 0.24f);
		indicatorDanger = lerp(indicatorDanger, combinedIndicator, combinedHazard);
		float3 indicatorColor = lerp(indicatorBase, indicatorDanger, dangerState);

		float frameMask = saturate(barOuter - barInner) * 0.72f;
		float indicatorMask = max(iconMask, max(frameMask, fillMask));
		float indicatorAlpha = indicatorMask * indicatorOpacity * indicatorActive * entryPulse * urgentPulse;
		indicatorAlpha *= lerp(0.72f + warningProgress * 0.18f, 0.86f + dangerProgress * 0.14f, dangerState);
		indicatorAlpha = saturate(indicatorAlpha);

		color = lerp(color, indicatorColor, indicatorAlpha);
		alpha = saturate(alpha + indicatorAlpha * (1.0f - alpha));
	}

	return float4(color, alpha);
}
