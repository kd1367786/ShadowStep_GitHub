#include "DeferredShadowSampling.hlsli"

float ComputeEnvironmentIndirectShadowVisibility(float shadowVisibility)
{
	float strength = clamp(gPointShadowParams.w, 0.0f, 1.5f);
	if (strength <= 1.0e-3f)
		// 通常の Look でも影の中への環境光の回り込みを少し絞る。0.50 まで絞ると影の中の地面が黒く潰れた。
		return lerp(0.62f, 1.0f, smoothstep(0.05f, 0.95f, saturate(shadowVisibility)));

	float twilight = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float sunHeight = gTimeOfDayParams.y;
	float noon = smoothstep(0.28f, 0.72f, sunHeight) * (1.0f - twilight) * (1.0f - night);

	// Shadow Actionの影は黒を基準にする。正午だけ間接光の回り込みを
	// 実シャドウ内で抑え、画面全体の環境光は変えない。
	// 写実寄り: 日向と影の差をはっきりさせるため、影の中の間接光を以前（0.86..0.92）より強く絞る。
	// 夜は月明かりの影が元々弱いので、絞りすぎない。
	float minVisibility = lerp(0.62f, 0.68f, twilight);
	minVisibility = lerp(minVisibility, 0.84f, night);
	float noonDarkness = saturate(strength / 1.10f);
	float noonMinVisibility = lerp(0.52f, 0.44f, noonDarkness);
	minVisibility = lerp(minVisibility, noonMinVisibility, noon);

	// PCFの段階値をそのまま使わず、影内部と境界を滑らかにつなぐ。
	float shapedVisibility = smoothstep(0.08f, 0.92f, saturate(shadowVisibility));
	return lerp(minVisibility, 1.0f, shapedVisibility);
}

// Shadow Action用の最終補正。影を青白く持ち上げず、黒い影の中へ
// ベースカラー由来の明度差だけを残して地形・凹凸を読み取れるようにする。
// gPointShadowParams.w は ApplicationEnvironment から渡される 0..1.5 の強度。
// outlineVisibility: 凹凸を含まない面の向きで求めた影。境界線はこちらだけを見る。
// upFacing: 面の法線の上向き成分 (N.y)。影の境界線は床・地面の日向／影を見分けるためのもの。
// プレイヤーや壁のような縦の面に引くと、体の日向と影の切り替わりに青い筋が出てしまうので、上向きの面だけに引く。
float3 ApplyEnvironmentShadowReadability(float3 sourceColor, float3 baseColor, float shadowVisibility, float ndl, float3 worldPos, float outlineVisibility, float shadowVisibilityWidth, float upFacing)
{
	float readabilityStrength = clamp(gPointShadowParams.w, 0.0f, 1.5f);
	float outlineStrength = clamp(gLocalEnvironmentZonePadding.x, 0.0f, 1.8f);
	float outlineWidth = clamp(gLocalEnvironmentZonePadding.y, 0.5f, 5.0f);
	float outlineDarkness = saturate(gLocalEnvironmentZonePadding.z);

	float3 result = max(sourceColor, 0.0f);
	if (readabilityStrength <= 1.0e-3f && outlineStrength <= 1.0e-3f)
		return result;

	float twilight = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float sunHeight = gTimeOfDayParams.y;
	float noon = smoothstep(0.28f, 0.72f, sunHeight) * (1.0f - twilight) * (1.0f - night);
	float twilightOrNight = max(twilight, night);
	float occlusion = 1.0f - saturate(shadowVisibility);

	// Keep the existing core-shadow treatment only when Shadow Action readability is active.
	if (readabilityStrength > 1.0e-3f)
	{
		float effective = saturate(readabilityStrength / 1.10f) * saturate(0.90f + twilightOrNight * 0.16f + noon * 0.10f);
		float castStart = lerp(0.08f, 0.045f, noon);
		float castEnd = lerp(0.70f, 0.56f, noon);
		float shadowMask = smoothstep(castStart, castEnd, occlusion);
		shadowMask = shadowMask * shadowMask * (3.0f - 2.0f * shadowMask);

		float3 albedo = max(baseColor, 0.0f);
		float albedoLuma = dot(albedo, float3(0.2126f, 0.7152f, 0.0722f));
		float sourceLuma = dot(result, float3(0.2126f, 0.7152f, 0.0722f));
		float materialDetailFloor = 0.006f + pow(saturate(albedoLuma), 0.85f) * 0.055f;
		float sourceRetention = lerp(0.30f, 0.22f, noon);
		sourceRetention = lerp(sourceRetention, 0.26f, twilightOrNight);
		float targetLuma = max(materialDetailFloor, sourceLuma * sourceRetention);
		float3 blackDetailTarget = float3(targetLuma, targetLuma, targetLuma);
		float3 darkened = min(result, blackDetailTarget);

		float warningApproach = saturate(max(twilight * 0.82f, night));
		float shadowTintMask = shadowMask * smoothstep(0.16f, 0.96f, warningApproach);
		float shadowTintLumaScale = lerp(0.92f, 1.06f, night);
		float3 warningTintColor = lerp(float3(0.26f, 0.33f, 0.62f), float3(0.34f, 0.46f, 0.94f), night);
		float3 warningTintTarget = warningTintColor * (targetLuma * shadowTintLumaScale + materialDetailFloor * 0.18f);
		float tintStrength = saturate(shadowTintMask * effective * lerp(0.16f, 0.42f, night));
		darkened = lerp(darkened, min(blackDetailTarget, warningTintTarget), tintStrength);

		float shadowBlend = saturate(shadowMask * effective * 0.96f);
		shadowBlend = min(shadowBlend, 0.92f);
		result = lerp(result, darkened, shadowBlend);
	}

	// Gameplay border: require an actual screen-space visibility gradient.
	// This prevents uniform PCF values, cascade blending, water, and distant fade from becoming a blue surface.
	if (outlineStrength > 1.0e-3f)
	{
		float visibilityWidth = max(shadowVisibilityWidth, 1.0e-5f);
		float gradientGate = smoothstep(0.0018f, 0.016f, visibilityWidth);
		float widthPixels = lerp(1.35f, 6.00f, saturate((outlineWidth - 0.5f) / 4.5f));
		float bandRadius = max(visibilityWidth * widthPixels, 0.018f);
		float edgeBand = 1.0f - smoothstep(bandRadius * 0.25f, bandRadius, abs(outlineVisibility - 0.50f));
		float outlineOcclusion = 1.0f - saturate(outlineVisibility);
		float transitionGate = smoothstep(0.025f, 0.11f, outlineOcclusion) * (1.0f - smoothstep(0.90f, 0.985f, outlineOcclusion));

		float viewDepth = mul(float4(worldPos, 1.0f), mView).z;
		float cascadeGuard = 1.0f;
		float guard0 = max(gCascadeFade * 0.85f, max(gCascadeSplits.x * 0.012f, 0.65f));
		float guard1 = max(gCascadeFade * 0.85f, max(gCascadeSplits.y * 0.012f, 0.65f));
		float guard2 = max(gCascadeFade * 0.85f, max(gCascadeSplits.z * 0.012f, 0.65f));
		cascadeGuard *= smoothstep(guard0 * 0.35f, guard0, abs(viewDepth - gCascadeSplits.x));
		cascadeGuard *= smoothstep(guard1 * 0.35f, guard1, abs(viewDepth - gCascadeSplits.y));
		cascadeGuard *= smoothstep(guard2 * 0.35f, guard2, abs(viewDepth - gCascadeSplits.z));

		float distanceGuard = 1.0f;
		if (gShadowDistance > 1.0f)
		{
			distanceGuard = 1.0f - smoothstep(gShadowDistance * 0.72f, gShadowDistance * 0.90f, viewDepth);
		}

		float floorGate = smoothstep(0.45f, 0.75f, upFacing);
		float outlineMask = saturate(edgeBand * gradientGate * transitionGate * cascadeGuard * distanceGuard * floorGate);
		outlineMask = smoothstep(0.045f, 0.52f, outlineMask);

		// Saturated blue remains readable against orange sunset and strong water/terrain colors.
		float3 dayTint = float3(0.035f, 0.13f, 0.56f);
		float3 sunsetTint = float3(0.045f, 0.30f, 0.98f);
		float3 nightTint = float3(0.06f, 0.34f, 1.00f);
		float sunsetWeight = saturate(twilight * 1.35f + night * 0.22f);
		float3 outlineTint = lerp(dayTint, sunsetTint, sunsetWeight);
		outlineTint = lerp(outlineTint, nightTint, night * 0.55f);

		float sourceLuma = max(dot(result, float3(0.2126f, 0.7152f, 0.0722f)), 0.035f);
		float coreDark = lerp(0.58f, 0.20f, outlineDarkness);
		float tintEnergy = max(0.10f + sunsetWeight * 0.07f, sourceLuma * 0.16f);
		float3 outlineTarget = result * coreDark + outlineTint * tintEnergy;
		float borderBlend = saturate(outlineMask * outlineStrength);
		result = lerp(result, outlineTarget, borderBlend);
	}

	return max(result, 0.0f);
}


float LocalEnvironmentZoneHazeNoise(float3 p)
{
	// 16 Zoneまで通るため、重い3D FBMではなく低コストな3波合成を使う。
	float waveA = sin(dot(p, float3(1.13f, 1.73f, 1.31f)));
	float waveB = sin(dot(p * 1.83f + 4.71f, float3(-1.41f, 1.07f, 1.67f)));
	float waveC = sin(dot(p * 0.61f - 2.39f, float3(1.91f, -1.27f, 0.83f)));
	return saturate(0.50f + waveA * 0.22f + waveB * 0.18f + waveC * 0.10f);
}

float3 ApplyLocalEnvironmentZones(float3 sourceColor, float3 worldPos)
{
	float3 result = max(sourceColor, 0.0f);
	const int count = min(max(gLocalEnvironmentZoneCount, 0), MaxLocalEnvironmentZones);

	[loop]
	for (int i = 0; i < count; ++i)
	{
		LocalEnvironmentZone zone = gLocalEnvironmentZones[i];
		float normalizedDistance = ComputeZoneNormalizedDistance(zone, worldPos);
		if (normalizedDistance > 1.0f) continue;

		float attenuation = ComputeZoneFill(normalizedDistance, zone.edgeSoftness);
		if (attenuation <= 1.0e-5f) continue;

		float boundaryWidth = clamp(zone.boundaryWidth, 0.01f, 0.45f);
		bool radialAura = zone.edgeEmphasis < 0.0f;
		float edgeBand = radialAura ? 0.0f :
			smoothstep(max(0.0f, 1.0f - boundaryWidth), 1.0f, normalizedDistance)
			* attenuation * max(zone.edgeEmphasis, 0.35f);

		float timeSec = gSkyCloudMotion.x * max(zone.hazeSpeed, 0.0f);
		float3 noisePosition = worldPos * max(zone.hazeScale, 0.02f)
			+ float3(timeSec * 0.37f, timeSec * 0.13f, -timeSec * 0.29f);
		float hazeNoise = lerp(0.32f, 1.0f, LocalEnvironmentZoneHazeNoise(noisePosition));
		float hazeAmount = min(max(zone.hazeStrength, 0.0f), 2.0f);
		float boundaryHaze = edgeBand * hazeNoise * hazeAmount;
		float innerHaze = attenuation * lerp(0.65f, 1.0f, hazeNoise) * hazeAmount;

		if (zone.strength >= 0.0f)
		{
			float3 dangerTint = max(zone.color, 0.0f);
			if (radialAura)
			{
				// 花のAuraは加算光で白く塗り潰さず、元の材質色へ薄く色を重ねる。
				// 半径が変わっても色相は固定し、変化するのは透明度だけにする。
				const bool fantasyVeil = zone.edgeEmphasis <= -2.5f;
				const bool coreAura = !fantasyVeil && zone.edgeEmphasis <= -1.5f;

				float profile = 0.0f;
				float3 auraColor = dangerTint / max(max(dangerTint.r, dangerTint.g), max(dangerTint.b, 1.0e-4f));

				// Auraの中心には光源のモデル自身(花など)が立っている。
				// 中心を塗ると、そのモデルだけが白く飛んで材質の色が読めなくなる。
				// 中心へ穴を開け、モデルの「周囲」だけを薄く染めるリング状にする。
				float centerHole = smoothstep(0.0f, 0.26f, normalizedDistance);

				if (fantasyVeil)
				{
					float veil = pow(saturate(1.0f - normalizedDistance), 1.18f) * centerHole;
					float ringCoord = (normalizedDistance - 0.44f) / 0.24f;
					float pearlRing = exp2(-ringCoord * ringCoord * 2.1f);
					float drift = 0.92f + 0.08f * sin(
						timeSec * 1.7f + dot(worldPos.xz, float2(0.37f, -0.29f)));
					float shimmerAmount = saturate(zone.hazeStrength);
					float shimmer = lerp(1.0f - shimmerAmount * 0.24f, 1.0f, hazeNoise) * drift;
					// リング側を主役にして、幻想的な薄い光の輪として見せる。
					profile = saturate(veil * 0.14f + pearlRing * 0.34f) * shimmer;

					// わずかな偏光感。距離ではなく時間だけで色を揺らす。
					float hueWave = 0.5f + 0.5f * sin(timeSec * 0.73f + 1.2f);
					auraColor = lerp(auraColor, auraColor.zxy, 0.10f * hueWave);
				}
				else if (coreAura)
				{
					// 中心の芯ではなく、モデルの足元を囲む内側のリングにする。
					float coreCoord = (normalizedDistance - 0.30f) / 0.20f;
					profile = exp2(-coreCoord * coreCoord * 2.2f) * centerHole;
				}
				else
				{
					float radial = pow(saturate(1.0f - normalizedDistance), 1.70f);
					float halo = pow(saturate(1.0f - normalizedDistance), 0.75f) * 0.08f;
					profile = (radial * 0.72f + halo) * centerHole;
				}

				float blendWeight = saturate(zone.strength * profile * (fantasyVeil ? 0.72f : 0.58f));
				float3 chromaScale = lerp(
					float3(1.0f, 1.0f, 1.0f),
					float3(0.86f, 0.86f, 0.86f) + auraColor * 0.18f,
					blendWeight);
				result *= chromaScale;

				// Bloomへ渡す発光はごく小さく制限し、花と地面の色を読み取れるようにする。
				float emission = min(zone.strength * profile * 0.035f, fantasyVeil ? 0.035f : 0.055f);
				result += auraColor * emission;
			}
			else
			{
				// 危険光は範囲内を一定の明るさにし、枠と判定範囲を一致させる。
				result += dangerTint * zone.strength
					* (attenuation * 0.86f + edgeBand * 0.34f + boundaryHaze * 0.24f);
			}
		}
		else
		{
			float shadowStrength = saturate(-zone.strength);
			float darkness = saturate(shadowStrength * attenuation);
			float3 safeTint = saturate(max(zone.color, float3(0.004f, 0.006f, 0.012f)));

			// Zoneの中心には、この影を生んでいる光源(花)が立っている。
			// 中心まで暗転させると花自身が黒く潰れるので、小さな抜けを作る。
			// 「花は光り、その周りを影が覆う」という見え方になる。
			darkness *= smoothstep(0.16f, 0.36f, normalizedDistance);

			// 影ライトはZone内部を均一に強く暗くする。材質の形だけは残し、青白く発光させない。
			float retain = lerp(0.16f, 0.025f, shadowStrength);
			float3 shadowTarget = result * retain + safeTint * 0.004f;
			result = lerp(result, shadowTarget, darkness);

			// もやは境界の立体感だけに使い、範囲そのものをぼかさない。
			result += safeTint
				* (boundaryHaze * 0.14f + edgeBand * 0.05f)
				* shadowStrength;
		}

		// Safe / DangerのGameplay範囲と完全に同じSDFから、独立した境界アウトラインを描く。
		// edgeEmphasis<0 はGlow/Aura用なので、正値のZoneだけを線表示する。
		if (!radialAura && zone.edgeEmphasis > 1.0e-4f)
		{
			float outlineMask = ComputeZoneBoundaryOutlineMask(normalizedDistance, boundaryWidth);
			float outlineAmount = saturate(outlineMask * zone.edgeEmphasis * 1.15f);
			if (outlineAmount > 1.0e-5f)
			{
				float3 outlineTint;
				if (zone.strength < 0.0f)
				{
					// Safeは通常影のアウトラインと同じ系統の青で統一する。
					outlineTint = float3(0.055f, 0.34f, 1.0f);
				}
				else
				{
					// Dangerは光源色を保ちつつ、暗い赤でも輪郭が読める最低輝度を持たせる。
					outlineTint = max(zone.color, float3(0.92f, 0.12f, 0.035f));
					outlineTint /= max(max(outlineTint.r, outlineTint.g), max(outlineTint.b, 1.0e-4f));
				}

				float sourceLuma = max(dot(result, float3(0.2126f, 0.7152f, 0.0722f)), 0.025f);
				float3 outlineTarget = result * 0.30f + outlineTint * (0.14f + sourceLuma * 0.30f);
				result = lerp(result, outlineTarget, outlineAmount);
			}
		}
	}
	return max(result, 0.0f);
}

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

static const float PI = 3.14159265359f;

float3 SafeNormalize(float3 v)
{
	float len2 = dot(v, v);
	return (len2 > 1.0e-8f) ? v * rsqrt(len2) : float3(0.0f, 1.0f, 0.0f);
}


float Hash12Deferred(float2 p)
{
	float3 p3 = frac(float3(p.x, p.y, p.x) * 0.1031f);
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.x + p3.y) * p3.z);
}

float2 Hash22Deferred(float2 p)
{
	float3 p3 = frac(float3(p.x, p.y, p.x) * float3(0.1031f, 0.1030f, 0.0973f));
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.xx + p3.yz) * p3.zy);
}

float ValueNoise2DDeferred(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	float2 u = f * f * (3.0f - 2.0f * f);
	float a = Hash12Deferred(i);
	float b = Hash12Deferred(i + float2(1.0f, 0.0f));
	float c = Hash12Deferred(i + float2(0.0f, 1.0f));
	float d = Hash12Deferred(i + float2(1.0f, 1.0f));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm4Deferred(float2 p)
{
	float v = 0.0f;
	float a = 0.50f;
	v += ValueNoise2DDeferred(p) * a;
	p = p * 2.03f + float2(17.13f, 7.91f); a *= 0.50f;
	v += ValueNoise2DDeferred(p) * a;
	p = p * 2.07f + float2(-11.47f, 19.21f); a *= 0.50f;
	v += ValueNoise2DDeferred(p) * a;
	p = p * 2.11f + float2(31.59f, -5.37f); a *= 0.50f;
	v += ValueNoise2DDeferred(p) * a;
	return saturate(v / 0.9375f);
}

float2 WaterSparkleDomainWarpDeferred(float2 p)
{
	float2 largeWarp = float2(Fbm4Deferred(p * 0.18f + float2(0.17f, -0.11f)), Fbm4Deferred(p * 0.21f + float2(-0.09f, 0.21f))) - 0.5f;
	float2 smallWarp = float2(Fbm4Deferred(p * 0.74f + float2(-0.71f, 0.38f)), Fbm4Deferred(p * 0.68f + float2(0.46f, -0.59f))) - 0.5f;
	return p + largeWarp * 3.2f + smallWarp * 0.85f;
}

float WaterSparkleHeightDeferred(float2 worldXZ, float worldScale)
{
	float scale = max(worldScale, 0.1f);
	float2 p = worldXZ * scale * 0.045f;
	float2 q = WaterSparkleDomainWarpDeferred(p);
	float surfaceNoise = (Fbm4Deferred(q * 0.35f) - 0.5f) * 1.7f;
	float h0 = sin(dot(q, float2(0.86f, 0.51f)) * 1.00f + surfaceNoise);
	float h1 = sin(dot(q, float2(-0.27f, 0.96f)) * 1.83f + 1.9f - surfaceNoise * 0.55f);
	float h2 = sin(dot(q, float2(0.37f, 0.93f)) * 2.74f + 3.1f + surfaceNoise * 0.35f);
	float h3 = sin(dot(q, float2(0.98f, -0.19f)) * 4.55f + 0.4f);
	float chop = (Fbm4Deferred(q * 2.35f + float2(0.15f, -0.11f)) - 0.5f) * 0.28f;
	return h0 * 0.36f + h1 * 0.27f + h2 * 0.20f + h3 * 0.11f + chop;
}

float WaterSparkleCellLayerDeferred(float2 p, float cellScale)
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
			float rnd = Hash12Deferred(cell);
			float density = step(0.48f, rnd);
			float2 center = Hash22Deferred(cell + 23.71f) * 0.82f + 0.09f;
			float2 d = (float2((float)x, (float)y) + center) - f;
			float anisotropy = lerp(0.55f, 1.65f, Hash12Deferred(cell + 5.13f));
			d *= float2(anisotropy, 1.0f / max(anisotropy, 0.2f));
			float dist = length(d);
			float radius = lerp(6.5f, 13.5f, Hash12Deferred(cell + 41.9f));
			float glint = pow(saturate(1.0f - dist * radius), lerp(5.0f, 14.0f, rnd)) * density;
			result = max(result, glint);
		}
	}

	return result;
}

float WaterSparkleMaskDeferred(float2 worldXZ, float worldScale)
{
	float scale = max(worldScale, 0.1f);
	float2 p = worldXZ * scale * 0.045f;
	float2 q = WaterSparkleDomainWarpDeferred(p);
	float h = WaterSparkleHeightDeferred(worldXZ, scale) * 0.5f + 0.5f;
	float crests = pow(saturate((h - 0.50f) * 1.85f), 2.2f);
	float breakup = smoothstep(0.28f, 0.92f, Fbm4Deferred(q * 0.90f));
	float fineBreakup = 0.35f + 0.65f * Fbm4Deferred(q * 3.25f + float2(-0.27f, 0.19f));
	float cellsA = WaterSparkleCellLayerDeferred(q, 1.35f);
	float cellsB = WaterSparkleCellLayerDeferred(q + float2(19.37f, -7.41f), 3.65f) * 0.55f;
	return saturate(max(crests * breakup * fineBreakup, saturate(cellsA + cellsB)));
}

float3 ComputeDeferredWaterSparkle(float3 worldPos, float3 N, float3 V, float3 L, float3 sunColor, float intensity, float roughness)
{
	if (intensity <= 1.0e-4f)
		return 0.0f;

	float3 H = SafeNormalize(V + L);
	float ndl = saturate(dot(N, L));
	float ndv = saturate(dot(N, V));
	float ndh = saturate(dot(N, H));
	float worldScale = lerp(18.0f, 40.0f, saturate(intensity * 0.25f));
	float sharpness = lerp(56.0f, 140.0f, saturate(intensity * 0.25f));
	float mask = WaterSparkleMaskDeferred(worldPos.xz, worldScale);
	float specPower = max(sharpness * lerp(1.0f, 0.40f, saturate(roughness * 8.0f)), 8.0f);
	float sunLine = pow(ndh, specPower);
	float grazingBoost = lerp(0.72f, 1.28f, pow(saturate(1.0f - ndv), 1.6f));
	float sparkle = min(mask * sunLine * ndl * grazingBoost * intensity, 8.0f);
	float3 sun = max(sunColor, float3(0.85f, 0.86f, 0.88f));
	return sun * sparkle;
}

float3 DecodeNormalVS(float4 nr)
{
	return SafeNormalize(nr.xyz * 2.0f - 1.0f);
}

float3 ViewToWorldDir(float3 v)
{
	return SafeNormalize(mul(v, transpose((float3x3)mView)));
}

float3 WorldToViewDir(float3 v)
{
	return SafeNormalize(mul(v, (float3x3)mView));
}

float2 ProjectViewToUV(float3 viewPos, out bool onScreen)
{
	float4 clip = mul(float4(viewPos, 1.0f), mProj);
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

float3 ViewToWorldPos(float3 viewPos)
{
	return CamPos + mul(viewPos, transpose((float3x3)mView));
}

float3 ReconstructViewPos(float2 uv, float depth)
{
	float2 ndc;
	ndc.x = uv.x * 2.0f - 1.0f;
	ndc.y = (1.0f - uv.y) * 2.0f - 1.0f;
	float4 clip = float4(ndc, depth, 1.0f);
	float4 view = mul(clip, mProjInv);
	return view.xyz / max(view.w, 1.0e-6f);
}

float DistributionGGX(float3 N, float3 H, float roughness)
{
	float a = roughness * roughness;
	float a2 = a * a;
	float NdotH = saturate(dot(N, H));
	float NdotH2 = NdotH * NdotH;
	float denom = (NdotH2 * (a2 - 1.0f) + 1.0f);
	return a2 / max(PI * denom * denom, 1.0e-6f);
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
	float r = roughness + 1.0f;
	float k = (r * r) / 8.0f;
	return NdotV / max(NdotV * (1.0f - k) + k, 1.0e-6f);
}

float GeometrySmith(float3 N, float3 V, float3 L, float roughness)
{
	return GeometrySchlickGGX(saturate(dot(N, V)), roughness) * GeometrySchlickGGX(saturate(dot(N, L)), roughness);
}

float DielectricF0FromIOR(float ior)
{
	ior = clamp(ior, 1.0f, 3.0f);
	float f = (ior - 1.0f) / max(ior + 1.0f, 1.0e-4f);
	return saturate(f * f);
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
	return F0 + (1.0f - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
	return F0 + (max(float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness), F0) - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float3 SampleAnalyticEnvironment(float3 dir)
{
	float t = dir.y * 0.5f + 0.5f;
	float3 lower = lerp(gEnvironmentGroundColor.rgb, gEnvironmentHorizonColor.rgb, saturate(t * 2.0f));
	float3 upper = lerp(gEnvironmentHorizonColor.rgb, gEnvironmentZenithColor.rgb, saturate((t - 0.5f) * 2.0f));
	return (t < 0.5f ? lower : upper) * gEnvironmentExposure;
}

float DeferredWaterLuma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 SampleDeferredWaterSkyCoherentEnvironment(float3 dir)
{
	float3 env = SampleAnalyticEnvironment(dir);

	float skyBlend = saturate(gTimeOfDayParams.x);
	if (skyBlend <= 0.0001f)
		return env;

	dir = normalize(dir);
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

float3 BuildDeferredWaterTint(float3 baseColor)
{
	float3 skyPalette = SampleDeferredWaterSkyCoherentEnvironment(float3(0.0f, 0.48f, 0.88f));
	float3 deepBlue = max(skyPalette * float3(0.22f, 0.42f, 0.88f), float3(0.018f, 0.105f, 0.220f));
	deepBlue = lerp(deepBlue, float3(0.026f, 0.130f, 0.260f), 0.35f);
	return lerp(baseColor, deepBlue, 0.58f);
}

float2 ApproximateBRDF(float NdotV, float roughness)
{
	const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
	const float4 c1 = float4( 1.0f,  0.0425f,  1.040f, -0.040f);
	float4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
	return float2(-1.04f, 1.04f) * a004 + r.zw;
}

float3 RotateEnvironmentY(float3 dir)
{
	float s, c;
	sincos(gIblRotationY, s, c);
	return float3(c * dir.x + s * dir.z, dir.y, -s * dir.x + c * dir.z);
}

float SpecularOcclusion(float NdotV, float ao, float roughness)
{
	return saturate(pow(NdotV + ao, exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);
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
		float3 irradiance = gIrradianceMap.Sample(gLinearClamp, mapN).rgb * gEnvironmentExposure;
		float3 diffuse = irradiance * baseColor * gIblDiffuseStrength;

		float3 R = RotateEnvironmentY(reflect(-V, N));
		float lod = saturate(roughness) * max(gPbrMaxReflectionLod, 1.0f);
		float3 prefilteredColor = gPrefilteredEnvMap.SampleLevel(gLinearClamp, R, lod).rgb * gEnvironmentExposure;
		float2 envBRDF = gBrdfLut.Sample(gLinearClamp, float2(NdotV, roughness)).rg;
		float3 specularTerm = max(F * envBRDF.x + envBRDF.y, float3(0.0f, 0.0f, 0.0f));
		float specOcc = SpecularOcclusion(NdotV, ao, roughness);
		float3 specular = prefilteredColor * specularTerm * gIblSpecularStrength * specOcc;

		float cc = saturate(clearcoat);
		if (cc > 1.0e-4f)
		{
			float ccRoughness = max(roughness * 0.35f, 0.035f);
			float3 ccR = RotateEnvironmentY(reflect(-V, N));
			float ccLod = ccRoughness * max(gPbrMaxReflectionLod, 1.0f);
			float3 ccEnv = gPrefilteredEnvMap.SampleLevel(gLinearClamp, ccR, ccLod).rgb * gEnvironmentExposure;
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
		float fallbackSpecOcc = SpecularOcclusion(NdotV, ao, fallbackRoughness);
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
	float specOcc = SpecularOcclusion(NdotV, ao, iblRoughness);
	float grazing = pow(saturate(1.0f - NdotV), 4.0f);
	float grazingDamp = lerp(1.0f, 0.58f, grazing * (1.0f - metallic));
	float3 specular = prefilteredColor * specularTerm * gIblSpecularStrength * specOcc * grazingDamp;
	float cc = saturate(clearcoat);
	if (cc > 1.0e-4f)
	{
		float3 ccEnv = SampleAnalyticEnvironment(reflect(-V, N));
		float3 ccF = FresnelSchlick(NdotV, float3(0.04f, 0.04f, 0.04f));
		specular += ccEnv * ccF * cc * gIblSpecularStrength;
	}
	float3 transmissionEnv = SampleAnalyticEnvironment(-V) * baseColor * transmission;

	return kD * diffuse * ao + specular + transmissionEnv;
}

// キャラクターとして描くモデル（cmp_ModelRenderer.suppressShadowOutline）の目印。
// 影の境界線を描かず、ComputeCharacterLight で体全体を照らす。
// sys_RenderTransform.cpp が受影強度を 0.98 にして描く。通常のモデルは 1.0 か 0.0 なので区別できる。
bool IsShadowOutlineExemptReceiver(float receiveStrength)
{
	return receiveStrength > 0.95f && receiveStrength < 0.995f;
}

int ContactShadowDebugMode()
{
	int mode = (int)floor(gShadowContactParams2.y + 0.5f);
	return min(7, max(0, mode));
}

float ContactShadowDistanceFade(float viewDepth)
{
	float fadeDistance = max(gShadowContactParams2.x, 1.0f);
	float fadeStart = max(fadeDistance * 0.45f, fadeDistance - 65.0f);
	return 1.0f - smoothstep(fadeStart, fadeDistance, viewDepth);
}

float ContactShadowUserStrength()
{
	return clamp(gShadowContactParams.y, 0.0f, 1.60f);
}

float ContactShadowIndirectStrength()
{
	return clamp(gShadowContactParams2.z, 0.0f, 0.25f);
}

float ContactShadowContrast()
{
	return clamp(gShadowContactParams2.w, 0.55f, 1.80f);
}

bool IsDynamicDeformShadowSuppressedReceiver(float materialValid)
{
	// Lit_PS.hlsl が Material.a=0.50～0.90 に詰めた波/水面系の動的メッシュ変形レシーバー。
	// Contact Shadow と通常シャドウの自己干渉をこの面だけ止めるためのGBuffer内マーカー。
	// 値の範囲内に水面キラキラ強度も軽くエンコードする。
	return (materialValid > 0.50f && materialValid < 0.90f);
}

float ComputeDirectionalContactHit(float3 centerViewPos, float3 centerWorld, float3 N, float3 lightDirWorld, float userRayLength, float thicknessBase, float normalFade, float distanceFade)
{
	float3 Lvs = WorldToViewDir(lightDirWorld);
	float maxHit = 0.0f;

	float bias = max(gShadowBias * 5.0f, 0.0020f);

	[unroll]
	for (int i = 1; i <= 18; ++i)
	{
		float u = (float)i / 18.0f;
		float t = u * u;
		float3 rayPos = centerViewPos + Lvs * (bias + userRayLength * t);
		if (rayPos.z <= 0.0f)
			continue;

		bool onScreen;
		float2 suv = ProjectViewToUV(rayPos, onScreen);
		if (!onScreen)
			continue;

		float edge = min(min(suv.x, 1.0f - suv.x), min(suv.y, 1.0f - suv.y));
		float edgeFade = saturate(edge * 100.0f);
		if (edgeFade <= 1.0e-4f)
			continue;

		float sceneDepth = gDepth.SampleLevel(gPointClamp, suv, 0).r;
		if (sceneDepth >= 0.999999f)
			continue;

		float3 scenePos = ReconstructViewPos(suv, sceneDepth);
		float3 sceneWorld = ViewToWorldPos(scenePos);
		float dz = rayPos.z - scenePos.z;

		float thickness = thicknessBase * lerp(1.00f, 2.65f, u) + centerViewPos.z * 0.00030f;

		float3 deltaWorld = sceneWorld - centerWorld;
		float receiverLift = dot(deltaWorld, N);
		float lateral = length(deltaWorld - N * receiverLift);

		float minLift = max(0.0030f, thicknessBase * 0.045f);
		float maxLift = max(userRayLength * 0.75f, 0.080f);
		float maxLateral = max(userRayLength * 0.55f, 0.060f);

		if (dz > -thickness * 0.28f && dz < thickness && receiverLift > minLift && receiverLift < maxLift && lateral < maxLateral)
		{
			float rayWeight = pow(saturate(1.0f - u), 0.70f);
			float depthWeight = pow(saturate(1.0f - abs(dz) / max(thickness, 1.0e-4f)), 0.65f);
			float liftIn = smoothstep(minLift, minLift + max(thicknessBase * 1.55f, 0.016f), receiverLift);
			float liftOut = 1.0f - smoothstep(maxLift * 0.68f, maxLift, receiverLift);
			float lateralW = 1.0f - smoothstep(maxLateral * 0.52f, maxLateral, lateral);
			float hit = rayWeight * depthWeight * liftIn * liftOut * lateralW * edgeFade * normalFade * distanceFade;
			maxHit = max(maxHit, hit);
		}
	}

	return saturate(maxHit);
}


float SampleLocalContactOffset(float2 centerUv, float3 centerViewPos, float3 centerWorld, float3 N, float userRayLength, float thicknessBase, float2 dir, float pixelRadius)
{
	float2 suv = centerUv + dir * InvRenderSize * pixelRadius;
	if (suv.x <= 0.0f || suv.x >= 1.0f || suv.y <= 0.0f || suv.y >= 1.0f)
		return 0.0f;

	float sceneDepth = gDepth.SampleLevel(gPointClamp, suv, 0).r;
	if (sceneDepth >= 0.999999f)
		return 0.0f;

	float3 sampleView = ReconstructViewPos(suv, sceneDepth);
	float3 sampleWorld = ViewToWorldPos(sampleView);
	float3 sampleN = ViewToWorldDir(DecodeNormalVS(gNormalRoughness.SampleLevel(gPointClamp, suv, 0)));

	float3 deltaWorld = sampleWorld - centerWorld;
	float lift = dot(deltaWorld, N);
	float3 lateralVec = deltaWorld - N * lift;
	float lateral = length(lateralVec);

	float normalBreak = 1.0f - saturate(dot(sampleN, N));
	float normalW = smoothstep(0.10f, 0.34f, normalBreak);

	float minLift = max(0.010f, thicknessBase * 0.28f);
	float maxLift = max(0.085f, userRayLength * 0.72f);
	float maxLateral = max(0.095f, userRayLength * 0.60f);

	float liftIn = smoothstep(minLift, minLift + max(thicknessBase * 1.8f, 0.020f), lift);
	float liftOut = 1.0f - smoothstep(maxLift * 0.72f, maxLift, lift);
	float lateralW = 1.0f - smoothstep(maxLateral * 0.42f, maxLateral, lateral);

	float depthJump = abs(sampleView.z - centerViewPos.z);
	float jumpW = smoothstep(max(0.010f, thicknessBase * 0.30f), max(0.050f, thicknessBase * 2.20f), depthJump);

	return saturate(liftIn * liftOut * lateralW * normalW * jumpW);
}

float ComputeLocalContactHit(float2 centerUv, float3 centerViewPos, float3 centerWorld, float3 N, float userRayLength, float thicknessBase, float distanceFade)
{
	float upwardReceiver = smoothstep(0.28f, 0.62f, N.y);
	if (upwardReceiver <= 1.0e-4f)
		return 0.0f;

	float pixelRadius = clamp(3.0f + userRayLength * 7.5f - centerViewPos.z * 0.010f, 2.0f, 9.0f);
	float hit = 0.0f;

	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2( 1.0f,  0.0f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2(-1.0f,  0.0f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2( 0.0f,  1.0f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2( 0.0f, -1.0f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2( 0.7071f,  0.7071f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2(-0.7071f,  0.7071f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2( 0.7071f, -0.7071f), pixelRadius));
	hit = max(hit, SampleLocalContactOffset(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, float2(-0.7071f, -0.7071f), pixelRadius));

	return saturate(hit * upwardReceiver * distanceFade * 0.82f);
}

float ComputeCombinedContactHit(float2 centerUv, float3 centerViewPos, float3 N, float3 lightDirWorld, out float rayHit, out float reservedHit)
{
	rayHit = 0.0f;
	reservedHit = 0.0f;

	if (gShadowContactParams.x < 0.5f || ContactShadowUserStrength() <= 1.0e-5f || centerViewPos.z <= 0.0f)
		return 0.0f;

	float3 centerWorld = ViewToWorldPos(centerViewPos);

	float ndl = saturate(dot(N, lightDirWorld));
	float normalFade = saturate((ndl - 0.010f) / 0.18f);
	float distanceFade = ContactShadowDistanceFade(centerViewPos.z);
	if (normalFade * distanceFade <= 1.0e-4f)
		return 0.0f;

	float userRayLength = clamp(gShadowContactParams.z, 0.03f, 0.95f);
	float rayLength = clamp(centerViewPos.z * 0.018f + userRayLength * 0.88f, 0.045f, userRayLength);
	float thicknessBase = clamp(gShadowContactParams.w, 0.004f, 0.115f);

	rayHit = ComputeDirectionalContactHit(centerViewPos, centerWorld, N, lightDirWorld, rayLength, thicknessBase, normalFade, distanceFade);
	reservedHit = ComputeLocalContactHit(centerUv, centerViewPos, centerWorld, N, userRayLength, thicknessBase, distanceFade);
	return saturate(max(rayHit, reservedHit * 0.85f));
}

float ScreenSpaceContactShadow(float2 centerUv, float3 centerViewPos, float3 N, float3 lightDirWorld)
{
	float rayHit;
	float reservedHit;
	float hit = ComputeCombinedContactHit(centerUv, centerViewPos, N, lightDirWorld, rayHit, reservedHit);
	float occlusion = saturate(pow(saturate(hit), ContactShadowContrast()) * ContactShadowUserStrength());
	return 1.0f - occlusion;
}

// この画素のマスに届きうるライトのビット。StandardShader::UpdateLightTileMasks が毎フレーム作る。
uint LoadLightTileMask(float2 uv)
{
	const uint2 tile = min((uint2)(saturate(uv) * float2(LightTileCountX, LightTileCountY)), uint2(LightTileCountX - 1u, LightTileCountY - 1u));
	const uint index = tile.y * LightTileCountX + tile.x;
	return gLightTileMasks[index >> 2u][index & 3u];
}

float3 ApplyGameLightReadability(float3 sourceColor, float3 worldPos, float3 N, uint lightMask)
{
	float3 result = max(sourceColor, 0.0f);
	[loop]
	while (lightMask != 0u)
	{
		const uint i = firstbitlow(lightMask);
		lightMask &= lightMask - 1u;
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

// ---- 陰影の濃淡づくり（見た目専用。ゲームの日向／影判定には影響しない） ----
//
// マイクロシャドウ: 素材AO（溝・隙間・凹み）を直接光にも効かせる。
//   AOが環境光にしか掛からないと、日向では凹凸がのっぺり消えてしまう。
//   Naughty Dog の手法 (Chan 2018): 光に近い向きほど影は浅く、斜めの光ほど凹みに影が残る。
static const float kMicroShadowStrength = 0.8f;
// ローカルライト（Point/Spot）のホットスポット。
//   照らす範囲の外縁（= ゲームの「光が届く」範囲）は変えず、光源の近くだけを明るくして
//   光だまり → 周囲の暗がり、というグラデーションを作る。0 で従来どおり。
static const float kLocalLightHotspotGain = 1.35f;
static const float kLocalLightHotspotPower = 3.0f;
// 影の色温度。昼間、影の中や太陽に背を向けた面は「空の青」で照らされるため、
// 日向（暖色の太陽光）に対して少し寒色に寄せる。明るさ（輝度）は変えず色相だけを動かす。
static const float kShadowSkyTintStrength = 0.38f;
// 日向と影の差（昼間だけ）。
//   kSunDirectBoost        : 太陽の直接光の倍率。日向をはっきり明るくする。
//   kCastShadowIndirectScale: 落ち影の中の環境光の倍率。小さいほど影が深くなる。
//   kSelfShadowIndirectScale: 太陽に背を向けた面（物の裏側）の環境光の倍率。形の陰影を出す。
// どれも見た目だけ。ゲームの日向／影の判定（ShadowQuery）はシャドウマップを見るので変わらない。
static const float kSunDirectBoost = 1.30f;
static const float kCastShadowIndirectScale = 0.88f;
static const float kSelfShadowIndirectScale = 0.85f;

float ComputeDaylightWeight()
{
	float night = saturate(gTimeOfDayParams.w);
	float sunUp = smoothstep(-0.02f, 0.18f, gTimeOfDayParams.y);
	return sunUp * (1.0f - night);
}

float3 ApplyDaylightShadowDepth(float3 indirect, float shadow, float NdotSun)
{
	float day = ComputeDaylightWeight();
	if (day <= 1.0e-4f)
		return indirect;
	float castScale = lerp(kCastShadowIndirectScale, 1.0f, smoothstep(0.05f, 0.95f, saturate(shadow)));
	float selfScale = lerp(kSelfShadowIndirectScale, 1.0f, smoothstep(-0.25f, 0.45f, NdotSun));
	return indirect * lerp(1.0f, castScale * selfScale, day);
}

float ComputeMicroShadow(float NdotL, float ao)
{
	float aperture = 2.0f * ao * ao;
	float micro = saturate(NdotL + aperture - 1.0f);
	return lerp(1.0f, micro, kMicroShadowStrength);
}

float LocalLightHotspot(float distanceRatio)
{
	float core = pow(saturate(1.0f - distanceRatio), kLocalLightHotspotPower);
	return 1.0f + kLocalLightHotspotGain * core;
}

float3 ApplyShadowSkyTint(float3 indirect, float shadow, float NdotSun)
{
	if (kShadowSkyTintStrength <= 1.0e-4f)
		return indirect;

	float twilight = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float sunUp = smoothstep(-0.02f, 0.18f, gTimeOfDayParams.y);
	// 夕方は空全体が暖色なので弱め、夜は月光の青を既存処理に任せる。
	float day = sunUp * (1.0f - night) * lerp(1.0f, 0.45f, twilight);
	if (day <= 1.0e-4f)
		return indirect;

	// 落ち影 + 太陽に背を向けた面（自己影）。
	float castOcclusion = 1.0f - saturate(shadow);
	float selfOcclusion = 1.0f - smoothstep(0.0f, 0.35f, NdotSun);
	float occlusion = max(castOcclusion, selfOcclusion);

	// HDRIの天頂色と固定の空色を混ぜ、極端なHDRIでも破綻しない色にする。
	const float3 lumaW = float3(0.2126f, 0.7152f, 0.0722f);
	float3 envSky = max(gEnvironmentZenithColor.rgb, 1.0e-4f);
	envSky /= max(dot(envSky, lumaW), 1.0e-4f);
	float3 fixedSky = float3(0.80f, 0.94f, 1.30f);
	fixedSky /= dot(fixedSky, lumaW);
	float3 skyTint = clamp(lerp(fixedSky, envSky, 0.5f), 0.55f, 1.55f);
	skyTint /= max(dot(skyTint, lumaW), 1.0e-4f);

	return indirect * lerp(float3(1.0f, 1.0f, 1.0f), skyTint, saturate(kShadowSkyTintStrength * occlusion * day));
}

float3 ApplyDirectLighting(float2 centerUv, float3 centerViewPos, float3 baseColor, float3 worldPos, float3 N, float3 V, float metallic, float roughness, float ior, float specularStrength, float clearcoat, float transmission, float shadowReceiveStrength, float ao, uint lightMask, out float localPointShadowVisibility)
{
	localPointShadowVisibility = 1.0f;
	float dielectricF0 = DielectricF0FromIOR(ior) * specularStrength;
	float3 F0 = lerp(float3(dielectricF0, dielectricF0, dielectricF0), baseColor, metallic);
	float3 outCol = 0.0f;
	[loop]
	while (lightMask != 0u)
	{
		const uint i = firstbitlow(lightMask);
		lightMask &= lightMask - 1u;
		PointLight Ls = gLights[i];
		float3 L;
		float att = 1.0f;
		float hotspot = 1.0f;
		if (Ls.range < 0.0f)
		{
			L = -SafeNormalize(Ls.position);
		}
		else
		{
			float3 toL = Ls.position - worldPos;
			float d = length(toL);
			if (d > Ls.range) continue;
			L = toL / max(d, 1.0e-4f);
			float x = saturate(1.0f - d / max(Ls.range, 1.0e-4f));
			att = x * x * ComputeSpotAttenuation(Ls, worldPos);
			if (att <= 1.0e-5f) continue;
			hotspot = LocalLightHotspot(d / max(Ls.range, 1.0e-4f));
		}

		float3 H = SafeNormalize(V + L);
		float NdotL = saturate(dot(N, L));
		float microShadow = ComputeMicroShadow(NdotL, ao);
		float NdotV = saturate(dot(N, V));
		float HdotV = saturate(dot(H, V));
		// Point/Spotはキューブ影、追加平行光は専用スライスの平行投影影を引く。
		// gLights[0] は主平行光で、その影はカスケード側で別に計算するためここでは 1.0。
		float pointVisibility = (Ls.range >= 0.0f)
			? ComputePointShadowVisibility(worldPos, N, Ls)
			: ((i > 0) ? ComputeExtraDirectionalShadowVisibility(worldPos, N, Ls) : 1.0f);
		pointVisibility = lerp(1.0f, pointVisibility, shadowReceiveStrength);
		if (Ls.shadowStrength > 1.0e-4f && (Ls.range >= 0.0f || i > 0))
		{
			// 幾何減衰だけで見ると Range の 1/4 で影の主張が消えてしまい、
			// 明るいライトの影なのに輪郭も濃さも出なかった。
			// 強度込みの到達量で見ることで、目に見えて照らされている範囲では
			// 影も最後まで残る。
			float reach = (Ls.range >= 0.0f) ? ComputeLightReach(Ls, att) : ComputeLightReach(Ls, 1.0f);
			float shadowInfluence = saturate(reach * Ls.shadowStrength * 1.35f);
			localPointShadowVisibility = min(localPointShadowVisibility, lerp(1.0f, pointVisibility, shadowInfluence));
		}
		// 影の到達量（上の reach）は従来の att のまま。ホットスポットは見た目の明るさだけに掛ける。
		float sunBoost = (i == 0 && Ls.range < 0.0f) ? lerp(1.0f, kSunDirectBoost, ComputeDaylightWeight()) : 1.0f;
		float3 radiance = Ls.color * (max(Ls.intensity, 0.0f) * att * hotspot * pointVisibility * microShadow * sunBoost);
		float NDF = DistributionGGX(N, H, roughness);
		float G = GeometrySmith(N, V, L, roughness);
		float3 F = FresnelSchlick(HdotV, F0);
		float3 specular = (NDF * G * F) / max(4.0f * NdotV * NdotL, 1.0e-5f);
		float cc = saturate(clearcoat);
		if (cc > 1.0e-4f)
		{
			float ccRoughness = max(roughness * 0.35f, 0.035f);
			float ccNDF = DistributionGGX(N, H, ccRoughness);
			float ccG = GeometrySmith(N, V, L, ccRoughness);
			float3 ccF = FresnelSchlick(HdotV, float3(0.04f, 0.04f, 0.04f));
			specular += (ccNDF * ccG * ccF) / max(4.0f * NdotV * NdotL, 1.0e-5f) * cc;
		}
		float3 kS = F;
		float3 kD = (1.0f - kS) * (1.0f - metallic) * (1.0f - transmission);
		float directDiffuseBoost = lerp(1.95f, 1.0f, metallic);
		float3 diffuse = kD * baseColor * directDiffuseBoost / PI;
		outCol += (diffuse + specular) * radiance * NdotL;
	}
	return outCol;
}

// ---- 見た目専用の補助ライト（照り返し・リム） ----
//
// 太陽 1 灯だけだと、太陽の当たらない面（物の下側・太陽と反対の側面）が IBL の平板な色だけになり、
// 形が読みにくい。屋外の撮影で使うレフ板・逆光のように、太陽から導いた 2 つの光を足す。
//   - 照り返し: 日向の地面が跳ね返す光。太陽と反対側の斜め下から当たる。
//               上を向いた面（地面）にはほぼ当たらないので、地面に落ちた影の濃さは変わらない。
//   - リム:     太陽の方を向いた時、物の輪郭が細く光る（逆光）。日向だけに出す。
// どちらも gLights へは入れないので、ライト枠（MaxLights）もゲームの日向／影の判定（ShadowJudge）も使わない。
static const float kSunBounceStrength = 0.14f;
// リム（逆光の縁取り）は写実寄りの絵では作り物に見えるため 0（無効）。輪郭を光らせたい時だけ上げる。
static const float kSunRimStrength = 0.0f;
// 環境光（IBL）全体の倍率。小さいほど影と暗部が締まる。
static const float kIndirectScale = 0.74f;

float3 ComputeSunFillLights(float3 albedo, float3 N, float3 V, float3 sunL, float metallic, float ao, float transmission, float directShadow, float shadow)
{
	if (gLightCount <= 0 || gLights[0].range >= 0.0f)
		return 0.0f;
	float3 sunRadiance = max(gLights[0].color, 0.0f) * max(gLights[0].intensity, 0.0f);
	float day = saturate(1.0f - gTimeOfDayParams.w);
	float sunHeight = saturate(sunL.y);
	if (day * sunHeight <= 1.0e-4f)
		return 0.0f;

	float3 diffuseAlbedo = albedo * (1.0f - metallic) * (1.0f - transmission);

	// 照り返し。光源の向きは「太陽と反対の水平方向 + 斜め下」。
	float2 horiz = -sunL.xz;
	float horizLen = length(horiz);
	horiz = (horizLen > 1.0e-4f) ? horiz / horizLen : float2(0.0f, 0.0f);
	float3 bounceL = normalize(float3(horiz.x * 0.85f, -0.55f, horiz.y * 0.85f));
	float bounceNdl = saturate((dot(N, bounceL) + 0.10f) / 1.10f);
	float3 groundAlbedo = saturate(lerp(float3(0.34f, 0.30f, 0.25f), gEnvironmentGroundColor.rgb * 2.0f, 0.35f));
	// 地面が日向でないと照り返しは来ない。高い太陽ほど地面が明るい。
	float3 bounce = diffuseAlbedo * sunRadiance * groundAlbedo * (bounceNdl * sunHeight * kSunBounceStrength * ao);
	// 影の中も少しは照り返しを受けるが、影の読みやすさを優先して弱める。
	bounce *= lerp(0.45f, 1.0f, shadow);

	// リム（逆光）。視線が太陽の方を向くほど、輪郭が明るく縁取られる。
	float NdotV = saturate(dot(N, V));
	float fresnelRim = pow(1.0f - NdotV, 4.0f);
	float backLit = pow(saturate(dot(-V, sunL)), 2.0f);
	float facingSun = saturate(dot(N, sunL) + 0.35f);
	float3 rimColor = lerp(diffuseAlbedo, float3(1.0f, 1.0f, 1.0f), 0.55f);
	float3 rim = sunRadiance * rimColor * (fresnelRim * backLit * facingSun * kSunRimStrength * directShadow);

	return (bounce + rim) * day;
}

// ---- キャラクター用ライト（プレイヤーなど cmp_ModelRenderer.suppressShadowOutline を付けたモデルだけ） ----
//
// 体のすぐ近くに点光源・スポットを置くと、光源に近い頭だけが明るく、体の途中に明るさの境目が出た。
// また床まで照らしてしまい、日陰に立っているのが見えにくくなる。
// そこで、目印の付いたピクセルにだけ、カメラ側から包むように当たる光を足す。
//   キー: カメラ方向 + 少し上から。wrap 付きなので明るさが急に 0 へ落ちる境目が出ない。
//   リム: 輪郭を淡く縁取り、暗い背景から姿を浮かせる。
// 影の中ほど強く、日向では弱める（日向で白飛びさせない）。床や他の物には一切当たらない。
static const float kCharacterKeyStrength = 0.85f;
static const float kCharacterRimStrength = 0.28f;

float3 ComputeCharacterLight(float3 albedo, float3 N, float3 V, float directShadow)
{
	float3 keyL = SafeNormalize(V + float3(0.0f, 0.55f, 0.0f));
	float wrap = saturate((dot(N, keyL) + 0.6f) / 1.6f);
	float inShadow = 1.0f - saturate(directShadow);
	float keyAmount = kCharacterKeyStrength * lerp(0.45f, 1.0f, inShadow);
	float3 key = albedo * float3(1.0f, 0.93f, 0.85f) * (wrap * keyAmount);

	float fresnel = pow(1.0f - saturate(dot(N, V)), 3.0f);
	float3 rim = float3(0.70f, 0.80f, 1.0f) * (fresnel * kCharacterRimStrength * lerp(0.6f, 1.0f, inShadow));
	return key + rim;
}

float4 main(PSInput input) : SV_TARGET
{
	float2 uv = saturate(input.UV);
	float4 material = gMaterial.SampleLevel(gPointClamp, uv, 0);
	if (material.a < 0.5f)
		discard;

	float depth = gDepth.SampleLevel(gPointClamp, uv, 0).r;
	if (depth >= 0.999999f)
		discard;

	float4 albedo = gAlbedo.SampleLevel(gLinearClamp, uv, 0);
	float4 nr = gNormalRoughness.SampleLevel(gPointClamp, uv, 0);
	float3 normalVS = DecodeNormalVS(nr);
	float3 N = ViewToWorldDir(normalVS);
	float roughness = clamp(nr.a, 0.045f, 1.0f);
	float metallic = saturate(material.r);
	float materialAo = saturate(material.b);
	float4 emissiveSample = gEmissive.SampleLevel(gLinearClamp, uv, 0);
	float3 emissive = emissiveSample.rgb;
	float shadowReceiveStrength = saturate(emissiveSample.a);
	float4 pbrExtra = gPbrExtra.SampleLevel(gPointClamp, uv, 0);
	float ior = clamp(pbrExtra.r, 1.0f, 3.0f);
	float specularStrength = saturate(pbrExtra.g);
	float clearcoat = saturate(pbrExtra.b);
	float transmission = saturate(pbrExtra.a);

	float3 viewPos = ReconstructViewPos(uv, depth);
	float3 worldPos = ViewToWorldPos(viewPos);
	float3 V = SafeNormalize(CamPos - worldPos);

	const bool dynamicDeformShadowSuppressedReceiver = IsDynamicDeformShadowSuppressedReceiver(material.a);
	// 凹凸を含まない面の向き。隣の画素との位置の差から求める。
	float3 faceN = SafeNormalize(cross(ddx(worldPos), ddy(worldPos)));
	faceN = (dot(faceN, V) < 0.0f) ? -faceN : faceN;
	float faceShadow = 1.0f;
	float shadow = lerp(1.0f, ComputeShadow(worldPos, N, faceN, faceShadow), shadowReceiveStrength);
	faceShadow = lerp(1.0f, faceShadow, shadowReceiveStrength);
	float3 mainLightDir = (gLightCount > 0 && gLights[0].range < 0.0f) ? -SafeNormalize(gLights[0].position) : SafeNormalize(float3(0.4f, 0.8f, -0.4f));
	float contactRayHit = 0.0f;
	float contactReservedHit = 0.0f;
	float contactHit = dynamicDeformShadowSuppressedReceiver ? 0.0f : ComputeCombinedContactHit(uv, viewPos, N, mainLightDir, contactRayHit, contactReservedHit);
	float contactOcclusion = dynamicDeformShadowSuppressedReceiver ? 0.0f : saturate(pow(saturate(contactHit), ContactShadowContrast()) * ContactShadowUserStrength() * shadowReceiveStrength);
	float contactShadow = 1.0f - contactOcclusion;
	float directShadow = dynamicDeformShadowSuppressedReceiver ? shadow : min(shadow, contactShadow);

	int shadowDebug = ContactShadowDebugMode();
	if (shadowDebug == 1)
	{
		float m = saturate(contactOcclusion * 4.0f);
		return float4(m, m, m, 1.0f);
	}
	if (shadowDebug == 2)
	{
		float m = saturate(contactRayHit * 5.0f);
		return float4(m, m, m, 1.0f);
	}
	if (shadowDebug == 3)
	{
		float m = saturate(contactReservedHit * 5.0f);
		return float4(m, m, m, 1.0f);
	}
	if (shadowDebug == 4)
	{
		float m = directShadow;
		return float4(m, m, m, 1.0f);
	}
	if (shadowDebug == 5)
	{
		float d = saturate(contactOcclusion * 7.0f);
		return float4(d, d * 0.45f, 0.0f, 1.0f);
	}
	if (shadowDebug == 6) return float4(shadow, shadow, shadow, 1.0f);
	if (shadowDebug == 7)
	{
		float valid = (depth < 0.999999f) ? 1.0f : 0.0f;
		return float4(valid, valid, valid, 1.0f);
	}

	float3 ibl = ComputeIBL(albedo.rgb, N, V, metallic, roughness, materialAo, ior, specularStrength, clearcoat, transmission);
	// 写実寄り: 環境光を全体に少し絞り、影の黒を締める（ambientFloor は以前 0.16）。
	ibl *= kIndirectScale;
	float3 ambientFloor = gAmbientColor * albedo.rgb * materialAo * 0.08f * (1.0f - transmission);
	float localPointShadowVisibility = 1.0f;
	const uint lightTileMask = LoadLightTileMask(uv);
	float3 direct = ApplyDirectLighting(uv, viewPos, albedo.rgb, worldPos, N, V, metallic, roughness, ior, specularStrength, clearcoat, transmission, shadowReceiveStrength, materialAo, lightTileMask, localPointShadowVisibility);
	float indirectVisibility = ComputeEnvironmentIndirectShadowVisibility(shadow);

	float contactIndirect = saturate(1.0f - contactOcclusion * ContactShadowIndirectStrength());
	float3 indirect = (ibl + ambientFloor) * indirectVisibility * contactIndirect;
	if (!dynamicDeformShadowSuppressedReceiver)
	{
		float NdotSun = dot(N, mainLightDir);
		indirect = ApplyDaylightShadowDepth(indirect, directShadow, NdotSun);
		indirect = ApplyShadowSkyTint(indirect, directShadow, NdotSun);
	}
	float3 color = indirect + direct * directShadow + emissive;
	const bool characterReceiver = IsShadowOutlineExemptReceiver(shadowReceiveStrength);
	if (characterReceiver)
	{
		// 壁の影の縁が体を横切ると、体の途中にくっきり明るさの境目が出る。
		// キャラクターだけは影の中でも直接光を 55% 残し、日向側を少し抑えて差を縮め、残りをキャラクター用ライトで補う。
		float characterShadow = lerp(0.55f, 1.0f, directShadow) * 0.85f;
		color = indirect + direct * characterShadow + emissive;
		color += ComputeCharacterLight(albedo.rgb, N, V, directShadow);
	}
	if (!dynamicDeformShadowSuppressedReceiver)
		color += ComputeSunFillLights(albedo.rgb, N, V, mainLightDir, metallic, materialAo, transmission, directShadow, shadow) * contactIndirect;

	if (dynamicDeformShadowSuppressedReceiver)
	{
		// Keep CSM readable on mesh-split water. Environment/reflection energy is reduced inside shadow.
		float3 waterTint = BuildDeferredWaterTint(albedo.rgb);
		float3 reflectedSky = SampleDeferredWaterSkyCoherentEnvironment(reflect(-V, N));
		float fresnel = pow(saturate(1.0f - dot(N, V)), 5.0f);
		float luma = DeferredWaterLuma(color);
		float waterShadowVisibility = lerp(0.38f, 1.0f, directShadow);
		float3 balancedWater = color * lerp(0.64f, 0.82f, directShadow)
			+ waterTint * (0.10f + luma * 0.24f) * waterShadowVisibility
			+ reflectedSky * (0.035f + fresnel * 0.12f) * waterShadowVisibility;
		color = lerp(color, balancedWater, 0.34f);
	}

	if (dynamicDeformShadowSuppressedReceiver && material.a < 0.855f)
	{
		// Lit_PS が 0.86→0.56 に詰めた sparkle 強度を復元する。
		// 0.86 付近は「動的変形だがキラキラ無し」として扱う。
		float encodedSparkle = saturate((0.86f - material.a) / 0.30f);
		float waterSparkleIntensity = encodedSparkle * 6.0f;
		float3 sunCol = max(gSkySunColor.rgb, float3(0.85f, 0.86f, 0.88f));
		color += ComputeDeferredWaterSparkle(worldPos, N, V, mainLightDir, sunCol, waterSparkleIntensity, roughness) * lerp(0.12f, 1.0f, directShadow);
	}

	if (dynamicDeformShadowSuppressedReceiver)
	{
		// Mesh-split/deformed water receives CSM after reflection/transmission are composed.
		// This prevents the bright sky reflection from erasing the visible cast shadow.
		float waterShadowOcclusion = saturate((1.0f - directShadow) / max(gShadowStrength, 0.05f));
		float waterShadowMultiplier = lerp(1.0f, 0.34f, waterShadowOcclusion);
		color *= waterShadowMultiplier;
	}

	float mainNdl = saturate(dot(N, mainLightDir));
	// 太陽の影だけでなく cmp_Light / cmp_GameLightEmitter が落とす影も同じ処理へ通す。
	// ここを通さないと局所ライトの影は「そのライトの寄与が減るだけ」で、
	// 環境光に埋もれて薄く、ゲームプレイ用のアウトラインも出なかった。
	float readabilityShadow = min(shadow, localPointShadowVisibility);
	float outlineShadow = min(faceShadow, localPointShadowVisibility);
	// 物の輪郭では faceN が隣の物との差で乱れるので、凹凸込みの N からも大きく外れない範囲に抑える。
	float upFacing = min(faceN.y, N.y + 0.35f);
	color = ApplyEnvironmentShadowReadability(
		color, albedo.rgb, readabilityShadow, mainNdl, worldPos, outlineShadow, fwidth(outlineShadow),
		characterReceiver ? -1.0f : upFacing);
	color = ApplyGameLightReadability(color, worldPos, N, lightTileMask & gLightTileParams.x);
	color = ApplyLocalEnvironmentZones(color, worldPos);
	return float4(color, albedo.a);
}
