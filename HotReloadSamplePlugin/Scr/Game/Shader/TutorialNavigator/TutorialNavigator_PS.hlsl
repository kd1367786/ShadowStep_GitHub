// チュートリアルの案内役を画面へ重ねる。
// Puppet2DRenderer が描いた絵（乗算済みアルファ）を読み、丸い台座・後光・白い縁取りを付けて出す。
// 位置と大きさは HUD 座標（1920x1080 基準・中心原点・+Y が上）で受け取る。

cbuffer cbHotReloadFullscreen : register(b0)
{
	float4 g_Data0;      // x: 描画先の幅, y: 高さ, z: HUD の拡大率, w: 全体の不透明度
	float4 g_Data1;      // xy: 絵の中心（HUD 座標）, z: 絵の一辺（HUD 座標）, w: 時間
	float4 g_Data2;      // x: 台座の半径, y: 台座の中心のずれ（絵の中心から）, z: 縁取りの太さ（UV）, w: 光る強さ
	float4 g_Data3;      // x: 1 なら絵は sRGB の値のまま（Live2D）。線形へ直してから重ねる
	                     // y: 1 なら台座の中心より下の絵を、台座の丸で切り抜く（頭は上へはみ出し、体の下は丸に収める）
	float4 g_Data4;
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

float4 main(PSInput input) : SV_TARGET
{
	const float scale = max(g_Data0.z, 1.0e-4f);
	// 画面のピクセル → HUD 座標
	const float2 hud = float2(input.Pos.x - g_Data0.x * 0.5f, g_Data0.y * 0.5f - input.Pos.y) / scale;
	const float2 center = g_Data1.xy;
	const float size = g_Data1.z;
	const float time = g_Data1.w;

	const float2 local = hud - center;
	// 絵の外側（後光の分も含めて）は何もしない
	if (abs(local.x) > size * 0.62f || abs(local.y) > size * 0.62f) discard;

	// ---- 丸い台座 ----
	const float radius = g_Data2.x;
	const float2 plateCenter = float2(0.0f, g_Data2.y);
	const float d = length(local - plateCenter);
	const float aa = 1.5f / scale;
	float4 color = 0.0f;

	// 後光（台座の外にふわっと）
	const float glow = saturate(1.0f - (d - radius) / 60.0f) * step(radius * 0.8f, d);
	const float pulse = 0.75f + 0.25f * sin(time * 2.2f);
	color = Over(float4(g_GlowColor.rgb, 1.0f) * (glow * glow * 0.35f * pulse + g_Data2.w * glow * 0.5f), color);

	// 台座の中身（上が明るい夜色、下が暗い）
	const float inside = saturate((radius - d) / aa + 0.5f);
	const float vy = saturate((local.y - plateCenter.y) / (radius * 2.0f) + 0.5f);
	float4 plate = lerp(g_PlateBottom, g_PlateTop, vy);
	// 中の星のきらめき: 格子ごとに1つ、ずらした位置へ小さな点を置いて瞬かせる
	const float2 sp = (local - plateCenter) / radius * 4.0f;
	const float2 cell = floor(sp);
	const float2 jitter = float2(Hash21(cell), Hash21(cell + 17.0f)) * 0.6f + 0.2f;
	const float starDist = length(frac(sp) - jitter);
	const float twinkle = 0.5f + 0.5f * sin(time * 2.5f + Hash21(cell + 5.0f) * 6.28f);
	const float stars = saturate(1.0f - starDist * 9.0f) * step(0.55f, Hash21(cell + 9.0f)) * twinkle;
	plate.rgb += g_RimColor.rgb * stars * 0.5f;
	plate.rgb += g_RimColor.rgb * g_Data2.w * 0.25f;
	color = Over(float4(plate.rgb * plate.a, plate.a) * inside, color);

	// 金のふち
	const float ringW = 4.0f;
	const float ring = saturate(1.0f - abs(d - radius) / (ringW * 0.5f + aa));
	color = Over(float4(g_RimColor.rgb, 1.0f) * ring * (0.9f + 0.1f * g_Data2.w), color);

	// ---- パペット ----
	// 絵の範囲の外は saturate で端を読む（端は透明なので何も出ない）。
	const float2 uv = float2(local.x / size + 0.5f, 0.5f - local.y / size);
	{
		float4 pm = g_Puppet.Sample(g_Sampler, saturate(uv));
		// Live2D は Cubism Editor と同じく sRGB の値のまま合成してある。乗算を外してから線形へ直す。
		if (g_Data3.x > 0.5f && pm.a > 1.0e-4f) pm.rgb = SrgbToLinear(pm.rgb / pm.a) * pm.a;
		// 白い縁取り: 周りの不透明度の最大
		const float o = g_Data2.z;
		float around = 0.0f;
		[unroll] for (int i = 0; i < 12; ++i)
		{
			const float a = 6.2831853f * i / 12.0f;
			around = max(around, g_Puppet.Sample(g_Sampler, saturate(uv + float2(cos(a), sin(a)) * o)).a);
		}
		const float rim = saturate(around - pm.a);
		// 台座の中心より下は丸の中だけ見せる（絵の四角の下端で体が水平に切れて見えないように）
		const float clipBelow = (g_Data3.y > 0.5f && local.y < plateCenter.y) ? saturate((radius - ringW * 0.5f - d) / aa + 0.5f) : 1.0f;
		// 足元の影（台座の上に落とす）
		const float shadowA = g_Puppet.Sample(g_Sampler, saturate(uv + float2(-0.012f, -0.018f))).a * 0.35f * inside * clipBelow;
		color = Over(float4(0.0f, 0.0f, 0.02f, 1.0f) * shadowA, color);
		color = Over(float4(g_OutlineColor.rgb, 1.0f) * rim * clipBelow, color);
		color = Over(pm * clipBelow, color);
		// 切り抜いた所の上へ、金のふちをもう一度重ねる（体の上でふちが途切れないように）
		if (g_Data3.y > 0.5f && local.y < plateCenter.y) color = Over(float4(g_RimColor.rgb, 1.0f) * ring, color);
	}

	color *= saturate(g_Data0.w);
	if (color.a <= 1.0e-4f) discard;
	return float4(color.rgb / color.a, color.a);
}
