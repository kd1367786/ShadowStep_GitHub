#include "../../inc_ShaderHeader.hlsli"

struct PSInput
{
	float4 pos : SV_POSITION;
	float4 currClip : TEXCOORD0;
	float4 prevClip : TEXCOORD1;

	float2 uv : TEXCOORD2;
	float useTex : TEXCOORD3;
	float alpha : TEXCOORD4;
};

struct PSOutput
{
	float2 mv : SV_Target0;
};

Texture2D g_tex0 : register(t0);
SamplerState g_samp0 : register(s0);

static float2 JitterUv(float2 jitterPx)
{
	return float2(jitterPx.x * InvRenderSize.x, jitterPx.y * InvRenderSize.y);
}

static float2 ClipToUv(float4 clipPos)
{
	float2 ndc = clipPos.xy / clipPos.w;
	float2 uv = ndc * 0.5f + 0.5f;
	uv.y = 1.0f - uv.y;
	return uv;
}

// Velocity パスは深度を書かない（ZWriteDisable）ので、clip があっても深度テストを先に行って結果は変わらない。
// 先に行えば、手前の物に隠れた画素（草の重なりなど）のピクセルシェーダーを走らせずに済む。
[earlydepthstencil]
PSOutput main(PSInput input)
{
	PSOutput o;

	if (input.useTex > 0.5f && input.useTex < 1.5f)
	{
		float a = input.alpha;
		float4 tex = g_tex0.Sample(g_samp0, input.uv);
		a *= tex.a;
		clip(a - 0.5f);
	}

	if (input.currClip.w <= 1e-6f || input.prevClip.w <= 1e-6f)
	{
		o.mv = float2(0.0f, 0.0f);
		return o;
	}

	float2 currUV = ClipToUv(input.currClip) - JitterUv(CurrJitterPixels);
	float2 prevUV = ClipToUv(input.prevClip) - JitterUv(PrevJitterPixels);

	float2 mvPx = (prevUV - currUV) * RenderSize;

	if (!(mvPx.x == mvPx.x) || !(mvPx.y == mvPx.y))
		mvPx = float2(0.0f, 0.0f);

	const float mvQuant = 2048.0f;
	mvPx = round(mvPx * mvQuant) / mvQuant;

	const float maxMv = max(RenderSize.x, RenderSize.y) * 2.0f;
	mvPx = clamp(mvPx, -maxMv, maxMv);

	o.mv = mvPx;
	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
