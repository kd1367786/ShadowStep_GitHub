cbuffer cbTemporalAccumulation : register(b0)
{
	float4 g_ScreenSize; // x=w, y=h, z=1/w, w=1/h
	float4 g_Params0;
	float4 g_Params1;
};

Texture2D g_CurrentColor : register(t0);
Texture2D g_HistoryColor : register(t1);
Texture2D g_CurrentDepth : register(t2);
Texture2D g_PreviousDepth : register(t3);
Texture2D g_MotionVectors : register(t4);

SamplerState g_LinearClamp : register(s0);
SamplerState g_PointClamp : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

static float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

static float3 SafeColor(float3 c)
{
	c = max(c, float3(0.0f, 0.0f, 0.0f));
	c = min(c, float3(65504.0f, 65504.0f, 65504.0f));
	return c;
}

// Standard DirectX depth (0..1, non-reversed) is strongly compressed in the distance.
// 1/(1-depth) behaves approximately like view-space distance, so the relative difference
// remains useful for rejecting far-distance disocclusions without requiring near/far values.
static float RelativeDepthDifference(float currentDepth, float previousDepth)
{
	const float currentLike = rcp(max(1.0f - currentDepth, 1.0e-5f));
	const float previousLike = rcp(max(1.0f - previousDepth, 1.0e-5f));
	return abs(currentLike - previousLike) / max(max(currentLike, previousLike), 1.0f);
}

float4 main(PSInput input) : SV_TARGET
{
	const float2 uv = input.UV;
	const float2 invSize = g_ScreenSize.zw;

	const float4 current4 = g_CurrentColor.SampleLevel(g_LinearClamp, uv, 0);
	const float3 current = SafeColor(current4.rgb);
	const float currentDepth = g_CurrentDepth.SampleLevel(g_PointClamp, uv, 0).r;
	const int debugMode = (int)g_Params1.w;
	const bool alphaMaskStabilizeMode = (debugMode == 4);

	if (g_Params1.z > 0.5f || currentDepth >= 0.999999f)
	{
		if (debugMode == 1) return float4(0.0f, 0.0f, 0.0f, current4.a);
		return float4(current, current4.a);
	}

	const float2 motionPx = g_MotionVectors.SampleLevel(g_PointClamp, uv, 0).rg;
	const float2 prevUv = uv + motionPx * invSize;

	bool validHistory = all(prevUv >= float2(0.0f, 0.0f)) && all(prevUv <= float2(1.0f, 1.0f));
	const float prevDepth = validHistory ? g_PreviousDepth.SampleLevel(g_PointClamp, prevUv, 0).r : 1.0f;

	const float rawDepthDiff = abs(currentDepth - prevDepth);
	const float depthEdge = max(abs(ddx(currentDepth)), abs(ddy(currentDepth)));

	// Silhouette edges must be stricter, not looser. The previous implementation enlarged
	// the threshold at depth edges and allowed stale foreground/background history to leak.
	const float edgeScale = saturate(depthEdge / max(g_Params0.y * 2.0f, 1.0e-6f));
	const float rawDepthThreshold = lerp(g_Params0.y, g_Params0.y * 0.40f, edgeScale);
	const float rawDepthAccept = validHistory
		? saturate(1.0f - rawDepthDiff / max(rawDepthThreshold, 1.0e-6f))
		: 0.0f;

	const float relativeDepthDiff = validHistory ? RelativeDepthDifference(currentDepth, prevDepth) : 1.0f;
	const float relativeDepthThreshold = max(g_Params0.y * 10.0f, 0.018f);
	const float relativeDepthAccept = validHistory
		? saturate(1.0f - relativeDepthDiff / relativeDepthThreshold)
		: 0.0f;

	const float depthAccept = min(rawDepthAccept, relativeDepthAccept);

	// Use nearby motion as well as the center pixel. A newly exposed background pixel often
	// has zero/camera-only velocity while the moving object is one or two pixels away.
	// Looking around the pixel suppresses the characteristic trailing silhouette.
	float maxMotionLen = length(motionPx);
	[unroll]
	for (int my = -1; my <= 1; ++my)
	{
		[unroll]
		for (int mx = -1; mx <= 1; ++mx)
		{
			const float2 muv = uv + float2((float)mx, (float)my) * invSize;
			const float2 neighborMotion = g_MotionVectors.SampleLevel(g_PointClamp, muv, 0).rg;
			maxMotionLen = max(maxMotionLen, length(neighborMotion));
		}
	}

	const float motionRange = max(g_Params1.x, 1.0f);
	const float motionLinear = saturate(1.0f - maxMotionLen / motionRange);
	const float motionFast = saturate(1.0f - maxMotionLen / max(motionRange * 0.25f, 1.0f));
	const float motionAccept = motionLinear * lerp(1.0f, motionFast, 0.75f);

	float3 cMin = current;
	float3 cMax = current;

	[unroll]
	for (int y = -1; y <= 1; ++y)
	{
		[unroll]
		for (int x = -1; x <= 1; ++x)
		{
			float2 suv = uv + float2((float)x, (float)y) * invSize;
			float3 s = SafeColor(g_CurrentColor.SampleLevel(g_LinearClamp, suv, 0).rgb);
			cMin = min(cMin, s);
			cMax = max(cMax, s);
		}
	}

	float4 history4 = g_HistoryColor.SampleLevel(g_LinearClamp, prevUv, 0);
	float3 history = SafeColor(history4.rgb);

	const float margin = g_Params0.w;
	const float3 clampMin = max(cMin - float3(margin, margin, margin), float3(0.0f, 0.0f, 0.0f));
	const float3 clampMax = cMax + float3(margin, margin, margin);
	const float3 clampedHistory = lerp(history, clamp(history, clampMin, clampMax), g_Params0.z);

	const float currentLuma = Luma(current);
	const float historyLuma = Luma(clampedHistory);
	const float lumaDiff = abs(currentLuma - historyLuma);
	const float relativeLumaDiff = lumaDiff / max(max(currentLuma, historyLuma), 0.10f);
	const float reactiveStrength = 1.0f + g_Params1.y * 4.0f;
	const float reactiveAccept = saturate(1.0f - relativeLumaDiff * reactiveStrength);

	// 静止フレームではエッジ用の履歴カットを緩める。
	//
	// reactiveAccept と下のneighborhood減衰は、動いている物の残像を防ぐためのもの。
	// ところがジッターの効いたエッジでは、静止していても現在色と履歴色が毎フレーム
	// 食い違うため両方が強く効き、実効の履歴重みが 0.2 前後まで落ちていた。
	// 蓄積窓が1〜2フレームでは8位相のジッターを平均できず、
	// 静止画なのにエッジだけが揺れて見える。
	//
	// 残像は「動き」か「遮蔽の変化」が無ければ原理的に起きない。
	// 動きが無く深度も一致しているフレームに限ってカットを外し、
	// ジッターを収束させる。動き出せば今までどおりの厳しい判定へ戻る。
	const float staticFactor = saturate(1.0f - maxMotionLen * 6.0f) * depthAccept;

	// 8位相を平均するには蓄積窓が8フレーム以上必要。1/(1-w) >= 8 なので w >= 0.875。
	float baseWeight = saturate(g_Params0.x);
	baseWeight = lerp(baseWeight, max(baseWeight, 0.93f), staticFactor);

	const float reactiveAcceptStable = lerp(reactiveAccept, 1.0f, staticFactor);

	float historyWeight = baseWeight * depthAccept * motionAccept * reactiveAcceptStable;

	const float neighborhoodRange = Luma(cMax - cMin);
	const float edgePenalty = lerp(1.02f, 0.72f, saturate(neighborhoodRange * 4.0f));
	historyWeight *= lerp(edgePenalty, 1.0f, staticFactor);
	historyWeight = saturate(historyWeight);

	float alphaMin = current4.a;
	float alphaMax = current4.a;
	float alphaMaxNeighborhood = current4.a;
	[unroll]
	for (int ay = -1; ay <= 1; ++ay)
	{
		[unroll]
		for (int ax = -1; ax <= 1; ++ax)
		{
			float2 auv = uv + float2((float)ax, (float)ay) * invSize;
			float a = g_CurrentColor.SampleLevel(g_LinearClamp, auv, 0).a;
			alphaMin = min(alphaMin, a);
			alphaMax = max(alphaMax, a);
			alphaMaxNeighborhood = max(alphaMaxNeighborhood, a);
		}
	}

	const float clampedHistoryAlpha = lerp(history4.a, clamp(history4.a, alphaMin - margin, alphaMax + margin), g_Params0.z);

	if (alphaMaskStabilizeMode)
	{
		const float currentMask = saturate(alphaMaxNeighborhood);
		const float historyMask = validHistory ? saturate(clampedHistoryAlpha) : 0.0f;
		const float ssrMask = saturate(max(currentMask, historyMask) * 1.65f);
		historyWeight *= ssrMask;
	}

	const float3 outColor = lerp(current, clampedHistory, historyWeight);
	const float outAlpha = alphaMaskStabilizeMode
		? max(current4.a, lerp(current4.a, saturate(clampedHistoryAlpha), historyWeight))
		: lerp(current4.a, clampedHistoryAlpha, historyWeight);

	if (debugMode == 1)
		return float4(float3(historyWeight, historyWeight, historyWeight), 1.0f);
	if (debugMode == 2)
		return float4(depthAccept, motionAccept, reactiveAccept, 1.0f);
	if (debugMode == 3)
		return float4(clampedHistory, current4.a);

	return float4(outColor, outAlpha);
}
