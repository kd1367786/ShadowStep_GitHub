cbuffer cbHotReloadFullscreen : register(b0)
{
	// data0: intensity, flow(-1..1), time, gauge
	float4 g_Data0;
	// data1: speed01, flash, vignetteStart, vignetteWidth
	float4 g_Data1;
	// data2: ringDensity, ringSpeed, streakStrength, aspect
	float4 g_Data2;
	// data3: clockOpacity, clockScale, grainStrength, alphaScale
	float4 g_Data3;
	// data4: centerX, centerY, scanlineStrength, swirlStrength
	float4 g_Data4;
	float4 g_RewindEdge;
	float4 g_RewindCore;
	float4 g_ForwardEdge;
	float4 g_ForwardCore;
	float4 g_PauseColor;
	// rgb: 衝撃波の色 / w: ゲージ残りわずか(0..1)
	float4 g_FlashColor;
};

static const float kPi = 3.14159265358979f;
static const float kTau = 6.28318530717959f;

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float Hash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

float Noise(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	float a = Hash21(i);
	float b = Hash21(i + float2(1.0f, 0.0f));
	float c = Hash21(i + float2(0.0f, 1.0f));
	float d = Hash21(i + float2(1.0f, 1.0f));
	float2 u = f * f * (3.0f - 2.0f * f);
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm(float2 p)
{
	float v = 0.0f;
	float a = 0.5f;
	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		v += Noise(p) * a;
		p = p * 2.07f + 17.17f;
		a *= 0.5f;
	}
	return v;
}

// 距離関数を線の太さで切る。画面解像度が変わっても線幅が一定に見える。
float LineMask(float distanceValue, float halfWidth)
{
	float aa = max(fwidth(distanceValue), 0.00035f);
	return 1.0f - smoothstep(halfWidth - aa, halfWidth + aa, distanceValue);
}

float SdSegment(float2 p, float2 a, float2 b)
{
	float2 pa = p - a;
	float2 ba = b - a;
	float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6f));
	return length(pa - ba * h);
}

// 角度方向に等間隔で並ぶ目盛りまでの「弧の距離」。半径を掛けて画面距離へ揃える。
float TickDistance(float turn01, float count, float radius)
{
	float idx = turn01 * count;
	return abs(frac(idx) - 0.5f) / count * kTau * radius;
}

float4 main(PSInput input) : SV_TARGET
{
	float intensity = saturate(g_Data0.x);
	if (intensity <= 0.002f) discard;

	float flow = clamp(g_Data0.y, -1.0f, 1.0f);
	float time = g_Data0.z;
	float gauge = saturate(g_Data0.w);
	float speed01 = saturate(g_Data1.x);
	float flash = saturate(g_Data1.y);
	float vignetteStart = clamp(g_Data1.z, 0.02f, 0.95f);
	float vignetteWidth = clamp(g_Data1.w, 0.05f, 1.50f);
	float ringDensity = max(g_Data2.x, 0.5f);
	float ringSpeed = max(g_Data2.y, 0.0f);
	float streakStrength = max(g_Data2.z, 0.0f);
	float aspect = max(g_Data2.w, 0.01f);
	float clockOpacity = saturate(g_Data3.x);
	float clockScale = clamp(g_Data3.y, 0.30f, 2.50f);
	float grainStrength = max(g_Data3.z, 0.0f);
	float alphaScale = max(g_Data3.w, 0.0f);
	float2 centerUv = float2(g_Data4.x, g_Data4.y);
	float scanlineStrength = max(g_Data4.z, 0.0f);
	float swirlStrength = max(g_Data4.w, 0.0f);

	float2 uv = input.UV;
	float2 p = float2((uv.x - centerUv.x) * aspect, uv.y - centerUv.y);
	float radius = length(p);
	float angle = atan2(p.y, p.x);
	float turn01 = frac((angle + kPi) / kTau);

	// 画面端は「円」ではなく「画面の形」で測る。16:9で上下だけ素通しになるのを防ぐ。
	float2 edgeVec = (uv - centerUv) * 2.0f;
	float2 edgeQuad = edgeVec * edgeVec;
	edgeQuad *= edgeQuad;
	float edgeMetric = pow(edgeQuad.x + edgeQuad.y, 0.25f);

	// 巻き戻しは内向き、加速は外向き。停止は「ほぼ動かないが完全には止まらない」。
	float direction = (flow >= 0.0f) ? 1.0f : -1.0f;
	float magnitude = abs(flow);
	float modeWeight = smoothstep(0.02f, 0.32f, magnitude);
	float pauseWeight = 1.0f - modeWeight;
	float motion = lerp(0.14f, 1.0f, magnitude) * (0.55f + speed01 * 0.85f);

	float3 modeEdge = (flow >= 0.0f) ? g_ForwardEdge.rgb : g_RewindEdge.rgb;
	float3 modeCore = (flow >= 0.0f) ? g_ForwardCore.rgb : g_RewindCore.rgb;
	float3 edgeColor = lerp(g_PauseColor.rgb, modeEdge, modeWeight);
	float3 coreColor = lerp(g_PauseColor.rgb * 1.45f, modeCore, modeWeight);

	// ---------------- 画面端のうねり ----------------
	// 真円のビネットは「板を貼った」ように見える。低周波のFbmで輪郭を崩し、
	// 操作方向へゆっくり流す。中央は常に抜けたままにする。
	// turn01 は9時方向で 1→0 に飛ぶので、1周ずらした2枚を turn01 で混ぜて継ぎ目を消す。
	float swirlRadial = radius * 2.4f - direction * time * 0.22f * motion;
	float swirlAngular = turn01 * 3.0f + direction * time * 0.06f * motion;
	float swirl = lerp(Fbm(float2(swirlAngular, swirlRadial)),
					   Fbm(float2(swirlAngular - 3.0f, swirlRadial)),
					   turn01);
	float warped = radius + (swirl - 0.5f) * 0.10f * swirlStrength;
	float warpedEdge = edgeMetric + (swirl - 0.5f) * 0.12f * swirlStrength;
	float vignette = saturate(smoothstep(vignetteStart, vignetteStart + vignetteWidth, warpedEdge));

	// ---------------- 時環（同心リング） ----------------
	float ringPhase = warped * ringDensity - direction * time * ringSpeed * motion;
	float ringWave = abs(frac(ringPhase) - 0.5f) * 2.0f;
	float ring = pow(saturate(1.0f - ringWave), 14.0f);
	ring *= smoothstep(vignetteStart * 0.42f, vignetteStart + vignetteWidth * 0.75f, warped);

	// ---------------- 放射する時の流線 ----------------
	float streakCount = 84.0f;
	float streakSeed = Hash21(float2(floor(turn01 * streakCount), 3.7f));
	float streakHead = frac(streakSeed * 5.31f + direction * time * (0.35f + streakSeed * 0.55f) * motion * 0.8f);
	float headRadius = lerp(0.12f, 1.15f, streakHead);
	float streakLength = lerp(0.06f, 0.26f, streakSeed) * (0.35f + speed01);
	float along = ((direction > 0.0f) ? (headRadius - warped) : (warped - headRadius)) / streakLength;
	float streak = saturate(1.0f - along) * step(0.0f, along);
	float streakThin = pow(saturate(1.0f - abs(frac(turn01 * streakCount) - 0.5f) * 2.0f), 6.0f);
	streak *= streakThin * streakStrength * smoothstep(0.10f, 0.45f, warped);

	// ---------------- 中央の時計盤 ----------------
	// 文字盤は線だけで描き、内側は塗らない。プレイ中の視界を塞がないため。
	float faceRadius = 0.175f * clockScale;
	float clock = 0.0f;

	clock = max(clock, LineMask(abs(radius - faceRadius), 0.0016f) * 0.95f);
	clock = max(clock, LineMask(abs(radius - faceRadius * 0.885f), 0.0008f) * 0.42f);

	float minorBand = saturate(smoothstep(faceRadius * 0.900f, faceRadius * 0.912f, radius)
							 - smoothstep(faceRadius * 0.948f, faceRadius * 0.960f, radius));
	clock = max(clock, LineMask(TickDistance(turn01, 60.0f, radius), 0.0011f) * minorBand * 0.55f);

	float majorBand = saturate(smoothstep(faceRadius * 0.848f, faceRadius * 0.860f, radius)
							 - smoothstep(faceRadius * 0.962f, faceRadius * 0.974f, radius));
	clock = max(clock, LineMask(TickDistance(turn01, 12.0f, radius), 0.0022f) * majorBand);

	// 針。時間の進む向きと速さがそのまま回転になる。
	float handSpeed = direction * motion * (0.55f + speed01 * 1.9f);
	float minuteAngle = time * handSpeed * 1.35f;
	float hourAngle = minuteAngle / 12.0f;
	float2 minuteTip = float2(sin(minuteAngle), -cos(minuteAngle)) * faceRadius * 0.80f;
	float2 hourTip = float2(sin(hourAngle), -cos(hourAngle)) * faceRadius * 0.52f;
	clock = max(clock, LineMask(SdSegment(p, -minuteTip * 0.14f, minuteTip), 0.0017f));
	clock = max(clock, LineMask(SdSegment(p, -hourTip * 0.16f, hourTip), 0.0027f));
	clock = max(clock, LineMask(radius, 0.0060f * clockScale) * 0.90f);

	// 外周の残量リング。12時から時計回りに、残っているゲージ分だけ閉じる。
	float gaugeTurn = frac(atan2(p.x, -p.y) / kTau + 1.0f);
	float gaugeArc = LineMask(abs(radius - faceRadius * 1.055f), 0.0026f) * step(gaugeTurn, gauge);
	clock = max(clock, gaugeArc * 0.85f);

	clock *= clockOpacity;

	// ---------------- 巻き戻しのフィルム感 ----------------
	float rewindWeight = saturate(-flow);
	float scanLines = (0.5f + 0.5f * sin(uv.y * 900.0f + time * 12.0f * direction)) * 0.32f;
	float trackingBand = 1.0f - smoothstep(0.0f, 0.085f, abs(uv.y - frac(-time * 0.35f)));
	float film = (scanLines + trackingBand * 0.85f) * scanlineStrength * rewindWeight;
	film *= (0.22f + vignette * 0.95f);

	// ---------------- 加速のシャッター明滅 ----------------
	float forwardWeight = saturate(flow);
	float shutter = pow(saturate(0.5f + 0.5f * sin(time * (18.0f + speed01 * 26.0f))), 3.0f)
		* 0.22f * forwardWeight * vignette;

	// ---------------- 停止の霜 ----------------
	float frostSeed = Hash21(float2(floor(turn01 * 18.0f), 11.0f));
	float frostThin = pow(saturate(1.0f - abs(frac(turn01 * 18.0f) - 0.5f) * 2.0f), 10.0f);
	float frostReach = lerp(0.42f, 0.78f, frostSeed);
	float frost = frostThin * smoothstep(frostReach, frostReach + 0.42f, warpedEdge) * pauseWeight;

	// ---------------- 切り替えの衝撃波 ----------------
	float flashRadius = (1.0f - flash) * 1.10f;
	float flashRing = pow(saturate(1.0f - abs(warped - flashRadius) / 0.09f), 3.0f) * flash;
	float flashGlow = flash * flash * 0.20f;

	float grain = (Hash21(uv * 640.0f + frac(time) * 97.0f) - 0.5f) * grainStrength * 0.35f;

	// ---------------- ゲージ残りわずか ----------------
	// 鼓動のように「ドクン」と2回打ってから休む。減るほど速く、赤く、内側まで迫る。
	float lowGauge = saturate(g_FlashColor.w);
	float beatPhase = frac(time * lerp(1.1f, 2.2f, lowGauge));
	float beat = exp(-beatPhase * 14.0f) + 0.6f * exp(-abs(beatPhase - 0.22f) * 16.0f);
	float lowEdge = smoothstep(vignetteStart - 0.18f * lowGauge, vignetteStart + vignetteWidth, warpedEdge);
	float lowPulse = lowGauge * lowEdge * (0.35f + 0.65f * saturate(beat));
	// 外周の残量リングも同じ鼓動で明滅させ、どこを見ても「切れる」が伝わるようにする。
	clock = max(clock, gaugeArc * 0.85f * clockOpacity * (1.0f + lowGauge * saturate(beat)));

	// ---------------- 合成 ----------------
	float highlight = saturate(ring * 0.85f + streak * 0.60f + clock * 0.55f + frost * 0.35f);
	float3 color = lerp(edgeColor, coreColor, highlight);
	color = lerp(color, g_FlashColor.rgb, saturate(flashRing * 0.90f + flashGlow));
	color = lerp(color, float3(1.00f, 0.16f, 0.10f), saturate(lowPulse * 1.2f));
	color *= (0.90f + ring * 0.55f + flashRing * 1.30f);

	float alpha = vignette * (0.32f + gauge * 0.05f);
	alpha += lowPulse * 0.30f;
	alpha += ring * 0.30f;
	alpha += streak * 0.42f;
	alpha += clock * 0.80f;
	alpha += film * 0.20f;
	alpha += shutter;
	alpha += frost * 0.28f;
	alpha += flashRing * 0.55f + flashGlow;
	alpha += grain * vignette;
	alpha *= intensity * alphaScale;

	// 中央の視界とHUDの可読性を守るため、上限を設ける。
	alpha = min(saturate(alpha), 0.74f);
	if (alpha <= 0.002f) discard;

	return float4(color, alpha);
}
