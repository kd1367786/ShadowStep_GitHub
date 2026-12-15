cbuffer cbFog : register(b0)
{
	float4x4 g_InvProjection;
	float4x4 g_InvView;
	float4x4 g_LightViewProj[4];
	float4   g_ScreenSize;
	float4   g_RenderSize;
	float4   g_CameraPos_Start;
	float4   g_LightDir_MaxDist;
	float4   g_LightColor_Int;
	float4   g_AmbientColor_Int;
	float4   g_FogAlbedo_Dens;
	float4   g_Height_Aniso;
	float4   g_ShadowParams0;
	float4   g_ShadowParams1;
	float4   g_CascadeSplits;
	float4   g_DebugMode;
	float4   g_Noise;            // x=時間(秒), y=濃淡の量, z=模様の細かさ(1/m), w=風の速さ(m/s)
	float4   g_Wind_Back;        // xy=風向き(XZ), z=後方散乱の割合
	float4   g_LocalLightParams; // x=ローカルライト数, y=散乱の強さ
	float4   g_LocalPosRange[32];
	float4   g_LocalRadiance[32]; // w=spotFalloff
	float4   g_LocalDirOuter[32]; // w=spotOuterCos
	float4   g_LocalSpot[32];     // x=spotInnerCos, y=isSpot
};

// C++ 側 VolumetricFogShader::kMaxLocalLights と同じ値（マスクが 32bit なので最大 32）。
static const int kMaxFogLocalLights = 32;

Texture2D              g_SceneColor  : register(t0);
Texture2D              g_Depth       : register(t1);
Texture2DArray<float>  g_ShadowMap   : register(t2);
Texture2D              g_FogRaw      : register(t3);
SamplerState           g_LinearClamp : register(s0);
SamplerState           g_PointClamp  : register(s1);
SamplerComparisonState g_ShadowSamp  : register(s2);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float PI = 3.14159265359f;

float3 SafeNormalize(float3 v, float3 fallback)
{
	float len2 = dot(v, v);
	return (len2 > 1e-10f) ? (v * rsqrt(len2)) : fallback;
}

float InterleavedGradientNoise(float2 pixel)
{
	return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
}

float SampleSceneDepth(float2 uv)
{
	return g_Depth.SampleLevel(g_PointClamp, ClampScreenUV(uv), 0).r;
}

float ComputeSkySilhouetteGuard(float2 uv, bool skyPixel)
{
	if (!skyPixel)
		return 1.0f;

	float2 px = g_ScreenSize.zw;

	float minDepth1 = 1.0f;
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2( px.x, 0.0f)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2(-px.x, 0.0f)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2(0.0f,  px.y)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2(0.0f, -px.y)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2( px.x,  px.y)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2(-px.x,  px.y)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2( px.x, -px.y)));
	minDepth1 = min(minDepth1, SampleSceneDepth(uv + float2(-px.x, -px.y)));

	float2 px2 = px * 2.0f;
	float minDepth2 = 1.0f;
	minDepth2 = min(minDepth2, SampleSceneDepth(uv + float2( px2.x, 0.0f)));
	minDepth2 = min(minDepth2, SampleSceneDepth(uv + float2(-px2.x, 0.0f)));
	minDepth2 = min(minDepth2, SampleSceneDepth(uv + float2(0.0f,  px2.y)));
	minDepth2 = min(minDepth2, SampleSceneDepth(uv + float2(0.0f, -px2.y)));

	// Sky pixels directly touching geometry used to keep the full sun-facing fog,
	// which made a bright peter-panning gap between buildings and the sun.
	float nearGeometry1 = 1.0f - step(0.9995f, minDepth1);
	float nearGeometry2 = 1.0f - step(0.9995f, minDepth2);
	float guard = 1.0f;
	guard = min(guard, lerp(1.0f, 0.18f, nearGeometry1));
	guard = min(guard, lerp(1.0f, 0.58f, nearGeometry2));
	return guard;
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

float3 ViewToWorld(float3 viewPos)
{
	float4 world = mul(float4(viewPos, 1.0f), g_InvView);
	return world.xyz / max(abs(world.w), 1e-6f);
}

int ChooseCascade(float viewZ)
{
	if (viewZ <= g_CascadeSplits.x) return 0;
	if (viewZ <= g_CascadeSplits.y) return 1;
	if (viewZ <= g_CascadeSplits.z) return 2;
	return 3;
}

float ShadowSamplePCF(int cascadeIndex, float2 uv, float depthCmp, float kernelScale)
{
	float2 shadowMapSize = max(g_ShadowParams1.xy, float2(1.0f, 1.0f));
	float2 texel = 1.0f / shadowMapSize;

	float2 uvMin = texel * 1.5f;
	float2 uvMax = 1.0f - uvMin;
	if (any(uv < 0.0f) || any(uv > 1.0f))
		return 1.0f;
	uv = clamp(uv, uvMin, uvMax);

	// Fog is integrated at reduced resolution and depth-aware composited later.
	// Four taps are enough here and halve the dominant shadow-map sampling cost.
	static const float2 Poisson[4] =
	{
		float2(-0.326212f, -0.405810f),
		float2(-0.695914f,  0.457137f),
		float2( 0.962340f, -0.194983f),
		float2( 0.519456f,  0.767022f)
	};

	float cascadeMul = 1.0f + (float)cascadeIndex * 0.35f;
	float effectiveKernel = max(kernelScale * cascadeMul, 0.5f);

	float vis = 0.0f;
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		float2 o = Poisson[i] * texel * effectiveKernel;
		float2 suv = clamp(uv + o, uvMin, uvMax);
		vis += g_ShadowMap.SampleCmpLevelZero(g_ShadowSamp, float3(suv, cascadeIndex), depthCmp);
	}
	return vis * 0.25f;
}

float ShadowVisibilityForCascade(int cascadeIndex, float3 worldPos, float kernelScale)
{
	float4 clip = mul(float4(worldPos, 1.0f), g_LightViewProj[cascadeIndex]);
	if (clip.w <= 1e-6f)
		return 1.0f;

	float3 ndc = clip.xyz / clip.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f)
		return 1.0f;

	float2 uv = ndc.xy * float2(0.5f, -0.5f) + 0.5f;

	float t = (cascadeIndex <= 0) ? 0.0f : ((float)cascadeIndex / 3.0f);
	t = t * t * (3.0f - 2.0f * t);
	float cascadeBiasMul = lerp(1.0f, 2.5f, t);
	float depthCmp = saturate(ndc.z - g_ShadowParams0.z * cascadeBiasMul);

	return ShadowSamplePCF(cascadeIndex, uv, depthCmp, kernelScale);
}

float ComputeShadowVisibility(float3 worldPos, float viewZ)
{
	if (g_ShadowParams1.w < 0.5f)
		return 1.0f;

	float shadowDistance = g_ShadowParams0.w;
	if (shadowDistance > 0.0f)
	{
		if (viewZ >= shadowDistance)
			return 1.0f;
	}

	int c = ChooseCascade(viewZ);
	float kernelScale = max(g_ShadowParams0.y, 0.5f);
	float vis = ShadowVisibilityForCascade(c, worldPos, kernelScale);

	float cascadeFade = max(g_ShadowParams1.z, 0.0f);
	if (c < 3 && cascadeFade > 0.0f)
	{
		float splitFar = g_CascadeSplits[c];
		float fade = min(cascadeFade, splitFar * 0.08f);
		fade = max(fade, 0.0001f);
		float blendStart = splitFar - fade;
		if (viewZ > blendStart)
		{
			float visN = ShadowVisibilityForCascade(c + 1, worldPos, kernelScale);
			float t = saturate((viewZ - blendStart) / fade);
			t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
			vis = lerp(vis, visN, t);
		}
	}

	if (shadowDistance > 0.0f)
	{
		float fadeLen = max(shadowDistance * 0.10f, 10.0f);
		float distFade = saturate((shadowDistance - viewZ) / fadeLen);
		vis = lerp(1.0f, vis, distFade);
	}

	// Allow dawn/dusk fog shadows to become slightly stronger than the raw map
	// visibility so shafts do not wash out building silhouettes.
	float strength = max(g_ShadowParams0.x, 0.0f);
	return saturate(1.0f - (1.0f - vis) * strength);
}

float PhaseHG(float cosTheta, float g)
{
	float g2 = g * g;
	float denom = pow(max(1.0f + g2 - 2.0f * g * cosTheta, 1e-4f), 1.5f);
	return (1.0f - g2) / (4.0f * PI * denom);
}

float CleanVisibility(float vis)
{
	// 日向と日陰の境目を少しだけ締め、光の筋の輪郭が PCF でぼやけて消えないようにする。
	float v = smoothstep(0.20f, 0.80f, saturate(vis));
	return saturate(pow(v, 1.10f));
}

float ComputeDensity(float3 worldPos)
{
	float h = worldPos.y - g_Height_Aniso.x;
	float density = g_FogAlbedo_Dens.w * exp(-h * g_Height_Aniso.y);
	return clamp(density, 0.0f, 2.5f);
}

// ---- 霧の濃淡 ----
// 一様な霧は「画面に色を掛けただけ」に見える。ゆっくり流れる 3D ノイズで濃い所と薄い所を作ると、
// 光の筋が霧の塊を照らしながら抜けていくように見え、空気に奥行きが出る。
float FogHash13(float3 p)
{
	p = frac(p * 0.1031f);
	p += dot(p, p.zyx + 31.32f);
	return frac((p.x + p.y) * p.z);
}

float FogNoise3D(float3 p)
{
	float3 i = floor(p);
	float3 f = frac(p);
	f = f * f * (3.0f - 2.0f * f);
	float n000 = FogHash13(i);
	float n100 = FogHash13(i + float3(1.0f, 0.0f, 0.0f));
	float n010 = FogHash13(i + float3(0.0f, 1.0f, 0.0f));
	float n110 = FogHash13(i + float3(1.0f, 1.0f, 0.0f));
	float n001 = FogHash13(i + float3(0.0f, 0.0f, 1.0f));
	float n101 = FogHash13(i + float3(1.0f, 0.0f, 1.0f));
	float n011 = FogHash13(i + float3(0.0f, 1.0f, 1.0f));
	float n111 = FogHash13(i + float3(1.0f, 1.0f, 1.0f));
	return lerp(
		lerp(lerp(n000, n100, f.x), lerp(n010, n110, f.x), f.y),
		lerp(lerp(n001, n101, f.x), lerp(n011, n111, f.x), f.y),
		f.z);
}

// 1 を中心に上下する濃さの倍率。平均がほぼ 1 なので、霧全体の量（density 設定）は変わらない。
// lightRayDir は光が進む向き。光の向きに沿って引き伸ばしたノイズを混ぜると、
// 光源へ収束する細い筋（薄明光線）が霧の中に現れる。平均は 1 のままなので明るさは変わらない。
float FogDensityVariation(float3 worldPos, float3 lightRayDir)
{
	float amount = saturate(g_Noise.y);
	if (amount <= 1.0e-3f)
		return 1.0f;
	float scale = max(g_Noise.z, 1.0e-3f);
	float t = g_Noise.x;
	float2 wind = g_Wind_Back.xy * (g_Noise.w * t);
	float3 windOfs = float3(wind.x, 0.0f, wind.y);
	// 大きな塊は風で流れ、細かい筋は少し速く、少し上へ巻き上がる。
	float3 p0 = (worldPos - windOfs) * scale;
	float3 p1 = (worldPos - float3(wind.x * 1.6f, -t * 0.12f, wind.y * 1.6f)) * scale * 2.7f + 17.3f;

	// 光の向きに沿った成分は粗く（約 10 倍長く）、垂直な成分は細かくする。
	float3 ps = worldPos - windOfs * 0.6f;
	float along = dot(ps, lightRayDir);
	float3 perp = ps - lightRayDir * along;
	float3 p2 = (perp * 3.2f + lightRayDir * (along * 0.30f)) * scale + 41.7f;

	float n = FogNoise3D(p0) * 0.46f + FogNoise3D(p1) * 0.20f + FogNoise3D(p2) * 0.34f;
	// 値ノイズの和は 0.5 付近に集まるので、少し強めにコントラストを付けて 0.15..1.85 程度へ。
	float v = saturate((n - 0.5f) * 2.3f + 0.5f);
	return max(lerp(1.0f, v * 1.7f + 0.15f, amount), 0.0f);
}

// ---- 点光源・スポットライトの霧への散乱 ----
float LocalSpotCone(uint i, float3 fromLight)
{
	if (g_LocalSpot[i].y < 0.5f)
		return 1.0f;
	float lenSq = dot(fromLight, fromLight);
	if (lenSq <= 1.0e-8f)
		return 1.0f;
	float coneDot = dot(fromLight * rsqrt(lenSq), SafeNormalize(g_LocalDirOuter[i].xyz, float3(0.0f, -1.0f, 0.0f)));
	float outerCos = g_LocalDirOuter[i].w;
	float innerCos = g_LocalSpot[i].x;
	float cone = saturate((coneDot - outerCos) / max(innerCos - outerCos, 1.0e-4f));
	cone = cone * cone * (3.0f - 2.0f * cone);
	return pow(max(cone, 1.0e-4f), max(g_LocalRadiance[i].w, 0.15f));
}

// 視線の上の位置 p で、ローカルライトから霧へ入る光（位相関数込み）。
// activeMask は「視線がそのライトの届く範囲を通る」ライトだけのビット。
float3 EvaluateLocalLightsInFog(float3 p, float3 rayDir, uint activeMask)
{
	float3 sum = 0.0f;
	[loop]
	while (activeMask != 0u)
	{
		// 立っているビットだけを回る。灯りの総数が増えても、視線に関係する灯りの分しか計算しない。
		const uint i = firstbitlow(activeMask);
		activeMask &= activeMask - 1u;
		float3 fromLight = p - g_LocalPosRange[i].xyz;
		float range = g_LocalPosRange[i].w;
		float d2 = dot(fromLight, fromLight);
		if (d2 >= range * range)
			continue;
		float d = sqrt(d2);
		// 描画（DeferredLighting）と同じ (1 - d/range)^2。光源のすぐ近くは 1/d^2 寄りに少し持ち上げ、
		// 電球のまわりがぼうっと光るようにする。
		float x = saturate(1.0f - d / max(range, 1.0e-4f));
		float att = x * x * (1.0f + 1.5f / (1.0f + d2 * 4.0f));
		att *= LocalSpotCone(i, fromLight);
		if (att <= 1.0e-5f)
			continue;
		float cosT = dot(rayDir, fromLight / max(d, 1.0e-4f));
		// 弱い前方散乱。4π を掛けて等方散乱 = 1 に揃える。
		float phase = PhaseHG(cosT, 0.35f) * (4.0f * PI);
		sum += g_LocalRadiance[i].rgb * (att * phase);
	}
	return sum;
}

// 視線（camPos から rayDir へ [tMin, tMax]）が届く範囲を通るライトだけを選ぶ。
uint BuildLocalLightMask(float3 camPos, float3 rayDir, float tMin, float tMax)
{
	uint mask = 0u;
	int count = min((int)round(g_LocalLightParams.x), kMaxFogLocalLights);
	[loop]
	for (int i = 0; i < count; ++i)
	{
		float3 c = g_LocalPosRange[i].xyz;
		float r = g_LocalPosRange[i].w;
		float tc = clamp(dot(c - camPos, rayDir), tMin, tMax);
		float3 closest = camPos + rayDir * tc;
		float3 dc = closest - c;
		if (dot(dc, dc) < r * r)
			mask |= (1u << i);
	}
	return mask;
}

float4 mainIntegrate(PSInput input) : SV_TARGET
{
	float2 uv = ClampScreenUV(input.UV);
	float depth = SampleSceneDepth(uv);
	bool skyPixel = (depth >= 0.999999f);
	float skySilhouetteGuard = ComputeSkySilhouetteGuard(uv, skyPixel);

	float3 surfaceVS = ReconstructViewPosition(uv, skyPixel ? 1.0f : depth);
	float viewDistance = length(surfaceVS);

	float startDistance = max(g_CameraPos_Start.w, 0.0f);
	float maxDistance = max(g_LightDir_MaxDist.w, 1.0f);

	if (skyPixel)
	{
		viewDistance = maxDistance;
	}

	if (viewDistance <= startDistance)
		return float4(0.0f, 0.0f, 0.0f, 1.0f);

	float marchDistance = min(viewDistance, maxDistance);
	if (marchDistance <= startDistance)
		return float4(0.0f, 0.0f, 0.0f, 1.0f);

	float3 camPos = g_CameraPos_Start.xyz;
	float3 surfaceWS = ViewToWorld(surfaceVS);
	float3 rayDirWS = SafeNormalize(surfaceWS - camPos, float3(0.0f, 0.0f, 1.0f));

	int baseStepCount = clamp((int)round(g_Height_Aniso.w), 8, 128);
	float totalLen = marchDistance - startDistance;
	// Keep the distance marched per step reasonably small so shafts do not staircase at long view distances.
	int distanceDrivenStepCount = (int)ceil(totalLen / 2.25f);
	int stepCount = clamp(max(baseStepCount, distanceDrivenStepCount), 8, 128);
	float stepLen = totalLen / (float)stepCount;
	if (stepLen <= 1e-5f)
		return float4(0.0f, 0.0f, 0.0f, 1.0f);

	// Use a modest, centered offset. Large full-step jitter hides bands but turns the fog into grain.
	float dither = (InterleavedGradientNoise(input.Pos.xy) - 0.5f) * 0.16f;

	float3 lightRayDir = SafeNormalize(g_LightDir_MaxDist.xyz, float3(-0.4f, -0.8f, 0.4f));
	float3 toLight = -lightRayDir;
	float cosTheta = dot(rayDirWS, toLight);
	// 前方（太陽の方を見た時に光る）と後方（太陽を背にした時にうっすら光る）の 2 つの山。
	float backWeight = saturate(g_Wind_Back.z);
	// 太陽まわりの見え方（光輪の大きさ・明るさ）は変えないため、位相関数は元のまま。
	float phase = PhaseHG(cosTheta, clamp(g_Height_Aniso.z, -0.90f, 0.90f)) * (1.0f - backWeight)
		+ PhaseHG(cosTheta, -0.30f) * backWeight;

	float3 fogAlbedo = saturate(g_FogAlbedo_Dens.xyz);
	float3 lightColor = max(g_LightColor_Int.xyz, 0.0f) * max(g_LightColor_Int.w, 0.0f);
	float3 ambientColor = max(g_AmbientColor_Int.xyz, 0.0f) * max(g_AmbientColor_Int.w, 0.0f);

	float shaftStrength = saturate(g_DebugMode.y * 0.25f) * 4.0f;
	float shaftFocus = clamp(g_DebugMode.z, 1.0f, 80.0f);
	float skyFogAmount = saturate(g_DebugMode.w);
	float sunFacing = saturate(cosTheta);
	// Separate the visible beam core from the broad sun halo.  The old wide lobe made
	// the sun look much larger than the sky disk and caused glowing gaps near silhouettes.
	// Use a tighter sun lobe than the user-facing shaft focus.  This keeps god rays
	// readable while preventing the fog from inflating the visible sun disk.
	float coreFocus = max(shaftFocus * 1.35f, 8.0f);
	float sunCone = pow(sunFacing, coreFocus);
	float shaftShoulder = pow(sunFacing, max(shaftFocus * 0.82f, 5.0f));
	float shaftWide = pow(sunFacing, max(shaftFocus * 0.58f, 4.0f));
	float shaftForwardBoost = 1.0f + shaftStrength * (sunCone * 1.10f + shaftShoulder * 0.12f + shaftWide * 0.003f);

	float transmittance = 1.0f;
	float3 inscatter = 0.0f;
	float cachedCleanVis = 1.0f;

	// ローカルライト（点光源・スポット）。視線の通らないライトは最初に外しておく。
	float localScatterStrength = max(g_LocalLightParams.y, 0.0f);
	uint localMask = (localScatterStrength > 0.0f)
		? BuildLocalLightMask(camPos, rayDirWS, startDistance, marchDistance)
		: 0u;
	// Reduced-resolution fog does not need a full cascaded-shadow PCF on every
	// march segment. Reuse one visibility result for the following segment;
	// per-pixel dither and depth-aware upsample hide the 2-step cadence.
	int shadowStride = (stepCount >= 32) ? 2 : 1;

	[loop]
	for (int i = 0; i < stepCount; ++i)
	{
		// Keep two density samples to suppress depth bands, but evaluate the expensive
		// cascaded shadow only once at the segment center.
		float densitySum = 0.0f;
		float firstDistAlong = 0.0f;

		[unroll]
		for (int sub = 0; sub < 2; ++sub)
		{
			float subOffset = (sub == 0) ? 0.28f : 0.78f;
			float t = saturate(((float)i + subOffset + dither) / (float)stepCount);
			float distAlong = startDistance + totalLen * t;
			float3 sampleWS = camPos + rayDirWS * distAlong;
			densitySum += ComputeDensity(sampleWS);
			if (sub == 0)
				firstDistAlong = distAlong;
		}

		float centerT = saturate(((float)i + 0.53f + dither) / (float)stepCount);
		float shadowDistanceAlong = startDistance + totalLen * centerT;
		float3 centerWS = camPos + rayDirWS * shadowDistanceAlong;

		float localDensity = densitySum * 0.5f * FogDensityVariation(centerWS, lightRayDir);
		if (localDensity <= 1e-4f)
			continue;
		// 近くの筋は細かく見えるので毎ステップ影を取る。間引くのは遠く（40m 以降）だけ。
		if ((i % shadowStride) == 0 || shadowDistanceAlong < 40.0f)
		{
			float3 shadowSampleWS = camPos + rayDirWS * shadowDistanceAlong;
			cachedCleanVis = CleanVisibility(ComputeShadowVisibility(shadowSampleWS, shadowDistanceAlong));
		}
		float cleanVis = cachedCleanVis;
		float shadowedAir = 1.0f - cleanVis;
		float distanceFade = smoothstep(startDistance, min(maxDistance, startDistance + totalLen * 0.60f), firstDistAlong);
		// 以前は手前の光を 0.70 倍にしていたため、一番よく見えるはずの近くの筋が弱かった。
		float beamMask = cleanVis * lerp(0.92f, 1.0f, distanceFade);
		// 日陰の空気の環境光を少し下げ、日向との差（＝筋）をはっきりさせる。日向側はほぼ据え置き。
		float ambientMask = lerp(0.26f, 0.84f, cleanVis);
		float directScatter = phase * 7.25f * shaftForwardBoost * beamMask;
		float3 scatterColor = fogAlbedo * (ambientColor * ambientMask + lightColor * directScatter);
		scatterColor *= lerp(0.82f, 1.0f, saturate(cleanVis + shadowedAir * 0.10f));
		if (localMask != 0u)
			scatterColor += fogAlbedo * EvaluateLocalLightsInFog(centerWS, rayDirWS, localMask) * localScatterStrength;

		float opticalDepth = localDensity * stepLen;
		float stepTrans = exp(-opticalDepth);
		float stepWeight = 1.0f - stepTrans;

		inscatter += transmittance * scatterColor * stepWeight;
		transmittance *= stepTrans;

		if (transmittance < 0.01f)
			break;
	}

	float fogAmount = saturate(1.0f - transmittance);
	if (skyPixel)
	{
		// Sky pixels must not receive a broad forward-scatter halo; otherwise the
		// sun appears large and a bright rim remains around buildings.
		float sunSkyBoost = saturate((sunCone + shaftShoulder * 0.035f + shaftWide * 0.0015f) * shaftStrength);
		float skyKeep = lerp(skyFogAmount, 1.0f, sunSkyBoost);
		skyKeep *= skySilhouetteGuard;
		inscatter *= skyKeep;
		transmittance = lerp(1.0f, transmittance, skyKeep);
		fogAmount = saturate(1.0f - transmittance);
	}
	// Raw reduced-resolution fog encoding. Debug visualization is handled by the
	// full-resolution composite so the integration representation stays stable.
	return float4(inscatter, saturate(transmittance));
}

float FogViewDistance(float2 uv, float depth)
{
	if (depth >= 0.999999f)
		return max(g_LightDir_MaxDist.w, 1.0f);
	return length(ReconstructViewPosition(uv, depth));
}

float FogUpsampleWeight(bool centerSky, float centerDistance, float2 sampleUv, float sampleDepth)
{
	bool sampleSky = sampleDepth >= 0.999999f;
	if (centerSky != sampleSky)
		return 0.0005f;

	float sampleDistance = FogViewDistance(sampleUv, sampleDepth);
	float depthDelta = abs(centerDistance - sampleDistance);

	// Tight near silhouettes, more tolerant in the far distance.
	float tolerance = max(0.20f, centerDistance * 0.0125f);
	return exp2(-depthDelta / tolerance);
}

float4 SampleFogDepthAware(float2 uv)
{
	float2 rawSize = max(g_RenderSize.xy, float2(1.0f, 1.0f));
	float2 rawPos = uv * rawSize - 0.5f;
	float2 basePixel = floor(rawPos);
	float2 f = frac(rawPos);

	float2 uv00 = ClampScreenUV((basePixel + float2(0.5f, 0.5f)) * g_RenderSize.zw);
	float2 uv10 = ClampScreenUV((basePixel + float2(1.5f, 0.5f)) * g_RenderSize.zw);
	float2 uv01 = ClampScreenUV((basePixel + float2(0.5f, 1.5f)) * g_RenderSize.zw);
	float2 uv11 = ClampScreenUV((basePixel + float2(1.5f, 1.5f)) * g_RenderSize.zw);

	float centerDepth = SampleSceneDepth(uv);
	float d00 = SampleSceneDepth(uv00);
	float d10 = SampleSceneDepth(uv10);
	float d01 = SampleSceneDepth(uv01);
	float d11 = SampleSceneDepth(uv11);
	bool centerSky = centerDepth >= 0.999999f;
	bool sameDepthClass =
		centerSky == (d00 >= 0.999999f) &&
		centerSky == (d10 >= 0.999999f) &&
		centerSky == (d01 >= 0.999999f) &&
		centerSky == (d11 >= 0.999999f);
	float maxRawDepthDelta = max(
		max(abs(centerDepth - d00), abs(centerDepth - d10)),
		max(abs(centerDepth - d01), abs(centerDepth - d11)));

	// Most of the screen is locally depth-continuous. A hardware bilinear fog
	// sample is sufficient there; only silhouettes enter the expensive
	// reconstruction-based four-tap resolve below.
	if (sameDepthClass && (centerSky || maxRawDepthDelta <= 0.00015f))
		return g_FogRaw.SampleLevel(g_LinearClamp, uv, 0);

	float centerDistance = FogViewDistance(uv, centerDepth);
	float4 fogSum = 0.0f;
	float weightSum = 0.0f;

	float w00 = (1.0f - f.x) * (1.0f - f.y) * FogUpsampleWeight(centerSky, centerDistance, uv00, d00);
	float w10 = f.x * (1.0f - f.y) * FogUpsampleWeight(centerSky, centerDistance, uv10, d10);
	float w01 = (1.0f - f.x) * f.y * FogUpsampleWeight(centerSky, centerDistance, uv01, d01);
	float w11 = f.x * f.y * FogUpsampleWeight(centerSky, centerDistance, uv11, d11);

	fogSum += g_FogRaw.SampleLevel(g_PointClamp, uv00, 0) * w00;
	fogSum += g_FogRaw.SampleLevel(g_PointClamp, uv10, 0) * w10;
	fogSum += g_FogRaw.SampleLevel(g_PointClamp, uv01, 0) * w01;
	fogSum += g_FogRaw.SampleLevel(g_PointClamp, uv11, 0) * w11;
	weightSum = w00 + w10 + w01 + w11;

	if (weightSum <= 1e-5f)
		return g_FogRaw.SampleLevel(g_PointClamp, uv, 0);
	return fogSum / weightSum;
}

float4 mainComposite(PSInput input) : SV_TARGET
{
	float2 uv = ClampScreenUV(input.UV);
	// Scene color remains full resolution. Only fog integration is reduced.
	float4 scene = g_SceneColor.SampleLevel(g_PointClamp, uv, 0);
	float4 fogRaw = SampleFogDepthAware(uv);
	float transmittance = saturate(fogRaw.a);
	float3 inscatter = max(fogRaw.rgb, 0.0f);

	int debugMode = clamp((int)round(g_DebugMode.x), 0, 2);
	if (debugMode == 1)
	{
		float fogAmount = saturate(1.0f - transmittance);
		return float4(fogAmount.xxx, 1.0f);
	}
	if (debugMode == 2)
		return float4(inscatter, 1.0f);

	return float4(scene.rgb * transmittance + inscatter, scene.a);
}
