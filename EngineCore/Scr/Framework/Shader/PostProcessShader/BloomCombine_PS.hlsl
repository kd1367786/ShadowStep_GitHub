cbuffer cbPostProcess : register(b0)
{
	float4 Params0; // x=threshold(未使用), y=softKnee(未使用), z=intensity, w=blurScale(未使用)
	float4 Params1;
};

Texture2D g_SceneTex : register(t0);
Texture2D g_BloomTex : register(t1);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

float4 main(PSInput input) : SV_TARGET
{

	float3 scene = g_SceneTex.Sample(g_Sampler, input.UV).rgb;
	float3 bloom = g_BloomTex.Sample(g_Sampler, input.UV).rgb;

	float intensity = Params0.z; // 1.0～3.0くらい
	float3 outCol = scene + bloom * intensity;

	return float4(outCol, 1.0);
}
