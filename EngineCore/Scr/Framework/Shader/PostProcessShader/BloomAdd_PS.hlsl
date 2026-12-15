cbuffer cbPostProcess : register(b0)
{
	float4 Params0;
	float4 Params1;
	float4 ScreenSize;
	float4 Reserved;
};

Texture2D g_BloomTex : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float3 SafeColor(float3 c)
{
	return min(max(c, 0.0), 64.0);
}

float4 main(PSInput input) : SV_Target
{
	float gain = max(Params0.z, 0.0);
	float radius = max(Params1.x, 0.0);
	float2 d = Params1.yz * radius;
	float2 uv = input.UV;

	float3 c = SafeColor(g_BloomTex.Sample(g_Sampler, uv).rgb) * 4.0;
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2( d.x, 0.0)).rgb) * 2.0;
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2(-d.x, 0.0)).rgb) * 2.0;
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2(0.0,  d.y)).rgb) * 2.0;
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2(0.0, -d.y)).rgb) * 2.0;
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2( d.x,  d.y)).rgb);
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2(-d.x,  d.y)).rgb);
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2( d.x, -d.y)).rgb);
	c += SafeColor(g_BloomTex.Sample(g_Sampler, uv + float2(-d.x, -d.y)).rgb);
	c *= (1.0 / 16.0);

	return float4(c * gain, 1.0);
}
