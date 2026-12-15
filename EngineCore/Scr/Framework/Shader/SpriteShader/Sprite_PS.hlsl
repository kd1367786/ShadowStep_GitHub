cbuffer cbSprite : register(b0)
{
	float4x4 g_mWorldProj;
	float4 g_Color;
	float4 g_VfxParams0;
	float4 g_VfxParams1;
	float4 g_VfxEffectColor;
};

Texture2D g_Tex : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

int ResolveVfxEffectMode(float encodedMode)
{
	if (encodedMode < 99.5f || encodedMode > 105.5f) return 0;
	return (int)round(encodedMode - 100.0f);
}

float3 ApplyVfxEffectShader(float3 sourceColor, float4 params0, float4 params1, float4 effectColor)
{
	const int mode = ResolveVfxEffectMode(params0.y);
	const float strength = saturate(params0.z);
	float3 filtered = sourceColor;

	if (mode == 1)
	{
		const float contrast = clamp(params0.w, 0.10f, 4.0f);
		const float brightness = clamp(params1.x, -1.0f, 1.0f);
		float luminance = dot(sourceColor, float3(0.2126f, 0.7152f, 0.0722f));
		luminance = saturate((luminance - 0.5f) * contrast + 0.5f + brightness);
		filtered = luminance.xxx;
	}
	else if (mode == 2)
	{
		const float bands = clamp(round(params0.w), 2.0f, 8.0f);
		const float saturation = clamp(params1.x, 0.0f, 2.0f);
		const float luminance = dot(sourceColor, float3(0.2126f, 0.7152f, 0.0722f));
		float3 saturatedColor = lerp(luminance.xxx, sourceColor, saturation);
		const float steps = max(bands - 1.0f, 1.0f);
		filtered = round(saturate(saturatedColor) * steps) / steps;
	}
	else if (mode == 3)
	{
		const float levels = clamp(round(params0.w), 2.0f, 16.0f);
		const float steps = max(levels - 1.0f, 1.0f);
		filtered = round(saturate(sourceColor) * steps) / steps;
	}
	else if (mode == 4)
	{
		filtered = 1.0f - saturate(sourceColor);
	}
	else if (mode == 5)
	{
		filtered = saturate(effectColor.rgb);
	}

	return lerp(sourceColor, filtered, strength);
}

float4 main(PSInput input) : SV_TARGET
{
	float4 texCol = g_Tex.Sample(g_Sampler, input.UV);

	if (g_VfxParams0.x > 0.5f)
	{
		float derivedAlpha = saturate(max(texCol.r, max(texCol.g, texCol.b)));
		texCol.rgb = (derivedAlpha > 1.0e-5f) ? saturate(texCol.rgb / derivedAlpha) : 0.0f;
		texCol.a = derivedAlpha;
	}

	float4 result = texCol * g_Color;
	result.rgb = ApplyVfxEffectShader(result.rgb, g_VfxParams0, g_VfxParams1, g_VfxEffectColor);
	if (ResolveVfxEffectMode(g_VfxParams0.y) == 5)
	{
		result.a *= lerp(1.0f, saturate(g_VfxEffectColor.a), saturate(g_VfxParams0.z));
	}
	return result;
}
