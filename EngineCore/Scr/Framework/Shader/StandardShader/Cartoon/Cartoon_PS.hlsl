#include "../../inc_ShaderHeader.hlsli"

Texture2D g_baseTex : register(t0);
Texture2DArray g_shadowMap : register(t1);
TextureCubeArray<float> g_pointShadowMap : register(t11);

SamplerState g_samp : register(s0);
SamplerComparisonState g_sampShadow : register(s1);
SamplerState g_sampShadowDepth : register(s2);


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

struct PSInput
{
	float4 pos : SV_POSITION;
	float3 worldPos : POSITION;
	float3 normal : NORMAL;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;

	float3 emissive : TEXCOORD2;
	float metallic : TEXCOORD3;
	float roughness : TEXCOORD4;

	float shadowReceiveStrength : TEXCOORD5;
	float shadowSoftness : TEXCOORD6;
	float4 axisFadeParam : TEXCOORD7;
	float4 dissolveCoord : TEXCOORD8;
	nointerpolation float4 dissolveParam : TEXCOORD9;
	nointerpolation float4 dissolveColor : TEXCOORD10;
};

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

struct MainLightData
{
	float3 L;
	float3 color;
	float intensity;
	bool valid;
};

float3 LimitSceneLightColor(float3 c)
{
	float lum = dot(c, float3(0.299f, 0.587f, 0.114f));
	return lerp(float3(lum, lum, lum), c, 0.18f);
}

MainLightData GetMainLight(float3 worldPos)
{
	MainLightData o;
	o.L = float3(0.0f, 1.0f, 0.0f);
	o.color = float3(1.0f, 1.0f, 1.0f);
	o.intensity = 1.0f;
	o.valid = false;

	// 平行光（range < 0）を探す。
	// 注意: このループで PointLight を丸ごとローカルへコピー（PointLight l = gLights[i];）すると、
	// DXC 1.9 の -Od（Debug ビルド）で "llvm::cast<X>() argument of incompatible type!" の内部エラーになり、
	// Cartoon の Mesh Shader PSO が作れなかった。必要なフィールドだけを直接読む。
	[loop]
	for (int i = 0; i < gLightCount; ++i)
	{
		if (gLights[i].range < 0.0f)
		{
			o.L = -normalize(gLights[i].position);
			o.color = LimitSceneLightColor(gLights[i].color);
			o.intensity = max(gLights[i].intensity, 0.0f);
			o.valid = true;
			return o;
		}
	}

	if (gLightCount > 0)
	{
		PointLight l = gLights[0];
		float3 toL = l.position - worldPos;
		float d = length(toL);
		if (d > 1e-4f)
		{
			float x = (l.range > 0.0f) ? saturate(1.0f - d / max(l.range, 1e-4f)) : 1.0f;
			o.L = toL / d;
			o.color = LimitSceneLightColor(l.color);
			o.intensity = max(l.intensity * x * x, 0.0f);
			o.valid = true;
		}
	}

	return o;
}

float3 ComputeShadowTint(float3 baseColor)
{
	float luma = dot(baseColor, float3(0.299f, 0.587f, 0.114f));
	float3 coolTint = lerp(float3(0.38f, 0.44f, 0.60f), float3(0.52f, 0.58f, 0.72f), luma);
	return saturate(baseColor * 0.58f + coolTint * 0.22f);
}

float3 ComputeDeepShadowTint(float3 shadowColor)
{
	return saturate(shadowColor * float3(0.72f, 0.74f, 0.82f));
}

float StylizedLitMask(float ndl, float shadowVis)
{
	float halfLambert = ndl * 0.5f + 0.5f;
	float lightStep = smoothstep(0.50f - 0.035f, 0.50f + 0.035f, halfLambert);
	float shadowStep = smoothstep(0.55f - 0.05f, 0.55f + 0.05f, shadowVis);
	return saturate(lightStep * shadowStep);
}

float3 ApplyAdditionalLights(float3 worldPos, float3 N, float3 baseColor)
{
	float3 acc = 0.0f;
	[loop]
	for (int i = 0; i < gLightCount; ++i)
	{
		PointLight l = gLights[i];
		if (l.range < 0.0f)
			continue;

		float3 toL = l.position - worldPos;
		float d = length(toL);
		if (d > l.range || d <= 1e-4f)
			continue;

		float3 L = toL / d;
		float x = saturate(1.0f - d / max(l.range, 1e-4f));
		float att = x * x * ComputeSpotAttenuation(l, worldPos);
		if (att <= 1.0e-5f) continue;
		float ndl = saturate(dot(N, L));
		float softBand = smoothstep(0.35f, 0.80f, ndl);
		float pointShadowVisibility = ComputePointShadowVisibility(worldPos, N, l);
		float3 color = LimitSceneLightColor(l.color);
		acc += baseColor * color * (l.intensity * att * pointShadowVisibility) * softBand * 0.18f;
	}
	return acc;
}

float3 ComputeStylizedLighting(float3 baseColor, float3 worldPos, float3 N, float roughness, float shadowVis)
{
	MainLightData mainLight = GetMainLight(worldPos);
	float3 V = normalize(CamPos - worldPos);
	float3 shadowColor = ComputeShadowTint(baseColor);
	float3 deepShadowColor = ComputeDeepShadowTint(shadowColor);

	if (!mainLight.valid)
	{
		return shadowColor + gAmbientColor * baseColor * 0.20f;
	}

	float3 L = mainLight.L;
	float ndl = saturate(dot(N, L));
	float litMask = StylizedLitMask(ndl, shadowVis);

	float halfLambert = ndl * 0.5f + 0.5f;
	float deepMask = 1.0f - smoothstep(0.28f, 0.45f, halfLambert * shadowVis);

	float3 limitedLightColor = lerp(float3(1.0f, 1.0f, 1.0f), mainLight.color, 0.30f);
	float lightScale = 0.90f + 0.20f * saturate(mainLight.intensity);

	float3 litColor = baseColor * limitedLightColor * lightScale;
	float3 shadeBase = lerp(shadowColor, litColor, litMask);
	shadeBase = lerp(shadeBase, deepShadowColor, deepMask * (1.0f - litMask) * 0.55f);

	float3 H = normalize(L + V);
	float ndh = saturate(dot(N, H));
	float specThreshold = lerp(0.95f, 0.88f, saturate(1.0f - roughness));
	float spec = smoothstep(specThreshold - 0.015f, specThreshold + 0.015f, ndh);
	spec *= litMask;
	float3 specular = limitedLightColor * spec * (0.12f + (1.0f - roughness) * 0.18f);

	float rim = pow(saturate(1.0f - dot(N, V)), 2.6f);
	rim *= smoothstep(0.20f, 0.75f, 1.0f - litMask);
	rim *= smoothstep(-0.15f, 0.40f, dot(L, -V));
	float3 rimColor = lerp(shadowColor, limitedLightColor, 0.65f) * rim * 0.28f;

	float3 ambient = baseColor * gAmbientColor * 0.18f;
	float3 extraLights = ApplyAdditionalLights(worldPos, N, baseColor);

	// カートゥーン経路にはPBRのIBLが無いため、低い夕日では大部分が一様な黒になりやすい。
	// 弱い空からの補助光を足し、後段の実シャドウマスクで影だけを一段暗く保つ。
	float twilight = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float3 timeOfDayFill = baseColor * (twilight * 0.070f + night * 0.045f);

	return shadeBase + ambient + specular + rimColor + extraLights + timeOfDayFill;
}

float4 main(PSInput input) : SV_TARGET
{
	float3 N = normalize(input.normal);

	float4 base = input.col;
	if (input.useTex > 0.5f)
	{
		float4 texCol = g_baseTex.Sample(g_samp, input.uv);
		base *= texCol;
		if (input.useTex < 1.5f)
		{
			clip(base.a - 0.5f);
		}
	}

	// ディゾルブ。縁の手前を焦がし、縁そのものは最後に発光として足す。
	const float2 dissolve = ApplyDissolve(input.dissolveCoord, input.dissolveParam, input.pos.xy);
	base.rgb *= 1.0f - dissolve.y;

	float shadow = ComputeShadow(input.worldPos, N, input.shadowReceiveStrength, input.shadowSoftness);
	float3 lit = ComputeStylizedLighting(base.rgb, input.worldPos, N, input.roughness, shadow);
	float3 mainLightDir = (gLightCount > 0 && gLights[0].range < 0.0f)
		? -SafeNormalize3(gLights[0].position)
		: SafeNormalize3(float3(0.4f, 0.8f, -0.4f));
	float mainNdl = saturate(dot(N, mainLightDir));
	lit = ApplyEnvironmentShadowReadability(lit, base.rgb, shadow, mainNdl, input.worldPos, fwidth(shadow));
	lit += input.emissive * gEmissiveStrength;
	lit += input.dissolveColor.rgb * dissolve.x;
	lit = ApplyGameLightReadability(lit, input.worldPos, N);
	lit = ApplyLocalEnvironmentZones(lit, input.worldPos);

	// 軸フェード。切り抜き判定の後に掛けるので、形は保ったまま薄くなる。
	ApplyAxisFade(input.axisFadeParam, base.a, input.pos.xy);
	return float4(max(lit, 0.0f), base.a);
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
