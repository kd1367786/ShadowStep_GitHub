// 太陽のグレア（画面空間）。
//
// 以前のレンズフレアは空（Skybox_PS）の中で描いていたため、空の画素にしか出ず、
// 柱や建物で途中から切れて作り物に見えた。また太陽が物に隠れても消えなかった。
// ここではシーンの深度から「太陽がどれだけ見えているか」を測り、その分だけ次の光をシーンへ加算する:
//   1. 光芒（ゴッドレイ）: 画素から太陽へ向かって深度を辿り、空が見えている所だけ光を集める。
//      柱や木の隙間から放射状に伸びる光の筋になる。
//   2. 光条（スターバースト）: 太陽から放射状に伸びる細い光の線と、横に伸びる筋。
//   3. ゴースト: 太陽と画面中心を結ぶ線の上に並ぶ六角形・円の光（レンズ内の反射）と、虹色の輪。
//   4. ベーリンググレア: 太陽を見ると画面全体が白く霞む（目がくらむ）。
// どれも太陽の見えている割合（visibility）を掛けるので、太陽が柱に隠れると全部消える。
// 加算ブレンドで HDR のシーンへ足す（ブルーム・トーンマップの前）。

cbuffer cbSunGlare : register(b0)
{
	float4x4 g_ViewProj;      // 転置済み（mul(v, M)）
	float4   g_SunDir_Master; // xyz = シーンから太陽への向き（ワールド）, w = 全体の強さ（昼・晴れ）
	float4   g_SunColor_Time; // rgb = 太陽の色, w = 時間（秒）
	float4   g_ScreenSize;    // xy = 解像度, zw = 1/解像度
	float4   g_Strength;      // x = 光芒, y = ゴースト, z = ベーリンググレア, w = 光条
	float4   g_RayParams;     // x = 光芒の減衰, y = 光芒の長さ(0..1), z = 太陽の見かけの半径(UV), w = 予約
};

Texture2D    g_Unused0    : register(t0);
Texture2D    g_Depth      : register(t1);
SamplerState g_LinearClamp : register(s0);
SamplerState g_PointClamp  : register(s1);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float kTau = 6.28318530718f;

float InterleavedGradientNoise(float2 pixel)
{
	return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

float Hash11(float x)
{
	return frac(sin(x * 127.1f) * 43758.5453f);
}

// その UV に空そのもの（深度 1.0）が見えているか。
// 空に浮かぶ天体は深度 0.9999996 を書く（SkyBody.hlsl）ので、ここでは遮る物として扱われる。
// 他の処理の「空」判定（0.999999 以上）より厳しいしきい値にしているのはそのため。
static const float kPureSkyDepth = 0.9999999f;

float SkyMask(float2 uv)
{
	// 画面の外は深度が無い。以前は「見えている」とみなしていたため、太陽が画面の上の外にあると
	// 手前の塔や柱に隠れていても光芒・光条が出ていた。
	// いちばん近い画面の端の画素で代わりに判定する。遮る物が画面の端まで続いていれば隠れている扱い、
	// 端に空が見えていれば今までどおり光が差す。
	float2 halfTexel = 0.5f / max(g_ScreenSize.xy, float2(1.0f, 1.0f));
	float2 clampedUv = clamp(uv, halfTexel, 1.0f - halfTexel);
	float d = g_Depth.SampleLevel(g_PointClamp, clampedUv, 0).r;
	return (d >= kPureSkyDepth) ? 1.0f : 0.0f;
}

// 太陽の円盤のまわりを 1 + 8 + 16 点で調べ、空が見えている割合を返す。
// radiusScale で調べる範囲を広げられる（光芒用に、太陽の少し外まで見る）。
float SunVisibility(float2 sunUv, float aspect, float radiusScale)
{
	float r = g_RayParams.z * radiusScale;
	float sum = SkyMask(sunUv);
	float count = 1.0f;
	[unroll]
	for (int ring = 1; ring <= 2; ++ring)
	{
		int n = ring * 8;
		float rr = r * (float)ring * 0.5f;
		for (int i = 0; i < n; ++i)
		{
			float a = (float)i / (float)n * kTau + ring * 0.4f;
			float2 o = float2(cos(a) / aspect, sin(a)) * rr;
			sum += SkyMask(sunUv + o);
			count += 1.0f;
		}
	}
	return sum / count;
}

// 正六角形の内側（1 で中、0 で外）。p は半径 1 に正規化済み。
float HexShape(float2 p, float softness)
{
	p = abs(p);
	float d = max(dot(p, float2(0.8660254f, 0.5f)), p.y);
	return 1.0f - smoothstep(1.0f - softness, 1.0f, d);
}

float3 Spectrum(float t)
{
	// 虹色（0..1）。
	return saturate(float3(
		abs(t * 6.0f - 3.0f) - 1.0f,
		2.0f - abs(t * 6.0f - 2.0f),
		2.0f - abs(t * 6.0f - 4.0f)));
}

float4 main(PSInput input) : SV_TARGET
{
	float master = g_SunDir_Master.w;
	if (master <= 1.0e-4f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	float3 sunDir = normalize(g_SunDir_Master.xyz);
	float4 clip = mul(float4(sunDir, 0.0f), g_ViewProj);
	// カメラの後ろにある太陽は何も出さない。
	if (clip.w <= 1.0e-4f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);
	float2 sunNdc = clip.xy / clip.w;
	float2 sunUv = sunNdc * float2(0.5f, -0.5f) + 0.5f;

	float aspect = g_ScreenSize.x / max(g_ScreenSize.y, 1.0f);
	// 画面の外へ出ていくほど弱く（少し外までは光芒が画面へ差し込む）。
	float2 outside = max(abs(sunNdc) - 1.0f, 0.0f);
	float onScreen = 1.0f - smoothstep(0.0f, 0.6f, length(outside));
	if (onScreen <= 1.0e-4f)
		return float4(0.0f, 0.0f, 0.0f, 0.0f);

	float visibility = SunVisibility(sunUv, aspect, 1.0f) * onScreen;
	// 光芒の出る量。太陽の 3 倍の範囲で空が見えている割合。
	// 太陽が柱の真後ろに完全に隠れていれば 0 になり、筋は出ない。
	// 縁から少し覗いている時（隙間から差す時）だけ、見えている量に応じて筋が出る。
	float rayVisibility = saturate(SunVisibility(sunUv, aspect, 3.0f) * 1.6f) * onScreen;
	float3 sunColor = max(g_SunColor_Time.rgb, 0.0f);
	float2 uv = input.UV;

	// 縦横比をそろえた座標（太陽からの距離・角度に使う）。
	float2 toPixel = (uv - sunUv) * float2(aspect, 1.0f);
	float dist = length(toPixel);

	float3 col = 0.0f;

	// ---- 1. 光芒（ゴッドレイ） ----
	// 太陽のまわりの見えている量（rayVisibility）で出す。太陽が完全に隠れたら出ない。
	float rayStrength = g_Strength.x * rayVisibility;
	if (rayStrength > 1.0e-4f)
	{
		const int kSteps = 40;
		float2 delta = (sunUv - uv) * (g_RayParams.y / (float)kSteps);
		float jitter = InterleavedGradientNoise(input.Pos.xy);
		float2 p = uv + delta * jitter;
		float decay = g_RayParams.x;
		float weight = 1.0f;
		float accum = 0.0f;
		float norm = 0.0f;
		[loop]
		for (int i = 0; i < kSteps; ++i)
		{
			accum += SkyMask(p) * weight;
			norm += weight;
			weight *= decay;
			p += delta;
		}
		float shafts = accum / max(norm, 1.0e-4f);
		// 太陽から遠い所ほど弱く。画面の端まで届くが、太陽のまわりで最も濃い。
		float falloff = exp(-dist * 2.2f) * 0.85f + exp(-dist * 0.7f) * 0.15f;
		// 物の上に重なる筋は、手前の空気に光が差している分だけ（弱く）。
		// 強くすると、光の届かない木や地面の上に光が漏れて見える。
		float selfSky = SkyMask(uv);
		col += sunColor * shafts * falloff * lerp(0.30f, 0.60f, selfSky) * rayStrength;
	}

	// ここから下はレンズの中で起きる光なので、太陽が隠れると消える。
	if (visibility > 1.0e-4f)
	{
		// ---- 2. 光条（スターバースト）と横の筋 ----
		float starStrength = g_Strength.w;
		if (starStrength > 1.0e-4f)
		{
			float angle = atan2(toPixel.y, toPixel.x);
			float rot = g_SunColor_Time.w * 0.02f;
			// 太い 6 本 + 細かい不規則な筋。
			float spikes6 = pow(abs(cos(angle * 3.0f + rot)), 220.0f);
			float fine = 0.0f;
			[unroll]
			for (int k = 0; k < 3; ++k)
			{
				float f = 9.0f + k * 7.0f;
				float h = Hash11(floor((angle / kTau + 0.5f) * f * 6.0f) + k * 17.0f);
				fine += pow(abs(cos(angle * f + rot * (1.0f + k) + k)), 600.0f) * (0.4f + h * 0.6f);
			}
			float spikeLen = exp(-dist / 0.42f);
			float fineLen = exp(-dist / 0.22f);
			float core = exp(-dist / 0.012f) * 3.0f + exp(-dist / 0.05f) * 0.6f;
			float anamorphic = exp(-abs(toPixel.y) / 0.0035f) * exp(-abs(toPixel.x) / 0.55f);
			float3 streakTint = lerp(sunColor, sunColor * float3(0.75f, 0.85f, 1.15f), 0.5f);
			col += sunColor * (spikes6 * spikeLen * 1.2f + fine * fineLen * 0.6f + core) * starStrength * visibility;
			col += streakTint * anamorphic * 0.35f * starStrength * visibility;
		}

		// ---- 3. ゴースト（六角形・円）と虹色の輪 ----
		float ghostStrength = g_Strength.y;
		if (ghostStrength > 1.0e-4f)
		{
			// 太陽が画面の中心に近いほどゴーストは中心に集まって弱くなる（本物のレンズと同じ）。
			float centerDist = length(sunNdc * float2(aspect, 1.0f));
			float ghostFade = smoothstep(0.05f, 0.45f, centerDist);
			float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);

			// 太陽と画面中心を結ぶ線の上の位置（-1 で中心の反対側）と、大きさ・色。
			static const float kGhostT[6] = { 0.42f, -0.18f, -0.46f, -0.72f, -1.05f, -1.45f };
			static const float kGhostSize[6] = { 0.050f, 0.090f, 0.035f, 0.140f, 0.065f, 0.200f };
			static const float kGhostHex[6] = { 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f };
			static const float3 kGhostTint[6] =
			{
				float3(1.00f, 0.80f, 0.45f),
				float3(0.45f, 0.75f, 1.00f),
				float3(0.95f, 0.55f, 1.00f),
				float3(0.55f, 1.00f, 0.70f),
				float3(1.00f, 0.60f, 0.40f),
				float3(0.50f, 0.65f, 1.00f),
			};
			float3 ghosts = 0.0f;
			[unroll]
			for (int g = 0; g < 6; ++g)
			{
				float2 center = sunNdc * kGhostT[g];
				float2 q = (ndc - center) * float2(aspect, 1.0f) / kGhostSize[g];
				float shape = (kGhostHex[g] > 0.5f)
					? HexShape(q, 0.18f)
					: (1.0f - smoothstep(0.75f, 1.0f, length(q)));
				// 縁が少し明るい（レンズの絞りの形が縁で強く出る）。
				float rim = saturate(length(q)) * 0.6f + 0.4f;
				ghosts += kGhostTint[g] * shape * rim;
			}
			col += ghosts * sunColor * 0.10f * ghostStrength * ghostFade * visibility;

			// 太陽を中心にした淡い虹色の輪。
			float ringR = 0.38f;
			float ringW = 0.025f;
			float ringT = saturate((dist - (ringR - ringW)) / (2.0f * ringW));
			float ring = exp(-pow((dist - ringR) / ringW, 2.0f));
			col += Spectrum(ringT) * ring * sunColor * 0.06f * ghostStrength * visibility;
		}

		// ---- 4. ベーリンググレア（目がくらむ） ----
		float glareStrength = g_Strength.z;
		if (glareStrength > 1.0e-4f)
		{
			// 太陽を画面の中央で見るほど強い。画面全体を一様に白ませ、太陽のまわりは更に強く。
			float facing = 1.0f - saturate(length(sunNdc * float2(aspect, 1.0f)) / 1.6f);
			facing = facing * facing * facing;
			float veil = facing * 0.22f + exp(-dist / 0.28f) * 0.55f * (0.4f + facing * 0.6f);
			col += sunColor * veil * glareStrength * visibility;
		}
	}

	col *= master;
	return float4(max(col, 0.0f), 0.0f);
}
