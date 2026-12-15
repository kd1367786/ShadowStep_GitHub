cbuffer cbComposite : register(b0)
{
	float4 gParams;
	float4 gParams2;
	float4 gParams3;
};
Texture2D<float4> gSceneColor : register(t0);
Texture2D<float4> gDxrReflection : register(t1);
Texture2D<float4> gMaterial : register(t2);
Texture2D<float4> gNormalRoughness : register(t3);
SamplerState gLinearClamp : register(s0);

struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 ClampReflectionEnergy(float3 reflection, float3 scene)
{
	reflection = max(reflection, 0.0f);
	float sceneLuma = max(Luma(scene), 0.030f);
	float reflLuma = Luma(reflection);

	float maxLuma = sceneLuma * 1.12f + 0.18f;
	if (reflLuma > maxLuma)
		reflection *= maxLuma / max(reflLuma, 1.0e-4f);
	return min(reflection, float3(5.0f, 5.0f, 5.0f));
}

float3 DecodeNormal(float4 nr)
{
	float3 n = nr.xyz * 2.0f - 1.0f;
	float l2 = dot(n, n);
	return (l2 > 1.0e-6f) ? n * rsqrt(l2) : float3(0.0f, 0.0f, 1.0f);
}

float EdgeAwareWeight(float2 uv, float2 sampleUv, float centerRoughness, float centerMetallic, float3 centerNormal)
{
	float4 sm = gMaterial.SampleLevel(gLinearClamp, sampleUv, 0);
	float4 snr = gNormalRoughness.SampleLevel(gLinearClamp, sampleUv, 0);
	float3 sampleNormal = DecodeNormal(snr);

	float roughDiff = abs(saturate(sm.g) - centerRoughness);
	float metalDiff = abs(saturate(sm.r) - centerMetallic);
	float normalWeight = saturate((dot(centerNormal, sampleNormal) - 0.35f) / 0.65f);
	float materialWeight = saturate(1.0f - roughDiff * 5.0f - metalDiff * 2.5f);
	return normalWeight * materialWeight;
}

float4 SampleDxrReflectionEdgeAware(float2 uv, float roughness, float metallic)
{
	float4 center = gDxrReflection.SampleLevel(gLinearClamp, uv, 0);

	bool checkerboard = (gParams3.x > 0.5f);
	bool edgeAware = (gParams3.y > 0.5f);
	float resolveStrength = saturate(gParams3.z);
	if (!checkerboard || !edgeAware || resolveStrength <= 0.001f)
		return center;

	if (center.a > 0.35f)
		return center;

	uint width = 0;
	uint height = 0;
	gDxrReflection.GetDimensions(width, height);
	float2 texel = 1.0f / max(float2(width, height), float2(1.0f, 1.0f));
	float3 centerNormal = DecodeNormal(gNormalRoughness.SampleLevel(gLinearClamp, uv, 0));

	float4 sum = center * max(center.a, 0.0001f);
	float weightSum = max(center.a, 0.0001f);

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		float2 dir = (i == 0) ? float2(-1.0f, 0.0f) :
					 (i == 1) ? float2( 1.0f, 0.0f) :
					 (i == 2) ? float2( 0.0f,-1.0f) : float2(0.0f, 1.0f);
		float2 suv = uv + dir * texel;
		float4 s = gDxrReflection.SampleLevel(gLinearClamp, suv, 0);
		float w = s.a * EdgeAwareWeight(uv, suv, roughness, metallic, centerNormal);
		sum += s * w;
		weightSum += w;
	}

	if (weightSum < 0.020f)
	{
		[unroll]
		for (int j = 0; j < 4; ++j)
		{
			float2 dir = (j == 0) ? float2(-1.0f,-1.0f) :
						 (j == 1) ? float2( 1.0f,-1.0f) :
						 (j == 2) ? float2(-1.0f, 1.0f) : float2(1.0f, 1.0f);
			float2 suv = uv + dir * texel;
			float4 s = gDxrReflection.SampleLevel(gLinearClamp, suv, 0);
			float w = 0.55f * s.a * EdgeAwareWeight(uv, suv, roughness, metallic, centerNormal);
			sum += s * w;
			weightSum += w;
		}
	}

	float4 resolved = sum / max(weightSum, 1.0e-4f);
	resolved.a = saturate(resolved.a);
	return lerp(center, resolved, resolveStrength);
}

uint2 ClampDxrCell(int2 cell, int2 maxCell)
{
	int2 c;
	c.x = clamp(cell.x, 0, maxCell.x);
	c.y = clamp(cell.y, 0, maxCell.y);
	return uint2(c);
}

float4 SampleDxrReflectionCellCenter(uint2 cell, uint2 cellCount, uint2 dim, uint traceStep)
{
	cell = min(cell, cellCount - uint2(1u, 1u));
	uint2 step2 = uint2(traceStep, traceStep);
	uint2 p = min(cell * step2 + step2 / uint2(2u, 2u), dim - uint2(1u, 1u));
	float2 uv = (float2(p) + 0.5f) / max(float2(dim), float2(1.0f, 1.0f));
	return gDxrReflection.SampleLevel(gLinearClamp, uv, 0);
}

float4 SampleDxrReflectionLowResBilinear(float2 uv, uint2 dim, uint traceStep)
{
	uint2 step2 = uint2(traceStep, traceStep);
	uint2 cellCount = max((dim + step2 - uint2(1u, 1u)) / step2, uint2(1u, 1u));

	float2 pixel = uv * float2(dim) - 0.5f;
	float2 low = (pixel - float(traceStep) * 0.5f) / max(float(traceStep), 1.0f);
	float2 baseF = floor(low);
	float2 f = saturate(low - baseF);

	int2 baseCell = int2(baseF);
	int2 maxCell = int2(cellCount) - 1;
	uint2 c00 = ClampDxrCell(baseCell + int2(0, 0), maxCell);
	uint2 c10 = ClampDxrCell(baseCell + int2(1, 0), maxCell);
	uint2 c01 = ClampDxrCell(baseCell + int2(0, 1), maxCell);
	uint2 c11 = ClampDxrCell(baseCell + int2(1, 1), maxCell);

	float4 s00 = SampleDxrReflectionCellCenter(c00, cellCount, dim, traceStep);
	float4 s10 = SampleDxrReflectionCellCenter(c10, cellCount, dim, traceStep);
	float4 s01 = SampleDxrReflectionCellCenter(c01, cellCount, dim, traceStep);
	float4 s11 = SampleDxrReflectionCellCenter(c11, cellCount, dim, traceStep);

	float4 a = lerp(s00, s10, f.x);
	float4 b = lerp(s01, s11, f.x);
	return lerp(a, b, f.y);
}

float2 FogDirection8(int index)
{
	return (index == 0) ? float2( 1.000f,  0.000f) :
		   (index == 1) ? float2(-1.000f,  0.000f) :
		   (index == 2) ? float2( 0.000f,  1.000f) :
		   (index == 3) ? float2( 0.000f, -1.000f) :
		   (index == 4) ? float2( 0.707f,  0.707f) :
		   (index == 5) ? float2(-0.707f,  0.707f) :
		   (index == 6) ? float2( 0.707f, -0.707f) : float2(-0.707f, -0.707f);
}

void AccumulateFogSample(float4 s, float weight, inout float3 colorSum, inout float alphaSum, inout float coverageSum)
{
	float a = saturate(s.a);
	colorSum += max(s.rgb, 0.0f) * a * weight;
	alphaSum += a * weight;
	coverageSum += weight;
}

float4 SampleDxrReflectionSmoothed(float2 uv, float roughness)
{
	const float traceDivisor = max(round(gParams2.x), 1.0f);
	const float blurEnable = gParams2.w;
	const float blurStrength = saturate(gParams2.y);
	const float blurRadius = max(gParams2.z, 0.0f);

	uint width = 0;
	uint height = 0;
	gDxrReflection.GetDimensions(width, height);
	uint2 dim = max(uint2(width, height), uint2(1u, 1u));
	uint traceStep = (uint)min(max(round(traceDivisor), 1.0f), 8.0f);

	float4 center = (traceStep > 1u)
		? SampleDxrReflectionLowResBilinear(uv, dim, traceStep)
		: gDxrReflection.SampleLevel(gLinearClamp, uv, 0);

	if (blurEnable < 0.5f || traceDivisor <= 1.0f || blurStrength <= 0.001f || blurRadius <= 0.001f)
		return center;

	float2 texel = 1.0f / float2(dim);

	float roughScale = lerp(0.86f, 1.34f, saturate(roughness));
	float pixelRadius = traceDivisor * max(blurRadius, 0.75f) * roughScale;
	float2 r0 = texel * (pixelRadius * 0.30f);
	float2 r1 = texel * (pixelRadius * 0.72f);
	float2 r2 = texel * (pixelRadius * 1.28f);
	float2 r3 = texel * (pixelRadius * 1.92f);

	float3 colorSum = 0.0f;
	float alphaSum = 0.0f;
	float coverageSum = 0.0f;

	AccumulateFogSample(center, 5.50f, colorSum, alphaSum, coverageSum);

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		float2 d = FogDirection8(i);
		AccumulateFogSample(SampleDxrReflectionLowResBilinear(uv + d * r0, dim, traceStep), 2.85f, colorSum, alphaSum, coverageSum);
		AccumulateFogSample(gDxrReflection.SampleLevel(gLinearClamp, uv + d * r1, 0), 1.45f, colorSum, alphaSum, coverageSum);
	}

	[unroll]
	for (int j = 0; j < 8; ++j)
	{
		float2 d = FogDirection8(j);
		AccumulateFogSample(gDxrReflection.SampleLevel(gLinearClamp, uv + d * r2, 0), 0.82f, colorSum, alphaSum, coverageSum);
	}

	[unroll]
	for (int k = 0; k < 4; ++k)
	{
		float2 d = FogDirection8(k);
		AccumulateFogSample(gDxrReflection.SampleLevel(gLinearClamp, uv + d * r3, 0), 0.42f, colorSum, alphaSum, coverageSum);
	}

	float4 fog;
	fog.rgb = (alphaSum > 1.0e-4f) ? colorSum / alphaSum : center.rgb;
	float coverageAlpha = alphaSum / max(coverageSum, 1.0e-4f);
	fog.a = saturate(max(coverageAlpha * 1.68f, center.a * 0.58f));

	fog.rgb = lerp(fog.rgb, center.rgb, saturate(center.a) * 0.12f);
	float t = saturate(blurStrength * lerp(0.92f, 1.16f, saturate(roughness)));
	return lerp(center, fog, t);
}

float4 main(PSIn input) : SV_TARGET
{
	float4 scene = gSceneColor.SampleLevel(gLinearClamp, input.uv, 0);
	float4 mat = gMaterial.SampleLevel(gLinearClamp, input.uv, 0);
	float roughness = saturate(mat.g);
	float metallic = saturate(mat.r);
	float4 refl = SampleDxrReflectionEdgeAware(input.uv, roughness, metallic);
	if (gParams2.w > 0.5f)
		refl = SampleDxrReflectionSmoothed(input.uv, roughness);

	int debugMode = (int)round(gParams.w);
	if (debugMode == 1) return float4(refl.aaa, 1.0f);
	if (debugMode == 2) return float4(refl.rgb, 1.0f);
	if (debugMode == 3) return float4(refl.rgb, 1.0f);

	float mask = saturate(refl.a);
	// Material.a=0.75 marks deforming receivers that suppress contact shadows.
	// Keep those pixels eligible for DXR composite; only reject truly invalid material pixels.
	if (mask <= 0.0001f || mat.a < 0.50f)
		return scene;

	float smoothness = saturate(1.0f - roughness);
	float3 reflection = ClampReflectionEnergy(refl.rgb, scene.rgb);

	float waterLikeReceiver = saturate(smoothness * (1.0f - metallic));
	if (waterLikeReceiver > 0.18f)
	{
		// 水面や濡れた非金属面では、白い反射だけが線として残りやすい。
		// 反射の輝度と彩度を水面側へ寄せ、白い筋を消す。
		float sceneLuma = max(Luma(scene.rgb), 0.035f);
		float reflLuma = Luma(reflection);
		float waterMaxLuma = sceneLuma * 0.72f + 0.10f;
		if (reflLuma > waterMaxLuma)
		{
			reflection *= waterMaxLuma / max(reflLuma, 1.0e-4f);
		}
		float chroma = max(reflection.r, max(reflection.g, reflection.b)) - min(reflection.r, min(reflection.g, reflection.b));
		float whiteLine = saturate((reflLuma - sceneLuma * 0.72f) * 2.2f) * saturate(1.0f - chroma * 3.5f);
		reflection = lerp(reflection, scene.rgb, (0.20f + whiteLine * 0.55f) * saturate(waterLikeReceiver));
	}

	float dielectricWeight = (1.0f - metallic) * smoothness * smoothness * 0.32f;
	float metalWeight = metallic * lerp(0.42f, 0.74f, smoothness);
	float receiverWeight = max(dielectricWeight, metalWeight);
	receiverWeight = max(receiverWeight, waterLikeReceiver * 0.18f);
	float blendWeight = saturate(mask * receiverWeight);
	scene.rgb = lerp(scene.rgb, reflection, blendWeight);
	scene.a = 1.0f;
	return scene;
}
