#include "../../inc_ShaderHeader.hlsli"

Texture2D g_baseTex : register(t0);
SamplerState g_samp : register(s0);

struct PSInput
{
	float4 pos : SV_POSITION;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
};

float4 main(PSInput input) : SV_TARGET
{
	// Keep alpha-cutout textures faithful to their visible shape, but use the
	// editor selection color instead of tinting the source texture RGB.
	if (input.useTex > 0.5f)
	{
		float4 texCol = g_baseTex.Sample(g_samp, input.uv);
		clip(texCol.a - 0.08f);
	}

	return float4(saturate(input.col.rgb), 1.0f);
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
