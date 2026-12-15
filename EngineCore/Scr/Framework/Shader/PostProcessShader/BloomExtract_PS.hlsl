cbuffer cbPostProcess : register(b0)
{
	float4 Params0;
	float4 Params1;
	float4 ScreenSize;
	float4 Reserved;
};

Texture2D g_scene  : register(t0);
Texture2D g_source : register(t1);
SamplerState g_samp0 : register(s0);

float3 SafeColor(float3 c)
{
	return min(max(c, 0.0), 64.0);
}

float3 SoftThreshold(float3 color, float threshold, float softKnee)
{
	color = SafeColor(color);

	float br = max(max(color.r, color.g), color.b);
	float knee = max(1e-4, threshold * softKnee);

	float soft = br - threshold + knee;
	soft = clamp(soft, 0.0, 2.0 * knee);
	soft = (soft * soft) / max(4.0 * knee, 1e-4);

	float contrib = max(br - threshold, soft);
	float scale = contrib / max(br, 1e-4);
	return color * scale;
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
	float3 sceneCol = g_scene.Sample(g_samp0, uv).rgb;
	float3 maskCol  = g_source.Sample(g_samp0, uv).rgb;

	float threshold = Params0.x;
	float softKnee = Params0.y;

	float sceneStrength = max(Params1.x, 0.0);
	float maskStrength = max(Params1.y, 0.0);

	float3 sceneBright = SoftThreshold(sceneCol, threshold, softKnee) * sceneStrength;
	float3 maskBright = SafeColor(maskCol) * maskStrength;

	return float4(sceneBright + maskBright, 1.0);
}
