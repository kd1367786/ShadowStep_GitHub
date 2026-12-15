// 地面投影インジケーター。
//
// 深度からワールド座標を復元し、ピクセルごとに扇形／輪の内外を数式で判定する。
// メッシュを持たないので分割数が無く、距離を変えても縁は滑らかなまま。
// 判定に使う面は「実際に見えている面」そのものなので、坂・階段・小物の上へ自動で沿う。

// 影のサンプリングを描画と共有する。
// 安全域オーバーレイ（プレイヤーが立てる影を地面に描く）が、
// ゲーム判定とまったく同じ ComputeShadow を使えるようにするため。
//
// このヘッダーは t0..t10 / s0..s2 / b0 / b2 を使う。
// このシェーダー自身のリソースはぶつからないよう高い番号へ寄せてある。
#include "../DeferredLightingShader/DeferredShadowSampling.hlsli"

cbuffer cbGroundIndicator : register(b1)
{
	float4x4 g_InvProjection;
	float4x4 g_InvView;
	float4   g_ScreenSize;        // x=w, y=h, z=1/w, w=1/h
	float4   g_Meta;              // x=count

	float4   g_OriginRange[8];    // xyz=origin, w=range
	float4   g_Shape[8];          // x=forwardYaw, y=halfArcRadians, z=innerRadius, w=kind
	float4   g_BaseColor[8];      // rgb=fill color, a=fill alpha
	float4   g_AccentColor[8];    // rgb=ring color, a=ring strength
	float4   g_EdgeColor[8];      // rgb=outer edge color, a=edge strength
	float4   g_Anim[8];           // x=progress01, y=time, z=alert, w=occlusionValid
	float4   g_Fade[8];           // x=farAlphaRatio, y=fadeCurve, z=scanStrength, w=rimStrength
	float4   g_Line[8];           // x=ringThickness, y=edgeThickness, z=verticalFalloff, w=reserved
	float4   g_Occlusion[64];     // 8 indicators * 8 float4 (= 32 slots each)
};

// DeferredShadowSampling.hlsli が t0..t10 / s0..s2 を占有しているので、
// このパス自身のリソースは番号を離しておく。
Texture2D    g_SceneColor  : register(t20);
Texture2D    g_Depth       : register(t21);
SamplerState g_LinearClamp : register(s10);
SamplerState g_PointClamp  : register(s11);

#define INDICATOR_KIND_VISION_CONE 0
#define INDICATOR_KIND_ATTACK_TELEGRAPH 1
// 安全域オーバーレイ。範囲内の地面を「影か日向か」で塗り分ける。
// 判定と同じ ComputeShadow を使うので、見えている境界がそのままゲームの境界になる。
#define INDICATOR_KIND_SAFE_SHADOW 2
// 解放ゾーン。「ここに入れば外れる」地点を示す全周の円。
#define INDICATOR_KIND_UNLOCK_ZONE 3
#define OCCLUSION_SLOTS 32
#define OCCLUSION_VEC4S 8

static const float kPi = 3.14159265359f;
static const float kTwoPi = 6.28318530718f;
// 1ピクセルぶんのワールド距離。main でループに入る前に一度だけ求める（ループ内で微分を取らないため）。
static float g_PixelWorld = 0.01f;

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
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

float3 ViewToWorld(float3 viewPos)
{
	float4 world = mul(float4(viewPos, 1.0f), g_InvView);
	return world.xyz / max(abs(world.w), 1.0e-6f);
}

// [-pi, pi] へ折り返す。
float WrapPi(float a)
{
	a = fmod(a + kPi, kTwoPi);
	if (a < 0.0f) a += kTwoPi;
	return a - kPi;
}

// 遮蔽テーブルの1スロットを読む。cbuffer への動的インデックスはそのまま使える。
float ReadOcclusionSlot(int indicator, int slot)
{
	int vecIndex = indicator * OCCLUSION_VEC4S + (slot >> 2);
	int component = slot & 3;
	float4 v = g_Occlusion[vecIndex];
	// 分岐なしで1成分を選ぶ。
	float4 pick = float4(component == 0, component == 1, component == 2, component == 3);
	return dot(v, pick);
}

// 扇の角度範囲を等分したテーブルから、この方向の到達距離を補間で引く。
// テーブルは CPU 側の視線 Ray（AI の Line of Sight と同じ物理ワールド）で作る。
float SampleVisibleDistance(int indicator, float delta, float halfArc, float range, float valid)
{
	float u = saturate((delta + halfArc) / max(halfArc * 2.0f, 1.0e-5f));
	float f = u * (float)(OCCLUSION_SLOTS - 1);
	int i0 = clamp((int)floor(f), 0, OCCLUSION_SLOTS - 1);
	int i1 = min(i0 + 1, OCCLUSION_SLOTS - 1);

	float d0 = ReadOcclusionSlot(indicator, i0);
	float d1 = ReadOcclusionSlot(indicator, i1);
	float sampled = lerp(d0, d1, saturate(f - (float)i0));

	// テーブルが無効なフレームは遮蔽なし扱い。分岐なしで選ぶ。
	return lerp(range, sampled, step(0.5f, valid));
}

// 地面へ投影する表示なので、壁や兵士自身の胴体まで塗らないよう高さで落とす。
// 坂や階段には乗ってほしいので、切り捨てずになだらかに減衰させる。
float ComputeHeightMask(float deltaY, float falloff)
{
	float f = max(falloff, 0.05f);
	return 1.0f - smoothstep(f * 0.6f, f, abs(deltaY));
}

// 深度から復元した面の向き（ワールド空間の法線）。
// 上下・左右の隣の深度を読み、差が小さい側を使う。
// こうするとモデルの輪郭（手前と奥の境目）で法線が壊れにくい。
float3 ReconstructWorldNormal(float2 uv, float3 centerWorld)
{
	const float2 texel = g_ScreenSize.zw;

	const float2 uvR = ClampScreenUV(uv + float2(texel.x, 0.0f));
	const float2 uvL = ClampScreenUV(uv - float2(texel.x, 0.0f));
	const float2 uvD = ClampScreenUV(uv + float2(0.0f, texel.y));
	const float2 uvU = ClampScreenUV(uv - float2(0.0f, texel.y));

	const float3 pR = ViewToWorld(ReconstructViewPosition(uvR, g_Depth.SampleLevel(g_PointClamp, uvR, 0).r));
	const float3 pL = ViewToWorld(ReconstructViewPosition(uvL, g_Depth.SampleLevel(g_PointClamp, uvL, 0).r));
	const float3 pD = ViewToWorld(ReconstructViewPosition(uvD, g_Depth.SampleLevel(g_PointClamp, uvD, 0).r));
	const float3 pU = ViewToWorld(ReconstructViewPosition(uvU, g_Depth.SampleLevel(g_PointClamp, uvU, 0).r));

	const float3 dR = pR - centerWorld;
	const float3 dL = centerWorld - pL;
	const float3 dD = pD - centerWorld;
	const float3 dU = centerWorld - pU;

	const float3 dx = (dot(dR, dR) < dot(dL, dL)) ? dR : dL;
	const float3 dy = (dot(dD, dD) < dot(dU, dU)) ? dD : dU;

	const float3 n = cross(dy, dx);
	const float len = length(n);
	// 退化したら上向き扱い（従来どおり塗る）。
	return (len > 1.0e-8f) ? n / len : float3(0.0f, 1.0f, 0.0f);
}

// 地面とみなせる面だけを残すマスク。
// 壁・木の幹・岩の側面のような垂直に近い面へ投影すると、
// 「地面は水平」という前提の影判定や境界の加算光がそこへ乗って白く浮いてしまう。
// 坂（〜45度程度）には乗せたいので、なだらかに落とす。
float ComputeSlopeMask(float3 worldNormal)
{
	return smoothstep(0.55f, 0.80f, abs(worldNormal.y));
}

void AccumulateVisionCone(
	int i,
	float radius,
	float delta,
	float halfArc,
	float visibleDistance,
	float heightMask,
	inout float3 fillColor,
	inout float fillAlpha,
	inout float3 glow)
{
	float range = g_OriginRange[i].w;
	float farAlphaRatio = g_Fade[i].x;
	float fadeCurve = g_Fade[i].y;
	float scanStrength = g_Fade[i].z;
	float rimStrength = g_Fade[i].w;
	float alert = g_Anim[i].z;
	float time = g_Anim[i].y;

	// 扇の外側の縁。1ピクセル分ではなく角度で少しぼかす。
	// 距離が遠いほど1ピクセルあたりの角度が小さくなるので、距離で幅を調整する。
	float angularSoftness = max(0.02f, 0.35f / max(radius, 0.5f));
	float angleMask = 1.0f - smoothstep(halfArc - angularSoftness, halfArc, abs(delta));

	// 遮蔽で切られた先は塗らない。壁際は少しぼかして硬さを消す。
	float distanceMask = 1.0f - smoothstep(visibleDistance - 0.12f, visibleDistance, radius);

	float mask = angleMask * distanceMask * heightMask;
	if (mask <= 0.0f) return;

	// 距離フェード。兵士から遠いほど薄い。
	float t = saturate(radius / max(range, 1.0e-4f));
	float fade = lerp(1.0f, farAlphaRatio, pow(t, fadeCurve));

	// 警戒時の脈動。
	float pulse = 1.0f + alert * 0.16f * sin(time * 5.0f);

	float alpha = g_BaseColor[i].a * fade * mask * pulse;

	fillColor = lerp(fillColor, g_BaseColor[i].rgb, saturate(alpha / max(fillAlpha + alpha, 1.0e-4f)));
	fillAlpha = saturate(fillAlpha + alpha * (1.0f - fillAlpha));

	// 外側へ流れるスキャン線。
	if (scanStrength > 0.0f)
	{
		float scan = frac(t * 3.0f - time * 0.55f);
		float band = smoothstep(0.86f, 1.0f, scan);
		glow += g_BaseColor[i].rgb * band * scanStrength * mask * fade;
	}

	// 到達距離の縁取り。壁で切られた場所にも出るので、視界の輪郭が読みやすい。
	if (rimStrength > 0.0f)
	{
		float rimWidth = max(0.10f, visibleDistance * 0.03f);
		float rim = 1.0f - smoothstep(0.0f, rimWidth, abs(radius - visibleDistance));
		glow += g_AccentColor[i].rgb * rim * rimStrength * angleMask * heightMask;
	}
}

void AccumulateAttackTelegraph(
	int i,
	float radius,
	float delta,
	float halfArc,
	float heightMask,
	inout float3 fillColor,
	inout float fillAlpha,
	inout float3 glow)
{
	float range = g_OriginRange[i].w;
	float inner = g_Shape[i].z;
	float progress = g_Anim[i].x;
	float ringThickness = g_Line[i].x;
	float edgeThickness = g_Line[i].y;

	float angularSoftness = max(0.02f, 0.30f / max(radius, 0.5f));
	float angleMask = 1.0f - smoothstep(halfArc - angularSoftness, halfArc, abs(delta));
	if (angleMask <= 0.0f) return;

	// 内周より内側は攻撃範囲ではない。
	float innerMask = smoothstep(inner - 0.06f, inner + 0.06f, radius);
	float outerMask = 1.0f - smoothstep(range - 0.04f, range + 0.04f, radius);
	float areaMask = angleMask * innerMask * outerMask * heightMask;

	// 薄い塗りつぶし。ここが攻撃の当たる範囲。
	float alpha = g_BaseColor[i].a * areaMask;
	fillColor = lerp(fillColor, g_BaseColor[i].rgb, saturate(alpha / max(fillAlpha + alpha, 1.0e-4f)));
	fillAlpha = saturate(fillAlpha + alpha * (1.0f - fillAlpha));

	// 外周の縁取り。輪のゴール位置を示す。
	float edge = 1.0f - smoothstep(0.0f, edgeThickness, abs(radius - range));
	glow += g_EdgeColor[i].rgb * edge * g_EdgeColor[i].a * angleMask * heightMask;

	// 中心から外周へ広がる輪。外周に重なった瞬間が命中タイミング。
	// 色は CPU 側で開始色から着弾色へ進捗で寄せてある。
	float ringRadius = lerp(inner, range, saturate(progress));
	float ring = 1.0f - smoothstep(0.0f, ringThickness, abs(radius - ringRadius));
	// 命中直前ほど輪を強くして、避ける判断をしやすくする。
	float ringBoost = 1.0f + saturate(progress) * 0.9f;
	glow += g_AccentColor[i].rgb * ring * g_AccentColor[i].a * ringBoost * angleMask * heightMask;
}

// 影の判定に使う「その地点のいちばん明るい光の届き具合」。0=完全な影、1=日向。
// 判定に使う ComputeShadow は cmp_Player の日向判定とまったく同じ関数なので、
// ここで引いた値の境界が、そのままゲームの安全境界になる。
float SampleBrightestLight(float3 worldPos, float sunFactor)
{
	// 地面はほぼ水平とみなす。判定側も真上の法線を渡している。
	const float3 normal = float3(0.0f, 1.0f, 0.0f);
	const float sunVisibility = ComputeShadowVisibilityForGameplay(worldPos, normal) * sunFactor;

	// 太陽以外で影を落とすライト。判定側と同じ集め方をする。
	float otherVisibility = 0.0f;
	// 影を落とさない飾りの灯りは判定に関係しないので、最初から回らない（UpdateLightTileMasks が作るビット）。
	uint shadowLightMask = gLightTileParams.y;
	[loop]
	while (shadowLightMask != 0u)
	{
		const uint li = firstbitlow(shadowLightMask);
		shadowLightMask &= shadowLightMask - 1u;
		PointLight light = gLights[li];
		if (light.shadowStrength <= 0.0f) continue;
		if (light.intensity <= 0.0f) continue;

		if (light.range < 0.0f)
		{
			otherVisibility = max(otherVisibility,
				ComputeExtraDirectionalShadowVisibility(worldPos, normal, light));
			continue;
		}

		const float3 toLight = light.position - worldPos;
		const float distanceToLight = length(toLight);
		if (distanceToLight >= light.range) continue;

		const float radial = saturate(1.0f - distanceToLight / max(light.range, 1.0e-4f));
		const float attenuation = radial * radial * ComputeSpotAttenuation(light, worldPos);
		if (attenuation <= 1.0e-5f) continue;

		otherVisibility = max(otherVisibility,
			ComputePointShadowVisibility(worldPos, normal, light) * attenuation);
	}
	return max(sunVisibility, otherVisibility);
}

// 安全域オーバーレイ。
// プレイヤーの周囲を、影（安全）と日向（危険）で塗り分ける。
// 塗りは境界の周りだけに寄せ、影の奥は塗らない（影は影の色のまま見せる）。
// 太陽が動いて影が動けば、この表示も同じように動く。
void AccumulateSafeShadow(
	int i,
	float radius,
	float3 worldPos,
	float heightMask,
	inout float3 fillColor,
	inout float fillAlpha,
	inout float3 glow)
{
	const float range = g_OriginRange[i].w;

	// 外周へ向かってなだらかに消す。四角く切れて見えないように。
	const float edgeFade = 1.0f - smoothstep(range * 0.75f, range, radius);
	const float mask = edgeFade * heightMask;
	if (mask <= 0.0f) return;

	// Anim.x に「日向とみなすしきい値」、Anim.z に太陽の寄与を入れてある。
	const float litThreshold = g_Anim[i].x;
	const float sunFactor = saturate(g_Anim[i].z);
	// Fade.x = 境界の帯の幅、Fade.y = 帯から離れた場所の塗りの残し具合。
	const float bandWidth = max(g_Fade[i].x, 0.01f);
	const float farFillRatio = saturate(g_Fade[i].y);

	const float brightest = SampleBrightestLight(worldPos, sunFactor);

	// しきい値の前後だけをなだらかにして、境界線がジャギらないようにする。
	const float softness = max(litThreshold * 0.18f, 0.02f);
	const float danger = smoothstep(litThreshold - softness, litThreshold + softness, brightest);

	// 境界からどれだけ離れているか。1=境界の上、0=帯の外。
	// 全面を塗ると画面全体が色被りして肝心の境界が読めなくなるので、
	// 塗りは境界の周りだけに寄せ、遠いところは farFillRatio まで落とす。
	const float nearBoundary = 1.0f - smoothstep(0.0f, bandWidth, abs(brightest - litThreshold));
	const float fillWeight = lerp(farFillRatio, 1.0f, nearBoundary);

	// 安全側 = baseColor、危険側 = accentColor。
	const float3 tint = lerp(g_BaseColor[i].rgb, g_AccentColor[i].rgb, danger);
	const float alpha = lerp(g_BaseColor[i].a, g_AccentColor[i].a, danger) * mask * fillWeight;

	if (alpha > 0.0f)
	{
		fillColor = lerp(fillColor, tint, saturate(alpha / max(fillAlpha + alpha, 1.0e-4f)));
		fillAlpha = saturate(fillAlpha + alpha * (1.0f - fillAlpha));
	}

	// 境界そのものを1本の線として光らせる。ここが「セーフの端」。
	// 塗りを薄くしてもこの線だけは残るので、境界の位置は常に読める。
	const float boundary = 1.0f - smoothstep(0.0f, softness, abs(brightest - litThreshold));
	glow += g_EdgeColor[i].rgb * boundary * g_EdgeColor[i].a * mask;
}

// 解放ゾーン。
// 円の範囲そのものが「ここに入れば外れる」判定なので、外周の輪を一番はっきり描く。
//   待機中: 薄い塗り＋外周の輪＋回る破線＋外周から中心へ流れ込む波（「ここへ来て」）
//   起動  : progress01 で塗りと輪が明るくなり、alert の間だけ中心→外周へ光の波が走る
void AccumulateUnlockZone(
	int i,
	float radius,
	float3 d,
	float heightMask,
	inout float3 fillColor,
	inout float fillAlpha,
	inout float3 glow)
{
	const float range = g_OriginRange[i].w;
	const float activation = saturate(g_Anim[i].x);
	const float time = g_Anim[i].y;
	const float burst = g_Anim[i].z;
	const float dashStrength = g_Fade[i].z;
	const float rimStrength = g_Fade[i].w;
	const float rimThickness = max(g_Line[i].x, 0.01f);

	const float t = saturate(radius / max(range, 1.0e-4f));
	// 外周の少し外まで輪の光をにじませたいので、塗りだけを外周で切る。
	const float inside = 1.0f - smoothstep(range - 0.03f, range + 0.03f, radius);
	const float3 accent = g_AccentColor[i].rgb;
	const float accentAlpha = g_AccentColor[i].a;

	// 塗り。中心は薄く外周へ向かって濃くし、円の「縁」がどこかを面でも伝える。
	// 起動すると全体が明るくなる。
	const float fillShape = lerp(0.45f, 1.0f, t * t);
	const float alpha = g_BaseColor[i].a * fillShape * inside * heightMask * (1.0f + activation * 1.4f);
	if (alpha > 0.0f)
	{
		fillColor = lerp(fillColor, g_BaseColor[i].rgb, saturate(alpha / max(fillAlpha + alpha, 1.0e-4f)));
		fillAlpha = saturate(fillAlpha + alpha * (1.0f - fillAlpha));
	}

	// 外周の輪。判定の境界そのもの。ゆっくり息をするように明滅させ、起動で強くする。
	const float breathe = 0.85f + 0.15f * sin(time * 2.4f);
	const float rimDist = abs(radius - range);
	// 芯（くっきりした線）と、その外側のやわらかな光の2層にする。Bloom で拾われるのは芯。
	const float rimCore = 1.0f - smoothstep(rimThickness * 0.35f, rimThickness * 0.35f + g_PixelWorld * 1.25f, rimDist);
	const float rimHalo = 1.0f - smoothstep(0.0f, rimThickness * 1.6f, rimDist);
	const float rim = saturate(rimCore * 1.2f + rimHalo * rimHalo * 0.55f);
	glow += accent * rim * rimStrength * accentAlpha * breathe * (1.0f + activation * 1.5f) * heightMask;

	// 魔法陣の模様。外周の内側に「ルーンの帯・回る破線・六芒星・内円」を重ね、
	// 回る光（掃引）が模様をなぞって明るくする。線は画面上の太さで縁を滑らかにする（fwidth）。
	// 強さは dashStrength（破線の強さ）でまとめて調整する。0 なら模様を出さない。
	if (dashStrength > 0.0f)
	{
		const float angle = atan2(d.x, d.z);
		// 1ピクセルぶんのワールド距離。線の縁のぼかしに使う。
		const float aa = g_PixelWorld * 1.25f;
		const float lineW = max(range * 0.010f, 0.010f);
		const float spinScale = 1.0f + activation * 3.0f; // 起動中は模様の回転を速める
		const float strength = dashStrength * accentAlpha * heightMask * inside;

		// 掃引: 1本の光がゆっくり一周し、通った所の模様を明るくする。後ろへ尾を引く。
		const float sweepAngle = frac((angle - time * 1.1f * spinScale) / kTwoPi);
		const float sweep = pow(1.0f - sweepAngle, 5.0f);
		const float pulse = 0.65f + 0.55f * sweep + activation * 0.6f;

		float pattern = 0.0f;

		// ルーンの帯: 2本の細い輪で挟み、その間に長短交互の目盛りを並べる（外周と逆向きに回る）。
		const float bandOuter = range * 0.915f;
		const float bandInner = range * 0.80f;
		pattern += (1.0f - smoothstep(lineW * 0.6f, lineW * 0.6f + aa, abs(radius - bandOuter))) * 0.9f;
		pattern += (1.0f - smoothstep(lineW * 0.6f, lineW * 0.6f + aa, abs(radius - bandInner))) * 0.9f;
		if (radius > bandInner && radius < bandOuter)
		{
			const float ticks = 48.0f;
			const float tu = angle / kTwoPi * ticks - time * 0.06f * spinScale * ticks;
			const float cell = floor(tu);
			const float local = abs(frac(tu) - 0.5f) * kTwoPi * radius / ticks; // 目盛りの中心からの距離（m）
			const float longTick = (fmod(abs(cell), 4.0f) < 0.5f) ? 1.0f : 0.0f;
			const float bandT = (radius - bandInner) / max(bandOuter - bandInner, 1.0e-4f);
			const float tickLen = lerp(0.45f, 0.95f, longTick);
			const float tickMask = 1.0f - smoothstep(tickLen - 0.08f, tickLen, abs(bandT - 0.5f) * 2.0f);
			pattern += (1.0f - smoothstep(lineW * 0.5f, lineW * 0.5f + aa, local)) * tickMask * lerp(0.55f, 1.0f, longTick);
		}

		// 回る破線（従来の破線）。帯のすぐ内側。
		{
			const float dashRadius = range * 0.72f;
			const float dashWidth = max(rimThickness * 0.45f, lineW);
			const float band = 1.0f - smoothstep(dashWidth, dashWidth + aa, abs(radius - dashRadius));
			if (band > 0.0f)
			{
				const float segments = 14.0f;
				const float spin = time * (0.10f + activation * 0.35f);
				const float u = frac(angle / kTwoPi * segments + spin * segments);
				const float dash = smoothstep(0.0f, 0.08f, u) * (1.0f - smoothstep(0.50f, 0.58f, u));
				pattern += band * dash * 1.1f;
			}
		}

		// 六芒星: 正三角形2つ。外接円の半径 starR の正N角形の辺までの距離で線を引く。
		{
			const float starR = range * 0.64f;
			const float rot = time * 0.12f * spinScale;
			[unroll]
			for (int k = 0; k < 2; ++k)
			{
				const float sides = 3.0f;
				const float sector = kTwoPi / sides;
				const float theta = angle - rot + (float)k * (kPi / 3.0f);
				const float phi = theta - (floor(theta / sector) + 0.5f) * sector;
				const float apothem = starR * cos(kPi / sides);
				const float distEdge = abs(radius * cos(phi) - apothem);
				pattern += (1.0f - smoothstep(lineW * 0.55f, lineW * 0.55f + aa, distEdge)) * 0.85f * step(radius, starR);
			}
			// 六芒星を囲む円。
			pattern += (1.0f - smoothstep(lineW * 0.5f, lineW * 0.5f + aa, abs(radius - starR))) * 0.75f;
		}

		// 内円: 細い2重の輪と、中心のやわらかな光。
		{
			const float innerA = range * 0.32f;
			const float innerB = range * 0.27f;
			pattern += (1.0f - smoothstep(lineW * 0.6f, lineW * 0.6f + aa, abs(radius - innerA))) * 0.9f;
			pattern += (1.0f - smoothstep(lineW * 0.4f, lineW * 0.4f + aa, abs(radius - innerB))) * 0.6f;
			const float core = 1.0f - smoothstep(0.0f, innerB, radius);
			pattern += core * core * (0.25f + 0.35f * (0.5f + 0.5f * sin(time * 3.0f)));
		}

		glow += accent * pattern * strength * pulse * 0.85f;
	}

	// 外周から中心へ流れ込む波。3本を時間差で流し、中心に近づくほど細く薄くする。
	[unroll]
	for (int w = 0; w < 3; ++w)
	{
		const float phase = frac(time * 0.45f + (float)w / 3.0f);
		const float waveRadius = range * (1.0f - phase) * 0.95f;
		const float width = lerp(0.03f, rimThickness * 0.7f, 1.0f - phase);
		const float wave = 1.0f - smoothstep(0.0f, width, abs(radius - waveRadius));
		// 出てすぐと消える直前を弱めて、ぱっと現れたように見えないようにする。
		const float life = smoothstep(0.0f, 0.15f, phase) * (1.0f - smoothstep(0.7f, 1.0f, phase));
		glow += accent * wave * life * 0.35f * accentAlpha * (1.0f + activation * 0.8f) * heightMask * inside;
	}

	// 起動の波。中心から外周へ一気に広がり、通った後を光で満たす。
	if (burst > 0.0f && burst < 1.0f)
	{
		const float3 burstColor = g_EdgeColor[i].rgb * g_EdgeColor[i].a;
		const float front = range * (1.0f - (1.0f - burst) * (1.0f - burst)); // 出だしが速い
		const float fade = 1.0f - burst;
		const float frontWidth = max(range * 0.10f, 0.06f);
		const float frontRing = 1.0f - smoothstep(0.0f, frontWidth, abs(radius - front));
		const float wake = (1.0f - smoothstep(front - frontWidth, front, radius)) * inside;
		glow += burstColor * (frontRing * 2.2f + wake * 0.45f) * fade * heightMask;
	}
}

float4 main(PSInput input) : SV_TARGET
{
	float2 uv = ClampScreenUV(input.UV);
	float4 color = g_SceneColor.Sample(g_LinearClamp, uv);

	int count = (int)g_Meta.x;
	if (count <= 0) return color;

	float depth = g_Depth.SampleLevel(g_PointClamp, uv, 0).r;
	// 空には何も投影しない。
	if (depth >= 0.999999f) return color;

	float3 viewPos = ReconstructViewPosition(uv, depth);
	if (length(viewPos) <= 1.0e-5f) return color;
	float3 worldPos = ViewToWorld(viewPos);
	// 地面の上で1ピクセルが何mか。魔法陣の細い線の縁を滑らかにするのに使う。
	g_PixelWorld = max(length(fwidth(worldPos.xz)), 1.0e-4f);

	// 垂直に近い面（モデルの側面など）には投影しない。
	const float slopeMask = ComputeSlopeMask(ReconstructWorldNormal(uv, worldPos));
	if (slopeMask <= 0.0f) return color;

	float3 fillColor = 0.0f;
	float  fillAlpha = 0.0f;
	float3 glow = 0.0f;

	[loop]
	for (int i = 0; i < count; ++i)
	{
		float3 origin = g_OriginRange[i].xyz;
		float range = g_OriginRange[i].w;

		float3 d = worldPos - origin;
		// 水平距離で見る。高さは別途マスクに使う。
		float radius = length(d.xz);
		if (radius > range) continue;

		float heightMask = ComputeHeightMask(d.y, g_Line[i].z) * slopeMask;
		if (heightMask <= 0.0f) continue;

		float halfArc = g_Shape[i].y;
		float delta = 0.0f;
		if (halfArc < kPi - 1.0e-3f)
		{
			// C++ 側の ResolveForwardYaw と同じ atan2(x, z) 基準。
			float pixelYaw = atan2(d.x, d.z);
			delta = WrapPi(pixelYaw - g_Shape[i].x);
			if (abs(delta) > halfArc) continue;
		}
		else
		{
			// 全周。角度テストなし。
			halfArc = kPi;
		}

		int kind = (int)g_Shape[i].w;
		if (kind == INDICATOR_KIND_UNLOCK_ZONE)
		{
			AccumulateUnlockZone(i, radius, d, heightMask, fillColor, fillAlpha, glow);
		}
		else if (kind == INDICATOR_KIND_SAFE_SHADOW)
		{
			AccumulateSafeShadow(i, radius, worldPos, heightMask, fillColor, fillAlpha, glow);
		}
		else if (kind == INDICATOR_KIND_ATTACK_TELEGRAPH)
		{
			AccumulateAttackTelegraph(i, radius, delta, halfArc, heightMask, fillColor, fillAlpha, glow);
		}
		else
		{
			float visibleDistance = SampleVisibleDistance(i, delta, halfArc, range, g_Anim[i].w);
			if (radius > visibleDistance) continue;
			AccumulateVisionCone(i, radius, delta, halfArc, visibleDistance, heightMask, fillColor, fillAlpha, glow);
		}
	}

	// 塗りつぶしはアルファ合成、輪と縁と走査線は加算。
	// 加算にしておくと Bloom が拾って光って見えるので、輪の到達が分かりやすい。
	color.rgb = lerp(color.rgb, fillColor, saturate(fillAlpha));
	color.rgb += glow;
	return color;
}
