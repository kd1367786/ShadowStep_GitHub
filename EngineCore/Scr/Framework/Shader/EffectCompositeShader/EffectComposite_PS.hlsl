cbuffer cbEffectComposite : register(b0)
{
	float4 g_EffectParams; // x=mode, y=strength, z=param0, w=param1
	float4 g_EffectColor;
};

Texture2D g_EffectTexture : register(t0);
SamplerState g_LinearClamp : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

float3 ApplyEffectShader(float3 sourceColor)
{
	const int mode = (int)round(clamp(g_EffectParams.x, 0.0f, 5.0f));
	const float strength = saturate(g_EffectParams.y);
	float3 filtered = sourceColor;

	if (mode == 1)
	{
		const float contrast = clamp(g_EffectParams.z, 0.10f, 4.0f);
		const float brightness = clamp(g_EffectParams.w, -1.0f, 1.0f);
		float luminance = dot(sourceColor, float3(0.2126f, 0.7152f, 0.0722f));
		luminance = saturate((luminance - 0.5f) * contrast + 0.5f + brightness);
		filtered = luminance.xxx;
	}
	else if (mode == 2)
	{
		const float bands = clamp(round(g_EffectParams.z), 2.0f, 8.0f);
		const float saturation = clamp(g_EffectParams.w, 0.0f, 2.0f);
		const float luminance = dot(sourceColor, float3(0.2126f, 0.7152f, 0.0722f));
		const float3 saturatedColor = lerp(luminance.xxx, sourceColor, saturation);
		const float steps = max(bands - 1.0f, 1.0f);
		filtered = round(saturate(saturatedColor) * steps) / steps;
	}
	else if (mode == 3)
	{
		const float levels = clamp(round(g_EffectParams.z), 2.0f, 16.0f);
		const float steps = max(levels - 1.0f, 1.0f);
		filtered = round(saturate(sourceColor) * steps) / steps;
	}
	else if (mode == 4)
	{
		filtered = 1.0f - saturate(sourceColor);
	}
	else if (mode == 5)
	{
		filtered = saturate(g_EffectColor.rgb);
	}

	return lerp(sourceColor, filtered, strength);
}

float4 main(PSInput input) : SV_TARGET
{
	const float4 effect = g_EffectTexture.Sample(g_LinearClamp, input.UV);
	const float maxRgb = max(effect.r, max(effect.g, effect.b));
	const float storedAlpha = saturate(effect.a);

	// EffekseerのAdditive/一部Materialは透明黒領域でもRTのAlphaに値が残ることがある。
	// このAlphaだけをcoverageとして使うと、Cartoon/Monochrome/Invert後に
	// 元画像の黒背景が不透明な黒としてsceneRTへ戻ってしまう。
	// Shader加工より前のRGB寄与が無い画素は、Effekseer本来の直接描画と同様にsceneへ影響させない。
	if (maxRgb <= 1.0e-5f)
	{
		clip(-1.0f);
	}

	// Alpha Blendで透明RTに描かれた色はpremultiplied相当になる。
	// RGBがAlphaを明確に超える場合はAdditive系とみなし、scene colorを減衰させず加算する。
	const bool additiveLike =
		(storedAlpha <= 1.0e-5f && maxRgb > 1.0e-5f) ||
		(maxRgb > storedAlpha + 0.05f);

	if (additiveLike)
	{
		// Additiveの寄与量そのものをInvert/Posterizeすると弱い粒子が急に白くなるため、
		// 色方向だけを加工し、元のHDR寄与強度は維持する。
		const float contributionScale = max(maxRgb, 1.0e-5f);
		const float3 contributionColor = effect.rgb / contributionScale;
		const float3 filteredContribution = ApplyEffectShader(contributionColor) * contributionScale;
		return float4(filteredContribution, 0.0f);
	}

	float alpha = storedAlpha;
	if (alpha <= 1.0e-5f)
	{
		clip(-1.0f);
	}

	const float3 straightColor = effect.rgb / max(alpha, 1.0e-5f);
	const float3 filteredColor = ApplyEffectShader(straightColor);

	if ((int)round(clamp(g_EffectParams.x, 0.0f, 5.0f)) == 5)
	{
		alpha *= lerp(1.0f, saturate(g_EffectColor.a), saturate(g_EffectParams.y));
	}

	return float4(filteredColor * alpha, alpha);
}
