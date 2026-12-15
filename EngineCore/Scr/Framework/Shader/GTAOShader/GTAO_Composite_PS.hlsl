cbuffer cbGTAO : register(b0)
{
	float4x4 g_InvProjection;
	float4   g_ScreenSize; // x=w, y=h, z=1/w, w=1/h
	float4   g_Params0;
	float4   g_Params1;
	float4   g_Params2;
};

Texture2D    g_SceneColor : register(t0);
Texture2D    g_AO         : register(t1);
SamplerState g_LinearClamp : register(s0);
SamplerState g_PointClamp  : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float4 main(PSInput input) : SV_TARGET
{
	float4 color = g_SceneColor.SampleLevel(g_LinearClamp, input.UV, 0);
	float ao = saturate(g_AO.SampleLevel(g_LinearClamp, input.UV, 0).r);

	int debugMode = clamp((int)round(g_Params1.w), 0, 2);

	if (debugMode == 1)
		return float4(ao.xxx, color.a);

	if (debugMode == 2)
	{
		color.rgb *= saturate(ao * 0.85f);
		return color;
	}

	float luminance = max(0.0f, Luma(color.rgb));
	float brightProtection = smoothstep(0.78f, 3.10f, luminance);

	float occlusion = saturate(1.0f - ao);
	occlusion = saturate(occlusion * 1.28f);

	float aoWeight = lerp(1.08f, 0.46f, brightProtection);
	float appliedAO = 1.0f - occlusion * aoWeight;
	appliedAO = max(appliedAO, 0.46f);

	color.rgb *= appliedAO;
	return color;
}
