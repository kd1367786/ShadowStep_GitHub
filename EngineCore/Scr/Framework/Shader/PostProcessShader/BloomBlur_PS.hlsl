cbuffer cbPostProcess : register(b0)
{
	float4 Params0;
	float4 Params1;
}

Texture2D t0 : register(t0);
SamplerState s0 : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
	float2 texel = Params1.xy;
	float2 dir = float2(Params1.z, 1.0 - Params1.z); // z=1 -> H, z=0 -> V
	float iterScale = max(1.0, Params1.w);

	// Kawase風：blurScale * iterScale で半径を段階的に拡張
	float radius = max(1.0, Params0.w) * iterScale;

	float3 acc = 0;
	float wsum = 0;

	// 8サンプル程度でも十分拡散
	[unroll]
	for (int i = -4; i <= 4; ++i)
	{
		float w = 1.0 - abs(i) / 5.0; // 簡易ウェイト
		float2 uvOff = uv + (texel * dir) * (radius * i);
		acc += t0.Sample(s0, uvOff).rgb * w;
		wsum += w;
	}

	float3 blurred = acc / max(wsum, 1e-3);
	return float4(blurred, 1.0);
}
