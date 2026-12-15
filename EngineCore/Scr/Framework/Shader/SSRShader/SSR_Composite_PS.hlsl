cbuffer cbSSR : register(b0)
{
	float4x4 g_InvProjection;
	float4x4 g_Projection;
	float4   g_ScreenSize; // x=w, y=h, z=1/w, w=1/h
	float4   g_Params0;
	float4   g_Params1;
	float4   g_Params2;
};

Texture2D    g_SceneColor      : register(t0);
Texture2D    g_Depth           : register(t1);
Texture2D    g_NormalRoughness : register(t2);
Texture2D    g_Material        : register(t3);
Texture2D    g_Albedo          : register(t4);
Texture2D    g_PbrExtra        : register(t5);
SamplerState g_LinearClamp     : register(s0);
SamplerState g_PointClamp      : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 SafeNormalize(float3 v, float3 fallback)
{
	float len2 = dot(v, v);
	return (len2 > 1.0e-10f) ? (v * rsqrt(len2)) : fallback;
}

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
}

float3 DecodeNormalVS(float4 normalRoughness)
{
	return SafeNormalize(normalRoughness.xyz * 2.0f - 1.0f, float3(0.0f, 0.0f, -1.0f));
}

float3 ReconstructViewPosition(float2 uv, float depth)
{
	float2 ndc;
	ndc.x = uv.x * 2.0f - 1.0f;
	ndc.y = (1.0f - uv.y) * 2.0f - 1.0f;

	float4 clip = float4(ndc, depth, 1.0f);
	float4 view = mul(clip, g_InvProjection);
	return view.xyz / max(abs(view.w), 1.0e-6f);
}

float2 ProjectViewToUV(float3 viewPos, out float ndcZ, out bool onScreen)
{
	float4 clip = mul(float4(viewPos, 1.0f), g_Projection);
	if (abs(clip.w) <= 1.0e-6f)
	{
		ndcZ = 0.0f;
		onScreen = false;
		return float2(0.0f, 0.0f);
	}

	float3 ndc = clip.xyz / clip.w;
	float2 uv = float2(ndc.x * 0.5f + 0.5f, 1.0f - (ndc.y * 0.5f + 0.5f));
	ndcZ = ndc.z;
	onScreen = (ndc.z > 0.0f && ndc.z < 1.0f && uv.x > 0.0f && uv.x < 1.0f && uv.y > 0.0f && uv.y < 1.0f);
	return uv;
}

float EdgeFade(float2 uv)
{
	float edge = min(min(uv.x, 1.0f - uv.x), min(uv.y, 1.0f - uv.y));
	return smoothstep(0.0f, max(g_Params2.x, 1.0e-4f), edge);
}

float HitDepthStability(float2 uv, float centerSceneZ)
{
	float2 texel = g_ScreenSize.zw;
	float d0 = g_Depth.SampleLevel(g_PointClamp, ClampScreenUV(uv + float2( texel.x, 0.0f)), 0).r;
	float d1 = g_Depth.SampleLevel(g_PointClamp, ClampScreenUV(uv + float2(-texel.x, 0.0f)), 0).r;
	float d2 = g_Depth.SampleLevel(g_PointClamp, ClampScreenUV(uv + float2(0.0f,  texel.y)), 0).r;
	float d3 = g_Depth.SampleLevel(g_PointClamp, ClampScreenUV(uv + float2(0.0f, -texel.y)), 0).r;

	float maxDz = 0.0f;
	if (d0 < 0.999999f) maxDz = max(maxDz, abs(ReconstructViewPosition(ClampScreenUV(uv + float2( texel.x, 0.0f)), d0).z - centerSceneZ));
	if (d1 < 0.999999f) maxDz = max(maxDz, abs(ReconstructViewPosition(ClampScreenUV(uv + float2(-texel.x, 0.0f)), d1).z - centerSceneZ));
	if (d2 < 0.999999f) maxDz = max(maxDz, abs(ReconstructViewPosition(ClampScreenUV(uv + float2(0.0f,  texel.y)), d2).z - centerSceneZ));
	if (d3 < 0.999999f) maxDz = max(maxDz, abs(ReconstructViewPosition(ClampScreenUV(uv + float2(0.0f, -texel.y)), d3).z - centerSceneZ));

	float allowed = max(0.085f, abs(centerSceneZ) * 0.018f);
	return 1.0f - smoothstep(allowed, allowed * 3.4f, maxDz);
}

float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
	float3 oneMinusRough = float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness);
	return F0 + (max(oneMinusRough, F0) - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float DielectricF0FromIOR(float ior)
{
	ior = clamp(ior, 1.0f, 3.0f);
	float f = (ior - 1.0f) / max(ior + 1.0f, 1.0e-4f);
	return saturate(f * f);
}

bool ReadSceneViewZ(float2 uv, out float sceneZ)
{
	float sampleDepth = g_Depth.SampleLevel(g_PointClamp, uv, 0).r;
	if (sampleDepth >= 0.999999f)
	{
		sceneZ = 0.0f;
		return false;
	}

	sceneZ = ReconstructViewPosition(uv, sampleDepth).z;
	return true;
}

bool EvaluateSSRHit(float3 rayPos, float2 uv, float centerZ, float rayT, float roughness, out float sceneZ, out float zDiff, out float quality)
{
	sceneZ = 0.0f;
	zDiff = 0.0f;
	quality = 0.0f;

	if (!ReadSceneViewZ(uv, sceneZ))
		return false;

	zDiff = rayPos.z - sceneZ;
	float viewThickness = max(g_Params0.z, abs(sceneZ) * 0.0028f + rayT * lerp(0.0075f, 0.018f, saturate(roughness)));
	float notSelfGap = max(0.014f, g_Params0.z * 0.14f);
	bool notSelf = sceneZ > centerZ + notSelfGap;

	bool nearSurface = (zDiff > -viewThickness * 0.14f && zDiff < viewThickness);
	float thicknessQuality = 1.0f - saturate(abs(zDiff) / max(viewThickness, 1.0e-4f));
	quality = smoothstep(0.10f, 0.92f, thicknessQuality);
	return nearSurface && notSelf;
}

bool RefineSSRHit(float3 lo, float3 hi, float centerZ, float roughness, float rayT, out float2 hitUV, out float sceneZ, out float zDiff, out float quality)
{
	hitUV = float2(0.0f, 0.0f);
	sceneZ = 0.0f;
	zDiff = 0.0f;
	quality = 0.0f;

	int binarySteps = clamp((int)round(g_Params1.y), 0, 6);

	[loop]
	for (int b = 0; b < binarySteps; ++b)
	{
		float3 mid = (lo + hi) * 0.5f;
		float midNdcZ;
		bool midOnScreen;
		float2 midUV = ProjectViewToUV(mid, midNdcZ, midOnScreen);
		if (!midOnScreen)
		{
			hi = mid;
			continue;
		}

		float midSceneZ, midDiff, midQuality;
		bool midHit = EvaluateSSRHit(mid, midUV, centerZ, rayT, roughness, midSceneZ, midDiff, midQuality);
		if (midHit || midDiff > 0.0f)
		{
			hi = mid;
			hitUV = midUV;
			sceneZ = midSceneZ;
			zDiff = midDiff;
			quality = max(quality, midQuality);
		}
		else
		{
			lo = mid;
		}
	}

	float finalNdcZ;
	bool finalOnScreen;
	float2 finalUV = ProjectViewToUV(hi, finalNdcZ, finalOnScreen);
	if (!finalOnScreen)
		return false;

	float finalSceneZ, finalDiff, finalQuality;
	bool finalHit = EvaluateSSRHit(hi, finalUV, centerZ, rayT, roughness, finalSceneZ, finalDiff, finalQuality);
	hitUV = finalUV;
	sceneZ = finalSceneZ;
	zDiff = finalDiff;
	quality = max(quality, finalQuality);
	return finalHit || quality > 0.01f;
}

bool RayMarchSSR(float3 originVS, float3 reflDirVS, float roughness, out float2 hitUV, out float hitConfidence)
{
	hitUV = float2(0.0f, 0.0f);
	hitConfidence = 0.0f;

	const int stepCount = clamp((int)round(g_Params1.x), 8, 128);
	float maxDistance = max(g_Params0.y, 1.0f);

	float3 prevPos = originVS;
	float prevDiff = -1.0e8f;
	bool prevHasDepth = false;
	bool prevOnScreen = false;

	[loop]
	for (int i = 0; i < stepCount; ++i)
	{
		float step01 = ((float)i + 1.0f) / (float)stepCount;
		float shaped = lerp(step01, step01 * step01, 0.56f);
		float rayT = maxDistance * shaped;
		float3 rayPos = originVS + reflDirVS * rayT;
		if (rayPos.z <= 0.001f)
		{
			prevPos = rayPos;
			prevHasDepth = false;
			prevOnScreen = false;
			continue;
		}

		float ndcZ;
		bool onScreen;
		float2 uv = ProjectViewToUV(rayPos, ndcZ, onScreen);
		if (!onScreen)
		{
			if (prevOnScreen)
				break;
			prevPos = rayPos;
			prevHasDepth = false;
			prevOnScreen = false;
			continue;
		}

		float sceneZ, zDiff, surfaceQuality;
		bool directHit = EvaluateSSRHit(rayPos, uv, originVS.z, rayT, roughness, sceneZ, zDiff, surfaceQuality);
		bool hasSceneDepth = sceneZ > 0.0f;
		bool crossedSurface = hasSceneDepth && prevHasDepth && prevDiff < 0.0f && zDiff >= 0.0f;

		if (directHit || crossedSurface)
		{
			float3 lo = (prevOnScreen ? prevPos : originVS);
			float3 hi = rayPos;
			float2 refinedUV;
			float refinedSceneZ, refinedDiff, refinedQuality;
			bool refined = RefineSSRHit(lo, hi, originVS.z, roughness, rayT, refinedUV, refinedSceneZ, refinedDiff, refinedQuality);
			if (!refined)
			{
				refinedUV = uv;
				refinedSceneZ = sceneZ;
				refinedDiff = zDiff;
				refinedQuality = surfaceQuality;
			}

			float travelFade = pow(1.0f - saturate(rayT / maxDistance), 0.54f);
			float edge = EdgeFade(refinedUV);
			float thicknessFade = smoothstep(0.04f, 0.46f, refinedQuality);
			float depthStable = HitDepthStability(refinedUV, refinedSceneZ);

			hitUV = ClampScreenUV(refinedUV);
			hitConfidence = saturate(edge * lerp(0.36f, 1.0f, travelFade) * thicknessFade * lerp(0.22f, 1.0f, depthStable));
			return hitConfidence > 0.001f;
		}

		prevPos = rayPos;
		prevDiff = zDiff;
		prevHasDepth = hasSceneDepth;
		prevOnScreen = true;
	}

	return false;
}

float3 SampleFilteredReflection(float2 hitUV, float roughness, float hitConfidence)
{
	float2 texel = g_ScreenSize.zw;
	float blurPx = lerp(1.10f, 5.80f, saturate(roughness * 1.55f));
	blurPx *= lerp(2.10f, 1.0f, saturate(hitConfidence));

	float3 sum = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV), 0).rgb * 0.42f;
	float sumW = 0.42f;

	float2 o0 = texel * blurPx;
	float2 o1 = texel * blurPx * 1.65f;

	float3 c;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2( o0.x, 0.0f)), 0).rgb; sum += c * 0.095f; sumW += 0.095f;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(-o0.x, 0.0f)), 0).rgb; sum += c * 0.095f; sumW += 0.095f;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(0.0f,  o0.y)), 0).rgb; sum += c * 0.095f; sumW += 0.095f;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(0.0f, -o0.y)), 0).rgb; sum += c * 0.095f; sumW += 0.095f;

	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2( o1.x,  o1.y)), 0).rgb; sum += c * 0.050f; sumW += 0.050f;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(-o1.x,  o1.y)), 0).rgb; sum += c * 0.050f; sumW += 0.050f;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2( o1.x, -o1.y)), 0).rgb; sum += c * 0.050f; sumW += 0.050f;
	c = g_SceneColor.SampleLevel(g_LinearClamp, ClampScreenUV(hitUV + float2(-o1.x, -o1.y)), 0).rgb; sum += c * 0.050f; sumW += 0.050f;

	return sum / max(sumW, 1.0e-5f);
}

float4 main(PSInput input) : SV_TARGET
{
	float2 uv = ClampScreenUV(input.UV);
	float4 baseColor = g_SceneColor.SampleLevel(g_LinearClamp, uv, 0);
	float depth = g_Depth.SampleLevel(g_PointClamp, uv, 0).r;
	if (depth >= 0.999999f)
		return float4(baseColor.rgb, 0.0f);

	float4 nr = g_NormalRoughness.SampleLevel(g_PointClamp, uv, 0);
	float4 material = g_Material.SampleLevel(g_PointClamp, uv, 0);
	float valid = material.a;
	if (valid < 0.5f)
		return float4(baseColor.rgb, 0.0f);

	float roughness = clamp(nr.a, 0.035f, 1.0f);
	float metallic = saturate(material.r);
	float ao = saturate(material.b);
	float4 albedo = g_Albedo.SampleLevel(g_LinearClamp, uv, 0);
	float4 pbrExtra = g_PbrExtra.SampleLevel(g_PointClamp, uv, 0);
	float ior = clamp(pbrExtra.r, 1.0f, 3.0f);
	float specularStrength = saturate(pbrExtra.g);
	float clearcoat = saturate(pbrExtra.b);

	float roughStart = min(g_Params1.z, g_Params1.w);
	float roughEnd = max(g_Params1.z + 0.001f, g_Params1.w);
	float roughFade = 1.0f - smoothstep(roughStart, roughEnd, roughness);
	if (roughFade <= 0.001f)
	{
		int debugEarly = clamp((int)round(g_Params2.y), 0, 3);
		if (debugEarly == 3)
			return float4(float3(roughFade, roughFade, roughFade), baseColor.a);
		return float4(baseColor.rgb, 0.0f);
	}

	float3 viewPos = ReconstructViewPosition(uv, depth);
	float3 N = DecodeNormalVS(nr);
	float3 V = SafeNormalize(-viewPos, float3(0.0f, 0.0f, -1.0f));
	float NdotV = saturate(dot(N, V));

	float dielectricF0 = DielectricF0FromIOR(ior) * specularStrength;
	float3 F0 = lerp(float3(dielectricF0, dielectricF0, dielectricF0), saturate(albedo.rgb), metallic);
	float3 F = FresnelSchlickRoughness(NdotV, F0, roughness);
	float fresnel = max(max(F.r, F.g), F.b);
	float smoothness = saturate(1.0f - roughness);
	float smoothDielectricBoost = smoothstep(0.26f, 0.02f, roughness) * (1.0f - metallic) * 0.12f;
	float metalFloor = metallic * lerp(0.34f, 0.82f, smoothness);
	float reflectance = saturate(max(fresnel, metalFloor) + clearcoat * 0.20f + smoothDielectricBoost);

	float3 reflDir = SafeNormalize(reflect(-V, N), float3(0.0f, 0.0f, 1.0f));
	float grazingStability = smoothstep(0.055f, 0.22f, abs(reflDir.z));
	float3 origin = viewPos + N * max(g_Params0.w, 0.0f) + reflDir * 0.024f;

	float2 hitUV;
	float hitConfidence;
	bool hit = RayMarchSSR(origin, reflDir, roughness, hitUV, hitConfidence);

	float response = saturate(g_Params0.x * reflectance * roughFade * hitConfidence * grazingStability * lerp(0.72f, 1.0f, ao));
	int debugMode = clamp((int)round(g_Params2.y), 0, 3);
	if (debugMode == 1)
	{
		return float4(float3(hit ? response : 0.0f, hitConfidence, roughFade), baseColor.a);
	}
	if (debugMode == 3)
	{
		return float4(float3(reflectance, roughFade, metallic), baseColor.a);
	}

	if (!hit || response <= 0.001f)
		return float4(baseColor.rgb, 0.0f);

	float3 hitColor = SampleFilteredReflection(hitUV, roughness, hitConfidence);

	float hitLum = Luma(max(hitColor, float3(0.0f, 0.0f, 0.0f)));
	float3 clippedHit = min(hitColor, float3(hitLum, hitLum, hitLum) * 2.45f + 0.85f);

	float3 tint = lerp(float3(1.0f, 1.0f, 1.0f), saturate(albedo.rgb) * 1.06f, metallic * 0.76f);
	float3 reflection = clippedHit * tint;

	if (debugMode == 2)
		return float4(reflection * response * 2.0f, baseColor.a);

	float3 finalColor = baseColor.rgb + reflection * response * lerp(0.54f, 0.82f, smoothness);
	float ssrMask = saturate(response * 2.0f);
	return float4(max(finalColor, float3(0.0f, 0.0f, 0.0f)), ssrMask);
}
