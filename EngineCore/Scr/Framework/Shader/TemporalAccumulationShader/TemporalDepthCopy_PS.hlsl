cbuffer cbTemporalDepthCopy : register(b0)
{
	float4 g_ScreenSize;
};

Texture2D g_CurrentDepth : register(t0);
SamplerState g_PointClamp : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

float main(PSInput input) : SV_TARGET
{
	return g_CurrentDepth.SampleLevel(g_PointClamp, input.UV, 0).r;
}
