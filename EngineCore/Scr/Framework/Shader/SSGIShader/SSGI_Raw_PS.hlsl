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
SamplerState g_LinearClamp : register(s0);
SamplerState g_PointClamp  : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float PI = 3.14159265359f;
static const float GOLDEN_ANGLE = 2.39996322973f;

float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
}

float EdgeFade(float2 uv)
{
	float e = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
	return smoothstep(0.0f, 0.035f, e);
}

float InterleavedGradientNoise(float2 pixel)
{
	return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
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

float3 SampleSceneColorPrefilter(float2 uv, float sample01)
{
	float2 texel = g_ScreenSize.zw * lerp(1.25f, 2.65f, sample01);

	float3 c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv), 0).rgb * 0.36f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(texel.x, 0.0f)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv - float2(texel.x, 0.0f)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(0.0f, texel.y)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv - float2(0.0f, texel.y)), 0).rgb * 0.16f;
	return c;
}

float3 CleanBounceColor(float3 c)
{
	const float maxBounce = max(g_Params0.w, 0.01f);
	c = clamp(c, float3(0.0f, 0.0f, 0.0f), float3(maxBounce, maxBounce, maxBounce));

	c = c / (1.0f + c * 0.35f);

	float l = max(Luma(c), 1e-5f);
	float3 gray = float3(l, l, l);
	return lerp(gray, c, saturate(g_Params0.z));
}

float4 main(PSInput input) : SV_TARGET
{
	float depth = g_Depth.SampleLevel(g_PointClamp, input.UV, 0).r;
	if (depth >= 0.999999f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	const float radius = max(g_Params0.x, 0.01f);
	const float thickness = max(g_Params1.x, 0.01f);
	const int directionCount = clamp((int)round(g_Params1.y), 4, 12);
	const int stepCount = clamp((int)round(g_Params1.z), 2, 8);
	const float normalBias = max(g_Params2.x, 0.0f);
	const float minRadiusPx = max(g_Params2.y, 1.0f);
	const float maxRadiusPx = max(g_Params2.z, minRadiusPx + 1.0f);
	const float fadeDistance = max(g_Params2.w, 1.0f);
	const float contactStrength = saturate(g_Params3.z);

	float3 centerPos = ReconstructViewPosition(input.UV, depth);
	float3 normalVS = EstimateViewNormal(input.UV, centerPos);

	const float viewZ = max(abs(centerPos.z), 1e-4f);
	const float farFade = smoothstep(fadeDistance, fadeDistance * 0.35f, viewZ);
	if (farFade <= 0.001f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	float radiusPixels = clamp((radius / viewZ) * g_ScreenSize.y * 0.50f, minRadiusPx, maxRadiusPx);
	float2 radiusUV = radiusPixels * g_ScreenSize.zw;

	float random = InterleavedGradientNoise(input.UV * g_ScreenSize.xy);
	float3 indirectSum = float3(0.0f, 0.0f, 0.0f);
	float totalWeight = 0.0f;

	[loop]
	for (int d = 0; d < directionCount; ++d)
	{
		float baseAngle = (2.0f * PI) * ((float)d + random * 0.35f) / (float)directionCount;

		[loop]
		for (int s = 0; s < stepCount; ++s)
		{
			float step01 = ((float)s + 0.5f) / (float)stepCount;
			float angle = baseAngle + GOLDEN_ANGLE * (float)s;
			float2 dir = float2(cos(angle), sin(angle));

			float curvedStep = pow(step01, 1.55f);
			float2 suv = input.UV + dir * radiusUV * curvedStep;
			if (suv.x <= 0.0f || suv.x >= 1.0f || suv.y <= 0.0f || suv.y >= 1.0f)
				continue;

			float sampleDepth = g_Depth.SampleLevel(g_PointClamp, suv, 0).r;
			if (sampleDepth >= 0.999999f)
				continue;

			float3 samplePos = ReconstructViewPosition(suv, sampleDepth);
			float3 delta = samplePos - centerPos;
			float dist2 = dot(delta, delta);
			if (dist2 <= 1e-8f)
				continue;

			float dist = sqrt(dist2);
			if (dist > radius)
				continue;

			float3 rayDir = delta / dist;

			float heightAbovePlane = dot(delta, normalVS);
			float planeGate = smoothstep(normalBias * dist + 0.003f, max(0.026f, dist * 0.34f), heightAbovePlane);
			planeGate = lerp(planeGate, planeGate * planeGate, contactStrength);
			if (planeGate <= 0.0005f)
				continue;

			float depthDelta = abs(samplePos.z - centerPos.z);
			float depthGate = exp2(-depthDelta * 2.65f / max(radius * thickness, 0.035f));

			float range = saturate(1.0f - dist / radius);
			range = range * range * (3.0f - 2.0f * range);

			float nearWeight = lerp(1.0f, 0.50f, step01);
			float screenWeight = EdgeFade(suv);

			float3 sampleColor = CleanBounceColor(SampleSceneColorPrefilter(suv, step01));
			float lum = Luma(sampleColor);
			float lumGate = smoothstep(0.035f, 0.38f, lum);

			float weight = planeGate * depthGate * range * nearWeight * screenWeight * lumGate * farFade;
			if (weight <= 0.0001f)
				continue;

			indirectSum += sampleColor * weight;
			totalWeight += weight;
		}
	}

	if (totalWeight <= 1e-5f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	float3 indirect = indirectSum / totalWeight;
	float confidence = saturate(totalWeight * 0.30f);

	return float4(indirect, confidence);
}
