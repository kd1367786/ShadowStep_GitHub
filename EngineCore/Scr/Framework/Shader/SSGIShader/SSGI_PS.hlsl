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

Texture2D    g_SceneColor  : register(t0);
Texture2D    g_Depth       : register(t1);
Texture2D    g_NormalRoughness : register(t2);
Texture2D    g_Material    : register(t3);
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
float2 ProjectViewToUV(float3 viewPos, out bool onScreen)
{
	float4 clip = mul(float4(viewPos, 1.0f), g_Projection);
	if (abs(clip.w) <= 1.0e-6f)
	{
		onScreen = false;
		return float2(0.0f, 0.0f);
	}

	float3 ndc = clip.xyz / clip.w;
	float2 uv = float2(ndc.x * 0.5f + 0.5f, 1.0f - (ndc.y * 0.5f + 0.5f));
	onScreen = (ndc.z > 0.0f && ndc.z < 1.0f && uv.x > 0.0f && uv.x < 1.0f && uv.y > 0.0f && uv.y < 1.0f);
	return uv;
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
	if (g_Params3.x > 0.5f)
	{
		float4 nr = g_NormalRoughness.SampleLevel(g_PointClamp, ClampScreenUV(uv), 0);
		float3 n = nr.xyz * 2.0f - 1.0f;
		n = SafeNormalize(n, float3(0.0f, 0.0f, -1.0f));
		if (n.z > 0.0f) n = -n;
		return n;
	}
	return EstimateViewNormal(uv, centerPos);
}

float4 LoadMaterial(float2 uv)
{
	if (g_Params3.y > 0.5f)
	{
		return saturate(g_Material.SampleLevel(g_PointClamp, ClampScreenUV(uv), 0));
	}
	return float4(0.0f, 0.85f, 1.0f, 0.0f);
}

float3 CompressSceneColorForBounce(float3 c, float saturation, float maxBounce)
{
	c = max(c, float3(0.0f, 0.0f, 0.0f));
	c = min(c, float3(maxBounce, maxBounce, maxBounce));

	float lumBefore = max(Luma(c), 1e-5f);
	c = c / (1.0f + lumBefore * 0.22f);

	float l = max(Luma(c), 1e-5f);
	float3 gray = float3(l, l, l);

	float sat = lerp(0.55f, 1.18f, saturate(saturation / 1.25f));
	float3 colored = lerp(gray, c, sat);

	colored = max(colored, float3(0.0f, 0.0f, 0.0f));

	float outLum = max(Luma(colored), 1e-5f);
	float3 outGray = float3(outLum, outLum, outLum);
	float chroma = saturate(length(colored - outGray) / max(outLum, 0.05f));
	colored *= lerp(0.90f, 1.03f, chroma);

	return min(colored, float3(maxBounce, maxBounce, maxBounce));
}

float3 SampleLowFrequencySceneColor(float2 uv, float2 texelScale, float saturation, float maxBounce)
{
	float2 texel = g_ScreenSize.zw * texelScale;

	float3 c = float3(0.0f, 0.0f, 0.0f);
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv), 0).rgb * 0.30f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2( texel.x, 0.0f)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(-texel.x, 0.0f)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(0.0f,  texel.y)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(0.0f, -texel.y)), 0).rgb * 0.16f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2( texel.x,  texel.y)), 0).rgb * 0.015f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(-texel.x,  texel.y)), 0).rgb * 0.015f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2( texel.x, -texel.y)), 0).rgb * 0.015f;
	c += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(uv + float2(-texel.x, -texel.y)), 0).rgb * 0.015f;

	return CompressSceneColorForBounce(c, saturation, maxBounce);
}

void GatherCleanSSGI(
	float2 uv,
	float depth,
	float3 baseColor,
	out float3 indirect,
	out float geometryMask,
	out float sampleMask)
{
	indirect = float3(0.0f, 0.0f, 0.0f);
	geometryMask = 0.0f;
	sampleMask = 0.0f;

	if (depth >= 0.999999f)
		return;

	float radius = max(g_Params0.x, 0.02f);
	float saturation = saturate(g_Params0.z);
	float maxBounce = max(g_Params0.w, 0.10f);
	float thickness = max(g_Params1.x, 0.03f);
	int directionCount = clamp((int)round(g_Params1.y), 4, 12);
	int stepCount = clamp((int)round(g_Params1.z), 2, 8);
	float normalBias = saturate(g_Params2.x);
	float minRadiusPx = max(g_Params2.y, 1.0f);
	float maxRadiusPx = max(g_Params2.z, minRadiusPx + 1.0f);
	float fadeDistance = max(g_Params2.w, 1.0f);

	float3 centerPos = ReconstructViewPosition(uv, depth);
	float3 normalVS = LoadViewNormal(uv, centerPos);
	float4 material = LoadMaterial(uv);
	float metallic = material.r;
	float roughness = material.g;
	float materialAO = material.b;
	float viewZ = max(abs(centerPos.z), 1e-4f);

	float farFade = 1.0f - smoothstep(fadeDistance * 0.80f, fadeDistance * 1.05f, viewZ);
	if (farFade <= 0.001f)
		return;

	float radiusPixels = clamp((radius / viewZ) * g_ScreenSize.y * 0.78f, minRadiusPx, maxRadiusPx);
	float2 radiusUV = radiusPixels * g_ScreenSize.zw;

	float edgeDist = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
	float edgeSoftness = saturate(edgeDist / max(max(radiusUV.x, radiusUV.y) * 0.12f, 1e-4f));
	edgeSoftness = lerp(0.92f, 1.0f, edgeSoftness);

	float3 colorSum = float3(0.0f, 0.0f, 0.0f);
	float colorWeight = 0.0f;
	float depthVariation = 0.0f;
	float horizonEnergy = 0.0f;
	float horizonWeight = 0.0f;
	float tapCount = 0.0f;
	float tapQuality = 0.0f;

	[loop]
	for (int d = 0; d < directionCount; ++d)
	{
		float baseAngle = (2.0f * PI) * ((float)d + 0.5f) / (float)directionCount;

		[loop]
		for (int s = 0; s < stepCount; ++s)
		{
			float step01 = ((float)s + 0.5f) / (float)stepCount;
			float curvedStep = lerp(step01 * step01, sqrt(step01), 0.45f);
			float angle = baseAngle + GOLDEN_ANGLE * (float)s;
			float2 dir = float2(cos(angle), sin(angle));

			float2 rawSuv = uv + dir * radiusUV * curvedStep;
			float2 suv = ClampScreenUV(rawSuv);

			float2 clampDelta = abs(rawSuv - suv);
			float borderPenalty = 1.0f - saturate(
				max(
					clampDelta.x / max(radiusUV.x, g_ScreenSize.z),
					clampDelta.y / max(radiusUV.y, g_ScreenSize.w)
				) * 1.25f);
			if (borderPenalty <= 0.0001f)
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
			float maxWorldRadius = radius * 1.85f;
			if (dist > maxWorldRadius)
				continue;

			tapCount += 1.0f;
			tapQuality += borderPenalty;

			float3 rayDir = delta / dist;
			float ndotr = dot(normalVS, rayDir);

			float hemi = saturate((ndotr + 0.55f - normalBias * 0.35f) / 1.30f);
			hemi = hemi * hemi * (3.0f - 2.0f * hemi);

			float range = saturate(1.0f - dist / maxWorldRadius);
			range = range * range * (3.0f - 2.0f * range);

			float dz = abs(samplePos.z - centerPos.z);
			float depthContinuous = saturate(1.0f - dz / max(radius * thickness * 2.40f, 0.05f));
			depthContinuous = depthContinuous * depthContinuous;

			float sampleWeight = range * lerp(0.50f, 1.0f, hemi) * depthContinuous;
			if (sampleWeight <= 0.0001f)
				continue;

			float2 prefilterScale = lerp(float2(1.1f, 1.1f), float2(3.4f, 3.4f), step01);
			float3 sampleColor = SampleLowFrequencySceneColor(suv, prefilterScale, saturation, maxBounce);
			float sampleLum = Luma(sampleColor);

			float lumWeight = smoothstep(0.012f, 0.28f, sampleLum);
			float finalWeight = sampleWeight * lerp(0.60f, 1.0f, lumWeight) * lerp(0.72f, 1.0f, borderPenalty);

			colorSum += sampleColor * finalWeight;
			colorWeight += finalWeight;

			float localDepthChange = saturate(dz / max(radius * 0.22f, 0.02f));
			depthVariation += localDepthChange * range;
			horizonEnergy += saturate(hemi * (0.40f + localDepthChange)) * range;
			horizonWeight += range;
		}
	}

	if (colorWeight <= 1e-5f || horizonWeight <= 1e-5f)
		return;

	indirect = colorSum / colorWeight;

	float edgeAvg = depthVariation / horizonWeight;
	float hemiAvg = horizonEnergy / horizonWeight;
	float geom = saturate(edgeAvg * 1.35f + hemiAvg * 0.55f);

	float baseLum = Luma(max(baseColor, float3(0.0f, 0.0f, 0.0f)));
	float darkFill = 1.0f - smoothstep(0.45f, 1.50f, baseLum);
	float openSurfaceReduce = smoothstep(0.88f, 1.0f, abs(normalVS.z));
	float planeFill = saturate(hemiAvg * 0.70f + darkFill * 0.10f);

	geometryMask = saturate(max(geom * (1.0f - openSurfaceReduce * 0.25f), planeFill * 0.38f) + darkFill * 0.10f);
	geometryMask *= lerp(1.0f, 0.38f, saturate(metallic));
	geometryMask *= lerp(0.82f, 1.06f, saturate(roughness));
	geometryMask *= lerp(0.70f, 1.0f, saturate(materialAO));

	float totalTapCount = max((float)directionCount * (float)stepCount, 1.0f);
	float coverageNorm = saturate(tapCount / (totalTapCount * 0.45f));
	float coverageQuality = saturate(tapQuality / max(tapCount, 1e-4f));
	float weightMask = saturate(colorWeight / (totalTapCount * 0.22f));

	sampleMask = saturate(max(weightMask, coverageNorm * lerp(0.65f, 1.0f, coverageQuality)));

	geometryMask *= farFade;
	sampleMask *= farFade * edgeSoftness;
}

float3 ComputeScreenSpaceReflection(float2 uv, float depth, float3 centerColor, float3 normalVS, float metallic, float roughness, float materialAO, out float reflectionMask)
{
	reflectionMask = 0.0f;
	if (depth >= 0.999999f)
		return float3(0.0f, 0.0f, 0.0f);

	float smoothness = saturate(1.0f - roughness);
	float materialWeight = saturate(lerp(0.18f, 1.0f, metallic) * smoothness * smoothness * materialAO);
	if (materialWeight <= 0.015f)
		return float3(0.0f, 0.0f, 0.0f);

	float3 centerPos = ReconstructViewPosition(uv, depth);
	float3 incident = SafeNormalize(centerPos, float3(0.0f, 0.0f, 1.0f));
	float3 rayDir = SafeNormalize(reflect(incident, normalVS), float3(0.0f, 0.0f, 1.0f));

	if (rayDir.z <= 0.025f)
		return float3(0.0f, 0.0f, 0.0f);

	float viewZ = max(abs(centerPos.z), 1.0e-4f);
	float maxDistance = lerp(3.5f, 20.0f, smoothness);
	maxDistance = min(maxDistance, max(4.0f, viewZ * 0.85f));
	int maxSteps = clamp((int)round(g_Params3.w), 8, 32);

	float stride = maxDistance / (float)maxSteps;
	float hitWeight = 0.0f;
	float2 hitUV = uv;

	[loop]
	for (int i = 1; i <= maxSteps; ++i)
	{
		float t = ((float)i + 0.35f) * stride;
		float3 rayPos = centerPos + rayDir * t;

		bool onScreen;
		float2 suv = ProjectViewToUV(rayPos, onScreen);
		if (!onScreen)
			break;

		float sampleDepth = g_Depth.SampleLevel(g_PointClamp, suv, 0).r;
		if (sampleDepth >= 0.999999f)
			continue;

		float3 scenePos = ReconstructViewPosition(suv, sampleDepth);
		float dz = rayPos.z - scenePos.z;
		float thickness = lerp(0.075f, 0.32f, roughness) + t * 0.018f;

		if (dz > 0.0f && dz < thickness && scenePos.z > centerPos.z + 0.035f)
		{
			float2 edge = min(suv, 1.0f - suv);
			float edgeFade = saturate(min(edge.x, edge.y) / 0.075f);
			float distFade = saturate(1.0f - t / maxDistance);
			hitWeight = edgeFade * (0.35f + 0.65f * distFade);
			hitUV = suv;
			break;
		}
	}

	if (hitWeight <= 0.001f)
		return float3(0.0f, 0.0f, 0.0f);

	float2 texel = g_ScreenSize.zw;
	float3 reflected = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV), 0).rgb * 0.55f;
	reflected += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2( texel.x, 0.0f)), 0).rgb * 0.1125f;
	reflected += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(-texel.x, 0.0f)), 0).rgb * 0.1125f;
	reflected += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(0.0f,  texel.y)), 0).rgb * 0.1125f;
	reflected += g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(0.0f, -texel.y)), 0).rgb * 0.1125f;

	float reflectedLum = Luma(reflected);
	float centerLum = Luma(max(centerColor, float3(0.0f, 0.0f, 0.0f)));
	float highlightProtection = 1.0f - smoothstep(4.0f, 12.0f, reflectedLum);

	reflectionMask = saturate(materialWeight * hitWeight * highlightProtection * g_Params3.z);
	reflected = min(reflected, float3(6.0f, 6.0f, 6.0f));
	reflected *= lerp(0.70f, 1.05f, metallic);
	reflected *= lerp(0.82f, 1.0f, smoothstep(0.0f, 0.8f, reflectedLum + centerLum));
	return reflected;
}

float4 main(PSInput input) : SV_TARGET
{
	float4 color = g_SceneColor.Sample(g_LinearClamp, input.UV);
	float depth = g_Depth.SampleLevel(g_PointClamp, input.UV, 0).r;

	int debugMode = clamp((int)round(g_Params1.w), 0, 3);

	if (depth >= 0.999999f)
	{
		if (debugMode == 3)
			return float4(lerp(color.rgb, float3(0.15f, 0.55f, 1.0f), 0.18f), color.a);
		return color;
	}

	float3 centerPosForMaterial = ReconstructViewPosition(input.UV, depth);
	float3 normalVSForMaterial = LoadViewNormal(input.UV, centerPosForMaterial);
	float4 materialForPost = LoadMaterial(input.UV);
	float metallicForPost = saturate(materialForPost.r);
	float roughnessForPost = saturate(materialForPost.g);
	float aoForPost = saturate(materialForPost.b);

	float3 indirect;
	float geometryMask;
	float sampleMask;
	GatherCleanSSGI(input.UV, depth, color.rgb, indirect, geometryMask, sampleMask);

	float baseLum = Luma(max(color.rgb, float3(0.0f, 0.0f, 0.0f)));
	float brightProtection = smoothstep(0.85f, 2.40f, baseLum);

	float mask = saturate(geometryMask * 0.82f + sampleMask * 0.36f);
	mask = saturate(max(mask, geometryMask * sampleMask * 0.90f));

	float strength = max(g_Params0.y, 0.0f) * mask;
	strength *= (1.0f - brightProtection * 0.38f);

	float indirectLum = max(Luma(indirect), 1e-5f);
	float3 indirectGray = float3(indirectLum, indirectLum, indirectLum);

	float saturationParam = saturate(g_Params0.z / 1.25f);
	float neutralCut = lerp(0.55f, 0.38f, saturationParam);
	float3 colorOnlyBounce = max(indirect - indirectGray * neutralCut, float3(0.0f, 0.0f, 0.0f));
	float3 neutralFill = indirectGray * lerp(0.025f, 0.006f, brightProtection);

	float colorGain = lerp(0.95f, 1.38f, saturationParam);
	float3 bounce = colorOnlyBounce * colorGain + neutralFill;

	float3 finalColor = color.rgb + bounce * strength;
	float finalLum = max(Luma(finalColor), 1e-5f);
	float3 finalGray = float3(finalLum, finalLum, finalLum);
	float satRestore = saturate(mask * max(g_Params0.y, 0.0f) * saturationParam * 0.16f);
	finalColor = max(lerp(finalGray, finalColor, 1.0f + satRestore), float3(0.0f, 0.0f, 0.0f));

	float ssrMask = 0.0f;
	float3 ssrColor = ComputeScreenSpaceReflection(input.UV, depth, color.rgb, normalVSForMaterial, metallicForPost, roughnessForPost, aoForPost, ssrMask);
	finalColor = lerp(finalColor, ssrColor, saturate(ssrMask));

	if (debugMode == 1)
	{
		return float4(saturate(bounce * 2.20f), color.a);
	}
	if (debugMode == 2)
	{
		return float4(float3(mask, mask, mask), color.a);
	}
	if (debugMode == 3)
	{
		float3 check = color.rgb + indirect * max(g_Params0.y * 5.0f, 0.45f) + float3(0.0f, 0.08f, 0.16f) * geometryMask;
		return float4(check, color.a);
	}

	return float4(finalColor, color.a);
}
