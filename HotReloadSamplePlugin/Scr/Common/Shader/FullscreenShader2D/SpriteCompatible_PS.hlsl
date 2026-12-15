cbuffer cbSprite : register(b0)
{
	float4x4 g_mWorldProj;
	float4   g_Color;
};

Texture2D    g_Tex     : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float4 main(PSInput input) : SV_TARGET
{
	return g_Tex.Sample(g_Sampler, input.UV) * g_Color;
}
