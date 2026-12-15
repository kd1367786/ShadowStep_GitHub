cbuffer cbGTAO : register(b0)
{
	float4x4 g_InvProjection;
	float4   g_ScreenSize; // x=w, y=h, z=1/w, w=1/h
	float4   g_Params0;
	float4   g_Params1;
	float4   g_Params2;
};

Texture2D    g_SceneColor : register(t0);
Texture2D    g_Depth      : register(t1);
Texture2D    g_NormalRoughness : register(t2);
Texture2D    g_Material   : register(t3);
SamplerState g_LinearClamp : register(s0);
SamplerState g_PointClamp  : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float PI = 3.14159265359f;

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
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


float3 LoadViewNormal(float2 uv, float3 centerPos)
{
	if (g_Params2.x > 0.5f)
	{
		float4 nr = g_NormalRoughness.SampleLevel(g_PointClamp, ClampScreenUV(uv), 0);
		float3 n = nr.xyz * 2.0f - 1.0f;
		n = SafeNormalize(n, float3(0.0f, 0.0f, -1.0f));
		if (n.z > 0.0f) n = -n;
		return n;
	}
	return EstimateViewNormal(uv, centerPos);
}

float GetMaterialAO(float2 uv)
{
	if (g_Params2.y > 0.5f)
	{
		return saturate(g_Material.SampleLevel(g_PointClamp, ClampScreenUV(uv), 0).b);
	}
	return 1.0f;
}

float ComputeRawAO(float2 uv, float depth)
{
	if (depth >= 0.999999f)
		return 1.0f;

	const float radius = max(g_Params0.x, 0.01f);
	const float strength = max(g_Params0.y, 0.0f);
	const float power = max(g_Params0.z, 0.05f);
	const float bias = max(g_Params0.w, 0.0f);
	const float thickness = max(g_Params1.x, 0.01f);
	const int directionCount = clamp((int)round(g_Params1.y), 2, 8);
	const int stepCount = clamp((int)round(g_Params1.z), 1, 4);

	float3 centerPos = ReconstructViewPosition(uv, depth);
	float3 normalVS = LoadViewNormal(uv, centerPos);

	const float viewZ = max(abs(centerPos.z), 1e-4f);

	float radiusPixels = clamp((radius / viewZ) * g_ScreenSize.y * 0.60f, 2.0f, 56.0f);
	float2 radiusUV = radiusPixels * g_ScreenSize.zw;

	float random = InterleavedGradientNoise(uv * g_ScreenSize.xy);
	float occlusion = 0.0f;
	float sampleWeight = 0.0f;

	[loop]
	for (int d = 0; d < directionCount; ++d)
	{
		float angle = (2.0f * PI) * ((float)d + random) / (float)directionCount;
		float2 dir = float2(cos(angle), sin(angle));

		[loop]
		for (int s = 0; s < stepCount; ++s)
		{
			float step01 = ((float)s + 0.5f) / (float)stepCount;
			step01 = step01 * step01;
			float2 suv = uv + dir * radiusUV * step01;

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

			float range = saturate(1.0f - dist / radius);
			range *= range;
			sampleWeight += max(range, 1e-4f);

			float closerAmount = centerPos.z - samplePos.z;
			if (closerAmount <= bias)
				continue;

			float3 v = delta / dist;

			float horizon = saturate((dot(normalVS, v) - 0.03f) * 2.0f);

			float closeOccluder = smoothstep(bias, bias + radius * thickness, closerAmount);

			occlusion += closeOccluder * horizon * range;
		}
	}

	if (sampleWeight <= 0.0f)
		return 1.0f;

	float occ = saturate((occlusion / sampleWeight) * strength * 3.0f);
	float ao = 1.0f - occ;
	ao = lerp(ao, ao * GetMaterialAO(uv), 0.55f);
	return pow(saturate(ao), power);
}

float ComputeAO(float2 uv, float depth)
{
	float radius = max(g_Params0.x, 0.01f);

	float3 centerPos = ReconstructViewPosition(uv, depth);
	float ao = ComputeRawAO(uv, depth);
	float weight = 1.0f;

	float2 offsets[4] =
	{
		float2( 1.0f,  0.0f),
		float2(-1.0f,  0.0f),
		float2( 0.0f,  1.0f),
		float2( 0.0f, -1.0f)
	};

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		float2 suv = ClampScreenUV(uv + offsets[i] * g_ScreenSize.zw);
		float sd = g_Depth.SampleLevel(g_PointClamp, suv, 0).r;
		if (sd >= 0.999999f)
			continue;

		float3 sp = ReconstructViewPosition(suv, sd);
		float dz = abs(sp.z - centerPos.z);
		float w = saturate(1.0f - dz / max(0.03f, radius * 0.20f));

		if (w > 0.001f)
		{
			ao += ComputeRawAO(suv, sd) * w;
			weight += w;
		}
	}

	return saturate(ao / max(weight, 1e-4f));
}

float4 main(PSInput input) : SV_TARGET
{
	float4 color = g_SceneColor.Sample(g_LinearClamp, input.UV);
	float depth = g_Depth.SampleLevel(g_PointClamp, input.UV, 0).r;

	if (depth >= 0.999999f)
		return color;

	float ao = ComputeAO(input.UV, depth);
	int debugMode = clamp((int)round(g_Params1.w), 0, 2);

	if (debugMode == 1)
	{
		return float4(ao.xxx, color.a);
	}
	if (debugMode == 2)
	{
		color.rgb *= saturate(ao * 0.85f);
		return color;
	}

	float luminance = max(0.0f, dot(color.rgb, float3(0.2126f, 0.7152f, 0.0722f)));
	float brightProtection = smoothstep(0.45f, 1.85f, luminance);
	float aoWeight = (1.0f - brightProtection) * 0.88f;

	float appliedAO = lerp(1.0f, ao, aoWeight);
	appliedAO = max(appliedAO, 0.58f);

	color.rgb *= appliedAO;
	return color;
}
