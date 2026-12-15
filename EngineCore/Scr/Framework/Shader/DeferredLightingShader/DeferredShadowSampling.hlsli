// 影のサンプリングだけを切り出した共有ヘッダー。
//
// 元は DeferredLighting_PS.hlsl の中にあった。ゲームプレイ側の日向判定
// (ShadowQuery_CS.hlsl) が「描画と完全に同じ影」を引けるようにするため、
// 宣言ごとこちらへ移した。DeferredLighting_PS.hlsl はこれを include する。
//
// ここを直すと見た目とゲーム判定の両方が同時に変わる。片方だけ変えないこと。

#ifndef DEFERRED_SHADOW_SAMPLING_HLSLI
#define DEFERRED_SHADOW_SAMPLING_HLSLI

Texture2D gAlbedo              : register(t0);
Texture2D gNormalRoughness     : register(t1);
Texture2D gMaterial            : register(t2);
Texture2D gEmissive            : register(t3);
Texture2D gDepth               : register(t4);
Texture2DArray gShadowMap      : register(t5);
TextureCube gIrradianceMap     : register(t6);
TextureCube gPrefilteredEnvMap : register(t7);
Texture2D gBrdfLut             : register(t8);
Texture2D gPbrExtra            : register(t9);
TextureCubeArray<float> gPointShadowMap : register(t10);

SamplerState gLinearClamp      : register(s0);
SamplerState gPointClamp       : register(s1);
SamplerComparisonState gShadowSampler : register(s2);

cbuffer CameraCB : register(b0)
{
	float4x4 mView;
	float4x4 mProj;
	float4x4 mProjInv;
	float3 CamPos;
	int blank;
	float4x4 mPrevViewProj;
	float2 CurrJitterPixels;
	float2 PrevJitterPixels;
	float2 RenderSize;
	float2 InvRenderSize;
}

struct PointLight
{
	float3 position;
	float range;
	float3 color;
	float intensity;
	float shadowStrength;
	float shadowBias;
	int shadowMapIndex;
	float shadowNear;
	float3 direction;
	float spotOuterCos;
	float spotInnerCos;
	float spotFalloff;
	int lightType;
	float shadowNormalBias;
	float shadowSoftness;
	float dangerReadabilityStrength;
	float shadowReadabilityStrength;
	float pointPadding0;
	float3 shadowReadabilityColor;
	float pointPadding1;
};

struct LocalEnvironmentZone
{
	float3 position;
	float range;
	float3 color;
	float strength;
	float3 direction;
	float spotOuterCos;
	float spotInnerCos;
	float spotFalloff;
	int shape;
	float edgeEmphasis;
	float hazeStrength;
	float hazeScale;
	float hazeSpeed;
	float boundaryWidth;
	float3 shapeParams;
	float edgeSoftness;
	float4 worldToLocalX;
	float4 worldToLocalY;
	float4 worldToLocalZ;
};

float ComputeSpotAttenuation(PointLight light, float3 worldPos)
{
	if (light.lightType != 1 || light.range < 0.0f)
		return 1.0f;
	float3 fromLight = worldPos - light.position;
	float lenSq = dot(fromLight, fromLight);
	if (lenSq <= 1.0e-8f) return 1.0f;
	float coneDot = dot(normalize(fromLight), normalize(light.direction));
	float width = max(light.spotInnerCos - light.spotOuterCos, 1.0e-4f);
	float cone = saturate((coneDot - light.spotOuterCos) / width);
	cone = cone * cone * (3.0f - 2.0f * cone);
	return pow(max(cone, 1.0e-4f), max(light.spotFalloff, 0.15f));
}

float3 TransformZoneWorldToLocal(LocalEnvironmentZone zone, float3 worldPos)
{
	float4 p = float4(worldPos, 1.0f);
	return float3(
		dot(p, zone.worldToLocalX),
		dot(p, zone.worldToLocalY),
		dot(p, zone.worldToLocalZ));
}

float ComputeZoneNormalizedDistance(LocalEnvironmentZone zone, float3 worldPos)
{
	float radius = max(zone.range, 1.0e-4f);

	// shape: 0=Sphere, 1=Cone, 2=Box, 3=Cylinder.
	if (zone.shape == 2)
	{
		float3 local = abs(TransformZoneWorldToLocal(zone, worldPos));
		float3 extents = max(zone.shapeParams, float3(1.0e-4f, 1.0e-4f, 1.0e-4f));
		return max(local.x / extents.x, max(local.y / extents.y, local.z / extents.z));
	}

	if (zone.shape == 3)
	{
		float3 local = TransformZoneWorldToLocal(zone, worldPos);
		float cylinderRadius = max(zone.shapeParams.x, 1.0e-4f);
		float cylinderHalfHeight = max(zone.shapeParams.y, 1.0e-4f);
		float radial = length(local.xz) / cylinderRadius;
		float vertical = abs(local.y) / cylinderHalfHeight;
		return max(radial, vertical);
	}

	if (zone.shape == 0)
	{
		float3 local = TransformZoneWorldToLocal(zone, worldPos);
		return length(local) / max(zone.shapeParams.x, 1.0e-4f);
	}

	float3 fromZone = worldPos - zone.position;
	float radialDistance = length(fromZone) / radius;
	if (dot(fromZone, fromZone) <= 1.0e-8f)
		return 0.0f;

	float coneDot = dot(normalize(fromZone), normalize(zone.direction));
	float angularDistance = (1.0f - coneDot) / max(1.0f - zone.spotOuterCos, 1.0e-4f);
	return max(radialDistance, angularDistance);
}

float ComputeZoneFill(float normalizedDistance, float edgeSoftness)
{
	float softness = clamp(edgeSoftness, 0.0f, 0.45f);
	if (softness <= 1.0e-4f)
		return (normalizedDistance <= 1.0f) ? 1.0f : 0.0f;

	// Zone内部は一定濃度。外周のごく細い帯だけを切り替える。
	return 1.0f - smoothstep(1.0f - softness, 1.0f, normalizedDistance);
}

float ComputeZoneBoundaryOutlineMask(float normalizedDistance, float boundaryWidth)
{
	// Hazeの幅をそのまま塗り潰しに使わず、判定境界の内側へ細い線だけを作る。
	// fwidthで最低限の画面上の太さを確保し、遠距離でも1px未満へ消えにくくする。
	float requestedWidth = clamp(boundaryWidth, 0.01f, 0.45f);
	float lineWidth = clamp(requestedWidth * 0.42f, 0.012f, 0.075f);
	float aa = max(fwidth(normalizedDistance) * 1.35f, 0.0015f);
	float inner = max(0.0f, 1.0f - lineWidth);
	float enterWidth = max(lineWidth * 0.22f, aa);
	float exitWidth = max(lineWidth * 0.18f, aa);
	float enter = smoothstep(inner, min(inner + enterWidth, 0.998f), normalizedDistance);
	float leave = 1.0f - smoothstep(max(inner + enterWidth, 1.0f - exitWidth), 1.0f, normalizedDistance);
	return saturate(enter * leave);
}

// C++ 側 StandardShader.h の kMaxLights と必ず同じ値にする。
static const int MaxLights = 32;
// タイルごとのライトのビットマスク。C++ 側 kLightTileCountX / Y と同じ値にする。
static const uint LightTileCountX = 32;
static const uint LightTileCountY = 18;
static const int MaxLocalEnvironmentZones = 32;
static const int CascadeCount = 4;
// 主平行光以外のDirectional Lightが落とす影の本数。
// gShadowMap の CascadeCount 番以降のスライスを1本につき1枚使う。
static const int MaxExtraDirectionalShadows = 2;

cbuffer LightCB : register(b2)
{
	PointLight gLights[MaxLights];
	uint4 gLightTileMasks[LightTileCountX * LightTileCountY / 4];
	uint4 gLightTileParams;
	int gLightCount;
	float3 gAmbientColor;

	float4x4 gLightViewProj[CascadeCount];
	float2 gShadowMapSize;
	float gShadowBias;
	float gShadowStrength;

	float gShadowSoftness;
	float gEmissiveStrength;
	float gShadowDistance;
	float gCascadeLambda;

	float gCascadeFade;
	float gShadowNormalOffset;
	float gShadowPcfRadius;
	float gShadowContactHardening;

	float4 gCascadeSplits;
	float4 gCascadeTexelSize;

	float4 gShadowContactParams;
	float4 gShadowContactParams2;

	float gIblDiffuseStrength;
	float gIblSpecularStrength;
	float gEnvironmentExposure;
	float gPbrMaxReflectionLod;
	float4 gEnvironmentGroundColor;
	float4 gEnvironmentHorizonColor;
	float4 gEnvironmentZenithColor;

	int gUseIblMaps;
	float gSkyboxIntensity;
	float gIblRotationY;
	float gIblPadding;

	float4 gSkySunDirection;
	float4 gSkySunColor;
	float4 gSkyMoonColor;
	float4 gTimeOfDayParams;
	float4 gSkyCloudMotion;

	LocalEnvironmentZone gLocalEnvironmentZones[MaxLocalEnvironmentZones];
	int gLocalEnvironmentZoneCount;
	float3 gLocalEnvironmentZonePadding;
	float4 gPointShadowParams;

	// 追加平行光の影。gLights[].shadowMapIndex が添字になり、
	// 同じ添字で gShadowMap のスライス CascadeCount + index を指す。
	float4x4 gExtraDirectionalViewProj[MaxExtraDirectionalShadows];
	// x=有効本数, y=1テクセルのワールド長, z/w=予約。
	float4 gExtraDirectionalShadowParams;

	// カスケードごとの平行投影の深度レンジ（ワールド長）。
	// gShadowBias は正規化深度なので、これを掛けるとワールドでの
	// 実バイアス量が出る。C++ 側 LightConstantBuffer と並びを合わせること。
	float4 gCascadeDepthRange;
	// x=ワールド換算での受け側バイアス上限(m)。
	float4 gShadowBiasWorldLimit;
}

// 光を背にした面には、そもそも影は落ちない。
//
// シャドウマップは「光から見た深度」しか持たないので、光と反対を向いた面へも
// 影の形をそのまま塗ってしまう。直接光は N·L で自然に消えるが、
// 影はアンビエントとIBLにも掛かるため、影が届くはずのない壁に影の形が浮き出る。
//
// N·L が0以下なら影を無効化し、そこから滑らかに戻す。
// 急に切り替えると光の当たり始めに硬い線が出るうえ、
// 斜め入射はシャドウバイアスが効きにくくアクネも出やすい。
// しきい値は接触影 (ComputeCombinedContactHit の normalFade) と同じ値にしてある。
// ここを揃えないと、カスケード影と接触影の境目に段差が出る。
float ApplyShadowFacingGate(float visibility, float3 N, float3 L)
{
	const float ndl = dot(normalize(N), L);
	const float facing = saturate((ndl - 0.010f) / 0.18f);
	return lerp(1.0f, visibility, facing);
}

// 主平行光の向きを取り出す。無ければ既定の向きを返す。
float3 MainDirectionalLightDir()
{
	if (gLightCount > 0 && gLights[0].range < 0.0f)
	{
		const float3 p = gLights[0].position;
		return -p * rsqrt(max(dot(p, p), 1.0e-8f));
	}
	return normalize(float3(0.4f, 0.8f, -0.4f));
}

int SelectCascade(float viewDepth)
{
	if (viewDepth <= gCascadeSplits.x) return 0;
	if (viewDepth <= gCascadeSplits.y) return 1;
	if (viewDepth <= gCascadeSplits.z) return 2;
	return 3;
}

// 影の深度バイアス。面が光に対して浅い角度になるほど強める。
//
// 定数バイアスのままだと、光を浅く受ける面で自己遮蔽（シャドウアクネ）が出る。
// 太陽が低いとき、垂直な壁はまさにこの浅い角度になるため、
// 影が届くはずのない壁に影のような陰りが乗る。
//
// 式は前方描画の Lit_PS.hlsl / ComputeShadowBias と同一にしてある。
// ここが食い違うと、前方描画と遅延描画で影の出方がずれる。
// ライトがその場所を実際にどれだけ照らしているか（0..1）。
//
// 幾何減衰 (1 - d/range)^2 だけを見ると、Rangeの半分の距離で 0.25 まで落ちる。
// ゲームプレイ側のしきい値は 0.5 前後なので、intensity 88 の明るいライトの
// 真下に立っていても「照らされていない」と判定され、cmp_Light の影では
// プレイヤー判定がまったく動かなかった。
// 描画の明るさは intensity * att で決まるので、判定も同じ量で見る。
static const float kGameplayLitIlluminance = 1.0f;

float ComputeLightReach(PointLight light, float attenuation)
{
	const float luma = dot(max(light.color, 0.0f), float3(0.2126f, 0.7152f, 0.0722f));
	const float illuminance = attenuation * max(light.intensity, 0.0f) * max(luma, 1.0e-4f);
	return saturate(illuminance / kGameplayLitIlluminance);
}

// 1テクセル横へずれた時の深度差は tan(入射角) に比例する。
// 光を真横から受ける面（モデルの側面）ではこれが跳ね上がるため、
// 角度に比例しない一定量のバイアスではアクネ（縞・点滅）を消せない。
float ShadowSlopeTan(float ndl)
{
	const float safeNdl = max(ndl, 0.12f);
	return min(sqrt(saturate(1.0f - ndl * ndl)) / safeNdl, 8.0f);
}

// 受け側を法線方向へ逃がす量（ワールド長）。
// 法線方向へ動かすので、深度バイアスと違って影の位置をライト方向へずらさない。
// 「影が物から離れる」問題を戻さずにアクネだけを消せるのはこのため。
float ShadowNormalOffsetWorld(float texelWorld, float ndl)
{
	const float scale = max(gShadowNormalOffset, 0.0f);
	return texelWorld * scale * (1.0f + ShadowSlopeTan(ndl) * 1.9f);
}

float CascadeDepthRangeAt(int cascadeIndex)
{
	float4 ranges = gCascadeDepthRange;
	float r = (cascadeIndex == 0) ? ranges.x
			: ((cascadeIndex == 1) ? ranges.y
			: ((cascadeIndex == 2) ? ranges.z : ranges.w));
	return max(r, 1.0e-3f);
}

float CascadeTexelSizeAt(int cascadeIndex)
{
	float4 texels = gCascadeTexelSize;
	float t = (cascadeIndex == 0) ? texels.x
			: ((cascadeIndex == 1) ? texels.y
			: ((cascadeIndex == 2) ? texels.z : texels.w));
	return max(t, 1.0e-5f);
}

// 受け側の深度バイアス。
//
// gShadowBias は正規化深度で指定されるが、カスケードの平行投影は
// 上流のキャスターを収めるために深度レンジが数百ユニットへ広がっている。
// そのため 0.00045 程度でもワールドでは 0.1m 近いバイアスになり、
// 影がライトの方向へずれて、落とし主のオブジェクトから離れて見えていた。
//
// ここでワールド換算の実バイアス量に上限を掛ける。
// 上限は gShadowBiasWorldLimit.x（Shadow / CSM パネルの Bias World Limit）と
// カスケードのテクセル幅から決める。テクセルが粗い遠景ほど自動的に緩くなるので、
// 近景で影がぴったり合ったまま、遠景のアクネも抑えられる。
float ComputeDeferredShadowBias(float3 N, float3 L, int cascadeIndex)
{
	const float ndl = saturate(dot(normalize(N), L));
	const float slope = saturate((1.0f - ndl) * 2.0f);
	const float cascadeMul = 1.0f + (float)cascadeIndex * 0.22f;
	const float requested = gShadowBias * cascadeMul * (1.0f + slope * 1.6f);

	const float depthRange = CascadeDepthRangeAt(cascadeIndex);
	const float texelWorld = CascadeTexelSizeAt(cascadeIndex);
	// 斜めに光を受ける面ほど1テクセル内の深度差が大きいので、そのぶん上限を広げる。
	// CBがまだ埋まっていないフレームで 0 が入ると、上限が実質ゼロになって
	// 画面全体にアクネが出る。値が来ていないうちは既定値へ倒す。
	const float limitBase = (gShadowBiasWorldLimit.x > 1.0e-4f) ? gShadowBiasWorldLimit.x : 0.030f;
	const float slopeTan = ShadowSlopeTan(ndl);
	const float limitWorld = limitBase * (0.55f + slope * 1.35f)
		+ texelWorld * (1.0f + slopeTan * 1.6f);
	return min(requested, limitWorld / depthRange);
}

float SampleDeferredShadowCascade(int cascadeIndex, float3 receiverPos, float3 N)
{
	float4 lp = mul(float4(receiverPos, 1.0f), gLightViewProj[cascadeIndex]);
	if (abs(lp.w) <= 1.0e-6f) return 1.0f;

	float3 ndc = lp.xyz / lp.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f) return 1.0f;

	float2 suv = float2(ndc.x * 0.5f + 0.5f, -ndc.y * 0.5f + 0.5f);
	if (suv.x <= 0.0f || suv.x >= 1.0f || suv.y <= 0.0f || suv.y >= 1.0f)
		return 1.0f;

	float compareDepth = saturate(ndc.z - ComputeDeferredShadowBias(N, MainDirectionalLightDir(), cascadeIndex));
	float2 texel = 1.0f / max(gShadowMapSize, float2(1.0f, 1.0f));
	float radius = max(0.75f, gShadowPcfRadius * gShadowSoftness * (1.0f + (float)cascadeIndex * 0.15f));

	float sum = 0.0f;
	[unroll]
	for (int y = -2; y <= 2; ++y)
	{
		[unroll]
		for (int x = -2; x <= 2; ++x)
		{
			float2 duv = float2((float)x, (float)y) * texel * radius;
			sum += gShadowMap.SampleCmpLevelZero(gShadowSampler, float3(suv + duv, (float)cascadeIndex), compareDepth);
		}
	}
	return sum / 25.0f;
}

// 追加平行光の影。主平行光のようなカスケード分割はせず、
// gShadowMap のスライス CascadeCount + shadowMapIndex を1枚だけ引く。
float ComputeExtraDirectionalShadowVisibility(float3 worldPos, float3 N, PointLight light)
{
	int slot = light.shadowMapIndex;
	if (slot < 0 || slot >= MaxExtraDirectionalShadows || light.shadowStrength <= 0.0f)
		return 1.0f;
	if (gShadowMapSize.x <= 1.0f || gShadowMapSize.y <= 1.0f)
		return 1.0f;

	float texelWorld = max(gExtraDirectionalShadowParams.y, 1.0e-5f);
	float ndlExtra = saturate(dot(normalize(N), -normalize(light.position)));
	float3 receiverPos = worldPos + normalize(N) * (ShadowNormalOffsetWorld(texelWorld, ndlExtra)
		+ max(light.shadowNormalBias, 0.0f));

	float4 lp = mul(float4(receiverPos, 1.0f), gExtraDirectionalViewProj[slot]);
	if (abs(lp.w) <= 1.0e-6f) return 1.0f;

	float3 ndc = lp.xyz / lp.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f) return 1.0f;

	float2 suv = float2(ndc.x * 0.5f + 0.5f, -ndc.y * 0.5f + 0.5f);
	if (suv.x <= 0.0f || suv.x >= 1.0f || suv.y <= 0.0f || suv.y >= 1.0f)
		return 1.0f;

	float slope = ShadowSlopeTan(ndlExtra);
	float compareDepth = saturate(ndc.z - max(light.shadowBias, 0.0f) * (1.0f + slope * 1.2f));
	float2 texel = 1.0f / max(gShadowMapSize, float2(1.0f, 1.0f));
	float radius = max(0.75f, gShadowPcfRadius * max(light.shadowSoftness, 0.35f));

	float sum = 0.0f;
	[unroll]
	for (int y = -1; y <= 1; ++y)
	{
		[unroll]
		for (int x = -1; x <= 1; ++x)
		{
			float2 duv = float2((float)x, (float)y) * texel * radius;
			sum += gShadowMap.SampleCmpLevelZero(
				gShadowSampler, float3(suv + duv, (float)(CascadeCount + slot)), compareDepth);
		}
	}
	return lerp(1.0f, sum / 9.0f, saturate(light.shadowStrength));
}


// faceN / faceShadow: 凹凸（法線マップ）を含まない面の向きと、その向きで求めた影。
// 影の境界線のように「面として日向か影か」を見る処理で使う。凹凸込みの N で見ると、細かな傾きを影の縁と取り違える。
float ComputeShadow(float3 worldPos, float3 N, float3 faceN, out float faceShadow)
{
	faceShadow = 1.0f;
	if (gShadowStrength <= 1.0e-5f || gShadowMapSize.x <= 1.0f || gShadowMapSize.y <= 1.0f)
		return 1.0f;

	float3 viewPos = mul(float4(worldPos, 1.0f), mView).xyz;
	float viewDepth = max(viewPos.z, 0.0f);
	if (viewDepth <= 0.0f) return 1.0f;

	float distanceFade = 1.0f;
	if (gShadowDistance > 0.0f)
	{
		if (viewDepth >= gShadowDistance) return 1.0f;
		float fadeLength = max(gShadowDistance * 0.10f, 12.0f);
		distanceFade = saturate((gShadowDistance - viewDepth) / fadeLength);
	}

	int c = SelectCascade(viewDepth);
	float texelWorld = max(gCascadeTexelSize[c], 1.0e-5f);
	float ndlMain = saturate(dot(normalize(N), MainDirectionalLightDir()));
	float3 receiverPos = worldPos + normalize(N) * ShadowNormalOffsetWorld(texelWorld, ndlMain);
	float visibility = SampleDeferredShadowCascade(c, receiverPos, N);

	if (c < (CascadeCount - 1) && gCascadeFade > 0.0f)
	{
		float splitFar = (c == 0) ? gCascadeSplits.x : ((c == 1) ? gCascadeSplits.y : gCascadeSplits.z);
		float fade = min(gCascadeFade, splitFar * 0.08f);
		fade = max(fade, 0.0001f);
		float blendStart = splitFar - fade;
		if (viewDepth > blendStart)
		{
			float nextVisibility = SampleDeferredShadowCascade(c + 1, receiverPos, N);
			float t = saturate((viewDepth - blendStart) / fade);
			t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
			visibility = lerp(visibility, nextVisibility, t);
		}
	}

	// 光を背にした面には影を掛けない。
	// ここを通さないと、アンビエント/IBL 経由で裏向きの壁に影の形が出る。
	const float faceVisibility = ApplyShadowFacingGate(visibility, faceN, MainDirectionalLightDir());
	visibility = ApplyShadowFacingGate(visibility, N, MainDirectionalLightDir());

	const float litFloor = 1.0f - saturate(gShadowStrength);
	faceShadow = lerp(1.0f, lerp(litFloor, 1.0f, faceVisibility), distanceFade);
	return lerp(1.0f, lerp(litFloor, 1.0f, visibility), distanceFade);
}

float ComputeShadow(float3 worldPos, float3 N)
{
	float faceShadow;
	return ComputeShadow(worldPos, N, N, faceShadow);
}

// cmp_Light / cmp_GameLightEmitter がVisual Shadowを有効にしたポイントライト用。
// ライトごとの6方向深度キューブを比較し、画面外の遮蔽物を含めてモデルが落とす影を反映する。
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
		visibility += gPointShadowMap.SampleCmpLevelZero(gShadowSampler, float4(sampleDir, light.shadowMapIndex), compareDepth);
	}
	visibility *= (1.0f / 9.0f);
	return lerp(1.0f, visibility, saturate(light.shadowStrength));
}

// ============================================================================
// ここから下はゲームプレイ判定専用。描画では呼ばないので、
// DeferredLighting_PS 側では未使用としてコンパイラに除去される。
// ============================================================================

// 描画用の SampleDeferredShadowCascade との違いは PCF の広さだけ。
//
// 描画は柔らかい影を出すために gShadowPcfRadius * gShadowSoftness で大きくぼかす。
// その幅のぶん「影と判定される範囲」が、目に見える影より外側へ広がってしまう。
// 影の根本で、日向に立っているのに日陰と判定されるのはこれが原因。
//
// 人が「影の縁」と感じるのはぼけの中心なので、判定は狭い固定カーネルで取る。
float SampleShadowCascadeForGameplay(int cascadeIndex, float3 receiverPos, float3 N)
{
	float4 lp = mul(float4(receiverPos, 1.0f), gLightViewProj[cascadeIndex]);
	if (abs(lp.w) <= 1.0e-6f) return 1.0f;

	float3 ndc = lp.xyz / lp.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f) return 1.0f;

	float2 suv = float2(ndc.x * 0.5f + 0.5f, -ndc.y * 0.5f + 0.5f);
	if (suv.x <= 0.0f || suv.x >= 1.0f || suv.y <= 0.0f || suv.y >= 1.0f)
		return 1.0f;

	float compareDepth = saturate(ndc.z - ComputeDeferredShadowBias(N, MainDirectionalLightDir(), cascadeIndex));
	float2 texel = 1.0f / max(gShadowMapSize, float2(1.0f, 1.0f));

	// 2x2。1点だけだとテクセル境界でちらつくので、最小限だけ均す。
	float sum = 0.0f;
	[unroll]
	for (int y = 0; y < 2; ++y)
	{
		[unroll]
		for (int x = 0; x < 2; ++x)
		{
			float2 duv = (float2((float)x, (float)y) - 0.5f) * texel;
			sum += gShadowMap.SampleCmpLevelZero(
				gShadowSampler, float3(suv + duv, (float)cascadeIndex), compareDepth);
		}
	}
	return sum * 0.25f;
}

// 遮蔽率そのものを返す。0=完全に影、1=完全に日向。
//
// ComputeShadow との違いがもう1つある。
// あちらに入れた ApplyShadowFacingGate は、ここでは意図的に掛けていない。
// あれは「光を背にした面に影の形を塗らない」という見た目だけの補正で、
// 遮蔽そのものの判定ではないため。
//
// ここへ持ち込むと、太陽が低い時に上向きの面の N·L が小さくなり、
// 日陰に立っているのに日向と判定される。ステルスの判定が壊れる。
// 遮蔽は面の向きと無関係に決まるので、判定側は素の遮蔽率のままにする。
//
// もう1つの違いは、影の濃さ(gShadowStrength)を掛けないこと。
// 濃さは「どれだけ暗く見えるか」であって「どこまでが影か」ではない。
// 判定に濃さを混ぜると、影を薄く設定しただけで日陰が日向に化ける。
// 影の形と境界は遮蔽率だけで決まるので、判定はこちらを使う。
// そのカスケードのシャドウマップが、この点の情報を持っているか。
// 持っていればサンプルすべき受け側の座標を返す。
//
// 判定用のカスケード選択は、描画とは別の基準で行う。
// 描画は SelectCascade(viewDepth) で「カメラからの奥行き」で選ぶ。見た目はそれで正しい。
// だが同じ基準を判定に使うと、次の3つがすべて「カメラ次第で日向になる」原因になっていた。
//
//   1. カメラの後ろ（viewPos.z <= 0）は無条件で 1.0（日向）を返していた。
//      影の中に立っていても、カメラが向きを変えて背中側へ回った瞬間に日向判定になる。
//   2. 影の描画距離より奥も 1.0 を返していた。カメラが離れるだけで日向になる。
//   3. 奥行きでカスケードを選ぶため、カメラが前後するだけで同じワールド座標が
//      別のカスケードへ移る。粗いカスケードはテクセルが大きく、Normal Offset も
//      深度バイアスもそのぶん緩むので、影の中なのに光が漏れて日向になる。
//
// 判定では「その点を実際に含んでいる、一番細かいカスケード」を選ぶ。
// どのカスケードが含むかはカスケードの配置だけで決まり、カメラの向きには依らない。
// mView を一切使わないので、同じ場所に立っている限りカメラを回しても結果が変わらない。
bool TryGetGameplayCascadeReceiver(int cascadeIndex, float3 worldPos, float3 N, out float3 outReceiverPos)
{
	const float texelWorld = CascadeTexelSizeAt(cascadeIndex);
	const float3 n = normalize(N);
	const float ndlMain = saturate(dot(n, MainDirectionalLightDir()));
	outReceiverPos = worldPos + n * ShadowNormalOffsetWorld(texelWorld, ndlMain);

	float4 lp = mul(float4(outReceiverPos, 1.0f), gLightViewProj[cascadeIndex]);
	if (abs(lp.w) <= 1.0e-6f) return false;

	float3 ndc = lp.xyz / lp.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f) return false;

	float2 suv = float2(ndc.x * 0.5f + 0.5f, -ndc.y * 0.5f + 0.5f);
	// 端の数テクセルは PCF の足が外へ出て、影の無い場所を読んでしまう。
	// 内側だけを「情報を持っている」とみなし、縁は次のカスケードへ譲る。
	float2 edge = 2.0f / max(gShadowMapSize, float2(1.0f, 1.0f));
	if (suv.x <= edge.x || suv.x >= 1.0f - edge.x) return false;
	if (suv.y <= edge.y || suv.y >= 1.0f - edge.y) return false;
	return true;
}

// outHasData: 1 = どれかのカスケードがこの点を含んでいた（戻り値は本物の遮蔽率）
//             0 = どのカスケードにも入っていない（戻り値は1だが「日向」ではなく「不明」）
//
// 0 を「日向」として扱ってはいけない。呼び出し側は物理レイなど別の方法へ切り替えるか、
// 直前の判定を保つ。ここを取り違えると、シャドウマップの外＝日向になってしまう。
float ComputeShadowVisibilityForGameplayEx(float3 worldPos, float3 N, out float outHasData)
{
	outHasData = 0.0f;
	if (gShadowStrength <= 1.0e-5f || gShadowMapSize.x <= 1.0f || gShadowMapSize.y <= 1.0f)
		return 1.0f;

	int chosen = -1;
	float3 receiverPos = worldPos;

	// 細かい側から順に見て、最初に含んだものを使う。
	[unroll]
	for (int c = 0; c < CascadeCount; ++c)
	{
		float3 candidate = worldPos;
		const bool contains = TryGetGameplayCascadeReceiver(c, worldPos, N, candidate);
		if (contains && chosen < 0)
		{
			chosen = c;
			receiverPos = candidate;
		}
	}

	if (chosen < 0) return 1.0f;

	outHasData = 1.0f;
	return saturate(SampleShadowCascadeForGameplay(chosen, receiverPos, N));
}

float ComputeShadowVisibilityForGameplay(float3 worldPos, float3 N)
{
	float hasData = 0.0f;
	return ComputeShadowVisibilityForGameplayEx(worldPos, N, hasData);
}

#endif // DEFERRED_SHADOW_SAMPLING_HLSLI
