cbuffer cbSpatialUpscale : register(b0)
{
	float2 g_SrcSize;
	float2 g_InvSrcSize; // (1/w, 1/h)

	float g_Sharpness; // 0..1
	float3 _pad0;
};

Texture2D g_Src : register(t0);
SamplerState g_LinearClamp : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

static float4 SampleLinear(float2 uv)
{
	return g_Src.Sample(g_LinearClamp, uv);
}

float4 main(PSInput input) : SV_TARGET
{
	float2 uv = input.UV;

	float4 c = SampleLinear(uv);
	float4 cx = (SampleLinear(uv + float2(g_InvSrcSize.x, 0)) + SampleLinear(uv - float2(g_InvSrcSize.x, 0))) * 0.5f;
	float4 cy = (SampleLinear(uv + float2(0, g_InvSrcSize.y)) + SampleLinear(uv - float2(0, g_InvSrcSize.y))) * 0.5f;

	float4 blur = (cx + cy) * 0.5f;
	float4 sharp = c + (c - blur) * saturate(g_Sharpness);

	return sharp;
}
