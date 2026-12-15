// ステージセレクトのゴースト（3Dモデル）の、ふれあいのエフェクト。
//   mode 0（g_C[0].w < 0.5）: 粒（人魂・キラキラ・Zzz・怒りマーク・汗・鼻ちょうちん）
//   mode 1                  : なでた手の軌跡（光の筋）
// 2D UI（上の帯など）より手前に出すため、sys_PersonaGhostFx（518）が描く。
// 座標は cmp_PersonaBackdrop と同じ。画面中心が原点、縦を1、+Yが下。

cbuffer cbHotReloadFullscreen : register(b0)
{
	float4 g_C[23];
};

// ---- mode 0: 粒 ----
// g_C[0]: time, opacity, aspect, mode
// g_C[1]: centerX, centerY, height, -（ゴーストの位置と大きさ）
// g_C[2]: 人魂の色  g_C[3]: キラキラの色  g_C[4]: 墨
// g_C[5..22]: 粒 18個。x, y（中心からの相対。高さを1）, size（0で無し）, type + variant * 10 + alpha * 0.99
//   variant 0..7: 粒ごとの色違い（キラキラ・Z の色、鼻ちょうちんの虹色のずれ）
//   type 5: 鼻ちょうちん / 6: はじける（alpha が残り） / 7, 8: 左右反転したもの
//   鼻ちょうちんは粒の座標 (-0.98, 0.54) が付け根（鼻）。呼ぶ側はそこが鼻に来るように位置を決める。
//
// ---- mode 1: 軌跡 ----
// g_C[1]: 軌跡の色 rgb
// g_C[5..22]: 軌跡の点 18個（古い順）。x, y（画面座標）, 経過 0..1, 0: 無し / 1: 線の始まり / 2: 前の点とつなぐ
static const int kFirstParticle = 5;
static const int kParticleCount = 18;

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

void Over(inout float4 acc, float3 color, float alpha)
{
	alpha = saturate(alpha);
	acc.rgb = color * alpha + acc.rgb * (1.0f - alpha);
	acc.a = alpha + acc.a * (1.0f - alpha);
}

float SMin(float a, float b, float k)
{
	float h = saturate(0.5f + 0.5f * (b - a) / k);
	return lerp(b, a, h) - k * h * (1.0f - h);
}

float SdSegment(float2 p, float2 a, float2 b)
{
	float2 pa = p - a;
	float2 ba = b - a;
	float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1.0e-6f));
	return length(pa - ba * h);
}

// 幅 aa の境目を持つ塗り。d<0 が内側。
float Fill(float d, float aa)
{
	return 1.0f - smoothstep(-aa, aa, d);
}


// 色相 h（0..1）の鮮やかな色。
float3 Hue(float h)
{
	return saturate(abs(frac(h + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
}

// キラキラの色（粒ごとに金・桃・水色・若葉）。0 番は設定の色を金寄りにしたもの。
float3 SparklePalette(float variant, float3 baseCol)
{
	int v = (int)variant % 4;
	if (v == 0) return lerp(baseCol, float3(1.0f, 0.80f, 0.26f), 0.6f);
	if (v == 1) return float3(1.0f, 0.46f, 0.74f);
	if (v == 2) return float3(0.36f, 0.82f, 1.0f);
	return float3(0.52f, 0.95f, 0.50f);
}

// Z の色（ラベンダー・空色・桃色）。上ほど明るい。
float3 SleepPalette(float variant)
{
	int v = (int)variant % 3;
	if (v == 0) return float3(0.58f, 0.52f, 1.0f);
	if (v == 1) return float3(0.36f, 0.72f, 1.0f);
	return float3(1.0f, 0.52f, 0.80f);
}

float SdTriangle(float2 p, float2 p0, float2 p1, float2 p2)
{
	float2 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
	float2 v0 = p - p0, v1 = p - p1, v2 = p - p2;
	float2 pq0 = v0 - e0 * saturate(dot(v0, e0) / dot(e0, e0));
	float2 pq1 = v1 - e1 * saturate(dot(v1, e1) / dot(e1, e1));
	float2 pq2 = v2 - e2 * saturate(dot(v2, e2) / dot(e2, e2));
	float s = sign(e0.x * e2.y - e0.y * e2.x);
	float2 d = min(min(float2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
		float2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
		float2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));
	return -sqrt(d.x) * sign(d.y);
}

// 人魂（ひとだま）。下が丸く、上へ揺らめきながら細く尖る炎。
float SdWisp(float2 u, float time, float seed)
{
	// 上へ行くほど横へゆらす
	float k = saturate((0.25f - u.y) / 1.2f);
	u.x -= sin(time * 7.0f + seed * 6.2831f + u.y * 3.0f) * 0.22f * k * k;
	float dc = length(u - float2(0.0f, 0.25f)) - 0.48f;
	float dt = SdTriangle(u, float2(0.0f, -0.98f), float2(-0.40f, 0.12f), float2(0.40f, 0.12f));
	return SMin(dc, dt, 0.12f);
}

// 鼻ちょうちん。u は粒の座標（大きさで割った値）。付け根は (-0.98, 0.54)。
static const float2 kBubbleCenter = float2(0.18f, -0.12f);
static const float kBubbleRadius = 0.74f;
static const float2 kBubbleNose = float2(-0.98f, 0.54f);

void DrawBubble(inout float4 acc, float2 u, float aaU, float alpha, float3 inkCol, float time, float variant)
{
	const float3 white = float3(1.0f, 1.0f, 1.0f);
	const float3 fillCol = float3(0.70f, 0.88f, 1.0f);
	const float2 bc = kBubbleCenter;
	const float R = kBubbleRadius;

	// 鼻から風船へ、細い管でつながる。管は風船へ近づくほど太い。
	float2 toNose = normalize(kBubbleNose - bc);
	float2 edge = bc + toNose * (R - 0.06f);
	float2 ne = edge - kBubbleNose;
	float tNeck = saturate(dot(u - kBubbleNose, ne) / max(dot(ne, ne), 1.0e-5f));
	float dNeck = SdSegment(u, kBubbleNose, edge) - lerp(0.07f, 0.16f, tNeck);
	float dBall = length(u - bc) - R;
	float dShape = SMin(dBall, dNeck, 0.14f);

	Over(acc, inkCol, Fill(dShape - 0.085f, aaU) * alpha);            // 縁取り
	Over(acc, fillCol, Fill(dShape, aaU) * alpha * 0.92f);             // 透けた水色
	// 光が透けて明るい内側（下寄り）
	float dIn = length((u - bc - float2(0.10f, 0.20f)) / float2(1.0f, 0.82f)) - R * 0.50f;
	Over(acc, lerp(fillCol, white, 0.35f), Fill(dIn, aaU) * alpha * 0.6f);
	float r = length(u - bc);
	float ang = atan2(u.y - bc.y, u.x - bc.x);                        // +Y が下なので、右下は 0..+π/2
	// しゃぼん玉のような虹色の膜。縁に近いほど濃く、色はゆっくり流れる。
	float film = smoothstep(R * 0.45f, R * 0.98f, r) * Fill(dBall, aaU);
	float hue = frac(ang * 0.159f + r * 0.9f + time * 0.12f + variant * 0.13f);
	Over(acc, lerp(Hue(hue), white, 0.30f), film * alpha * 0.45f);
	// 反対側の縁の照り返し（右下の細い弧）
	float dRim = abs(r - R * 0.84f) - 0.03f;
	float rimMask = smoothstep(0.15f, 0.35f, ang) * (1.0f - smoothstep(1.15f, 1.35f, ang));
	Over(acc, white, Fill(dRim, aaU) * rimMask * alpha * 0.7f);
	// 左上の光の筋と点
	float dArc = abs(r - R * 0.62f) - 0.075f;
	float arcMask = smoothstep(-2.80f, -2.60f, ang) * (1.0f - smoothstep(-1.95f, -1.75f, ang));
	Over(acc, white, Fill(dArc, aaU) * arcMask * alpha);
	Over(acc, white, Fill(length(u - bc - float2(-0.06f, -0.53f)) - 0.07f, aaU) * alpha);
}

// 鼻ちょうちんがはじける。progress 0→1。外へ飛ぶ短い光の線と、しぶき。
void DrawBubblePop(inout float4 acc, float2 u, float aaU, float progress, float3 inkCol, float variant)
{
	const float3 fillCol = float3(0.70f, 0.88f, 1.0f);
	const float2 bc = kBubbleCenter;
	float fade = 1.0f - progress;
	float ease = 1.0f - (1.0f - progress) * (1.0f - progress);
	[unroll]
	for (int k = 0; k < 8; ++k)
	{
		float a = k * 0.7853982f + 0.2f;
		float2 dir = float2(cos(a), sin(a));
		float r0 = kBubbleRadius * (0.55f + 0.55f * ease);
		float r1 = r0 + lerp(0.38f, 0.10f, progress);
		float d = SdSegment(u, bc + dir * r0, bc + dir * r1) - lerp(0.055f, 0.02f, progress);
		Over(acc, inkCol, Fill(d - 0.04f, aaU) * fade);
		Over(acc, lerp(Hue(k * 0.125f + variant * 0.13f), float3(1.0f, 1.0f, 1.0f), 0.35f), Fill(d, aaU) * fade);
	}
	[unroll]
	for (int j = 0; j < 5; ++j)
	{
		float a = j * 1.2566371f + 0.6f;
		float2 p = bc + float2(cos(a), sin(a)) * kBubbleRadius * (0.6f + 0.75f * ease) + float2(0.0f, 0.25f * progress * progress);
		float d = length(u - p) - lerp(0.10f, 0.04f, progress);
		Over(acc, inkCol, Fill(d - 0.04f, aaU) * fade);
		Over(acc, fillCol, Fill(d, aaU) * fade);
	}
}

float4 DrawParticles(float2 ac, float aa)
{
	float2 c = g_C[1].xy;
	float h = max(g_C[1].z, 1.0e-4f);
	float3 wispCol = g_C[2].rgb;
	float time = g_C[0].x;
	float3 sparkleCol = g_C[3].rgb;
	float3 inkCol = g_C[4].rgb;

	float4 acc = float4(0.0f, 0.0f, 0.0f, 0.0f);
	[loop]
	for (int i = 0; i < kParticleCount; ++i)
	{
		float4 pt = g_C[kFirstParticle + i];
		float size = pt.z * h;
		if (size <= 1.0e-4f) continue;
		float2 pos = c + pt.xy * h;
		float2 u = (ac - pos) / size;
		if (any(abs(u) > 1.4f)) continue;

		float packed = floor(pt.w);
		float variant = floor(packed / 10.0f);
		float type = packed - variant * 10.0f;
		float alpha = saturate(frac(pt.w) / 0.99f);
		float aaU = aa / size;

		if (type > 4.5f)            // 鼻ちょうちん（5, 6）と左右反転（7, 8）
		{
			float kind = type;
			if (kind > 6.5f) { u.x = -u.x; kind -= 2.0f; }
			if (kind < 5.5f) DrawBubble(acc, u, aaU, alpha, inkCol, time, variant);
			else DrawBubblePop(acc, u, aaU, 1.0f - alpha, inkCol, variant);
			continue;
		}
		float d = 1.0f;
		float3 fillCol = wispCol;
		float border = 0.16f;
		float3 borderCol = float3(1.0f, 1.0f, 1.0f);

		if (type < 0.5f)            // 人魂
		{
			float seed = frac(dot(pt.xy, float2(12.9898f, 78.233f)) * 4.37f);
			d = SdWisp(u, time, seed);
			border = 0.0f;
			// 青白いにじみ
			float halo = (1.0f - smoothstep(-0.05f, 0.55f, d)) * 0.45f;
			Over(acc, wispCol, halo * alpha);
		}
		else if (type < 1.5f)       // キラキラ（粒ごとの色。色のにじみ・濃い縁・白い芯）
		{
			float3 col = SparklePalette(variant, sparkleCol);
			float s = sqrt(abs(u.x)) + sqrt(abs(u.y));
			float glow = (1.0f - smoothstep(0.0f, 0.95f, length(u))) * 0.45f;
			Over(acc, col, glow * alpha);
			float dStar = (s - 1.0f) * 0.35f;
			Over(acc, col * 0.62f, Fill(dStar - 0.035f, aaU) * alpha);          // 濃い縁（明るい背景でも形が分かる）
			Over(acc, col, Fill(dStar, aaU) * alpha);
			float sCore = sqrt(abs(u.x) * 2.4f) + sqrt(abs(u.y) * 2.4f);
			Over(acc, float3(1.0f, 1.0f, 1.0f), Fill((sCore - 1.0f) * 0.25f, aaU) * alpha);
			continue;
		}
		else if (type < 2.5f)       // Z（粒ごとの色。上が明るいグラデーション＋光の筋）
		{
			float2 a0 = float2(-0.45f, -0.45f), a1 = float2(0.45f, -0.45f);
			float2 a2 = float2(-0.45f, 0.45f), a3 = float2(0.45f, 0.45f);
			d = min(min(SdSegment(u, a0, a1), SdSegment(u, a1, a2)), SdSegment(u, a2, a3)) - 0.13f;
			float3 col = SleepPalette(variant);
			Over(acc, col, (1.0f - smoothstep(-0.05f, 0.45f, d)) * 0.25f * alpha);  // 淡いにじみ
			Over(acc, inkCol, Fill(d - 0.11f, aaU) * alpha);
			float3 grad = lerp(lerp(col, float3(1.0f, 1.0f, 1.0f), 0.45f), col * 0.85f, saturate(u.y * 0.8f + 0.5f));
			Over(acc, grad, Fill(d, aaU) * alpha);
			float dHi = SdSegment(u, float2(-0.36f, -0.50f), float2(0.18f, -0.50f)) - 0.035f;
			Over(acc, float3(1.0f, 1.0f, 1.0f), Fill(dHi, aaU) * alpha * 0.85f);
			continue;
		}
		else if (type < 3.5f)       // 怒りマーク（赤のグラデーション＋赤いにじみ＋光）
		{
			float2 qa = abs(u);
			float rr = length(qa - float2(1.0f, 1.0f));
			float dArc = abs(rr - 0.72f) - 0.14f;
			dArc = max(dArc, max(qa.x, qa.y) - 1.0f);
			Over(acc, float3(1.0f, 0.25f, 0.30f), (1.0f - smoothstep(0.35f, 1.25f, length(u))) * 0.28f * alpha);   // 丸い赤いにじみ
			Over(acc, inkCol, Fill(dArc - 0.10f, aaU) * alpha);
			float k = saturate((rr - 0.58f) / 0.28f);                           // 内側（中心寄り）が明るい
			float3 grad = lerp(float3(1.0f, 0.42f, 0.34f), float3(0.86f, 0.06f, 0.20f), k);
			Over(acc, grad, Fill(dArc, aaU) * alpha);
			float dHi = abs(rr - 0.66f) - 0.035f;
			dHi = max(dHi, max(qa.x, qa.y) - 0.85f);
			Over(acc, float3(1.0f, 0.86f, 0.84f), Fill(dHi, aaU) * alpha * 0.8f);
			continue;
		}
		else                        // 汗（水色のグラデーション＋光）
		{
			float dc = length(u - float2(0.0f, 0.2f)) - 0.45f;
			float dt = SdTriangle(u, float2(0.0f, -0.85f), float2(-0.38f, 0.05f), float2(0.38f, 0.05f));
			d = SMin(dc, dt, 0.05f);
			Over(acc, inkCol, Fill(d - 0.11f, aaU) * alpha);
			float3 grad = lerp(float3(0.66f, 0.93f, 1.0f), float3(0.16f, 0.50f, 1.0f), saturate(u.y * 0.75f + 0.45f));
			Over(acc, grad, Fill(d, aaU) * alpha);
			float dHi = length((u - float2(-0.16f, 0.12f)) / float2(0.55f, 1.0f)) - 0.17f;
			Over(acc, float3(1.0f, 1.0f, 1.0f), Fill(dHi * 0.6f, aaU) * alpha * 0.9f);
			float dRim = abs(length(u - float2(0.0f, 0.2f)) - 0.32f) - 0.035f;
			float rimMask = smoothstep(0.05f, 0.25f, u.x) * smoothstep(0.25f, 0.45f, u.y);
			Over(acc, float3(0.85f, 0.97f, 1.0f), Fill(dRim, aaU) * rimMask * alpha * 0.7f);
			continue;
		}

		if (border > 0.0f) Over(acc, borderCol, Fill(d - border, aaU) * alpha);
		Over(acc, fillCol, Fill(d, aaU) * alpha);
		// 人魂の芯は白く
		if (type < 0.5f)
		{
			float dCore = length((u - float2(0.0f, 0.28f)) / float2(0.55f, 0.6f)) - 0.45f;
			Over(acc, lerp(wispCol, float3(1.0f, 1.0f, 1.0f), 0.75f), Fill(dCore * 0.5f, aaU) * alpha * 0.9f);
		}
	}
	return acc;
}

// ---------------------------------------------------------------
// mode 1: なでた手の軌跡
// ---------------------------------------------------------------
float4 DrawTrail(float2 ac, float aa)
{
	float4 acc = float4(0.0f, 0.0f, 0.0f, 0.0f);
	float3 col = g_C[1].rgb;
	float core = 0.0f;
	float glow = 0.0f;
	float sparkle = 0.0f;
	[loop]
	for (int i = 0; i < kParticleCount; ++i)
	{
		float4 p = g_C[kFirstParticle + i];
		if (p.w < 0.5f) continue;
		float age = saturate(p.z);
		float life = pow(1.0f - age, 1.3f);
		// 新しいほど太く柔らかい。手でなでた跡のように、ふわっと広がって細く消える
		float width = lerp(0.016f, 0.004f, age);
		float d;
		if (p.w > 1.5f && i > 0 && g_C[kFirstParticle + i - 1].w > 0.5f)
		{
			d = SdSegment(ac, g_C[kFirstParticle + i - 1].xy, p.xy);
		}
		else
		{
			d = length(ac - p.xy);
		}
		if (d > width * 4.0f + 0.03f) continue;
		core = max(core, Fill(d - width * 0.3f, aa) * life);
		glow = max(glow, exp(-(d * d) / (width * width * 5.0f)) * life);

		// 軌跡の上できらめく小さな星（点ごとに明滅をずらす）
		float fi = float(i);
		float2 starPos = p.xy + float2(sin(fi * 12.9898f), cos(fi * 78.233f)) * width * 1.5f;
		float2 su = (ac - starPos) / max(width * 1.3f, 1.0e-4f);
		float star = sqrt(abs(su.x)) + sqrt(abs(su.y));
		float twinkle = saturate(0.5f + 0.5f * sin(g_C[0].x * 18.0f + fi * 1.7f));
		sparkle = max(sparkle, Fill((star - 1.0f) * width * 0.4f, aa) * life * twinkle);
	}
	Over(acc, col, glow * 0.7f);
	Over(acc, lerp(col, float3(1.0f, 1.0f, 1.0f), 0.85f), core * 0.9f);
	Over(acc, float3(1.0f, 0.97f, 0.85f), sparkle);
	return acc;
}

float4 main(PSInput input) : SV_TARGET
{
	float opacity = saturate(g_C[0].y);
	if (opacity <= 0.001f) discard;
	float aspect = max(g_C[0].z, 0.01f);
	float2 ac = float2((input.UV.x - 0.5f) * aspect, input.UV.y - 0.5f);
	float aa = max(fwidth(ac.y), 1.0e-4f) * 0.9f;

	float4 acc;
	if (g_C[0].w > 0.5f)
	{
		acc = DrawTrail(ac, aa);
	}
	else
	{
		acc = DrawParticles(ac, aa);
	}
	if (acc.a <= 0.001f) discard;
	return float4(saturate(acc.rgb / acc.a), saturate(acc.a) * opacity);
}
