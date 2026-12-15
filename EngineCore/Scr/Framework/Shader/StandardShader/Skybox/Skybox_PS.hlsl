#include "../../inc_ShaderHeader.hlsli"

TextureCube g_environmentCube : register(t7);
SamplerState g_sampClamp : register(s3);

struct PSIn
{
	float4 pos : SV_POSITION;
	float2 ndc : TEXCOORD0;
};

float3 RotateEnvironmentY(float3 dir)
{
	float s, c;
	sincos(gIblRotationY, s, c);
	return float3(c * dir.x + s * dir.z, dir.y, -s * dir.x + c * dir.z);
}

float3 SafeNormalize(float3 v, float3 fallback)
{
	float len2 = dot(v, v);
	return (len2 > 1.0e-12f) ? v * rsqrt(len2) : fallback;
}

float2 BuildStableNdc(PSIn input)
{
	if (InvRenderSize.x <= 0.0f || InvRenderSize.y <= 0.0f)
		return input.ndc;

	float2 ndc;
	ndc.x = input.pos.x * InvRenderSize.x * 2.0f - 1.0f;
	ndc.y = 1.0f - input.pos.y * InvRenderSize.y * 2.0f;

	float2 jitterNdc = float2(
		CurrJitterPixels.x * InvRenderSize.x * 2.0f,
	   -CurrJitterPixels.y * InvRenderSize.y * 2.0f);
	return ndc - jitterNdc;
}

float Hash12(float2 p)
{
	float3 p3 = frac(float3(p.x, p.y, p.x + p.y) * 0.1031f);
	p3 += dot(p3, p3.yzx + 33.33f);
	return frac((p3.x + p3.y) * p3.z);
}

float Noise2D(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	f = f * f * (3.0f - 2.0f * f);

	float a = Hash12(i);
	float b = Hash12(i + float2(1.0f, 0.0f));
	float c = Hash12(i + float2(0.0f, 1.0f));
	float d = Hash12(i + float2(1.0f, 1.0f));
	return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float2 BuildSkyCloudUv(float3 dir)
{
	float denom = max(0.34f, dir.y + 0.58f);
	return dir.xz / denom;
}

float2 GetCloudWind()
{
	float2 w = gSkyCloudMotion.yz;
	float len2 = dot(w, w);
	return (len2 > 1.0e-8f) ? w * rsqrt(len2) : normalize(float2(0.85f, 0.30f));
}

float2 AnimateCloudUv(float2 uv, float layerScale, float layerSpeed)
{
	float timeSec = gSkyCloudMotion.x;
	float2 wind = GetCloudWind();
	float speed = gSkyCloudMotion.w;
	return uv * layerScale + wind * (timeSec * speed * layerSpeed);
}

float3 BuildSkyBase(float3 dir, float sunset, float night, float preserveExternalHdri, float cloudiness, float rain)
{
	float upRaw = dir.y;
	float up = saturate(upRaw);
	float down = saturate(-upRaw);
	float horizon = pow(1.0f - saturate(abs(upRaw)), 2.15f);

	// Clear-sky tuning: keep the daytime sky realistically blue instead of aqua/cyan.
	// HDRI still nudges the mood, but the visible sky stays strongly procedural.
	float3 hdriZenithTint = lerp(float3(0.018f, 0.095f, 0.300f), gEnvironmentZenithColor.rgb, 0.22f);
	float3 hdriHorizonTint = lerp(float3(0.105f, 0.185f, 0.430f), gEnvironmentHorizonColor.rgb, 0.18f);

	float3 dayZenith = lerp(float3(0.006f, 0.155f, 0.760f), hdriZenithTint, preserveExternalHdri * 0.16f);
	float3 dayUpper = lerp(float3(0.020f, 0.255f, 0.875f), float3(0.032f, 0.305f, 0.930f), preserveExternalHdri * 0.14f);
	float3 dayHorizon = lerp(float3(0.145f, 0.340f, 0.780f), hdriHorizonTint, preserveExternalHdri * 0.14f);
	float3 dayGround = lerp(float3(0.050f, 0.055f, 0.060f), gEnvironmentGroundColor.rgb, preserveExternalHdri * 0.10f);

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

	float tUpper = saturate(pow(up, 0.36f));
	float tZenith = saturate(pow(up, 1.45f));
	float3 sky = lerp(horizonColor, upper, tUpper);
	sky = lerp(sky, zenith, tZenith);

	float3 below = lerp(horizonColor, ground, saturate(down * 0.90f));
	sky = (upRaw >= 0.0f) ? sky : below;

	float clearAir = saturate(1.0f - cloudiness * 0.50f - rain * 0.35f);
	float clearDay = clearAir * (1.0f - sunset) * (1.0f - night);
	// Use a bluer lift and suppress the pale horizon wash that caused the water-like cyan tone.
	sky += float3(0.010f, 0.050f, 0.230f) * horizon * clearAir * (1.0f - night) * 0.30f;
	sky += float3(0.010f, 0.070f, 0.255f) * tZenith * clearDay * 0.72f;
	sky += float3(0.010f, 0.036f, 0.115f) * saturate((1.0f - up) * up * 4.0f) * clearDay * 0.10f;

	// Gentle clear-sky grading: slightly reduce green and push blue for a more realistic clear noon sky.
	float clearGrade = saturate(clearDay * (0.35f + 0.45f * up));
	sky *= lerp(float3(1.0f, 1.0f, 1.0f), float3(0.94f, 0.97f, 1.07f), clearGrade);

	sky += sunsetHorizon * horizon * sunset * 0.15f;

	// 地平線のかすみ（大気遠近）。実際の晴天は真上だけが深い青で、地平線へ向かうほど
	// 空気の層が厚くなって白っぽく霞む。これが無いと空が「塗った青」に見える。
	float hazeBand = pow(1.0f - saturate(abs(upRaw)), 5.0f);
	float3 hazeColor = lerp(float3(0.56f, 0.64f, 0.76f), float3(1.05f, 0.70f, 0.46f), sunset);
	hazeColor = lerp(hazeColor, float3(0.050f, 0.060f, 0.085f), night);
	float hazeAmount = hazeBand * saturate(0.40f + cloudiness * 0.35f) * (1.0f - night * 0.6f);
	sky = lerp(sky, hazeColor, hazeAmount);
	return sky;
}

struct CloudData
{
	float mask;
	float edge;
	float lighting;
	float ambient;
};

CloudData EvaluateClouds(float3 dir, float3 sunDir, float cloudiness, float rain)
{
	CloudData outData;
	outData.mask = 0.0f;
	outData.edge = 0.0f;
	outData.lighting = 0.0f;
	outData.ambient = 0.0f;

	float coverageWeight = saturate((cloudiness - 0.10f) / 0.90f);
	float rainWeight = saturate(rain);
	if (coverageWeight <= 0.0001f && rainWeight <= 0.0001f)
		return outData;

	float skyOnly = smoothstep(-0.02f, 0.08f, dir.y);
	if (skyOnly <= 0.0001f)
		return outData;

	float horizonFade = lerp(smoothstep(-0.05f, 0.10f, dir.y), 1.0f, saturate(coverageWeight * 0.65f + rainWeight * 0.85f));
	float2 uv = BuildSkyCloudUv(dir);

	float2 warp = float2(
		Noise2D(AnimateCloudUv(uv, 0.22f, 0.25f) + float2(11.7f, 4.2f)),
		Noise2D(AnimateCloudUv(uv, 0.22f, 0.20f) + float2(29.3f, 17.1f)));
	uv += (warp - 0.5f) * lerp(0.26f, 0.10f, rainWeight);

	float base = Noise2D(AnimateCloudUv(uv, 0.52f, 0.55f) + float2(3.1f, 9.2f));
	float mid  = Noise2D(AnimateCloudUv(uv, 1.05f, 0.95f) + float2(21.4f, 7.8f));
	float fine = Noise2D(AnimateCloudUv(uv, 2.25f, 1.65f) + float2(40.2f, 31.5f));

	float puff = base * 0.49f + mid * 0.34f + fine * 0.17f;
	float detailed = saturate(puff + (fine - 0.5f) * 0.24f);
	float billow = saturate((base - 0.42f) * 1.35f + (mid - 0.48f) * 0.95f + (fine - 0.50f) * 0.42f);
	float towering = saturate(detailed * 0.62f + billow * 0.58f);

	float overcast = smoothstep(0.62f, 0.98f, coverageWeight + rainWeight * 0.22f);
	float coverageThreshold = lerp(0.92f, 0.43f, coverageWeight);
	coverageThreshold = lerp(coverageThreshold, 0.34f, rainWeight * 0.75f);
	float coverageSoftness = lerp(0.036f, 0.13f, coverageWeight);
	coverageSoftness = lerp(coverageSoftness, 0.22f, rainWeight);

	float fairMask = smoothstep(coverageThreshold, coverageThreshold + coverageSoftness, towering);
	fairMask *= lerp(0.28f, 1.0f, coverageWeight);

	float sheetField = base * 0.74f + mid * 0.26f;
	float sheetMask = smoothstep(0.38f, 0.82f, sheetField) * overcast;

	float mask = max(fairMask, sheetMask);
	mask *= skyOnly * horizonFade;
	mask = saturate(mask);

	float edge = saturate((detailed - coverageThreshold) / max(coverageSoftness, 1.0e-4f));
	edge = saturate(edge * (1.0f - edge) * 4.0f);

	float2 lightDir2 = GetCloudWind();
	float lightStretch = lerp(0.12f, 0.06f, rainWeight);
	float lightHeight = max(0.35f, dir.y + 0.55f);
	float2 lightOffset = lightDir2 * (lightStretch / lightHeight);

	float litBase = Noise2D(AnimateCloudUv(uv + lightOffset, 0.52f, 0.55f) + float2(3.1f, 9.2f));
	float litMid  = Noise2D(AnimateCloudUv(uv + lightOffset, 1.05f, 0.95f) + float2(21.4f, 7.8f));
	float litFine = Noise2D(AnimateCloudUv(uv + lightOffset, 2.25f, 1.65f) + float2(40.2f, 31.5f));
	float litDetailed = saturate(litBase * 0.57f + litMid * 0.31f + litFine * 0.12f + (litFine - 0.5f) * 0.18f);

	float selfShadow = saturate((towering - litDetailed) * 3.1f + 0.46f);
	float topLight = saturate(0.58f + sunDir.y * 0.58f - rainWeight * 0.18f);
	float lighting = saturate(lerp(0.20f, 1.00f, topLight) + selfShadow * 0.72f);
	float ambient = saturate(0.40f + dir.y * 0.42f);

	outData.mask = mask;
	outData.edge = edge * mask;
	outData.lighting = lighting;
	outData.ambient = ambient;
	return outData;
}

float3 ApplyWeatherClouds(float3 dir, float3 sunDir, float3 sky, float sunset, float night, float cloudiness, float rain)
{
	CloudData clouds = EvaluateClouds(dir, sunDir, cloudiness, rain);
	if (clouds.mask <= 0.0001f)
		return sky;

	float coverageWeight = saturate((cloudiness - 0.10f) / 0.90f);
	float rainWeight = saturate(rain);
	float dayAmount = saturate(1.0f - night);

	float3 litCloud = lerp(float3(1.00f, 1.02f, 1.05f), float3(0.74f, 0.79f, 0.86f), coverageWeight);
	litCloud = lerp(litCloud, float3(0.46f, 0.52f, 0.60f), rainWeight);
	litCloud = lerp(litCloud, float3(1.08f, 0.66f, 0.35f), sunset * (1.0f - rainWeight * 0.65f));
	litCloud = lerp(litCloud, float3(0.070f, 0.085f, 0.120f), night);

	float3 shadowCloud = lerp(float3(0.68f, 0.74f, 0.83f), float3(0.36f, 0.41f, 0.49f), coverageWeight);
	shadowCloud = lerp(shadowCloud, float3(0.18f, 0.22f, 0.28f), rainWeight);
	shadowCloud = lerp(shadowCloud, float3(0.035f, 0.048f, 0.072f), night);

	float lightMix = saturate(clouds.lighting * 0.82f + clouds.ambient * 0.18f);
	float3 cloudColor = lerp(shadowCloud, litCloud, lightMix);

	float sunView = saturate(dot(dir, sunDir));
	float silver = clouds.edge * smoothstep(0.90f, 0.998f, sunView) * (1.0f - rainWeight) * dayAmount;
	cloudColor += litCloud * silver * 0.42f;

	float blendStrength = lerp(0.58f, 0.95f, coverageWeight);
	blendStrength = lerp(blendStrength, 0.98f, rainWeight);
	sky = lerp(sky, cloudColor, saturate(clouds.mask * blendStrength));

	float veil = smoothstep(0.72f, 1.0f, coverageWeight + rainWeight * 0.20f);
	veil *= smoothstep(-0.03f, 0.22f, dir.y);
	float3 veilColor = lerp(float3(0.68f, 0.76f, 0.88f), float3(0.30f, 0.36f, 0.45f), rainWeight);
	veilColor = lerp(veilColor, float3(0.055f, 0.070f, 0.100f), night);
	sky = lerp(sky, veilColor, veil * 0.16f);

	return sky;
}


float2 BuildStarUv(float3 dir)
{
	float3 n = normalize(dir);
	float longitude = atan2(n.z, n.x);
	float latitude = asin(clamp(n.y, -1.0f, 1.0f));
	return float2(longitude * 0.15915494309f, latitude * 0.31830988618f);
}

float SampleStarLayer(float2 uv, float scale, float threshold, float size, float twinklePhase)
{
	float2 p = uv * scale;
	float2 cell = floor(p);
	float2 f = frac(p) - 0.5f;

	float seed = Hash12(cell + float2(17.0f, 53.0f));
	if (seed < threshold)
		return 0.0f;

	float2 jitter = float2(
		Hash12(cell + float2(11.3f, 7.7f)),
		Hash12(cell + float2(5.1f, 19.9f))) - 0.5f;
	float2 d = f - jitter * 0.38f;
	float dist = length(d);

	float twinkleSeed = Hash12(cell + float2(37.2f, 91.4f));
	float twinkle = 0.82f + 0.18f * sin(twinklePhase * (1.1f + twinkleSeed * 1.7f) + twinkleSeed * 6.28318f);
	float star = smoothstep(size, 0.0f, dist);
	star *= star;
	return star * twinkle * saturate((seed - threshold) / max(1.0f - threshold, 1.0e-4f));
}


// ================= 宇宙背景 =================
//
// 空中に浮いたステージを、大気のある空ではなく深宇宙へ置くための背景。
// 星雲・暗黒帯・銀河核・星をすべて方向ベクトルから手続きで作る。
// 画像を1枚も使わないので、どの解像度でも滲まず、時刻に合わせて色が動く。
//
// 太陽と月はそのまま残す。ゲームの中心が日向と影なので、
// 太陽がどこにあるかは宇宙でも読み取れないと困る。

float Hash13(float3 p)
{
	p = frac(p * 0.1031f);
	p += dot(p, p.yzx + 33.33f);
	return frac((p.x + p.y) * p.z);
}

float Noise3D(float3 p)
{
	float3 i = floor(p);
	float3 f = frac(p);
	f = f * f * (3.0f - 2.0f * f);

	float n000 = Hash13(i + float3(0.0f, 0.0f, 0.0f));
	float n100 = Hash13(i + float3(1.0f, 0.0f, 0.0f));
	float n010 = Hash13(i + float3(0.0f, 1.0f, 0.0f));
	float n110 = Hash13(i + float3(1.0f, 1.0f, 0.0f));
	float n001 = Hash13(i + float3(0.0f, 0.0f, 1.0f));
	float n101 = Hash13(i + float3(1.0f, 0.0f, 1.0f));
	float n011 = Hash13(i + float3(0.0f, 1.0f, 1.0f));
	float n111 = Hash13(i + float3(1.0f, 1.0f, 1.0f));

	return lerp(
		lerp(lerp(n000, n100, f.x), lerp(n010, n110, f.x), f.y),
		lerp(lerp(n001, n101, f.x), lerp(n011, n111, f.x), f.y),
		f.z);
}

float Fbm3D(float3 p)
{
	float v = 0.0f;
	float a = 0.5f;
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		v += Noise3D(p) * a;
		p = p * 2.13f + 19.19f;
		a *= 0.5f;
	}
	return v;
}

// 星は立方体の面で並べる。BuildStarUv の球面UVだと真上と真下で
// セルが潰れ、天頂に星が団子になって見える。
float2 BuildSpaceStarUv(float3 dir, out float faceSeed)
{
	float3 a = abs(dir);
	if (a.x >= a.y && a.x >= a.z)
	{
		faceSeed = (dir.x > 0.0f) ? 0.0f : 1.0f;
		return dir.yz / max(a.x, 1.0e-5f);
	}
	if (a.y >= a.z)
	{
		faceSeed = (dir.y > 0.0f) ? 2.0f : 3.0f;
		return dir.xz / max(a.y, 1.0e-5f);
	}
	faceSeed = (dir.z > 0.0f) ? 4.0f : 5.0f;
	return dir.xy / max(a.z, 1.0e-5f);
}

float3 BuildSpaceSky(float3 dir, float sunset, float night)
{
	float nebulaAmount = max(gSkySpaceParams.y, 0.0f);
	float starDensity = max(gSkySpaceParams.z, 0.0f);
	float horizonGlow = saturate(gSkySpaceParams.w);

	float up = dir.y;
	// 深宇宙の下地。ほぼ黒のまま。持ち上げると霧に見えて宇宙に見えなくなる。
	float3 sky = gSkySpaceDeepColor.rgb * (0.45f + 0.55f * (1.0f - abs(up)));

	// 銀河面に沿った帯。空一面を濁らせず、帯の中だけ濃くする。
	float3 galacticNormal = normalize(float3(0.36f, 0.86f, -0.36f));
	float band = 1.0f - saturate(abs(dot(dir, galacticNormal)) * 1.55f);
	band = pow(band, 1.6f);

	// ---- 星雲 ----
	// 3枚を足すと平均化されてコントラストが消える。掛けて絞る。
	float shape = Fbm3D(dir * 1.55f + float3(11.3f, 4.7f, 21.9f));  // 大きな塊
	// 筋と縁はゆっくり流す。止まった絵にならず、星雲が呼吸するように形を変える。
	float flowT = gSkyCloudMotion.x;
	float wisp  = Fbm3D(dir * 4.10f + float3(37.1f, 13.5f, 5.2f) + float3(0.6f, 0.2f, -0.4f) * (flowT * 0.010f));  // 中くらいの筋
	float edge  = Fbm3D(dir * 9.50f + float3(3.4f, 27.8f, 44.1f) + float3(-0.5f, 0.3f, 0.6f) * (flowT * 0.028f));  // 縁のちぎれ

	float density = saturate((shape - 0.42f) * 2.6f);
	density *= saturate((wisp - 0.34f) * 1.9f);
	density *= lerp(0.55f, 1.0f, saturate(edge * 1.5f));
	density = pow(density, 1.25f) * band;

	float3 col = lerp(gSkySpaceNebulaColorA.rgb, gSkySpaceNebulaColorB.rgb, saturate((wisp - 0.32f) * 2.6f));
	float3 hot = lerp(col, float3(1.00f, 0.55f, 0.62f), 0.55f);
	float3 nebulaColor = lerp(col, hot, pow(density, 2.2f));
	// 時刻で色を寄せる。夕は赤紫、夜は沈める。時間操作が空にも出る。
	nebulaColor = lerp(nebulaColor, nebulaColor * float3(1.45f, 0.74f, 0.80f), sunset * 0.60f);
	nebulaColor = lerp(nebulaColor, nebulaColor * 0.55f, night * 0.55f);

	sky += nebulaColor * density * nebulaAmount * 4.2f;
	// 濃い所の芯。ここだけ明るく抜けると星雲らしくなる。
	sky += lerp(nebulaColor, float3(1.00f, 0.88f, 0.92f), 0.45f) * pow(density, 3.0f) * nebulaAmount * 1.6f;

	// 暗黒帯。星雲を横切る影で立体感が出る。
	float lane = Fbm3D(dir * 2.60f - float3(7.7f, 19.4f, 2.8f));
	float dust = saturate((lane - 0.55f) * 3.0f) * band;
	sky *= lerp(1.0f, 0.30f, dust * nebulaAmount);

	// ---- 銀河核 ----
	// 帯の上の1点だけを明るくする。広く白く光らせると霧に見える。
	float3 coreDir = normalize(float3(-0.55f, 0.16f, 0.82f));
	float coreDot = saturate(dot(dir, coreDir));
	float core = pow(coreDot, 120.0f) * 0.85f + pow(coreDot, 26.0f) * 0.12f;
	sky += lerp(gSkySpaceNebulaColorB.rgb, float3(1.00f, 0.86f, 0.62f), 0.62f) * core * band * 0.90f * nebulaAmount;

	// ---- 星 ----
	// 大気が無いので昼でも見える。明るさだけ夜で少し上げる。
	float faceSeed = 0.0f;
	float2 uv = BuildSpaceStarUv(dir, faceSeed);
	uv += faceSeed * 13.7f;
	float tw = gSkyCloudMotion.x * 0.35f;
	float starsA = SampleStarLayer(uv, 46.0f, 1.0f - 0.075f * starDensity, 0.15f, tw);
	float starsB = SampleStarLayer(uv + 3.1f, 92.0f, 1.0f - 0.045f * starDensity, 0.14f, tw * 1.23f + 1.4f);
	float starsC = SampleStarLayer(uv + 7.7f, 190.0f, 1.0f - 0.026f * starDensity, 0.12f, tw * 1.51f + 2.7f);
	float coolMix = Hash12(floor(uv * 64.0f) + float2(9.0f, 21.0f));
	float3 starTint = lerp(float3(0.70f, 0.82f, 1.00f), float3(1.00f, 0.90f, 0.74f), coolMix);
	float starLum = starsA * 1.35f + starsB * 0.95f + starsC * 0.60f;
	// 星雲の中の星は沈める。手前と奥が分かれて奥行きが出る。
	starLum *= lerp(1.0f, 0.45f, saturate(density * 1.6f));
	sky += starTint * starLum * lerp(0.85f, 1.0f, night);

	// ---- 地平線に残す大気 ----
	// 0で完全な宇宙。少し残すと、ステージの地面が宇宙へ切り貼りされたように見えない。
	float horizon = pow(1.0f - saturate(abs(up)), 4.0f);
	float3 rim = lerp(float3(0.09f, 0.22f, 0.52f), float3(0.95f, 0.40f, 0.14f), sunset);
	rim = lerp(rim, float3(0.05f, 0.07f, 0.18f), night);
	sky += rim * horizon * horizonGlow * 0.30f;

	return max(sky, 0.0f);
}

float3 ApplyNightStars(float3 dir, float3 sky, float night, float cloudiness, float rain)
{
	float nightVis = saturate((night - 0.18f) / 0.82f);
	float horizonVis = smoothstep(0.02f, 0.24f, dir.y);
	float weatherVis = saturate(1.0f - cloudiness * 0.92f - rain * 1.10f);
	float visibility = nightVis * horizonVis * weatherVis;
	if (visibility <= 0.0001f)
		return sky;

	float2 uv = BuildStarUv(dir);
	float twinkleTime = gSkyCloudMotion.x * 0.35f;

	float starsA = SampleStarLayer(uv + float2(0.11f, -0.07f), 140.0f, 0.988f, 0.10f, twinkleTime);
	float starsB = SampleStarLayer(uv + float2(-0.23f, 0.19f), 240.0f, 0.992f, 0.11f, twinkleTime * 1.23f + 1.4f);
	float starsC = SampleStarLayer(uv + float2(0.37f, 0.29f), 420.0f, 0.995f, 0.10f, twinkleTime * 1.51f + 2.7f);

	float band = smoothstep(0.18f, 0.95f, 1.0f - abs(dir.y * 1.45f - 0.12f));
	float bandNoise = Noise2D(uv * 36.0f + float2(6.2f, 4.8f));
	float milkyWay = band * saturate((bandNoise - 0.46f) * 1.35f) * 0.045f;

	float coolMix = Hash12(floor(uv * 128.0f) + float2(9.0f, 21.0f));
	float3 starTint = lerp(float3(0.78f, 0.84f, 1.00f), float3(1.00f, 0.96f, 0.88f), coolMix * 0.55f);
	float3 starColor = starTint * (starsA * 0.52f + starsB * 0.78f + starsC * 1.22f);
	starColor += float3(0.10f, 0.12f, 0.18f) * milkyWay;

	sky += starColor * visibility;
	return sky;
}


float Luminance(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 ClampSkyColor(float3 c)
{
	c = max(c, 0.0f);
	float lum = Luminance(c);
	// The visible shader sky should not show photographic HDRI detail directly.
	// Compress only the color/value influence so HDRI can tint the sky without reappearing as the sky texture.
	float compressed = lum / (1.0f + lum * 0.55f);
	float scale = (lum > 1.0e-4f) ? compressed / lum : 1.0f;
	return c * scale;
}

float3 ApplyHdriSkyInfluence(float3 proceduralSky, float3 hdriSky, float3 dir, float sunset, float night, float cloudiness, float rain, float influence)
{
	influence = saturate(influence);
	if (influence <= 0.0001f)
		return proceduralSky;

	hdriSky = ClampSkyColor(hdriSky);
	float hdriLum = max(Luminance(hdriSky), 0.020f);
	float procLum = max(Luminance(proceduralSky), 0.020f);

	// Keep the physically useful HDRI hue, but remove most image contrast.
	float3 hdriTint = clamp(hdriSky / hdriLum, 0.55f, 1.72f);
	float hdriValue = saturate((hdriLum - 0.20f) * 0.90f);
	float3 tintedSky = proceduralSky * lerp(1.0f, hdriTint, 0.44f);
	tintedSky *= lerp(0.92f, 1.10f, hdriValue);

	// Small amount of broad HDRI value near horizon/clouds. Zenith stays mostly procedural blue.
	float up = saturate(dir.y);
	float horizon = pow(1.0f - saturate(abs(dir.y)), 1.55f);
	float weatherWeight = saturate(cloudiness * 0.55f + rain * 0.35f);
	float clearNoon = saturate((1.0f - weatherWeight) * (1.0f - sunset) * (1.0f - night));
	float timeWeight = saturate(0.36f + sunset * 0.34f + night * 0.18f + weatherWeight * 0.22f);
	// Clear noon skies should stay dominantly procedural blue; HDRI only gently tints them.
	float w = influence * (0.04f + horizon * 0.10f + weatherWeight * 0.14f) * timeWeight;
	w *= lerp(1.0f, 0.40f, clearNoon);

	float3 mixed = lerp(proceduralSky, tintedSky, saturate(w));

	// Preserve the clear-sky gradient. Prevent a dark/gray HDRI from killing the blue noon sky.
	float protectBlue = saturate((1.0f - weatherWeight) * (1.0f - sunset) * (1.0f - night) * up);
	mixed = lerp(mixed, max(mixed, proceduralSky * 0.995f), protectBlue * 0.88f);

	// Avoid large exposure jumps; this is color influence, not a second skybox.
	float mixedLum = max(Luminance(mixed), 0.020f);
	float safeLum = lerp(procLum, mixedLum, 0.62f);
	mixed *= safeLum / mixedLum;
	return max(mixed, 0.0f);
}

// ================= 宇宙に浮かぶ天体 =================
//
// 星雲だけの空は寂しいので、大きな天体を浮かべる。
//   - 輪のある巨大な惑星・その衛星・遠くの小さな惑星・小惑星は glTF メッシュ
//     （Asset/Model/MyGame/エフェクト/SpaceBodies）。空を描いた直後に StandardShader::DrawSkyBodies
//     （StandardShader_SkyBodies.cpp / Skybox/SkyBody.hlsl）が遠平面の深度で重ねる。
//     天体が太陽を隠すのも、メッシュが空の上に描かれることで自然にそうなる。
//   - ここで描くのは、形を持たない光の物だけ: ゆっくり回る渦巻き銀河・流れ星・彗星・明るい星。
// 天体の時計（gSkySpaceBodies.x）はゲーム内時刻の積算なので、時間を早送りすると速く回り、巻き戻すと逆に回る。
// 周期はすべて 240 時間（C++ 側で時計を折り返す長さ）を割り切る値にしてある。

static const float kTau = 6.28318530718f;

struct SpaceBodyConfig
{
	float3 galaxyDir;     // 渦巻き銀河
	float  galaxySize;
	float3 galaxyColor;
};

SpaceBodyConfig GetSpaceBodyConfig(int variant)
{
	SpaceBodyConfig c;
	if (variant == 1)
	{
		c.galaxyDir = normalize(float3(0.20f, 0.80f, 0.56f));
		c.galaxySize = 0.12f;
		c.galaxyColor = float3(0.70f, 0.82f, 1.00f);
	}
	else if (variant == 2)
	{
		c.galaxyDir = normalize(float3(0.75f, 0.60f, 0.28f));
		c.galaxySize = 0.13f;
		c.galaxyColor = float3(1.00f, 0.80f, 0.92f);
	}
	else
	{
		c.galaxyDir = normalize(float3(-0.30f, 0.82f, 0.48f));
		c.galaxySize = 0.12f;
		c.galaxyColor = float3(0.78f, 0.80f, 1.00f);
	}
	return c;
}

float3 RotateAroundAxis(float3 v, float3 axis, float angle)
{
	float s, c;
	sincos(angle, s, c);
	return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0f - c);
}

void BuildTangentFrame(float3 n, out float3 t, out float3 b)
{
	float3 ref = (abs(n.y) < 0.95f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
	t = normalize(cross(ref, n));
	b = cross(n, t);
}

// 渦巻き銀河（遠くにある平たい円盤。方向空間に貼る）。
float3 SpiralGalaxy(float3 dir, float3 center, float size, float3 tint, float rotation)
{
	float facing = dot(dir, center);
	if (facing < 0.9f)
		return 0.0f;
	float3 t, b;
	BuildTangentFrame(center, t, b);
	float2 p = float2(dot(dir, t), dot(dir, b)) / facing / size;
	// 斜めに傾けて楕円に見せる。
	float2 q = float2(p.x * 0.82f + p.y * 0.57f, -p.x * 0.57f + p.y * 0.82f);
	q.y /= 0.46f;
	float r = length(q);
	if (r > 1.6f)
		return 0.0f;
	float theta = atan2(q.y, q.x);
	float arms = pow(saturate(0.5f + 0.5f * cos(2.0f * (theta - log(max(r, 1.0e-3f)) * 2.4f - rotation))), 2.5f);
	float clumps = Noise2D(q * 9.0f + rotation);
	float disk = exp(-r * 3.2f) * (0.25f + 0.75f * arms * lerp(0.6f, 1.2f, clumps));
	float core = exp(-r * r * 55.0f);
	float3 warm = float3(1.00f, 0.86f, 0.64f);
	return tint * disk * 0.55f + warm * core * 0.9f;
}

// 流れ星。slot ごとに周期を変え、周期ごとに出る場所と向きを変える。
float3 ShootingStars(float3 dir, float timeSec, float aa)
{
	float3 sum = 0.0f;
	[unroll]
	for (int i = 0; i < 6; ++i)
	{
		float period = 3.3f + 1.9f * i;
		float local = timeSec + i * 2.3f;
		float cycle = floor(local / period);
		float u = (local - cycle * period) / 0.95f; // 0..1 の間だけ光る
		if (u >= 1.0f)
			continue;
		float h0 = Hash12(float2(cycle, 17.0f + i * 13.0f));
		float h1 = Hash12(float2(cycle, 41.0f + i * 7.0f));
		float h2 = Hash12(float2(cycle, 73.0f + i * 5.0f));
		float azimuth = h0 * kTau;
		float elevation = lerp(0.30f, 1.05f, h1);
		float3 s = float3(cos(elevation) * cos(azimuth), sin(elevation), cos(elevation) * sin(azimuth));
		float3 east, north;
		BuildTangentFrame(s, east, north);
		// 斜め下へ流れる。
		float heading = lerp(0.35f, 1.15f, h2) * ((h2 > 0.5f) ? 1.0f : -1.0f);
		float3 travel = normalize(east * cos(heading) - north * abs(sin(heading)));
		float3 side = cross(s, travel);
		float facing = dot(dir, s);
		if (facing < 0.85f)
			continue;
		float2 p = float2(dot(dir, travel), dot(dir, side)) / facing;
		float streakLen = 0.30f;
		float head = streakLen * u;
		float tail = head - 0.13f;
		float width = aa * 0.9f + 0.0007f;
		float across = exp(-(p.y * p.y) / (width * width));
		float along = smoothstep(tail, head, p.x) * step(p.x, head + width);
		float fade = smoothstep(0.0f, 0.12f, u) * (1.0f - smoothstep(0.65f, 1.0f, u));
		float glow = exp(-dot(p - float2(head, 0.0f), p - float2(head, 0.0f)) / (width * width * 9.0f));
		sum += float3(0.80f, 0.90f, 1.00f) * (across * along * 2.4f + glow * 2.0f) * fade;
	}
	return sum;
}

// ゆっくり空を横切る彗星。核から、太陽と反対の向きへ長い尾が伸びる。数分かけて空を渡る。
float3 Comet(float3 dir, float3 sunDir, float timeSec, float aa)
{
	// 核の通り道は空の大円。6 分で一周する（実時間）。起動直後は空の高い所から始める。
	float3 axis = normalize(float3(0.62f, 0.20f, 0.76f));
	float3 start = normalize(cross(axis, float3(0.0f, 1.0f, 0.0f)));
	float3 head = RotateAroundAxis(start, axis, timeSec * (kTau / 360.0f) + 1.3f);
	// 地平線より下にいる間は出さない（見上げた時に見つかる位置へ）。
	float visible = smoothstep(0.02f, 0.18f, head.y);
	if (visible <= 0.0f || dot(dir, head) < 0.80f)
		return 0.0f;
	float3 t, b;
	BuildTangentFrame(head, t, b);
	// 尾は太陽と反対の向き。少し曲げる。
	float3 away = -sunDir - head * dot(-sunDir, head);
	if (dot(away, away) < 1.0e-6f) away = -t;
	away = normalize(away);
	float2 tailDir = normalize(float2(dot(away, t), dot(away, b)));
	float2 p = float2(dot(dir, t), dot(dir, b)) / dot(dir, head);
	float along = dot(p, tailDir);
	float2 perpV = p - tailDir * along;
	float bend = along * along * 0.35f;
	float across = abs(dot(perpV, float2(-tailDir.y, tailDir.x)) - bend);
	float tailLen = 0.30f;
	float u = saturate(along / tailLen);
	float width = 0.004f + 0.030f * u + aa;
	float tail = (along > 0.0f && along < tailLen) ? exp(-(across * across) / (width * width)) * pow(1.0f - u, 1.6f) : 0.0f;
	// 2 本目の、細く青いイオンの尾（まっすぐ）
	float acrossIon = abs(dot(p, float2(-tailDir.y, tailDir.x)));
	float ionW = 0.0025f + 0.008f * u + aa;
	float ion = (along > 0.0f && along < tailLen * 1.3f) ? exp(-(acrossIon * acrossIon) / (ionW * ionW)) * pow(1.0f - saturate(along / (tailLen * 1.3f)), 1.2f) : 0.0f;
	float core = exp(-dot(p, p) / (0.0035f * 0.0035f + aa * aa * 4.0f));
	float coma = exp(-dot(p, p) / (0.014f * 0.014f));
	float3 c = float3(1.0f, 0.95f, 0.85f) * (core * 3.0f + coma * 0.6f)
			 + float3(0.95f, 0.85f, 1.0f) * tail * 0.75f
			 + float3(0.45f, 0.75f, 1.0f) * ion * 0.55f;
	return c * visible;
}

// ひときわ明るい星。十字の光芒がゆっくり明滅する。星空の中に目を引く点を散らす。
float3 BrightStars(float3 dir, float timeSec, float aa)
{
	float3 sum = 0.0f;
	[unroll]
	for (int i = 0; i < 9; ++i)
	{
		float h0 = Hash12(float2(i * 3.1f, 7.7f));
		float h1 = Hash12(float2(i * 5.3f, 1.9f));
		float h2 = Hash12(float2(i * 2.7f, 4.4f));
		float az = h0 * kTau;
		float el = lerp(-0.15f, 1.1f, h1);
		float3 s = float3(cos(el) * cos(az), sin(el), cos(el) * sin(az));
		float facing = dot(dir, s);
		if (facing < 0.99f)
			continue;
		float3 t, b;
		BuildTangentFrame(s, t, b);
		float2 p = float2(dot(dir, t), dot(dir, b)) / facing;
		float pulse = 0.65f + 0.35f * sin(timeSec * (0.6f + h2 * 1.4f) + h0 * kTau);
		float r2 = dot(p, p);
		float core = exp(-r2 / (0.0012f * 0.0012f + aa * aa));
		float glow = exp(-r2 / (0.006f * 0.006f)) * 0.25f;
		// 光芒（縦横の細い光）。ゆっくり回る。
		float rot = timeSec * 0.02f + h2 * 3.0f;
		float2 q = float2(p.x * cos(rot) - p.y * sin(rot), p.x * sin(rot) + p.y * cos(rot));
		float spikeW = 0.0007f + aa * 0.7f;
		float spikes = exp(-abs(q.y) / spikeW) * exp(-abs(q.x) / 0.035f) + exp(-abs(q.x) / spikeW) * exp(-abs(q.y) / 0.035f);
		float3 tint = lerp(float3(0.75f, 0.85f, 1.0f), float3(1.0f, 0.85f, 0.70f), h2);
		sum += tint * (core * 2.2f + glow + spikes * 0.55f) * pulse;
	}
	return sum;
}

// 光の天体（銀河・流れ星・彗星・明るい星）を空へ重ねる。
// 惑星・衛星・小惑星はメッシュで後から描くので、ここでは空を隠さない（cover = 0）。
float3 ApplySpaceBodies(float3 dir, float3 sunDir, float sunset, float night, float3 sky, float amount, out float cover)
{
	cover = 0.0f;
	float aa = max(length(fwidth(dir)), 1.0e-4f);
	float clock = gSkySpaceBodies.x;
	float realTime = gSkyCloudMotion.x;
	SpaceBodyConfig c = GetSpaceBodyConfig((int)round(gSkySpaceBodies.z));

	float3 col = sky;
	col += SpiralGalaxy(dir, c.galaxyDir, c.galaxySize, c.galaxyColor, clock * (kTau / 120.0f) + realTime * 0.004f) * amount;
	col += ShootingStars(dir, realTime, aa) * amount;
	col += Comet(dir, sunDir, realTime, aa) * amount;
	col += BrightStars(dir, realTime, aa) * amount;
	return max(col, 0.0f);
}

// ================= 太陽 =================
//
// 以前の太陽は smoothstep で切った薄い円で、明るさも空とほとんど変わらず、
// ブルームにも乗らない「白い丸シール」に見えていた。ここでは角度で組み立てる:
//   - 円盤:   視半径 kSunAngularRadius。縁は画面上の 1px 幅で滑らかにする（fwidth）。
//   - 周縁減光: 中心ほど白く明るく、縁ほど暗く赤い（本物の太陽の見え方）。
//   - 光輪:   円盤のすぐ外の明るい光（Mie 散乱）と、空へ広く薄く広がる光の 2 段。
//   - 大気の減光: 太陽が低いほど通る大気が厚くなり、色が橙→赤へ寄り、暗くなる。
//   - 宇宙:   散乱が無いので光輪は細く鋭く、代わりにコロナの筋をうっすら出す。
// 円盤は HDR で十分明るくし、ブルームと自動露出が「眩しい物」として扱えるようにする。

static const float kSunAngularRadius = 0.0105f; // ラジアン（約 0.6 度。実物の倍ほど。ゲーム画面で読める大きさ）

// 角度（ラジアン）。acos は 1 付近で精度が落ちるので、小角度では弦の長さから求める。
float SunAngle(float3 dir, float3 sunDir)
{
	float3 d = dir - sunDir;
	float chord = length(d);
	return 2.0f * asin(saturate(chord * 0.5f));
}

// 大気を通る厚さ（エアマス, Kasten-Young）。真上で 1、地平線で約 38。
// sunElevation は太陽方向の y（= 高度角の sin）。
float SunAirMass(float sunElevation)
{
	float s = clamp(sunElevation, 0.0f, 1.0f);
	float elevDeg = asin(s) * 57.29578f;
	return 1.0f / (s + 0.50572f * pow(elevDeg + 6.07995f, -1.6364f));
}

float3 EvaluateSun(float3 dir, float3 sunDir, float3 sunColor, float sunset, float space, float sunElevation, float visibility, float cloudiness)
{
	if (visibility <= 1.0e-4f)
		return 0.0f;

	float theta = SunAngle(dir, sunDir);
	float atmosphere = 1.0f - space;

	// 低い太陽は少し大きく見える（大気の屈折と錯視）。
	float radius = kSunAngularRadius * lerp(1.0f, 1.28f, sunset * atmosphere);

	// 大気による減光。青から先に失われるので、低いほど赤くなる。
	float airMass = min(SunAirMass(sunElevation), 14.0f);
	float3 extinction = exp(-float3(0.060f, 0.135f, 0.300f) * (airMass - 1.0f) * atmosphere);
	float3 sunTint = max(sunColor, 0.0f) * lerp(extinction, 1.0f, 0.45f);

	// ---- 円盤 ----
	float aa = max(fwidth(theta), 1.0e-5f);
	float diskMask = 1.0f - smoothstep(radius - aa, radius + aa, theta);
	float r = saturate(theta / radius);
	float mu = sqrt(saturate(1.0f - r * r));
	// 周縁減光（波長ごとの係数。赤は暗くなりにくい）。
	float3 limb = 1.0f - float3(0.42f, 0.55f, 0.70f) * (1.0f - pow(mu, float3(0.80f, 0.85f, 0.95f)));
	// 地平線より下は地面に隠れる（宇宙では隠さない）。
	float horizonMask = lerp(smoothstep(-0.004f, 0.006f, dir.y), 1.0f, space);
	float diskBrightness = lerp(16.0f, 9.0f, sunset) * lerp(1.0f, 1.25f, space);
	float3 disk = sunTint * limb * diskMask * diskBrightness * horizonMask;

	// ---- 光輪 ----
	float outside = max(theta - radius, 0.0f);
	float haze = saturate(0.35f + cloudiness * 0.9f + sunset * 0.6f) * atmosphere;
	// 円盤のすぐ外（Mie の前方散乱）。大気では広め、宇宙ではごく細い。
	float aureoleWidth = lerp(0.0016f, 0.010f, atmosphere);
	float aureole = exp(-outside / aureoleWidth) * lerp(0.9f, 1.4f, haze);
	// 空へ広く薄く広がる光。夕方と曇りで強く。
	float bloomWidth = lerp(0.010f, 0.11f, atmosphere);
	float wide = exp(-outside / bloomWidth) * lerp(0.05f, 0.30f, haze);
	// とても広い前方散乱（空全体の太陽側をうっすら持ち上げる）。
	float cosT = cos(theta);
	float g = 0.76f;
	float hg = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cosT, 1.0e-4f), 1.5f) * 0.0796f;
	float forward = hg * 0.010f * atmosphere * lerp(1.0f, 2.2f, haze);

	float3 glowTint = lerp(sunTint, sunTint * float3(1.10f, 0.78f, 0.52f), sunset * atmosphere);
	float3 glow = glowTint * (aureole + wide + forward) * (1.0f - diskMask) * lerp(horizonMask, 1.0f, 0.65f);

	// ---- 宇宙のコロナ ----
	float3 corona = 0.0f;
	if (space > 1.0e-3f && outside > 0.0f)
	{
		float3 t, b;
		float3 ref = (abs(sunDir.y) < 0.95f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
		t = normalize(cross(ref, sunDir));
		b = cross(sunDir, t);
		float ang = atan2(dot(dir, b), dot(dir, t));
		float slowT = gSkyCloudMotion.x * 0.015f;
		float streamers = Noise2D(float2(ang * 3.8197f + 40.0f, slowT)) * 0.65f + Noise2D(float2(ang * 9.549f, slowT * 1.7f + 7.0f)) * 0.35f;
		float fall = exp(-outside / (radius * lerp(0.9f, 2.4f, streamers)));
		corona = sunTint * float3(1.0f, 0.96f, 0.90f) * fall * 0.9f * space;
	}

	return (disk + glow + corona) * visibility;
}

float3 TimeOfDayProceduralSky(float3 dir)
{
	dir = normalize(dir);
	float3 sunDir = normalize(gSkySunDirection.xyz);
	float sunset = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float preserveExternalHdri = saturate(gSkySunDirection.w);
	// 宇宙へ寄せる量。1で大気の空をやめ、深宇宙だけを描く。
	// 雲と大気の星は宇宙側と二重になるので、同じ量だけ引く。
	float space = saturate(gSkySpaceParams.x);
	float cloudiness = saturate(gSkySunColor.a) * (1.0f - space);
	float rain = saturate(gSkyMoonColor.a) * (1.0f - space);

	float3 sky = BuildSkyBase(dir, sunset, night, preserveExternalHdri, cloudiness, rain);
	// 天体が太陽・月を隠している割合（惑星の裏に太陽が入ると見えなくなる）。
	float bodyCover = 0.0f;
	if (space > 0.0005f)
	{
		sky = lerp(sky, BuildSpaceSky(dir, sunset, night), space);
		float bodies = saturate(gSkySpaceBodies.y) * space;
		if (bodies > 0.0005f)
		{
			sky = ApplySpaceBodies(dir, sunDir, sunset, night, sky, bodies, bodyCover);
			bodyCover *= bodies;
		}
	}
	float bodyClear = 1.0f - bodyCover;

	float sunDot = saturate(dot(dir, sunDir));
	float antiSun = saturate(dot(dir, -sunDir));
	float dayAmount = saturate(1.0f - night);
	float clearAir = saturate(1.0f - cloudiness * 0.72f - rain * 0.58f);

	// 宇宙には散乱が無いので、雲量で太陽が隠れる量も薄れる。
	float sunVisibility = lerp(clearAir, 1.0f, space) * dayAmount;
	// 太陽本体。円盤・周縁減光・光輪を角度で組み立てる（EvaluateSun）。
	float sunElevation = dot(sunDir, float3(0.0f, 1.0f, 0.0f));
	sky += EvaluateSun(dir, sunDir, gSkySunColor.rgb, sunset, space, sunElevation, sunVisibility, cloudiness) * bodyClear;

	sky += float3(0.018f, 0.036f, 0.078f) * antiSun * saturate(dir.y) * clearAir * dayAmount;

	sky = ApplyWeatherClouds(dir, sunDir, sky, sunset, night, cloudiness, rain);

	float moonVisibility = saturate(1.0f - cloudiness * 0.62f - rain * 0.45f);
	float moonDisk = smoothstep(0.9988f, 0.9997f, antiSun) * 0.46f;
	float moonGlow = smoothstep(0.970f, 0.9990f, antiSun) * 0.040f;
	sky += gSkyMoonColor.rgb * night * moonVisibility * (moonDisk + moonGlow) * bodyClear;
	// 大気側の星は宇宙側の星と二重になる。宇宙へ寄せたぶんだけ消す。
	sky = ApplyNightStars(dir, sky, night * (1.0f - space), cloudiness, rain);

	sky += night * float3(0.003f, 0.006f, 0.015f) * (1.0f - space);
	return max(sky, 0.0f);
}

float3 BuildWorldRay(float2 ndc)
{
	float4 view = mul(float4(ndc, 1.0f, 1.0f), mProjInv);
	float invW = (abs(view.w) > 1.0e-6f) ? rcp(view.w) : 1.0f;
	float3 viewDir = normalize(view.xyz * invW);

	float3x3 viewToWorld = transpose((float3x3)mView);
	float3 r0 = SafeNormalize(float3(viewToWorld._11, viewToWorld._12, viewToWorld._13), float3(1.0f, 0.0f, 0.0f));
	float3 r1 = SafeNormalize(float3(viewToWorld._21, viewToWorld._22, viewToWorld._23), float3(0.0f, 1.0f, 0.0f));
	float3 r2 = SafeNormalize(float3(viewToWorld._31, viewToWorld._32, viewToWorld._33), float3(0.0f, 0.0f, 1.0f));

	return normalize(mul(viewDir, float3x3(r0, r1, r2)));
}

float HexSdf(float2 p)
{
	const float2 axis = normalize(float2(1.0f, 1.7320508f));
	p = abs(p);
	return max(dot(p, axis), p.x) - 1.0f;
}

float HexMask(float2 uv, float2 center, float size, float feather)
{
	float2 p = (uv - center) / max(size, 1.0e-4f);
	float d = HexSdf(p);
	return 1.0f - smoothstep(0.0f, max(feather, 1.0e-4f), d);
}

float CircleMask(float2 uv, float2 center, float radius, float softness)
{
	float d = length((uv - center) / max(radius, 1.0e-4f));
	return saturate(1.0f - smoothstep(1.0f - softness, 1.0f, d));
}

float2 ProjectWorldDirectionToNdc(float3 worldDir, out float visible)
{
	float3 viewDir = mul(float4(worldDir, 0.0f), mView).xyz;
	float4 clip = mul(float4(viewDir, 1.0f), mProj);
	visible = (abs(clip.w) > 1.0e-5f) ? 1.0f : 0.0f;
	float invW = (abs(clip.w) > 1.0e-5f) ? rcp(clip.w) : 0.0f;
	return clip.xy * invW;
}

float3 ApplySunLensArtifacts(float3 sky, float2 ndc, float3 dir, float3 sunDir, float3 sunColor, float sunset, float night, float cloudiness, float rain)
{
	float visible = 0.0f;
	float2 sunNdc = ProjectWorldDirectionToNdc(sunDir, visible);
	if (visible <= 0.0f)
		return sky;

	float clearAir = saturate(1.0f - cloudiness * 0.78f - rain * 0.90f);
	float dayAmount = saturate(1.0f - night);
	float sunView = saturate(dot(dir, sunDir));
	float cameraFacing = 1.0f - saturate(length(sunNdc) / 2.35f);
	float glareAmount = smoothstep(0.90f, 0.99970f, sunView) * clearAir * dayAmount * max(cameraFacing, 0.42f);
	if (glareAmount <= 0.0f)
		return sky;

	float2 uv = ndc;
	float2 axis = -sunNdc;
	float axisLen = length(axis);
	axis = (axisLen > 1.0e-5f) ? axis / axisLen : float2(0.0f, 1.0f);
	float2 perp = float2(-axis.y, axis.x);

	float3 warm = lerp(float3(1.00f, 0.94f, 0.84f), float3(1.12f, 0.74f, 0.34f), sunset * 0.55f) * sunColor;
	float3 coolGhost = lerp(float3(0.60f, 0.84f, 1.18f), float3(0.96f, 0.88f, 1.10f), sunset * 0.35f);
	float3 flare = 0.0f;

	float solarCore = pow(CircleMask(uv, sunNdc, 0.090f, 0.58f), 3.0f);
	float solarGlow = pow(CircleMask(uv, sunNdc, 0.50f, 0.84f), 2.2f);
	// 太陽本体と光輪は EvaluateSun が描く。ここは画面上のにじみだけを薄く足す（芯を足すと円盤がぼやけて大きく見える）。
	flare += warm * (solarCore * 0.45f + solarGlow * 0.40f);

	// 六角形のゴースト・横の筋は空の画素にしか描けず、建物で途中から切れて作り物に見えるため描かない。
	// 写実寄りの絵では、太陽まわりのにじみ（上）と EvaluateSun の光輪だけで十分。
	float haze = CircleMask(uv, float2(0.0f, 0.0f), 1.15f, 0.45f) * 0.14f;
	flare += warm * haze * solarGlow * 0.38f;

	return sky + flare * glareAmount;
}

float4 main(PSIn input) : SV_TARGET
{
	float2 stableNdc = BuildStableNdc(input);
	float3 dir = RotateEnvironmentY(BuildWorldRay(stableNdc));
	// 鏡の地面（gSkySpaceBodies.w）: 地平線より下は、上の空をそのまま写す。
	// 遠い空は無限遠なので、見下ろした向きを上下に折り返すだけで正しい映り込みになる（太陽も写る）。
	float mirror = saturate(gSkySpaceBodies.w);
	bool mirrored = false;
	if (mirror > 0.001f && dir.y < 0.0f)
	{
		dir.y = -dir.y;
		mirrored = true;
	}
	float3 hdriSky = g_environmentCube.SampleLevel(g_sampClamp, dir, 0.0f).rgb;
	float3 sky = hdriSky;

	float skyBlend = saturate(gTimeOfDayParams.x);
	if (skyBlend > 0.0001f)
	{
		float sunset = saturate(gTimeOfDayParams.z);
		float night = saturate(gTimeOfDayParams.w);
		float cloudiness = saturate(gSkySunColor.a);
		float rain = saturate(gSkyMoonColor.a);
		// 宇宙へ寄せている間は、HDRI（昼の風景写真）の色を空へ移さない。
		float hdriInfluence = saturate(gSkySunDirection.w) * 0.18f * (1.0f - saturate(gSkySpaceParams.x));

		float3 todSky = TimeOfDayProceduralSky(dir);
		todSky = ApplyHdriSkyInfluence(todSky, hdriSky, dir, sunset, night, cloudiness, rain, hdriInfluence);
		sky = lerp(hdriSky, todSky, skyBlend);
	}

	sky = ApplySunLensArtifacts(sky, stableNdc, dir, normalize(gSkySunDirection.xyz), gSkySunColor.rgb, saturate(gTimeOfDayParams.z), saturate(gTimeOfDayParams.w), saturate(gSkySunColor.a), saturate(gSkyMoonColor.a));

	sky *= gEnvironmentExposure * gSkyboxIntensity;
	if (mirrored)
	{
		// 水面の映り込みは少し暗く、地平線の近く（浅い角度）ほど明るく映る。
		float grazing = 1.0f - saturate(dir.y);
		float reflectance = lerp(0.55f, 0.92f, grazing * grazing);
		sky = lerp(sky, sky * reflectance * float3(0.92f, 0.95f, 1.0f), mirror);
	}
	return float4(sky, 1.0f);
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
