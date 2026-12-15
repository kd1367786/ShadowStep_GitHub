cbuffer cbPostProcess : register(b0)
{
	float4 Params0;
	float4 Params1;
	float4 ScreenSize;
	float4 Reserved;
};

Texture2D g_SourceTex : register(t0);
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
	float2 t = Params1.xy;
	float2 uv = input.UV;

	float3 a = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2(-2.0, -2.0)).rgb);
	float3 b = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 0.0, -2.0)).rgb);
	float3 c = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 2.0, -2.0)).rgb);
	float3 d = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2(-2.0,  0.0)).rgb);
	float3 e = SafeColor(g_SourceTex.Sample(g_Sampler, uv).rgb);
	float3 f = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 2.0,  0.0)).rgb);
	float3 g = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2(-2.0,  2.0)).rgb);
	float3 h = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 0.0,  2.0)).rgb);
	float3 i = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 2.0,  2.0)).rgb);

	float3 j = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2(-1.0, -1.0)).rgb);
	float3 k = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 1.0, -1.0)).rgb);
	float3 l = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2(-1.0,  1.0)).rgb);
	float3 m = SafeColor(g_SourceTex.Sample(g_Sampler, uv + t * float2( 1.0,  1.0)).rgb);

	float3 color = e * 0.125;
	color += (b + d + f + h) * 0.0625;
	color += (a + c + g + i) * 0.03125;
	color += (j + k + l + m) * 0.125;

	return float4(color, 1.0);
}
