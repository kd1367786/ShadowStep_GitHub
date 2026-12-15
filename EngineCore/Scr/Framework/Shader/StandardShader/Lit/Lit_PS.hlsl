#include "../../inc_ShaderHeader.hlsli"

Texture2D g_baseTex : register(t0);
Texture2DArray g_shadowMap : register(t1);
Texture2D g_normalMap : register(t2);
Texture2D g_heightMap : register(t3);
Texture2D g_metallicRoughnessTex : register(t4);
Texture2D g_occlusionTex : register(t5);
Texture2D g_emissiveTex : register(t6);
TextureCube g_environmentCube : register(t7);
TextureCube g_irradianceMap : register(t8);
TextureCube g_prefilteredEnvMap : register(t9);
Texture2D g_brdfLut : register(t10);
TextureCubeArray<float> g_pointShadowMap : register(t11);

SamplerState g_samp : register(s0);
SamplerComparisonState g_sampShadow : register(s1);
SamplerState g_sampShadowDepth : register(s2);
SamplerState g_sampClamp : register(s3);


float ComputePointShadowVisibility(float3 worldPos, float3 N, PointLight light)
{
	if (light.range <= 0.0f || light.shadowStrength <= 1.0e-4f || light.shadowMapIndex < 0)
		return 1.0f;

	float nearPlane = max(light.shadowNear, 0.01f);
	float farPlane = max(light.range, nearPlane + 0.05f);
	float3 lightToReceiver = worldPos - light.position;
	float radialDistance = length(lightToReceiver);
	if (radialDistance <= nearPlane || radialDistance >= farPlane)
		return 1.0f;

	float3 L = normalize(light.position - worldPos);
	float ndlPoint = saturate(dot(N, L));
	float grazing = ShadowSlopeTan(ndlPoint);
	// 法線方向へReceiverを少し移動し、ワールド距離で比較位置を光源側へ寄せる。
	// normalized depthへ固定値を引く旧方式と違い、距離が伸びても影が大きく浮かない。
	float normalOffset = max(light.shadowNormalBias, 0.0f) * (1.0f + grazing * 1.1f);
	float3 biasedWorldPos = worldPos + N * normalOffset;
	float3 fromLight = biasedWorldPos - light.position;
	radialDistance = length(fromLight);
	float majorDistance = max(abs(fromLight.x), max(abs(fromLight.y), abs(fromLight.z)));
	float shadowSize = max(gPointShadowParams.x, 1.0f);
	float texelWorld = (2.0f * max(majorDistance, nearPlane)) / shadowSize;
	float worldBias = max(light.shadowBias, 0.0005f) + texelWorld * (0.55f + grazing * 1.05f);
	float compareMajorDistance = max(majorDistance - worldBias, nearPlane);
	float compareDepth = farPlane / (farPlane - nearPlane)
		- (nearPlane * farPlane) / ((farPlane - nearPlane) * compareMajorDistance);
	compareDepth = saturate(compareDepth);

	float3 dir = fromLight / max(radialDistance, 1.0e-5f);
	float3 tangent = normalize(abs(dir.y) < 0.95f ? cross(float3(0,1,0), dir) : cross(float3(1,0,0), dir));
	float3 bitangent = cross(dir, tangent);
	// 主平行光のカスケード影と同じくらいの硬さにする。
	// 1.65 では 1024 のキューブ面で 3x3 が 2 テクセル以上に広がり、
	// 4096 の CSM に比べて明らかに眠い縁になっていた。
	// 柔らかくしたいライトは Shadow Softness を個別に上げる。
	float angularTexel = max(gPointShadowParams.y, 1.0f / 4096.0f) * 1.20f * max(light.shadowSoftness, 0.35f);
	float2 kernel[9] = {
		float2(0,0), float2(1,0), float2(-1,0), float2(0,1), float2(0,-1),
		float2(0.7071f,0.7071f), float2(-0.7071f,0.7071f),
		float2(0.7071f,-0.7071f), float2(-0.7071f,-0.7071f)
	};
	float visibility = 0.0f;
	[unroll]
	for (int sampleIndex = 0; sampleIndex < 9; ++sampleIndex)
	{
		float3 sampleDir = normalize(dir + tangent * (kernel[sampleIndex].x * angularTexel)
			+ bitangent * (kernel[sampleIndex].y * angularTexel));
		visibility += g_pointShadowMap.SampleCmpLevelZero(g_sampShadow, float4(sampleDir, light.shadowMapIndex), compareDepth);
	}
	visibility *= (1.0f / 9.0f);
	return lerp(1.0f, visibility, saturate(light.shadowStrength));
}

float3 ApplyGameLightReadability(float3 sourceColor, float3 worldPos, float3 N)
{
	float3 result = max(sourceColor, 0.0f);
	[loop]
	for (int i = 0; i < min(gLightCount, MaxLights); ++i)
	{
		PointLight light = gLights[i];
		if (light.range <= 0.0f || (light.dangerReadabilityStrength <= 1.0e-4f && light.shadowReadabilityStrength <= 1.0e-4f))
			continue;
		float3 fromLight = worldPos - light.position;
		float distanceToLight = length(fromLight);
		if (distanceToLight >= light.range)
			continue;
		float radial = saturate(1.0f - distanceToLight / max(light.range, 1.0e-4f));
		float influence = radial * radial * ComputeSpotAttenuation(light, worldPos);
		if (influence <= 1.0e-5f)
			continue;
		float visibility = ComputePointShadowVisibility(worldPos, N, light);
		float3 dangerTint = normalize(max(light.color, float3(1.0e-4f, 1.0e-4f, 1.0e-4f)));
		float danger = influence * visibility * light.dangerReadabilityStrength;
		result += dangerTint * danger * 0.20f;
		float safe = influence * (1.0f - visibility) * light.shadowReadabilityStrength;
		float3 safeTint = saturate(light.shadowReadabilityColor);
		result = lerp(result, result * lerp(float3(0.66f, 0.66f, 0.70f), safeTint, 0.46f) + safeTint * 0.045f, saturate(safe));
		// PCFの中間値だけを拾い、実際の遮蔽物が作る影境界へ細い補助色を付ける。
		float shadowBoundary = 1.0f - saturate(abs(visibility - 0.50f) * 4.0f);
		result += safeTint * shadowBoundary * influence * light.shadowReadabilityStrength * 0.095f;
	}
	return max(result, 0.0f);
}

// 頂点段 (Lit_VS / Lit_MS) からの入力は軽量な LitVaryings。
// main の先頭で ExpandLitVaryings により以前と同じ内容の LitSurfaceInput へ展開する（オブジェクト定数は g_ObjectData から読む）。
#include "LitVaryings.hlsli"

struct LitOutput
{
#if defined(LIT_DEFERRED_GBUFFER_ONLY)
	float4 NormalRoughness : SV_TARGET0;
	float4 Material : SV_TARGET1;
	float4 Emissive : SV_TARGET2;
	float4 Albedo : SV_TARGET3;
	float4 PbrExtra : SV_TARGET4;
#else
	float4 Color : SV_TARGET0;
	#if defined(LIT_GBUFFER_OUTPUT)
	float4 NormalRoughness : SV_TARGET1;
	float4 Material : SV_TARGET2;
	float4 Emissive : SV_TARGET3;
	float4 Albedo : SV_TARGET4;
	float4 PbrExtra : SV_TARGET5;
	#endif
#endif
};

float WaterLuma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 LimitWaterWhiteEnergy(float3 color, float3 waterBase, float strength)
{
	float luma = WaterLuma(color);
	float baseLuma = max(WaterLuma(waterBase), 0.035f);
	float maxLuma = baseLuma * 1.18f + 0.14f;
	if (luma > maxLuma)
	{
		color *= maxLuma / max(luma, 1.0e-4f);
	}

	float whiteAmount = saturate((min(color.r, min(color.g, color.b)) - max(waterBase.r, max(waterBase.g, waterBase.b)) * 0.72f) * 2.4f);
	float3 tinted = lerp(color, waterBase * (0.72f + baseLuma), whiteAmount * saturate(strength));
	return max(tinted, 0.0f);
}

float2 ResolveDetailUv(float2 uv, bool clampToEdge)
{
	if (clampToEdge)
	{
		return clamp(uv, 0.001f, 0.999f);
	}

	// Wrap samplerへ連続UVをそのまま渡す。
	// frac()を先に適用するとタイル境界でUV微分が不連続になり、
	// mip選択のぼけ・継ぎ目・放射状の引き延ばしに見える乱れが発生する。
	return uv;
}

// 視差の探索に使う深度テクスチャのミップ。main で1度だけ決める。
// 最大解像度のまま引くと、遠くの面でちらつき、テクスチャキャッシュも外れて重くなる。
static float s_heightMapLod = 0.0f;

float SampleHeightMap(float2 uv, bool clampToEdge)
{
	const float2 resolvedUv = ResolveDetailUv(uv, clampToEdge);
	if (clampToEdge)
	{
		return g_heightMap.SampleLevel(g_sampClamp, resolvedUv, s_heightMapLod).r;
	}
	return g_heightMap.SampleLevel(g_samp, resolvedUv, s_heightMapLod).r;
}

float2 ApplyDetailUvTransform(float2 baseUv, float3 worldPos, float3 localPos, float detailUvMode, float4 detailUvTransform, float4 detailUvAnimation)
{
	float2 scale = detailUvTransform.xy;
	if (abs(scale.x) < 1.0e-5f) scale.x = 1.0f;
	if (abs(scale.y) < 1.0e-5f) scale.y = 1.0f;

	float2 offset = detailUvTransform.zw;
	float2 scroll = detailUvAnimation.xy * detailUvAnimation.z;

	float2 detailBase = baseUv;
	if (detailUvMode > 5.5f)
	{
		// Terrain-only shared sheet: local XZ projected to normalized 0..1 by Material scale/offset.
		detailBase = localPos.xz;
	}
	else if (detailUvMode > 4.5f)
	{
		detailBase = worldPos.yz;
	}
	else if (detailUvMode > 3.5f)
	{
		detailBase = worldPos.xy;
	}
	else if (detailUvMode > 1.5f)
	{
		detailBase = worldPos.xz;
	}
	else if (detailUvMode > 0.5f)
	{
		detailBase = localPos.xy;
	}
	return detailBase * scale + offset + scroll;
}

// 視差を弱め始める距離と、完全にやめる距離（m）。
static const float PARALLAX_FADE_START = 12.0f;
static const float PARALLAX_FADE_END = 24.0f;

bool IsSharedSheetMode(float detailUvMode)
{
	return detailUvMode > 2.5f;
}

void BuildSharedSheetTangentBasis(float detailUvMode, float3 normal, out float3 tangent, out float3 bitangent)
{
	float3 axisU = float3(1.0f, 0.0f, 0.0f);
	float3 axisV = float3(0.0f, 0.0f, 1.0f);
	if (detailUvMode > 5.5f)
	{
		axisU = float3(1.0f, 0.0f, 0.0f);
		axisV = float3(0.0f, 0.0f, 1.0f);
	}
	else if (detailUvMode > 4.5f)
	{
		axisU = float3(0.0f, 1.0f, 0.0f);
		axisV = float3(0.0f, 0.0f, 1.0f);
	}
	else if (detailUvMode > 3.5f)
	{
		axisU = float3(1.0f, 0.0f, 0.0f);
		axisV = float3(0.0f, 1.0f, 0.0f);
	}

	float3 projectedU = axisU - normal * dot(axisU, normal);
	if (dot(projectedU, projectedU) < 1.0e-6f)
	{
		projectedU = cross(axisV, normal);
	}
	if (dot(projectedU, projectedU) < 1.0e-6f)
	{
		projectedU = abs(normal.y) < 0.999f
			? cross(float3(0.0f, 1.0f, 0.0f), normal)
			: cross(float3(1.0f, 0.0f, 0.0f), normal);
	}

	tangent = normalize(projectedU);
	bitangent = normalize(cross(normal, tangent));
	if (dot(bitangent, axisV) < 0.0f)
	{
		bitangent = -bitangent;
	}
}

float2 ParallaxOcclusionMap(float2 texCoord, float3 viewDirTS, float4 pomParam0, bool clampToEdge)
{
	texCoord = ResolveDetailUv(texCoord, clampToEdge);

	float heightScale = max(pomParam0.x, 0.0f);
	float minLayers = max(pomParam0.y, 1.0f);
	float maxLayers = max(pomParam0.z, minLayers);
	float maxOffset = max(pomParam0.w, 0.0f);

	if (heightScale <= 1.0e-5f)
	{
		return ResolveDetailUv(texCoord, clampToEdge);
	}

	float viewZ = abs(viewDirTS.z);
	if (viewZ <= 1.0e-4f)
	{
		return ResolveDetailUv(texCoord, clampToEdge);
	}

	float ndotv = saturate(viewZ);
	float layerCount = lerp(maxLayers, minLayers, ndotv);
	float layerDepth = 1.0f / layerCount;
	float currentLayerDepth = 0.0f;

	float grazingFade = saturate((viewZ - 0.18f) / 0.25f);
	heightScale *= grazingFade;
	if (heightScale <= 1.0e-5f)
	{
		return ResolveDetailUv(texCoord, clampToEdge);
	}

	float2 parallaxDir = viewDirTS.xy / max(viewZ, 0.18f);
	float2 deltaTexCoord = parallaxDir * (heightScale / layerCount);
	deltaTexCoord = clamp(deltaTexCoord, -maxOffset / layerCount, maxOffset / layerCount);

	if (dot(deltaTexCoord, deltaTexCoord) <= 1.0e-10f)
	{
		return ResolveDetailUv(texCoord, clampToEdge);
	}

	float2 currentTexCoord = texCoord;
	float currentDepthMapValue = SampleHeightMap(currentTexCoord, clampToEdge);

	[loop]
	while (currentLayerDepth < currentDepthMapValue)
	{
		currentTexCoord -= deltaTexCoord;
		currentTexCoord = ResolveDetailUv(currentTexCoord, clampToEdge);

		currentDepthMapValue = SampleHeightMap(currentTexCoord, clampToEdge);
		currentLayerDepth += layerDepth;
	}

	float2 prevTexCoord = ResolveDetailUv(currentTexCoord + deltaTexCoord, clampToEdge);
	float afterDepth = currentDepthMapValue - currentLayerDepth;
	float beforeDepth = SampleHeightMap(prevTexCoord, clampToEdge) - currentLayerDepth + layerDepth;
	float denom = afterDepth - beforeDepth;
	float weight = (abs(denom) > 1.0e-5f) ? saturate(afterDepth / denom) : 0.0f;

	float2 result = lerp(currentTexCoord, prevTexCoord, weight);
	return ResolveDetailUv(result, clampToEdge);
}

static const int SHADOW_TAPS = 24;
static const float2 Poisson[SHADOW_TAPS] =
{
	float2(-0.94201624f, -0.39906216f),
	float2( 0.94558609f, -0.76890725f),
	float2(-0.09418410f, -0.92938870f),
	float2( 0.34495938f,  0.29387760f),
	float2(-0.91588581f,  0.45771432f),
	float2(-0.81544232f, -0.87912464f),
	float2(-0.38277543f,  0.27676845f),
	float2( 0.97484398f,  0.75648379f),
	float2( 0.44323325f, -0.97511554f),
	float2( 0.53742981f, -0.47373420f),
	float2(-0.26496911f, -0.41893023f),
	float2( 0.79197514f,  0.19090188f),
	float2(-0.24188840f,  0.99706507f),
	float2(-0.81409955f,  0.91437590f),
	float2( 0.19984126f,  0.78641367f),
	float2( 0.14383161f, -0.14100790f),
	float2(-0.53144562f, -0.10901331f),
	float2( 0.03422168f,  0.51239220f),
	float2( 0.63324708f,  0.42176357f),
	float2(-0.69110280f,  0.10684315f),
	float2( 0.33177891f, -0.64255351f),
	float2(-0.10362927f,  0.15199342f),
	float2( 0.75548110f, -0.01887736f),
	float2(-0.43358222f,  0.70492613f)
};

float GetFloat4ByIndex(float4 v, int index)
{
	if (index == 0) return v.x;
	if (index == 1) return v.y;
	if (index == 2) return v.z;
	return v.w;
}

int ChooseCascade(float viewZ)
{
	if (viewZ <= gCascadeSplits.x) return 0;
	if (viewZ <= gCascadeSplits.y) return 1;
	if (viewZ <= gCascadeSplits.z) return 2;
	return 3;
}

float Hash13(float3 p)
{
	p = frac(p * 0.1031f);
	p += dot(p, p.yzx + 33.33f);
	return frac((p.x + p.y) * p.z);
}

float2 Rotate2D(float2 v, float s, float c)
{
	return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

float3 MainLightToSurface()
{
	float3 L = float3(0.408248f, 0.816497f, -0.408248f);
	if (gLightCount > 0 && gLights[0].range < 0.0f)
		L = -normalize(gLights[0].position);
	return L;
}

float ComputeShadowBias(float3 N, int cascadeIndex)
{
	float3 L = MainLightToSurface();
	float ndl = saturate(dot(normalize(N), normalize(L)));

	float slope = saturate((1.0f - ndl) * 2.0f);
	float cascadeMul = 1.0f + (float)cascadeIndex * 0.22f;
	float requested = gShadowBias * cascadeMul * (1.0f + slope * 1.6f);
	return ClampShadowBiasToWorldLimit(requested, slope, ndl, cascadeIndex);
}

float EstimatePenumbraScale(int cascadeIndex, float2 uv, float depthCmp, float kernelScale, float2 texel, float3 worldPos)
{
	if (gShadowContactHardening <= 0.001f)
		return 1.0f;

	float angle = Hash13(worldPos * 0.17f + (float)cascadeIndex) * 6.28318530718f;
	float s, c;
	sincos(angle, s, c);

	float2 uvMin = texel * 1.5f;
	float2 uvMax = 1.0f - uvMin;
	float searchRadius = max(kernelScale * 1.75f, 1.0f);

	float sumBlocker = 0.0f;
	int blockerCount = 0;
	[unroll]
	for (int i = 0; i < 8; ++i)
	{
		float2 o = Rotate2D(Poisson[i], s, c) * texel * searchRadius;
		float2 suv = clamp(uv + o, uvMin, uvMax);
		float d = g_shadowMap.SampleLevel(g_sampShadowDepth, float3(suv, cascadeIndex), 0.0f).r;
		if (d < depthCmp)
		{
			sumBlocker += d;
			blockerCount += 1;
		}
	}

	if (blockerCount <= 0)
		return 1.0f;

	float avgBlocker = sumBlocker / (float)blockerCount;
	float penumbra = saturate((depthCmp - avgBlocker) * 180.0f);
	return 1.0f + penumbra * gShadowContactHardening * 3.0f;
}

float ShadowSamplePCF(int cascadeIndex, float2 uv, float depthCmp, float kernelScale, float3 worldPos)
{
	float2 texel = 1.0f / max(gShadowMapSize, float2(1.0f, 1.0f));
	float2 uvMin = texel * 1.5f;
	float2 uvMax = 1.0f - uvMin;
	if (any(uv < 0.0f) || any(uv > 1.0f))
		return 1.0f;
	uv = clamp(uv, uvMin, uvMax);

	float cascadeMul = 1.0f + (float)cascadeIndex * 0.18f;
	float effectiveKernel = max(kernelScale * max(gShadowPcfRadius, 0.25f) * cascadeMul, 0.55f);
	effectiveKernel *= EstimatePenumbraScale(cascadeIndex, uv, depthCmp, effectiveKernel, texel, worldPos);

	float angle = Hash13(worldPos * 0.23f + (float)cascadeIndex * 11.0f) * 6.28318530718f;
	float s, c;
	sincos(angle, s, c);

	float vis = 0.0f;
	[unroll]
	for (int i = 0; i < SHADOW_TAPS; ++i)
	{
		float2 o = Rotate2D(Poisson[i], s, c) * texel * effectiveKernel;
		float2 suv = clamp(uv + o, uvMin, uvMax);
		vis += g_shadowMap.SampleCmpLevelZero(g_sampShadow, float3(suv, cascadeIndex), depthCmp);
	}
	return vis / (float)SHADOW_TAPS;
}

float ShadowVisibilityForCascade(int cascadeIndex, float3 worldPos, float3 N, float kernelScale)
{
	float texelWorld = max(GetFloat4ByIndex(gCascadeTexelSize, cascadeIndex), 1.0e-5f);

	float ndlMain = saturate(dot(normalize(N), normalize(MainLightToSurface())));
	float3 receiverPos = worldPos + normalize(N) * ShadowNormalOffsetWorld(texelWorld, ndlMain);

	float4 clip = mul(float4(receiverPos, 1.0f), gLightViewProj[cascadeIndex]);
	if (clip.w <= 1e-6f)
		return 1.0f;

	float3 ndc = clip.xyz / clip.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f)
		return 1.0f;

	float2 uv = ndc.xy * float2(0.5f, -0.5f) + 0.5f;
	float depthCmp = saturate(ndc.z - ComputeShadowBias(N, cascadeIndex));
	return ShadowSamplePCF(cascadeIndex, uv, depthCmp, kernelScale, receiverPos);
}

// 追加平行光の影。主平行光のようなカスケード分割はせず、
// g_shadowMap のスライス CascadeCount + shadowMapIndex を1枚だけ引く。
// 影の濃さは light.shadowStrength でライトごとに決める。
float ComputeExtraDirectionalShadowVisibility(float3 worldPos, float3 N, PointLight light)
{
	int slot = light.shadowMapIndex;
	if (slot < 0 || slot >= MaxExtraDirectionalShadows || light.shadowStrength <= 0.0f)
		return 1.0f;

	float texelWorld = max(gExtraDirectionalShadowParams.y, 1.0e-5f);
	// 斜面のシャドウアクネを避けるため、受光面を法線方向へ1テクセル分逃がす。
	float3 receiverPos = worldPos + normalize(N) * (texelWorld * max(gShadowNormalOffset, 0.0f)
		+ max(light.shadowNormalBias, 0.0f));

	float4 clip = mul(float4(receiverPos, 1.0f), gExtraDirectionalViewProj[slot]);
	if (clip.w <= 1e-6f)
		return 1.0f;

	float3 ndc = clip.xyz / clip.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f)
		return 1.0f;

	float2 uv = ndc.xy * float2(0.5f, -0.5f) + 0.5f;
	if (any(uv < 0.0f) || any(uv > 1.0f))
		return 1.0f;

	float2 texel = 1.0f / max(gShadowMapSize, float2(1.0f, 1.0f));
	float2 uvMin = texel * 1.5f;
	float2 uvMax = 1.0f - uvMin;
	uv = clamp(uv, uvMin, uvMax);

	// 受光側のBiasは平行投影の深度範囲に対する割合。傾いた面ほど広げる。
	float slope = saturate(1.0f - abs(dot(normalize(N), -normalize(light.position))));
	float depthCmp = saturate(ndc.z - max(light.shadowBias, 0.0f) * (1.0f + slope * 1.6f));

	float kernel = max(max(gShadowPcfRadius, 0.25f) * max(light.shadowSoftness, 0.35f), 0.55f);
	float angle = Hash13(worldPos * 0.31f + (float)slot * 7.0f) * 6.28318530718f;
	float s, c;
	sincos(angle, s, c);

	float vis = 0.0f;
	[unroll]
	for (int i = 0; i < SHADOW_TAPS; ++i)
	{
		float2 o = Rotate2D(Poisson[i], s, c) * texel * kernel;
		float2 suv = clamp(uv + o, uvMin, uvMax);
		vis += g_shadowMap.SampleCmpLevelZero(
			g_sampShadow, float3(suv, CascadeCount + slot), depthCmp);
	}
	vis /= (float)SHADOW_TAPS;

	return lerp(1.0f, vis, saturate(light.shadowStrength));
}

float ComputeShadow(float3 worldPos, float3 N, float recvStrength, float recvSoftness)
{
	float viewZ = mul(float4(worldPos, 1.0f), mView).z;
	if (viewZ <= 0.0f)
		return 1.0f;

	float distFade = 1.0f;
	if (gShadowDistance > 0.0f)
	{
		if (viewZ >= gShadowDistance)
			return 1.0f;

		float fadeLen = max(gShadowDistance * 0.10f, 10.0f);
		distFade = saturate((gShadowDistance - viewZ) / fadeLen);
	}

	int c = ChooseCascade(viewZ);
	float kernelScale = max(recvSoftness * max(gShadowSoftness, 0.25f), 0.50f);

	float vis = ShadowVisibilityForCascade(c, worldPos, N, kernelScale);

	if (c < (CascadeCount - 1) && gCascadeFade > 0.0f)
	{
		float splitFar = GetFloat4ByIndex(gCascadeSplits, c);
		float fade = min(gCascadeFade, splitFar * 0.08f);
		fade = max(fade, 0.0001f);
		float blendStart = splitFar - fade;
		if (viewZ > blendStart)
		{
			float visN = ShadowVisibilityForCascade(c + 1, worldPos, N, kernelScale);
			float t = saturate((viewZ - blendStart) / fade);
			t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
			vis = lerp(vis, visN, t);
		}
	}

	// 光を背にした面には影を掛けない。
	// ここを通さないと、アンビエント/IBL 経由で裏向きの壁に影の形が出る。
	vis = ApplyShadowFacingGate(vis, N, MainDirectionalLightDir());

	float s = max(gShadowStrength * recvStrength, 0.0f);
	float shadow = 1.0f - (1.0f - vis) * s;
	shadow = saturate(shadow);
	shadow = lerp(1.0f, shadow, distFade);
	return shadow;
}

static const float PI = 3.14159265359f;

float3 SafeNormalize(float3 v)
{
	float lenSq = max(dot(v, v), 1.0e-8f);
	return v * rsqrt(lenSq);
}


float Hash12(float2 p)
{
	float3 p3 = frac(float3(p.x, p.y, p.x) * 0.1031f);
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.x + p3.y) * p3.z);
}

float2 Hash22(float2 p)
{
	float3 p3 = frac(float3(p.x, p.y, p.x) * float3(0.1031f, 0.1030f, 0.0973f));
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.xx + p3.yz) * p3.zy);
}

float ValueNoise2D(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	float2 u = f * f * (3.0f - 2.0f * f);

	float a = Hash12(i);
	float b = Hash12(i + float2(1.0f, 0.0f));
	float c = Hash12(i + float2(0.0f, 1.0f));
	float d = Hash12(i + float2(1.0f, 1.0f));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm4(float2 p)
{
	float v = 0.0f;
	float a = 0.50f;
	v += ValueNoise2D(p) * a;
	p = p * 2.03f + float2(17.13f, 7.91f); a *= 0.50f;
	v += ValueNoise2D(p) * a;
	p = p * 2.07f + float2(-11.47f, 19.21f); a *= 0.50f;
	v += ValueNoise2D(p) * a;
	p = p * 2.11f + float2(31.59f, -5.37f); a *= 0.50f;
	v += ValueNoise2D(p) * a;
	return saturate(v / 0.9375f);
}

float2 WaterSparkleDomainWarp(float2 p, float timeValue)
{
	float t = timeValue * 0.08f;
	float2 largeWarp = float2(
		Fbm4(p * 0.18f + float2(t, -t * 0.73f)),
		Fbm4(p * 0.21f + float2(-t * 0.61f, t * 0.94f))) - 0.5f;
	float2 smallWarp = float2(
		Fbm4(p * 0.74f + float2(-t * 1.7f, t * 0.8f)),
		Fbm4(p * 0.68f + float2(t * 1.1f, -t * 1.3f))) - 0.5f;
	return p + largeWarp * 3.2f + smallWarp * 0.85f;
}

float WaterSparkleHeight(float2 worldXZ, float timeValue, float worldScale)
{
	float scale = max(worldScale, 0.1f);
	float2 p = worldXZ * scale * 0.045f;
	float2 q = WaterSparkleDomainWarp(p, timeValue);

	// 似た向きの規則線にならないよう、速度・方向・周波数の違う小波を重ねる。
	float surfaceNoise = (Fbm4(q * 0.35f + timeValue * 0.025f) - 0.5f) * 1.7f;
	float h0 = sin(dot(q, float2(0.86f, 0.51f)) * 1.00f + timeValue * 1.05f + surfaceNoise);
	float h1 = sin(dot(q, float2(-0.27f, 0.96f)) * 1.83f - timeValue * 0.71f + 1.9f - surfaceNoise * 0.55f);
	float h2 = sin(dot(q, float2(0.37f, 0.93f)) * 2.74f + timeValue * 1.43f + 3.1f + surfaceNoise * 0.35f);
	float h3 = sin(dot(q, float2(0.98f, -0.19f)) * 4.55f - timeValue * 1.88f + 0.4f);
	float chop = (Fbm4(q * 2.35f + float2(timeValue * 0.06f, -timeValue * 0.045f)) - 0.5f) * 0.28f;
	return h0 * 0.36f + h1 * 0.27f + h2 * 0.20f + h3 * 0.11f + chop;
}

float WaterSparkleCellLayer(float2 p, float timeValue, float cellScale)
{
	float2 g = p * cellScale;
	float2 baseCell = floor(g);
	float2 f = frac(g);
	float result = 0.0f;

	[unroll]
	for (int y = -1; y <= 1; ++y)
	{
		[unroll]
		for (int x = -1; x <= 1; ++x)
		{
			float2 cell = baseCell + float2((float)x, (float)y);
			float rnd = Hash12(cell);
			float density = step(0.48f, rnd);
			float2 center = Hash22(cell + 23.71f) * 0.82f + 0.09f;
			center += (Hash22(cell + 71.37f) - 0.5f) * (0.12f + 0.06f * rnd) * sin(timeValue * (0.45f + rnd * 0.55f) + rnd * 6.28318f);

			float2 d = (float2((float)x, (float)y) + center) - f;
			float anisotropy = lerp(0.55f, 1.65f, Hash12(cell + 5.13f));
			d *= float2(anisotropy, 1.0f / max(anisotropy, 0.2f));
			float dist = length(d);
			float radius = lerp(6.5f, 13.5f, Hash12(cell + 41.9f));
			float twinkle = 0.60f + 0.40f * sin(timeValue * (2.1f + rnd * 3.5f) + rnd * 6.28318f);
			float glint = pow(saturate(1.0f - dist * radius), lerp(5.0f, 14.0f, rnd)) * density * saturate(twinkle);
			result = max(result, glint);
		}
	}

	return result;
}

float WaterSparkleMask(float2 worldXZ, float timeValue, float worldScale, float pixelFootprint)
{
	float scale = max(worldScale, 0.1f);
	float2 p = worldXZ * scale * 0.045f;
	float2 q = WaterSparkleDomainWarp(p, timeValue);

	// 1画素より細かいセル/波をそのまま評価すると、遠景の水面が砂嵐のように反転する。
	// ワールド座標の微分から縮小率を見て、高周波成分だけを連続的に弱める。
	float detailVisibility = 1.0f - smoothstep(0.18f, 1.10f, pixelFootprint);
	float fineVisibility = detailVisibility * detailVisibility;

	float h = WaterSparkleHeight(worldXZ, timeValue, scale) * 0.5f + 0.5f;
	float crests = pow(saturate((h - 0.50f) * 1.85f), 2.2f);
	float breakup = smoothstep(0.28f, 0.92f, Fbm4(q * 0.90f + float2(timeValue * 0.035f, -timeValue * 0.021f)));
	float fineBreakup = 0.35f + 0.65f * Fbm4(q * 3.25f + float2(-timeValue * 0.070f, timeValue * 0.047f));
	fineBreakup = lerp(0.68f, fineBreakup, fineVisibility);

	// 点状反射は近距離だけで使い、縮小時は幅のある波頭へ移行する。
	float cellsA = WaterSparkleCellLayer(q, timeValue, 1.35f);
	float cellsB = WaterSparkleCellLayer(q + float2(19.37f, -7.41f), timeValue * 1.17f + 8.0f, 3.65f) * 0.55f;
	float cellGlints = saturate(cellsA + cellsB) * fineVisibility;

	float brokenCrests = crests * breakup * fineBreakup * lerp(0.35f, 1.0f, detailVisibility);
	return saturate(max(brokenCrests, cellGlints));
}

float3 ApplyWaterSparkleMicroNormal(float3 N, float3 worldPos, float4 sparkleParams)
{
	float intensity = saturate(sparkleParams.x * 0.20f);
	if (intensity <= 1.0e-4f)
		return N;

	float scale = max(sparkleParams.y, 0.1f);
	float timeValue = sparkleParams.w;
	float eps = clamp(0.75f / scale, 0.006f, 0.12f);
	float hC = WaterSparkleHeight(worldPos.xz, timeValue, scale);
	float hX = WaterSparkleHeight(worldPos.xz + float2(eps, 0.0f), timeValue, scale);
	float hZ = WaterSparkleHeight(worldPos.xz + float2(0.0f, eps), timeValue, scale);
	float2 grad = float2(hX - hC, hZ - hC) / max(eps, 1.0e-4f);
	grad = clamp(grad, -1.8f, 1.8f);

	float3 up = (abs(N.y) < 0.96f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
	float3 T = normalize(cross(up, N));
	float3 B = normalize(cross(N, T));
	// Micro normalも画素Footprintより細かい時は弱める。これにより斜め・遠距離で
	// 法線がフレームごとに反転してSpecularノイズになるのを防ぐ。
	float pixelFootprint = max(length(ddx(worldPos.xz)), length(ddy(worldPos.xz))) * scale * 0.045f;
	float detailVisibility = 1.0f - smoothstep(0.16f, 1.05f, pixelFootprint);
	float normalAmount = lerp(0.025f, 0.105f, intensity) * detailVisibility;
	return normalize(N - T * grad.x * normalAmount - B * grad.y * normalAmount);
}

float3 ComputeWaterSunSparkle(float3 worldPos, float3 N, float3 V, float3 L, float3 sunColor, float4 sparkleParams, float roughness)
{
	float intensity = max(sparkleParams.x, 0.0f);
	if (intensity <= 1.0e-4f)
		return 0.0f;

	float3 H = SafeNormalize(V + L);
	float ndl = saturate(dot(N, L));
	float ndv = saturate(dot(N, V));
	float ndh = saturate(dot(N, H));

	float scale = max(sparkleParams.y, 0.1f);
	float sharpness = max(sparkleParams.z, 4.0f);
	float timeValue = sparkleParams.w;
	float pixelFootprint = max(length(ddx(worldPos.xz)), length(ddy(worldPos.xz))) * scale * 0.045f;
	float mask = WaterSparkleMask(worldPos.xz, timeValue, scale, pixelFootprint);

	// 極端に鋭いpowハイライトは1画素未満になり、カメラ移動で点滅する。
	// Footprintと法線微分に応じてローブを広げ、遠距離では安定した反射へ移行する。
	float normalFootprint = max(length(ddx(N)), length(ddy(N)));
	float aaDenominator = 1.0f + pixelFootprint * 18.0f + normalFootprint * sharpness * 0.55f;
	float filteredSharpness = min(sharpness / aaDenominator, 72.0f);
	float specPower = max(filteredSharpness * lerp(1.0f, 0.42f, saturate(roughness * 8.0f)), 8.0f);
	float analyticWidth = max(fwidth(ndh) * (2.0f + sqrt(specPower) * 0.20f), 1.0f / (specPower + 1.0f));
	float sunLine = smoothstep(1.0f - analyticWidth * 2.0f, 1.0f, ndh);
	float grazingBoost = lerp(0.72f, 1.20f, pow(saturate(1.0f - ndv), 1.6f));
	float sparkle = mask * sunLine * ndl * grazingBoost * intensity;

	// HDRでBloomへ入る程度には強くするが、全面白飛びは避ける。
	sparkle = min(sparkle, 8.0f);
	float3 sun = max(sunColor, float3(0.85f, 0.86f, 0.88f));
	return sun * sparkle;
}

float DistributionGGX(float3 N, float3 H, float roughness)
{
	float a = max(roughness * roughness, 0.001f);
	float a2 = a * a;
	float NdotH = saturate(dot(N, H));
	float NdotH2 = NdotH * NdotH;

	float denom = NdotH2 * (a2 - 1.0f) + 1.0f;
	return a2 / max(PI * denom * denom, 1.0e-6f);
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
	float r = roughness + 1.0f;
	float k = (r * r) * 0.125f;
	return NdotV / max(NdotV * (1.0f - k) + k, 1.0e-5f);
}

float GeometrySmith(float3 N, float3 V, float3 L, float roughness)
{
	float NdotV = saturate(dot(N, V));
	float NdotL = saturate(dot(N, L));
	return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

float DielectricF0FromIOR(float ior)
{
	ior = clamp(ior, 1.0f, 3.0f);
	float f = (ior - 1.0f) / max(ior + 1.0f, 1.0e-4f);
	return saturate(f * f);
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
	float f = pow(saturate(1.0f - cosTheta), 5.0f);
	return F0 + (1.0f - F0) * f;
}

float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
	float3 maxF = max(float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness), F0);
	float f = pow(saturate(1.0f - cosTheta), 5.0f);
	return F0 + (maxF - F0) * f;
}

float3 SampleAnalyticEnvironment(float3 dir)
{
	dir = SafeNormalize(dir);
	float up = saturate(dir.y * 0.5f + 0.5f);

	float3 sky = lerp(gEnvironmentHorizonColor.rgb, gEnvironmentZenithColor.rgb, up * up);
	float groundT = saturate(-dir.y);
	float3 ground = lerp(gEnvironmentHorizonColor.rgb, gEnvironmentGroundColor.rgb, groundT);
	float3 env = (dir.y >= 0.0f) ? sky : ground;

	return max(env * gEnvironmentExposure, 0.0f);
}

float3 SampleWaterSkyCoherentEnvironment(float3 dir)
{
	float3 env = SampleAnalyticEnvironment(dir);

	float skyBlend = saturate(gTimeOfDayParams.x);
	if (skyBlend <= 0.0001f)
		return env;

	dir = SafeNormalize(dir);
	float upRaw = dir.y;
	float up = saturate(upRaw);
	float down = saturate(-upRaw);

	float sunset = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);

	float3 dayZenith = float3(0.006f, 0.155f, 0.760f);
	float3 dayUpper = float3(0.020f, 0.255f, 0.875f);
	float3 dayHorizon = float3(0.145f, 0.340f, 0.780f);
	float3 dayGround = float3(0.050f, 0.055f, 0.060f);

	float3 sunsetZenith = float3(0.22f, 0.18f, 0.46f);
	float3 sunsetUpper = float3(0.54f, 0.30f, 0.56f);
	float3 sunsetHorizon = float3(1.24f, 0.62f, 0.22f);
	float3 sunsetGround = float3(0.066f, 0.050f, 0.042f);

	float3 nightZenith = float3(0.012f, 0.022f, 0.055f);
	float3 nightUpper = float3(0.022f, 0.034f, 0.070f);
	float3 nightHorizon = float3(0.055f, 0.068f, 0.110f);
	float3 nightGround = float3(0.015f, 0.018f, 0.024f);

	float3 zenith = lerp(dayZenith, sunsetZenith, sunset);
	zenith = lerp(zenith, nightZenith, night);
	float3 upper = lerp(dayUpper, sunsetUpper, sunset);
	upper = lerp(upper, nightUpper, night);
	float3 horizonColor = lerp(dayHorizon, sunsetHorizon, sunset);
	horizonColor = lerp(horizonColor, nightHorizon, night);
	float3 ground = lerp(dayGround, sunsetGround, sunset);
	ground = lerp(ground, nightGround, night);

	float tUpper = saturate(pow(up, 0.38f));
	float tZenith = saturate(pow(up, 1.40f));
	float3 procSky = lerp(horizonColor, upper, tUpper);
	procSky = lerp(procSky, zenith, tZenith);
	float3 below = lerp(horizonColor, ground, saturate(down * 0.90f));
	procSky = (upRaw >= 0.0f) ? procSky : below;

	procSky *= gEnvironmentExposure;
	return lerp(env, procSky, skyBlend * 0.82f);
}

float3 BuildWaterHorizonTint(float3 baseColor, float tintStrength)
{
	float3 skyPalette = SampleWaterSkyCoherentEnvironment(float3(0.0f, 0.48f, 0.88f));
	float3 deepBlue = max(skyPalette * float3(0.22f, 0.42f, 0.88f), float3(0.018f, 0.105f, 0.220f));
	deepBlue = lerp(deepBlue, float3(0.026f, 0.130f, 0.260f), 0.35f);
	return lerp(baseColor, deepBlue, saturate(tintStrength));
}


float2 ApproximateBRDF(float NdotV, float roughness)
{
	const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
	const float4 c1 = float4( 1.0f,  0.0425f,  1.040f, -0.040f);
	float4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
	return float2(-1.04f, 1.04f) * a004 + r.zw;
}

float SpecularOcclusionFallback(float NdotV, float ao, float roughness)
{
	float exponent = exp2(-16.0f * roughness - 1.0f);
	return saturate(pow(saturate(NdotV + ao), exponent) - 1.0f + ao);
}

float3 RotateEnvironmentY(float3 dir)
{
	float s, c;
	sincos(gIblRotationY, s, c);
	return float3(c * dir.x + s * dir.z, dir.y, -s * dir.x + c * dir.z);
}

float3 ComputeIBL(float3 baseColor, float3 N, float3 V, float metallic, float roughness, float ao, float ior, float specularStrength, float clearcoat, float transmission)
{
	float NdotV = saturate(dot(N, V));
	float dielectricF0 = DielectricF0FromIOR(ior) * specularStrength;
	float3 F0 = lerp(float3(dielectricF0, dielectricF0, dielectricF0), baseColor, metallic);

	if (gUseIblMaps != 0)
	{
		float3 F = FresnelSchlickRoughness(NdotV, F0, roughness);
		float3 kS = F;
		float3 kD = (1.0f - kS) * (1.0f - metallic) * (1.0f - transmission);

		float3 mapN = RotateEnvironmentY(N);
		float3 irradiance = g_irradianceMap.Sample(g_sampClamp, mapN).rgb * gEnvironmentExposure;
		float3 diffuse = irradiance * baseColor * gIblDiffuseStrength;

		float3 R = RotateEnvironmentY(reflect(-V, N));
		float lod = saturate(roughness) * max(gPbrMaxReflectionLod, 1.0f);
		float3 prefilteredColor = g_prefilteredEnvMap.SampleLevel(g_sampClamp, R, lod).rgb * gEnvironmentExposure;
		float2 envBRDF = g_brdfLut.Sample(g_sampClamp, float2(NdotV, roughness)).rg;
		float3 specularTerm = max(F * envBRDF.x + envBRDF.y, float3(0.0f, 0.0f, 0.0f));

		float specOcc = SpecularOcclusionFallback(NdotV, ao, roughness);
		float3 specular = prefilteredColor * specularTerm * gIblSpecularStrength * specOcc;

		float cc = saturate(clearcoat);
		if (cc > 1.0e-4f)
		{
			float ccRoughness = max(roughness * 0.35f, 0.035f);
			float3 ccR = RotateEnvironmentY(reflect(-V, N));
			float ccLod = ccRoughness * max(gPbrMaxReflectionLod, 1.0f);
			float3 ccEnv = g_prefilteredEnvMap.SampleLevel(g_sampClamp, ccR, ccLod).rgb * gEnvironmentExposure;
			float3 ccF = FresnelSchlick(NdotV, float3(0.04f, 0.04f, 0.04f));
			specular += ccEnv * ccF * cc * gIblSpecularStrength;
		}

		float3 transmissionEnv = SampleAnalyticEnvironment(-V) * baseColor * transmission;
		float3 realIbl = kD * diffuse * ao + specular + transmissionEnv;

		float mapBlend = saturate(gIblPadding);
		if (mapBlend >= 0.999f)
		{
			return realIbl;
		}

		float fallbackRoughness = max(roughness, lerp(0.42f, 0.28f, metallic));
		float3 fallbackF = FresnelSchlickRoughness(NdotV, F0, fallbackRoughness);
		float3 fallbackKS = fallbackF;
		float3 fallbackKD = (1.0f - fallbackKS) * (1.0f - metallic) * (1.0f - transmission);
		float3 fallbackDiffuseEnv = SampleAnalyticEnvironment(N);
		float3 fallbackIrradiance = fallbackDiffuseEnv * gIblDiffuseStrength * 1.65f;
		float3 fallbackDiffuse = fallbackIrradiance * baseColor * 1.18f;
		float3 fallbackR = reflect(-V, N);
		float3 fallbackReflectionEnv = SampleAnalyticEnvironment(fallbackR);
		float fallbackRoughBlend = saturate(fallbackRoughness * fallbackRoughness);
		float3 fallbackPrefiltered = lerp(fallbackReflectionEnv, fallbackDiffuseEnv, fallbackRoughBlend);
		float2 fallbackEnvBRDF = ApproximateBRDF(NdotV, fallbackRoughness);
		float3 fallbackSpecularTerm = max(fallbackF * fallbackEnvBRDF.x + fallbackEnvBRDF.y, float3(0.0f, 0.0f, 0.0f));
		float fallbackSpecOcc = SpecularOcclusionFallback(NdotV, ao, fallbackRoughness);
		float3 fallbackSpecular = fallbackPrefiltered * fallbackSpecularTerm * gIblSpecularStrength * fallbackSpecOcc;
		float3 fallbackIbl = fallbackKD * fallbackDiffuse * ao + fallbackSpecular + transmissionEnv;
		return lerp(fallbackIbl, realIbl, mapBlend);
	}

	float iblRoughness = max(roughness, lerp(0.42f, 0.28f, metallic));

	float3 F = FresnelSchlickRoughness(NdotV, F0, iblRoughness);
	float3 kS = F;
	float3 kD = (1.0f - kS) * (1.0f - metallic) * (1.0f - transmission);

	float3 diffuseEnv = SampleAnalyticEnvironment(N);
	float3 irradiance = diffuseEnv * gIblDiffuseStrength * 1.65f;
	float3 diffuse = irradiance * baseColor * 1.18f;

	float3 R = reflect(-V, N);
	float3 reflectionEnv = SampleAnalyticEnvironment(R);

	float roughBlend = saturate(iblRoughness * iblRoughness);
	float3 prefilteredColor = lerp(reflectionEnv, diffuseEnv, roughBlend);

	float2 envBRDF = ApproximateBRDF(NdotV, iblRoughness);
	float3 specularTerm = max(F * envBRDF.x + envBRDF.y, float3(0.0f, 0.0f, 0.0f));

	float specOcc = SpecularOcclusionFallback(NdotV, ao, iblRoughness);
	float grazing = pow(saturate(1.0f - NdotV), 4.0f);
	float grazingDamp = lerp(1.0f, 0.58f, grazing * (1.0f - metallic));

	float3 specular = prefilteredColor * specularTerm * gIblSpecularStrength * specOcc * grazingDamp;
	float cc = saturate(clearcoat);
	if (cc > 1.0e-4f)
	{
		float ccRoughness = max(roughness * 0.35f, 0.035f);
		float3 ccEnv = SampleAnalyticEnvironment(reflect(-V, N));
		float3 ccF = FresnelSchlick(NdotV, float3(0.04f, 0.04f, 0.04f));
		specular += ccEnv * ccF * cc * gIblSpecularStrength;
	}
	float3 transmissionEnv = SampleAnalyticEnvironment(-V) * baseColor * transmission;

	return kD * diffuse * ao + specular + transmissionEnv;
}

float3 ApplyLightingPBR(float3 baseColor, float3 worldPos, float3 N, float metallic, float roughness, float ior, float specularStrength, float clearcoat, float transmission, out float localPointShadowVisibility)
{
	localPointShadowVisibility = 1.0f;
	float3 V = SafeNormalize(CamPos - worldPos);
	float dielectricF0 = DielectricF0FromIOR(ior) * specularStrength;
	float3 F0 = lerp(float3(dielectricF0, dielectricF0, dielectricF0), baseColor, metallic);

	float3 outCol = 0.0f;

	[loop]
	for (int i = 0; i < gLightCount; ++i)
	{
		PointLight Ls = gLights[i];
		float3 L;
		float att = 1.0f;

		if (Ls.range < 0.0f)
		{
			L = -SafeNormalize(Ls.position);
		}
		else
		{
			float3 toL = (Ls.position - worldPos);
			float d = length(toL);
			if (d > Ls.range)
				continue;
			L = toL / max(d, 1.0e-4f);
			float x = saturate(1.0f - d / max(Ls.range, 1.0e-4f));
			att = x * x * ComputeSpotAttenuation(Ls, worldPos);
			if (att <= 1.0e-5f) continue;
		}

		float3 H = SafeNormalize(V + L);
		float NdotL = saturate(dot(N, L));
		float NdotV = saturate(dot(N, V));
		float HdotV = saturate(dot(H, V));

		// Point/Spotはキューブ影、追加平行光は専用スライスの平行投影影を引く。
		// gLights[0] は主平行光で、その影はカスケード側で別に計算するためここでは 1.0。
		float pointShadowVisibility = (Ls.range >= 0.0f)
			? ComputePointShadowVisibility(worldPos, N, Ls)
			: ((i > 0) ? ComputeExtraDirectionalShadowVisibility(worldPos, N, Ls) : 1.0f);
		if (Ls.shadowStrength > 1.0e-4f && (Ls.range >= 0.0f || i > 0))
		{
			// 局所ライトの影も太陽の影と同じ可読化 / アウトラインへ通すための取り出し。
			float reach = (Ls.range >= 0.0f) ? ComputeLightReach(Ls, att) : ComputeLightReach(Ls, 1.0f);
			float shadowInfluence = saturate(reach * Ls.shadowStrength * 1.35f);
			localPointShadowVisibility = min(localPointShadowVisibility, lerp(1.0f, pointShadowVisibility, shadowInfluence));
		}
		float3 radiance = Ls.color * (Ls.intensity * att * pointShadowVisibility);

		float NDF = DistributionGGX(N, H, roughness);
		float G = GeometrySmith(N, V, L, roughness);
		float3 F = FresnelSchlick(HdotV, F0);

		float3 numerator = NDF * G * F;
		float denom = max(4.0f * NdotV * NdotL, 1.0e-5f);
		float3 specular = numerator / denom;
		float cc = saturate(clearcoat);
		if (cc > 1.0e-4f)
		{
			float ccRoughness = max(roughness * 0.35f, 0.035f);
			float ccNDF = DistributionGGX(N, H, ccRoughness);
			float ccG = GeometrySmith(N, V, L, ccRoughness);
			float3 ccF = FresnelSchlick(HdotV, float3(0.04f, 0.04f, 0.04f));
			specular += (ccNDF * ccG * ccF) / denom * cc;
		}

		float3 kS = F;
		float3 kD = (1.0f - kS) * (1.0f - metallic) * (1.0f - transmission);
		float directDiffuseBoost = lerp(1.95f, 1.0f, metallic);
		float3 diffuse = kD * baseColor * directDiffuseBoost / PI;

		outCol += (diffuse + specular) * radiance * NdotL;
	}

	return outCol;
}

float TerrainDirectInvTileSize(uint layerIndex, float4 tile0To3, float2 tile4To5, float4 packed6ToOffset)
{
	if (layerIndex == 0u) return tile0To3.x;
	if (layerIndex == 1u) return tile0To3.y;
	if (layerIndex == 2u) return tile0To3.z;
	if (layerIndex == 3u) return tile0To3.w;
	if (layerIndex == 4u) return tile4To5.x;
	if (layerIndex == 5u) return tile4To5.y;
	if (layerIndex == 6u) return packed6ToOffset.x;
	return packed6ToOffset.y;
}

float TerrainDirectWeight(uint layerIndex, float4 weights0, float4 weights1)
{
	if (layerIndex == 0u) return weights0.x;
	if (layerIndex == 1u) return weights0.y;
	if (layerIndex == 2u) return weights0.z;
	if (layerIndex == 3u) return weights0.w;
	if (layerIndex == 4u) return weights1.x;
	if (layerIndex == 5u) return weights1.y;
	if (layerIndex == 6u) return weights1.z;
	return weights1.w;
}

float2 TerrainDirectAtlasGrid(float2 atlasDimensions)
{
	const float aspect = atlasDimensions.x / max(atlasDimensions.y, 1.0f);
	return aspect < 1.35f ? float2(1.0f, 1.0f) : float2(4.0f, 2.0f);
}

float2 TerrainDirectAtlasUv(uint layerIndex, float2 tiledUv, float2 atlasDimensions)
{
	const float2 atlasGrid = TerrainDirectAtlasGrid(atlasDimensions);
	const float paddingPixels = 32.0f;
	const float2 cellPixels = atlasDimensions / atlasGrid;
	const float2 contentPixels = max(cellPixels - paddingPixels * 2.0f, float2(1.0f, 1.0f));
	const bool singleLayerAtlas = atlasGrid.x < 1.5f;
	const float2 cellIndex = singleLayerAtlas
		? float2(0.0f, 0.0f)
		: float2((float)(layerIndex & 3u), (float)(layerIndex >> 2u));
	// Atlasの外側へWrapさせず、各セル内のPaddingへ収める。
	// fracは元Textureの繰り返し位相だけに使い、Atlasの別レイヤーへ滲むのを防ぐ。
	const float2 repeated = frac(tiledUv);
	const float2 contentSpan = max(contentPixels - 1.0f, float2(0.0f, 0.0f));
	return (cellIndex * cellPixels + paddingPixels + 0.5f + repeated * contentSpan) /
		max(atlasDimensions, float2(1.0f, 1.0f));
}

float2 TerrainDirectAtlasGradient(float2 tiledGradient, float2 atlasDimensions)
{
	const float2 atlasGrid = TerrainDirectAtlasGrid(atlasDimensions);
	const float paddingPixels = 32.0f;
	const float2 cellPixels = atlasDimensions / atlasGrid;
	const float2 contentPixels = max(cellPixels - paddingPixels * 2.0f, float2(1.0f, 1.0f));
	const float2 contentSpan = max(contentPixels - 1.0f, float2(0.0f, 0.0f));
	// 近距離の解像感を残しながら、斜面と遠景のちらつきだけを抑える。
	const float terrainMipStabilityScale = 1.10f;
	return tiledGradient * contentSpan / max(atlasDimensions, float2(1.0f, 1.0f)) *
		terrainMipStabilityScale;
}

// LIT_EARLY_DEPTH: clip を使わない不透明物（草など）専用。深度テストをピクセルシェーダーの前に行い、
// 隠れた画素を塗らない（この PS は alpha clip を含むので、付けないと GPU は深度テストを後回しにする）。
#if defined(LIT_EARLY_DEPTH)
[earlydepthstencil]
#endif
LitOutput main(LitVaryings varyings)
{
	const LitSurfaceInput input = ExpandLitVaryings(varyings);

	float3 N = normalize(input.normal);
	float tangentSign = (input.tangent.w < 0.0f) ? -1.0f : 1.0f;
	float3 Traw = input.tangent.xyz - N * dot(input.tangent.xyz, N);
	float3 T;
	if (dot(Traw, Traw) < 1.0e-6f)
	{
		T = normalize(abs(N.y) < 0.999f ? cross(float3(0.0f, 1.0f, 0.0f), N) : cross(float3(1.0f, 0.0f, 0.0f), N));
	}
	else
	{
		T = normalize(Traw);
	}
	float3 B = normalize(cross(N, T)) * tangentSign;

	const bool terrainDirect =
		input.detailUvMode > 6.5f && input.detailUvMode < 7.5f &&
		input.useMetallicRoughnessMap > 0.5f &&
		input.useOcclusionMap > 0.5f;
	const bool sharedSheetMode = IsSharedSheetMode(input.detailUvMode);
	if (sharedSheetMode)
	{
		BuildSharedSheetTangentBasis(input.detailUvMode, N, T, B);
	}

	float2 baseUv = input.uv;
	const float2 terrainLocalGradientX = ddx(input.localPos.xz);
	const float2 terrainLocalGradientY = ddy(input.localPos.xz);
	float4 terrainWeights0 = float4(1.0f, 0.0f, 0.0f, 0.0f);
	float4 terrainWeights1 = 0.0f;
	if (terrainDirect)
	{
		const float2 controlUv = saturate(baseUv);
		terrainWeights0 = g_metallicRoughnessTex.Sample(g_sampClamp, controlUv);
		terrainWeights1 = g_occlusionTex.Sample(g_sampClamp, controlUv);
		const float blendExponent = 1.0f / max(input.pbrExtra0.w, 0.05f);
		terrainWeights0 = pow(max(terrainWeights0, 0.0f), blendExponent);
		terrainWeights1 = pow(max(terrainWeights1, 0.0f), blendExponent);
		const float weightTotal = dot(terrainWeights0, float4(1.0f, 1.0f, 1.0f, 1.0f)) +
			dot(terrainWeights1, float4(1.0f, 1.0f, 1.0f, 1.0f));
		if (weightTotal > 1.0e-5f)
		{
			terrainWeights0 /= weightTotal;
			terrainWeights1 /= weightTotal;
		}
		else
		{
			terrainWeights0 = float4(1.0f, 0.0f, 0.0f, 0.0f);
			terrainWeights1 = 0.0f;
		}
	}
	bool detailClampToEdge = (input.detailUvClampToEdge > 0.5f);
	float2 detailBaseUv = ApplyDetailUvTransform(baseUv, input.worldPos, input.localPos, input.detailUvMode, input.detailUvTransform, input.detailUvAnimation);
	float2 detailUv = ResolveDetailUv(detailBaseUv, detailClampToEdge);
	float3 Vw = normalize(CamPos - input.worldPos);
	float3 viewDirTS = normalize(float3(dot(Vw, T), dot(Vw, B), dot(Vw, N)));

	// 微分を使う命令なので、条件分岐の外で求める。
	s_heightMapLod = g_heightMap.CalculateLevelOfDetail(g_samp, detailBaseUv);
	bool pomApplied = false;
	if (!terrainDirect && input.useHeightMap > 0.5f)
	{
		// 視差は近くでしか見分けられないので、離れるほど浅くして途中でやめる（凹凸は法線マップが受け持つ）。
		float4 pomParam = input.pomParam0;
		pomParam.x *= saturate((PARALLAX_FADE_END - length(CamPos - input.worldPos)) / (PARALLAX_FADE_END - PARALLAX_FADE_START));
		float2 pomUv = ParallaxOcclusionMap(detailBaseUv, viewDirTS, pomParam, detailClampToEdge);
		pomApplied = any(abs(pomUv - ResolveDetailUv(detailBaseUv, detailClampToEdge)) > 1.0e-6f);
		detailUv = pomUv;
	}

	bool normalApplied = false;
	if (input.useNormalMap > 0.5f)
	{
		float3 normalTS = float3(0.0f, 0.0f, 1.0f);
		if (terrainDirect)
		{
			uint normalAtlasWidth = 1u;
			uint normalAtlasHeight = 1u;
			g_normalMap.GetDimensions(normalAtlasWidth, normalAtlasHeight);
			const float2 atlasDimensions = float2((float)normalAtlasWidth, (float)normalAtlasHeight);
			const float2 terrainOffset = input.pomParam0.zw;
			normalTS = 0.0f;
			[unroll]
			for (uint layerIndex = 0u; layerIndex < 8u; ++layerIndex)
			{
				const float weight = TerrainDirectWeight(layerIndex, terrainWeights0, terrainWeights1);
				if (weight <= 1.0e-5f) continue;
				const float invTileSize = max(TerrainDirectInvTileSize(
					layerIndex,
					input.detailUvTransform,
					input.detailUvAnimation.xy,
					input.pomParam0), 1.0e-6f);
				const float2 layerUv = (input.localPos.xz + terrainOffset) * invTileSize;
				const float2 atlasUv = TerrainDirectAtlasUv(layerIndex, layerUv, atlasDimensions);
				const float2 atlasGradientX = TerrainDirectAtlasGradient(
					terrainLocalGradientX * invTileSize, atlasDimensions);
				const float2 atlasGradientY = TerrainDirectAtlasGradient(
					terrainLocalGradientY * invTileSize, atlasDimensions);
				float3 layerNormal = g_normalMap.SampleGrad(
					g_sampClamp, atlasUv, atlasGradientX, atlasGradientY).xyz * 2.0f - 1.0f;
				// Mipで平均されたNormalの長さを残し、遠距離の微細凹凸を自然に弱める。
				layerNormal.z = max(layerNormal.z, 0.0f);
				normalTS += layerNormal * weight;
			}
			normalTS.z = max(normalTS.z, 1.0e-4f);
		}
		else
		{
			const float3 normalSample =
				g_normalMap.Sample(g_samp, ResolveDetailUv(detailUv, detailClampToEdge)).xyz;
			normalTS = normalSample * 2.0f - 1.0f;
			// glTF の法線マップは緑が画像の上向き。ここの従法線 B は V が増える向き（画像の下向き）なので反転する。
			// 反転しないと、縦方向の凹凸だけ逆に照らされる。
			normalTS.y = -normalTS.y;
		}
		normalTS.xy *= max(input.normalMapStrength, 0.0f);
		normalTS.z = sqrt(saturate(1.0f - dot(normalTS.xy, normalTS.xy)));
		normalTS = normalize(normalTS);
		N = normalize(normalTS.x * T + normalTS.y * B + normalTS.z * N);
		normalApplied = true;
	}

	if (!terrainDirect && input.useHeightMap > 0.5f && !normalApplied)
	{
		uint heightW = 1;
		uint heightH = 1;
		g_heightMap.GetDimensions(heightW, heightH);
		float2 texel = 1.0f / max(float2((float)heightW, (float)heightH), float2(1.0f, 1.0f));

		float hL = g_heightMap.SampleLevel(g_samp, ResolveDetailUv(detailUv - float2(texel.x, 0.0f), detailClampToEdge), 0.0f).r;
		float hR = g_heightMap.SampleLevel(g_samp, ResolveDetailUv(detailUv + float2(texel.x, 0.0f), detailClampToEdge), 0.0f).r;
		float hD = g_heightMap.SampleLevel(g_samp, ResolveDetailUv(detailUv - float2(0.0f, texel.y), detailClampToEdge), 0.0f).r;
		float hU = g_heightMap.SampleLevel(g_samp, ResolveDetailUv(detailUv + float2(0.0f, texel.y), detailClampToEdge), 0.0f).r;

		float bumpStrength = saturate(input.pomParam0.x * 60.0f);
		float3 heightNormalTS = normalize(float3((hL - hR) * bumpStrength, (hD - hU) * bumpStrength, 1.0f));
		N = normalize(heightNormalTS.x * T + heightNormalTS.y * B + heightNormalTS.z * N);
	}

	// Shared SheetではBase/PBR/Normal/Height/POMが同じUVを使う。
	// POM適用後のUVをBase側にも渡すことで、色と凹凸の位置がずれない。
	float2 surfaceUv = sharedSheetMode
		? ResolveDetailUv(detailUv, detailClampToEdge)
		: baseUv;
	// モデルのUVをそのまま使う時も、視差でずれた分だけ色・粗さを一緒にずらす。
	if (pomApplied && !sharedSheetMode && input.detailUvMode < 0.5f)
	{
		float2 detailScale = input.detailUvTransform.xy;
		if (abs(detailScale.x) < 1.0e-5f) detailScale.x = 1.0f;
		if (abs(detailScale.y) < 1.0e-5f) detailScale.y = 1.0f;
		surfaceUv += (detailUv - ResolveDetailUv(detailBaseUv, detailClampToEdge)) / detailScale;
	}

	float waterNormalMask = saturate(input.pbrExtra1.w);
	if (waterNormalMask > 0.50f && input.waterSparkle.x > 1.0e-4f)
	{
		N = ApplyWaterSparkleMicroNormal(N, input.worldPos, input.waterSparkle);
	}

	float4 base = input.col;
	if (input.useTex > 0.5f)
	{
		float4 texCol = float4(1.0f, 1.0f, 1.0f, 1.0f);
		if (terrainDirect)
		{
			uint baseAtlasWidth = 1u;
			uint baseAtlasHeight = 1u;
			g_baseTex.GetDimensions(baseAtlasWidth, baseAtlasHeight);
			const float2 atlasDimensions = float2((float)baseAtlasWidth, (float)baseAtlasHeight);
			const float2 terrainOffset = input.pomParam0.zw;
			texCol = 0.0f;
			[unroll]
			for (uint layerIndex = 0u; layerIndex < 8u; ++layerIndex)
			{
				const float weight = TerrainDirectWeight(layerIndex, terrainWeights0, terrainWeights1);
				if (weight <= 1.0e-5f) continue;
				const float invTileSize = max(TerrainDirectInvTileSize(
					layerIndex,
					input.detailUvTransform,
					input.detailUvAnimation.xy,
					input.pomParam0), 1.0e-6f);
				const float2 layerUv = (input.localPos.xz + terrainOffset) * invTileSize;
				const float2 atlasUv = TerrainDirectAtlasUv(layerIndex, layerUv, atlasDimensions);
				const float2 atlasGradientX = TerrainDirectAtlasGradient(
					terrainLocalGradientX * invTileSize, atlasDimensions);
				const float2 atlasGradientY = TerrainDirectAtlasGradient(
					terrainLocalGradientY * invTileSize, atlasDimensions);
				texCol += g_baseTex.SampleGrad(
					g_sampClamp, atlasUv, atlasGradientX, atlasGradientY) * weight;
			}
			texCol.a = 1.0f;
		}
		else
		{
			texCol = g_baseTex.Sample(g_samp, surfaceUv);
		}
		base *= texCol;

		if (!terrainDirect && input.useTex < 1.5f)
		{
			// Alpha-cutoutの細い葉や柵が遠距離で1画素ごと消滅しないよう、
			// alpha勾配に応じて閾値を少しだけ緩める。TAAジッターと組み合わせて輪郭を安定化する。
			const float alphaFootprint = max(fwidth(base.a), 1.0f / 255.0f);
			const float stableAlphaThreshold = 0.5f - min(alphaFootprint * 0.35f, 0.12f);
			clip(base.a - stableAlphaThreshold);
		}
	}

	// ディゾルブ。軸フェードと同じく clip で抜くので、遅延のG-Buffer出力でもそのまま効く。
	// 縁の手前は焦がしてから、縁そのものは下で発光として足す。
	const float2 dissolve = ApplyDissolve(input.dissolveCoord, input.dissolveParam, input.pos.xy);
	base.rgb *= 1.0f - dissolve.y;

	// 軸フェード。カットアウトの後に掛けるので、切り抜き形状は保ったまま薄くなる。
	// 遅延のG-Buffer出力も同じコードを通るので、clip で間引けば両方で効く。
	ApplyAxisFade(input.axisFadeParam, base.a, input.pos.xy);

	float metallic = saturate(input.metallic);
	float roughness = saturate(input.roughness);

	if (!terrainDirect && input.useMetallicRoughnessMap > 0.5f)
	{
		float4 mr = g_metallicRoughnessTex.Sample(g_samp, surfaceUv);
		roughness = saturate(roughness * mr.g);
		metallic = saturate(metallic * mr.b);
	}
	roughness = clamp(roughness, 0.045f, 1.0f);

	float ior = clamp(input.pbrExtra0.x, 1.0f, 3.0f);
	float specularStrength = saturate(input.pbrExtra0.y);
	float aoStrength = saturate(input.pbrExtra0.z);
	float clearcoat = terrainDirect ? 0.0f : saturate(input.pbrExtra0.w);
	float transmission = saturate(input.pbrExtra1.x);
	float waterOpacity = saturate(input.pbrExtra1.y);
	float waterTintStrength = saturate(input.pbrExtra1.z);
	float waterMaterialMask = saturate(input.pbrExtra1.w);
	float waterVisualMask = (waterMaterialMask > 0.50f) ? 1.0f : 0.0f;
	float contactShadowSuppressMask = (waterMaterialMask > 0.50f) ? 1.0f : 0.0f;

	if (waterVisualMask > 0.5f && input.waterSparkle.x > 1.0e-4f)
	{
		// 以前はminでroughnessを0.005付近まで強制し、遠景水面を鏡面ノイズ化していた。
		// 指定値を最低roughnessとして扱い、1画素未満の反射ローブを作らない。
		roughness = max(roughness, clamp(input.waterReflectionRoughness, 0.045f, 0.25f));
	}

	// Toksvig/LEANに近い画面空間Specular AA。Normal Mapや細かな三角形が縮小された時、
	// 法線分散をroughnessへ移して、斜面・小物・遠景のハイライト点滅を抑える。
	const float3 normalDx = ddx(N);
	const float3 normalDy = ddy(N);
	const float normalVariance = min(
		max(dot(normalDx, normalDx), dot(normalDy, normalDy)) * 0.45f, 0.42f);
	roughness = sqrt(saturate(roughness * roughness + normalVariance));
	roughness = clamp(roughness, waterVisualMask > 0.5f ? 0.055f : 0.045f, 1.0f);

	if (waterVisualMask > 0.5f)
	{
		// 水面補正は色味と透過感だけを足す。
		// metallic / roughness / specular / clearcoat はモデルやエディタの値をそのまま使う。
		transmission = max(transmission, saturate(1.0f - waterOpacity) * 0.60f);
		float effectiveWaterTintStrength = max(waterTintStrength, waterVisualMask * 0.52f);
		float3 waterTint = BuildWaterHorizonTint(base.rgb, effectiveWaterTintStrength);
		base.rgb = lerp(base.rgb, waterTint, saturate(waterMaterialMask) * 0.54f);
	}

	float ao = 1.0f;
	if (!terrainDirect && input.useOcclusionMap > 0.5f)
	{
		ao = saturate(g_occlusionTex.Sample(g_samp, surfaceUv).r);
	}
	ao = lerp(1.0f, ao, aoStrength);

	float3 emissive = input.emissive;
	if (input.useEmissiveMap > 0.5f)
	{
		float3 emissiveTex = g_emissiveTex.Sample(g_samp, surfaceUv).rgb;
		float factorSum = input.emissive.r + input.emissive.g + input.emissive.b;
		float3 emissiveFactor = (factorSum > 1.0e-5f) ? input.emissive : float3(1.0f, 1.0f, 1.0f);
		emissive = emissiveTex * emissiveFactor;
	}
	// ディゾルブの縁。gEmissiveStrength を掛ける前に足し、他の発光と同じ明るさの基準にそろえる。
	emissive += input.dissolveColor.rgb * dissolve.x;

#if defined(LIT_DEFERRED_GBUFFER_ONLY)
	LitOutput deferredOut;
	float3 deferredNormalVS = normalize(mul(N, (float3x3)mView));
	float deferredNormalValid = (base.a > 0.001f) ? 1.0f : 0.0f;
	// Material.a=0.50～0.90 は「Contact Shadowを受けない波/水面系レシーバー」の目印。
	// DXR/SSR では有効ピクセルとして扱えるよう、反射側は 0.5 未満だけ無効扱いにする。
	// DeferredLighting側でのみ使い、色やPBR値は変更しない。範囲内にキラキラ強度も軽く詰める。
	float sparkleCode = saturate(input.waterSparkle.x * 0.125f);
	float deferredWaterMarker = lerp(0.86f, 0.56f, sparkleCode);
	float deferredMaterialValid = (contactShadowSuppressMask > 0.5f) ? deferredWaterMarker : deferredNormalValid;
	deferredOut.NormalRoughness = float4(deferredNormalVS * 0.5f + 0.5f, roughness);
	deferredOut.Material = float4(metallic, roughness, ao, deferredMaterialValid);
	// Emissive.a is unused by deferred lighting, so preserve per-object receive-shadow strength here.
	deferredOut.Emissive = float4(emissive * gEmissiveStrength, saturate(input.shadowReceiveStrength));
	deferredOut.Albedo = float4(base.rgb, base.a);
	deferredOut.PbrExtra = float4(ior, specularStrength, clearcoat, transmission);
	return deferredOut;
#else

	float3 V = SafeNormalize(CamPos - input.worldPos);
	// Water is a gameplay shadow receiver even when the source model has weak/no receive-shadow metadata.
	float effectiveShadowReceiveStrength = (waterVisualMask > 0.5f)
		? max(input.shadowReceiveStrength, 1.0f)
		: input.shadowReceiveStrength;
	float shadow = ComputeShadow(input.worldPos, N, effectiveShadowReceiveStrength, input.shadowSoftness);

	float3 ibl = ComputeIBL(base.rgb, N, V, metallic, roughness, ao, ior, specularStrength, clearcoat, transmission);
	float3 ambientFloor = gAmbientColor * base.rgb * ao * 0.16f;
	float localPointShadowVisibility = 1.0f;
	float3 direct = ApplyLightingPBR(base.rgb, input.worldPos, N, metallic, roughness, ior, specularStrength, clearcoat, transmission, localPointShadowVisibility);

	float indirectVisibility = ComputeEnvironmentIndirectShadowVisibility(shadow);
	float3 lit = (ibl + ambientFloor) * indirectVisibility + direct * shadow;

	if (waterVisualMask > 0.5f)
	{
		// 実アルファブレンドを使わない場合でも、水面がベタ塗りに見えないよう
		// 環境色を透過光として混ぜ、疑似的な透明感を作る。
		float transparency = saturate(1.0f - waterOpacity);
		float effectiveWaterTintStrength = max(waterTintStrength, waterVisualMask * 0.52f);
		float3 waterTint = BuildWaterHorizonTint(base.rgb, effectiveWaterTintStrength);
		float3 waterEnv = SampleWaterSkyCoherentEnvironment(-V);
		float waterShadowVisibility = lerp(0.38f, 1.0f, shadow);
		float3 transmitted = waterEnv * waterTint * (0.18f + transmission * 0.46f) * waterShadowVisibility;
		lit = lerp(lit, lit * lerp(0.52f, 0.86f, shadow) + transmitted, transparency * 0.70f);
		lit = LimitWaterWhiteEnergy(lit, waterTint, 0.36f);

		float3 sunL = MainLightToSurface();
		float3 sunCol = max(gSkySunColor.rgb, float3(0.85f, 0.86f, 0.88f));
		lit += ComputeWaterSunSparkle(input.worldPos, N, V, sunL, sunCol, input.waterSparkle, roughness) * waterVisualMask * lerp(0.12f, 1.0f, shadow);

		// Reflections/transmission can otherwise refill the CSM shadow on saturated water.
		// Normalize by the configured shadow strength so the water keeps a clearly visible cast shadow.
		float waterShadowOcclusion = saturate((1.0f - shadow) / max(gShadowStrength, 0.05f));
		float waterShadowMultiplier = lerp(1.0f, 0.34f, waterShadowOcclusion);
		lit *= waterShadowMultiplier;
	}

	float3 mainLightDir = (gLightCount > 0 && gLights[0].range < 0.0f)
		? -SafeNormalize3(gLights[0].position)
		: SafeNormalize3(float3(0.4f, 0.8f, -0.4f));
	float mainNdl = saturate(dot(N, mainLightDir));
	// 太陽の影だけでなく cmp_Light が落とす影も同じ可読化 / アウトラインへ通す。
	float readabilityShadow = min(shadow, localPointShadowVisibility);
	lit = ApplyEnvironmentShadowReadability(
		lit, base.rgb, readabilityShadow, mainNdl, input.worldPos, fwidth(readabilityShadow));

	lit += emissive * gEmissiveStrength;
	lit = ApplyGameLightReadability(lit, input.worldPos, N);
	lit = ApplyLocalEnvironmentZones(lit, input.worldPos);

	LitOutput output;
#if !defined(LIT_DEFERRED_GBUFFER_ONLY)
	output.Color = float4(lit, base.a);
#if !defined(LIT_GBUFFER_OUTPUT)
	if (IsGlassBlendParam(input.axisFadeParam))
	{
		// ガラス。ディザで間引かず、実アルファブレンド（SrcAlpha / InvSrcAlpha）で重ねる。
		//
		// 本物のガラスは正面ほど素通しで、斜めから見るほど映り込みが強くなる（Fresnel）。
		// 表面の陰影はベースカラーのアルファぶんだけ乗せ、映り込みはアルファに関係なく足したいので、
		// 「乗算済み」で組み立ててから、出力アルファで割り戻してブレンド式に合わせる。
		//   最終色 = lit * a + reflection + 背景 * (1 - aOut)
		const float glassAlpha = saturate(base.a);
		// 裏面を描く時は法線が向こうを向いているので、視線側へ反転してから Fresnel を取る。
		const float3 glassN = (dot(N, V) < 0.0f) ? -N : N;
		const float glassNdotV = saturate(dot(glassN, V));
		const float f0 = pow(saturate((ior - 1.0f) / (ior + 1.0f)), 2.0f);
		const float fresnel = f0 + (1.0f - f0) * pow(1.0f - glassNdotV, 5.0f);
		const float3 reflectDir = reflect(-V, glassN);
		const float3 reflection = SampleAnalyticEnvironment(reflectDir) * fresnel
			* lerp(1.0f, 0.35f, roughness) * max(specularStrength, 0.25f);

		// 縁ほど少しだけ濃くして、輪郭がわかるようにする（完全に消えないガラス）。
		const float aOut = clamp(glassAlpha + (1.0f - glassAlpha) * fresnel * 0.55f, 0.02f, 1.0f);
		const float3 premul = lit * glassAlpha + reflection;
		output.Color = float4(premul / aOut, aOut);
	}
#endif
#endif
#if defined(LIT_GBUFFER_OUTPUT)
	float3 normalVS = normalize(mul(N, (float3x3)mView));
	float normalValid = (base.a > 0.001f) ? 1.0f : 0.0f;
	float outputMaterialValid = (contactShadowSuppressMask > 0.5f) ? 0.75f : normalValid;
	output.NormalRoughness = float4(normalVS * 0.5f + 0.5f, roughness);
	output.Material = float4(metallic, roughness, ao, outputMaterialValid);
	output.Emissive = float4(emissive * gEmissiveStrength, 1.0f);
	output.Albedo = float4(base.rgb, base.a);
	output.PbrExtra = float4(ior, specularStrength, clearcoat, transmission);
#endif
	return output;
#endif
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
