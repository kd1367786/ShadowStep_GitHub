// cmp_Puppet2D: パペットの絵（Puppet2DRenderer が描いた乗算済みアルファ）を、丸い台座ごと画面へ重ねる。
// 位置と大きさは HUD 座標（1920x1080 基準・中心原点・+Y が上）で受け取る。
//
// 枠が途切れないための決まり:
//   1. パペットは「ふちの内側の線」で切り抜く。ふち（金の輪）は最後に一周まるごと上へ重ねる。
//      → 頭や手がふちに重なっても、ふちは切れない。切り抜きの境目もふちの下に隠れる。
//   2. 絵の外側は透明として読む（端の色を引き伸ばさない）。絵の端の近くは 1.5 テクセルかけて消す。
//      → 絵の四角の端で、体が水平・垂直に切れた線が出ない。
//   3. 縁取りは周りを 24 方向 × 2 段で調べる。方向が少ないと、細い所で点線のように途切れる。
//   4. 何も描かない範囲の判定は丸（枠＋後光）で行う。四角で捨てると後光の角が切れる。

cbuffer cbHotReloadFullscreen : register(b0)
{
	float4 g_Data0;      // x: 描画先の幅, y: 高さ, z: HUD の拡大率, w: 全体の不透明度
	float4 g_Data1;      // xy: 枠（絵）の中心（HUD 座標）, z: 絵の一辺（HUD 座標）, w: 時間
	float4 g_Data2;      // x: 枠の半径, y: ふちの太さ, z: 縁取りの太さ（UV）, w: 光る強さ
	float4 g_Data3;      // x: 1 なら枠を描く, y: 1 なら枠の内側で切り抜く, z: 後光の広がり, w: 絵の解像度（ピクセル）
	float4 g_Data4;      // x: 1 なら絵は sRGB の値のまま（Rive）。乗算を外してから線形へ直して重ねる
	                     // y: 絵の高さ（HUD 座標。0 なら幅と同じ正方形）, z: 絵の高さ（ピクセル。0 なら幅と同じ）
	float4 g_PlateTop;
	float4 g_PlateBottom;
	float4 g_RimColor;
	float4 g_OutlineColor;
	float4 g_GlowColor;
	float4 g_Unused5;
};

Texture2D    g_Puppet  : register(t0);
SamplerState g_Sampler : register(s0);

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

float3 SrgbToLinear(float3 c)
{
	c = saturate(c);
	return (c <= 0.04045f) ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f);
}

// 乗算済み同士を重ねる（over）
float4 Over(float4 top, float4 bottom)
{
	return top + bottom * (1.0f - top.a);
}

// 絵を読む。外側は透明、端の近くはなめらかに消す（端の色を引き伸ばさない）。
float4 SamplePuppet(float2 uv)
{
	const float2 texSize = max(float2(g_Data3.w, g_Data4.z > 0.0f ? g_Data4.z : g_Data3.w), 1.0f);
	const float2 edge = min(uv, 1.0f - uv) * texSize;
	const float fade = saturate(min(edge.x, edge.y) / 1.5f);
	if (fade <= 0.0f) return 0.0f;
	return g_Puppet.SampleLevel(g_Sampler, saturate(uv), 0.0f) * fade;
}

float SampleAlpha(float2 uv)
{
	return SamplePuppet(uv).a;
}

float4 main(PSInput input) : SV_TARGET
{
	const float scale = max(g_Data0.z, 1.0e-4f);
	// 画面のピクセル → HUD 座標
	const float2 hud = float2(input.Pos.x - g_Data0.x * 0.5f, g_Data0.y * 0.5f - input.Pos.y) / scale;
	const float2 center = g_Data1.xy;
	const float size = max(g_Data1.z, 1.0f);
	const float sizeH = g_Data4.y > 0.0f ? g_Data4.y : size;   // 横長の絵（タイトルロゴなど）の高さ
	const float time = g_Data1.w;

	const float radius = g_Data2.x;
	const float ringW = max(g_Data2.y, 0.0f);
	const float flash = g_Data2.w;
	const bool drawFrame = g_Data3.x > 0.5f;
	const bool clip = g_Data3.y > 0.5f;
	const float glowW = max(g_Data3.z, 0.0f);
	const float outlineUv = g_Data2.z;

	const float2 local = hud - center;
	const float d = length(local);
	const float aa = 1.0f / scale; // 1 画面ピクセル（HUD 座標）

	// ---- 何も描かない範囲（丸で判定） ----
	const float pad = outlineUv * size + aa;
	const bool outsideImage = abs(local.x) > size * 0.5f + pad || abs(local.y) > sizeH * 0.5f + pad;
	if (drawFrame)
	{
		if (d > radius + ringW + glowW + 2.0f * aa && (clip || outsideImage)) discard;
	}
	else if (outsideImage)
	{
		discard;
	}

	float4 color = 0.0f;
	const float ringInner = radius - ringW * 0.5f;

	if (drawFrame)
	{
		// 後光（枠の外へふわっと広がる。脈打ち、光る時は強く）
		const float outside = max(d - radius, 0.0f);
		const float glowT = glowW > 0.0f ? saturate(1.0f - outside / glowW) : 0.0f;
		const float pulse = 0.75f + 0.25f * sin(time * 2.2f);
		const float glowA = glowT * glowT * (0.35f * pulse + flash * 0.5f) * step(radius, d);
		color = Over(float4(g_GlowColor.rgb, 1.0f) * glowA, color);

		// 台座の中身（上が明るい夜色、下が暗い）
		const float inside = saturate((radius - d) / aa + 0.5f);
		const float vy = saturate(local.y / (radius * 2.0f) + 0.5f);
		float4 plate = lerp(g_PlateBottom, g_PlateTop, vy);
		// 中の星のきらめき: 格子ごとに1つ、ずらした位置へ小さな点を置いて瞬かせる
		const float2 sp = local / max(radius, 1.0f) * 4.0f;
		const float2 cell = floor(sp);
		const float2 jitter = float2(Hash21(cell), Hash21(cell + 17.0f)) * 0.6f + 0.2f;
		const float starDist = length(frac(sp) - jitter);
		const float twinkle = 0.5f + 0.5f * sin(time * 2.5f + Hash21(cell + 5.0f) * 6.28f);
		const float stars = saturate(1.0f - starDist * 9.0f) * step(0.55f, Hash21(cell + 9.0f)) * twinkle;
		plate.rgb += g_RimColor.rgb * stars * 0.5f;
		plate.rgb += g_RimColor.rgb * flash * 0.25f;
		// ふちの内側を少し暗くして、奥行きを出す
		plate.rgb *= lerp(1.0f, 0.55f, saturate((d - (radius - 26.0f)) / 26.0f));
		color = Over(float4(plate.rgb * plate.a, plate.a) * inside, color);
	}

	// ---- パペット ----
	{
		const float2 uv = float2(local.x / size + 0.5f, 0.5f - local.y / sizeH);
		float4 pm = SamplePuppet(uv);
		if (g_Data4.x > 0.5f && pm.a > 1.0e-4f) pm.rgb = SrgbToLinear(pm.rgb / pm.a) * pm.a;

		// 白い縁取り: 周りの不透明度の最大（24 方向 × 2 段。途切れない）
		float around = 0.0f;
		if (outlineUv > 0.0f)
		{
			[unroll] for (int i = 0; i < 24; ++i)
			{
				const float a = 6.2831853f * (i + 0.5f) / 24.0f;
				const float2 dir = float2(cos(a), sin(a) * size / sizeH) * outlineUv;
				around = max(around, SampleAlpha(uv + dir));
				around = max(around, SampleAlpha(uv + dir * 0.5f));
			}
		}
		const float rim = saturate(around - pm.a);

		// 枠の内側で切り抜く（境目はふちの下に隠れる）
		const float keep = clip ? saturate((ringInner + ringW * 0.25f - d) / aa + 0.5f) : 1.0f;

		// 足元の影（台座の上に落とす）
		if (drawFrame)
		{
			const float inside = saturate((radius - d) / aa + 0.5f);
			const float shadowA = SampleAlpha(uv + float2(-0.012f, -0.018f)) * 0.35f * inside * keep;
			color = Over(float4(0.0f, 0.0f, 0.02f, 1.0f) * shadowA, color);
		}
		color = Over(float4(g_OutlineColor.rgb, 1.0f) * (rim * g_OutlineColor.a * keep), color);
		color = Over(pm * keep, color);
	}

	// ---- 金のふち（最後に一周まるごと重ねる。何にも隠れない） ----
	if (drawFrame && ringW > 0.0f)
	{
		const float halfW = ringW * 0.5f;
		const float ring = saturate((halfW - abs(d - radius)) / aa + 0.5f);
		// ふちの内外に細い暗い線を添えて、明るい絵の上でもくっきり見せる
		const float edgeLine = saturate((halfW + 1.2f - abs(d - radius)) / aa + 0.5f) - ring;
		color = Over(float4(0.05f, 0.02f, 0.10f, 1.0f) * edgeLine * 0.8f, color);
		// 上が明るく下が少し暗い金。光る時は明るく
		const float shine = 0.85f + 0.15f * saturate(local.y / max(radius, 1.0f) * 0.5f + 0.5f) + 0.2f * flash;
		color = Over(float4(g_RimColor.rgb * shine, 1.0f) * ring * g_RimColor.a, color);
	}

	color *= saturate(g_Data0.w);
	if (color.a <= 1.0e-4f) discard;
	return float4(color.rgb / color.a, color.a);
}
