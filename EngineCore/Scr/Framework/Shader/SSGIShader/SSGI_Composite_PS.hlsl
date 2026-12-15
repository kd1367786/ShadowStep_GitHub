cbuffer cbSSGI : register(b0)
{
	float4x4 g_InvProjection;
	float4x4 g_Projection;
	float4   g_ScreenSize; // x=w, y=h, z=1/w, w=1/h
	float4   g_Params0;
	float4   g_Params1;
	float4   g_Params2;
	float4   g_Params3;
};

Texture2D    g_SceneColor : register(t0);
Texture2D    g_Depth      : register(t1);
Texture2D    g_RawGI      : register(t2);
SamplerState g_LinearClamp : register(s0);
SamplerState g_PointClamp  : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
}

float3 SafeNormalize(float3 v, float3 fallback)
{
	float len2 = dot(v, v);
	return (len2 > 1e-10f) ? (v * rsqrt(len2)) : fallback;
}

float3 ReconstructViewPosition(float2 uv, float depth)
{
	float2 ndc;
	ndc.x = uv.x * 2.0f - 1.0f;
	ndc.y = (1.0f - uv.y) * 2.0f - 1.0f;

	float4 clip = float4(ndc, depth, 1.0f);
	float4 view = mul(clip, g_InvProjection);
	return view.xyz / max(abs(view.w), 1e-6f);
}

float3 SampleViewPosition(float2 uv, out float depth)
{
	float2 cuv = ClampScreenUV(uv);
	depth = g_Depth.SampleLevel(g_PointClamp, cuv, 0).r;
	return ReconstructViewPosition(cuv, depth);
}

float3 EstimateViewNormal(float2 uv, float3 centerPos)
{
	const float2 texel = g_ScreenSize.zw;

	float dL, dR, dU, dD;
	float3 pL = SampleViewPosition(uv - float2(texel.x, 0.0f), dL);
	float3 pR = SampleViewPosition(uv + float2(texel.x, 0.0f), dR);
	float3 pU = SampleViewPosition(uv - float2(0.0f, texel.y), dU);
	float3 pD = SampleViewPosition(uv + float2(0.0f, texel.y), dD);

	float3 dxA = centerPos - pL;
	float3 dxB = pR - centerPos;
	float3 dyA = centerPos - pU;
	float3 dyB = pD - centerPos;

	float3 dx = (abs(dxA.z) < abs(dxB.z)) ? dxA : dxB;
	float3 dy = (abs(dyA.z) < abs(dyB.z)) ? dyA : dyB;

	float3 n = SafeNormalize(cross(dx, dy), float3(0.0f, 0.0f, -1.0f));
	if (n.z > 0.0f)
		n = -n;
	return n;
}

float LocalDepthContact(float2 uv, float3 centerPos)
{
	float2 texel = g_ScreenSize.zw;
	float maxDelta = 0.0f;

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		float2 o = (i == 0) ? float2(1.0f, 0.0f) :
				   (i == 1) ? float2(-1.0f, 0.0f) :
				   (i == 2) ? float2(0.0f, 1.0f) : float2(0.0f, -1.0f);
		float sd;
		float3 sp = SampleViewPosition(uv + o * texel * 2.0f, sd);
		if (sd < 0.999999f)
			maxDelta = max(maxDelta, abs(sp.z - centerPos.z));
	}

	float radius = max(g_Params0.x, 0.01f);
	float contact = smoothstep(0.0025f, max(0.025f, radius * 0.075f), maxDelta);
	return contact;
}

float4 FilterRawGI(float2 uv, float depth, float3 centerPos, float3 centerNormal)
{
	const float blurPx = max(g_Params3.x, 0.0f);
	const float edgeSharpness = max(g_Params3.y, 0.1f);
	const float radius = max(g_Params0.x, 0.01f);

	float4 centerGI = g_RawGI.SampleLevel(g_LinearClamp, uv, 0);
	float3 sumGI = centerGI.rgb;
	float sumA = centerGI.a;
	float sumW = 1.0f;

	if (blurPx <= 0.001f)
		return centerGI;

	float2 offsets[12] =
	{
		float2( 1.0f,  0.0f), float2(-1.0f,  0.0f), float2( 0.0f,  1.0f), float2( 0.0f, -1.0f),
		float2( 1.0f,  1.0f), float2(-1.0f,  1.0f), float2( 1.0f, -1.0f), float2(-1.0f, -1.0f),
		float2( 2.0f,  0.0f), float2(-2.0f,  0.0f), float2( 0.0f,  2.0f), float2( 0.0f, -2.0f)
	};

	float weights[12] =
	{
		0.78f, 0.78f, 0.78f, 0.78f,
		0.52f, 0.52f, 0.52f, 0.52f,
		0.32f, 0.32f, 0.32f, 0.32f
	};

	[unroll]
	for (int i = 0; i < 12; ++i)
	{
		float2 suv = ClampScreenUV(uv + offsets[i] * g_ScreenSize.zw * blurPx);
		float sd = g_Depth.SampleLevel(g_PointClamp, suv, 0).r;
		if (sd >= 0.999999f)
			continue;

		float3 sp = ReconstructViewPosition(suv, sd);
		float3 sn = EstimateViewNormal(suv, sp);

		float dz = abs(sp.z - centerPos.z);
		float depthW = exp2(-dz * edgeSharpness * 4.0f / max(radius * 0.22f, 0.025f));
		float normalW = pow(saturate(dot(centerNormal, sn) * 0.5f + 0.5f), edgeSharpness * 3.0f);
		float w = weights[i] * depthW * normalW;
		if (w <= 0.0005f)
			continue;

		float4 gi = g_RawGI.SampleLevel(g_LinearClamp, suv, 0);
		sumGI += gi.rgb * w;
		sumA += gi.a * w;
		sumW += w;
	}

	return float4(sumGI / max(sumW, 1e-5f), sumA / max(sumW, 1e-5f));
}

float4 main(PSInput input) : SV_TARGET
{
	float4 color = g_SceneColor.Sample(g_LinearClamp, input.UV);
	float depth = g_Depth.SampleLevel(g_PointClamp, input.UV, 0).r;

	if (depth >= 0.999999f)
		return color;

	float3 centerPos = ReconstructViewPosition(input.UV, depth);
	float3 centerNormal = EstimateViewNormal(input.UV, centerPos);

	float4 gi = FilterRawGI(input.UV, depth, centerPos, centerNormal);
	float confidence = saturate(gi.a);

	const float viewZ = max(abs(centerPos.z), 1e-4f);
	const float fadeDistance = max(g_Params2.w, 1.0f);
	float farFade = smoothstep(fadeDistance, fadeDistance * 0.35f, viewZ);

	float baseLum = Luma(max(color.rgb, float3(0.0f, 0.0f, 0.0f)));
	float brightProtection = smoothstep(0.62f, 2.80f, baseLum);

	float contact = LocalDepthContact(input.UV, centerPos);
	float contactBlend = lerp(1.0f, 0.76f, contact);

	float strength = max(g_Params0.y, 0.0f) * confidence * farFade * contactBlend;
	strength *= (1.0f - brightProtection * 0.58f);


	float3 indirect = gi.rgb;
	float indirectLum = Luma(indirect);
	indirect = min(indirect, float3(indirectLum, indirectLum, indirectLum) * 2.60f + 0.26f);

	float3 finalColor = color.rgb + indirect * strength;

	int debugMode = clamp((int)round(g_Params1.w), 0, 3);
	if (debugMode == 1)
	{
		return float4(indirect * saturate(confidence * 1.6f), color.a);
	}
	if (debugMode == 2)
	{
		float mask = saturate(confidence * farFade * contactBlend);
		return float4(float3(mask, mask, mask), color.a);
	}
	if (debugMode == 3)
	{
		return float4(color.rgb + indirect * max(g_Params0.y, 0.0f) * 3.0f, color.a);
	}

	return float4(finalColor, color.a);
}
