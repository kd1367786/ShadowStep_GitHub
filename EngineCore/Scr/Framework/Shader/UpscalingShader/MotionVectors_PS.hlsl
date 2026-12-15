cbuffer cbMotionVectors : register(b0)
{
	float4x4 g_CurrViewProjInv;
	float4x4 g_CurrViewProj;
	float4x4 g_PrevViewProj;

	float2 g_Jitter;
	float2 g_PrevJitter;

	float2 g_RenderSize;
	float2 g_InvRenderSize; // (1/w, 1/h)
};

Texture2D g_Depth : register(t0);
SamplerState g_PointClamp : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

float2 main(PSInput input) : SV_TARGET
{
	const float depth = g_Depth.Sample(g_PointClamp, input.UV).r;

	const float2 currUV = input.UV;

	float2 ndc;
	ndc.x = currUV.x * 2.0f - 1.0f;
	ndc.y = (1.0f - currUV.y) * 2.0f - 1.0f;

	float4 prevClip;
	if (depth >= 0.999999f)
	{
		// 空（遠平面）: 星・星雲・宇宙の天体（SkyBody）はどれも無限遠にある。
		// 以前はここで 0 を返していたため、カメラを回すと空が画面上で動いているのに FSR3/TAA には
		// 「止まっている」と伝わり、星や小惑星がぶれて残像が残っていた。
		// 無限遠の点は向きだけで決まるので、視線の向き（w = 0）を前フレームの ViewProj で投影し直す。
		// 平行移動は効かず、回転（と投影の変化）だけがモーションベクトルになる。
		float4 nearH = mul(float4(ndc, 0.0f, 1.0f), g_CurrViewProjInv);
		float4 farH = mul(float4(ndc, 1.0f, 1.0f), g_CurrViewProjInv);
		if (abs(nearH.w) <= 1e-6f || abs(farH.w) <= 1e-6f)
			return float2(0.0f, 0.0f);
		const float3 rayDir = farH.xyz / farH.w - nearH.xyz / nearH.w;
		if (dot(rayDir, rayDir) <= 1e-12f)
			return float2(0.0f, 0.0f);
		prevClip = mul(float4(normalize(rayDir), 0.0f), g_PrevViewProj);
	}
	else
	{
		const float4 currClip = float4(ndc, depth, 1.0f);

		float4 worldH = mul(currClip, g_CurrViewProjInv);
		if (abs(worldH.w) <= 1e-6f)
			return float2(0.0f, 0.0f);

		worldH /= worldH.w;
		prevClip = mul(worldH, g_PrevViewProj);
	}
	if (prevClip.w <= 1e-6f)
		return float2(0.0f, 0.0f);

	const float2 prevNdc = prevClip.xy / prevClip.w;

	float2 prevUV;
	prevUV.x = prevNdc.x * 0.5f + 0.5f;
	prevUV.y = 1.0f - (prevNdc.y * 0.5f + 0.5f);

	const float2 jitterUV = g_Jitter * g_InvRenderSize;
	const float2 prevJitterUV = g_PrevJitter * g_InvRenderSize;

	float2 mvPixels = ((prevUV - prevJitterUV) - (currUV - jitterUV)) * g_RenderSize;

	if (!(mvPixels.x == mvPixels.x) || !(mvPixels.y == mvPixels.y))
		return float2(0.0f, 0.0f);

	const float mvQuant = 2048.0f;
	mvPixels = round(mvPixels * mvQuant) / mvQuant;

	const float maxMv = max(g_RenderSize.x, g_RenderSize.y) * 2.0f;
	mvPixels = clamp(mvPixels, -maxMv, maxMv);

	return mvPixels;
}
