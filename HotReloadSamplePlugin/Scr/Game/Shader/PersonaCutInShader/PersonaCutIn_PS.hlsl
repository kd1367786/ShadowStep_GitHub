cbuffer cbHotReloadFullscreen : register(b0)
{
	float4 g_Data0;        // time, opacity, aspect, hasGhost
	float4 g_Ghost;        // centerX, centerY, height, rotationRad
	float4 g_Echo;         // centerX, centerY, height, rotationRad
	float4 g_Plate;        // windowEdgeWidth, windowJag, calmStart, plateStrength
	float4 g_Sun;          // x, y, beamHalfAngleRad, beamStrength
	float4 g_PlateColor;   // rgb, w: -
	float4 g_InkColor;     // rgb, w: inkThreshold（地の明るさ）
	float4 g_DarkColor;    // rgb, w: darkThreshold（光）
	float4 g_MidColor;     // rgb, w: lightThreshold（光）
	float4 g_LightColor;   // rgb, w: outlineWidth
	float4 g_OutlineColor; // rgb, w: rimWidth
	float4 g_Accent;       // rgb, w: dropStrength
	float4 g_React;        // dropOffsetX, dropOffsetY, kick, kickDirection
	float4 g_Beam;         // rgb, w: flash
	float4 g_EchoColor;    // rgb, w: echoStrength
	float4 g_Window;       // halfHeight, centerY, angleRad, windowBeamKeep
	float4 g_RimColor;     // rgb, w: halftoneScale
	float4 g_Misc;         // beamSlats, echoWindowKeep, trailStrength, fresnelRim
	float4 g_Calm;         // calmEnd, plateTop, plateLineWidth, -
	float4 g_Flood;        // originX, originY, radius, -
	float4 g_FloodColor;   // rgb, w: ripple（負で無し）
	float4 g_Pool;         // radiusX, radiusY, clipAtPool, -
	float4 g_Squash;       // squashX, squashY, hover, -
};

// R: 光の当たり具合  G: 地の明るさ  B: 輪郭の近さ  A: 被覆
Texture2D    g_Capture : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float kPi = 3.14159265f;

float2 Rotate2D(float2 v, float radians)
{
	float s = sin(radians);
	float c = cos(radians);
	return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// 画面座標 p を、中心 c・一辺 h・回転 rot で置いた正方形のUVへ戻す。
float2 SpriteUV(float2 p, float2 c, float h, float rot)
{
	float2 l = Rotate2D(p - c, -rot) / max(h, 1.0e-4f);
	return l + 0.5f;
}

bool InUnit(float2 uv)
{
	return all(uv >= 0.0f) && all(uv <= 1.0f);
}

// 本体の伸び縮み。足元（描いた正方形の下端より少し上）を支点にする。
float2 SquashUV(float2 uv)
{
	float2 s = max(g_Squash.xy, float2(0.3f, 0.3f));
	const float pivotY = 0.94f;
	uv.x = (uv.x - 0.5f) / s.x + 0.5f;
	uv.y = (uv.y - pivotY) / s.y + pivotY;
	return uv;
}

float GhostAlpha(float2 p, float2 c, float h, float rot)
{
	float2 uv = SpriteUV(p, c, h, rot);
	if (!InUnit(uv)) return 0.0f;
	return g_Capture.SampleLevel(g_Sampler, uv, 0.0f).a;
}

// 本体用（伸び縮みあり）
float BodyAlpha(float2 p, float2 c, float h, float rot)
{
	float2 uv = SquashUV(SpriteUV(p, c, h, rot));
	if (!InUnit(uv)) return 0.0f;
	return g_Capture.SampleLevel(g_Sampler, uv, 0.0f).a;
}

// 影だまりの面（足元の高さ）より下は見せない。主役が影へ沈む・影から出る時に使う。
float PoolClip(float2 p)
{
	if (g_Pool.z < 0.5f) return 1.0f;
	return 1.0f - smoothstep(-0.002f, 0.002f, p.y - g_Flood.y);
}

// 網点。coverage 0..1 で点の面積が変わる。
float DotMask(float2 p, float scale, float angle, float coverage)
{
	float2 q = Rotate2D(p, angle) * scale;
	float2 cell = frac(q) - 0.5f;
	float r = sqrt(saturate(coverage)) * 0.64f;
	return 1.0f - smoothstep(r - 0.08f, r + 0.08f, length(cell));
}

// 不透明度つきで上へ重ねる。acc は乗算済みの色とアルファ。
void Over(inout float4 acc, float3 color, float alpha)
{
	alpha = saturate(alpha);
	acc.rgb = color * alpha + acc.rgb * (1.0f - alpha);
	acc.a = alpha + acc.a * (1.0f - alpha);
}

// 窓の下縁（白線の外側）から下なら1。cmp_PersonaBackdrop の窓と同じ式で測る。
float BelowWindow(float2 ac)
{
	float halfH = g_Window.x;
	if (halfH <= 0.0001f) return 0.0f;
	float2 wp = Rotate2D(float2(ac.x, ac.y - g_Window.y), -g_Window.z);
	float jagBottom = max(g_Plate.y, 0.0f) * abs(frac(wp.x * 2.5f + 0.5f) - 0.5f) * 2.0f;
	float dist = wp.y - (halfH - jagBottom);
	float edge = max(g_Plate.x, 0.0f);
	return smoothstep(edge - 0.0015f, edge + 0.0015f, dist);
}

float WindowInside(float2 ac)
{
	float halfH = g_Window.x;
	if (halfH <= 0.0001f) return 0.0f;
	float2 wp = Rotate2D(float2(ac.x, ac.y - g_Window.y), -g_Window.z);
	return 1.0f - smoothstep(-0.003f, 0.003f, abs(wp.y) - halfH);
}

float4 main(PSInput input) : SV_TARGET
{
	float time = g_Data0.x;
	float opacity = saturate(g_Data0.y);
	if (opacity <= 0.001f) discard;
	float aspect = max(g_Data0.z, 0.01f);

	float2 ac = float2((input.UV.x - 0.5f) * aspect, input.UV.y - 0.5f);

	float2 ghostC = g_Ghost.xy;
	float ghostH = g_Ghost.z;
	float ghostRot = g_Ghost.w;
	float2 sun = g_Sun.xy;
	float window = WindowInside(ac);
	float flash = saturate(g_Beam.w);
	float kick = saturate(g_React.z);
	float kickDir = (g_React.w < 0.0f) ? -1.0f : 1.0f;

	// 文字の下敷き。水平な上辺より下と、窓の下縁より下を1色で塗る。
	float plateEdge = ac.y - g_Calm.y;
	float plate = max(BelowWindow(ac), smoothstep(-0.0012f, 0.0012f, plateEdge)) * saturate(g_Plate.w);
	// 光と影は、下の文字の高さへ近づくほど消す。下敷きの中には入れない。
	float calm = smoothstep(g_Plate.z, max(g_Calm.x, g_Plate.z + 0.001f), ac.y);
	float open = (1.0f - plate) * (1.0f - calm);

	float4 acc = float4(0.0f, 0.0f, 0.0f, 0.0f);

	// ---- 1. 光の帯 ----
	// 光源から主役へ向けた軸の周りだけを照らす。主役は必ず光の中に立ち、
	// その先の壁に影が落ちる。光と影の向きを1本に揃えるのが版面の芯。
	if (g_Sun.w > 0.0001f)
	{
		float2 axis = normalize(ghostC - sun);
		float2 v = ac - sun;
		float diff = atan2(axis.x * v.y - axis.y * v.x, dot(axis, v));
		float halfAngle = max(g_Sun.z, 0.001f);
		float core = 1.0f - smoothstep(halfAngle - 0.002f, halfAngle + 0.002f, abs(diff));
		float wide = 1.0f - smoothstep(halfAngle * 1.9f - 0.002f, halfAngle * 1.9f + 0.002f, abs(diff));
		// 帯の中に細い光の筋を数本。ゆっくり横へずらして空気が動いて見えるようにする。
		float n = diff / halfAngle;
		float slat = pow(saturate(0.5f + 0.5f * cos(n * kPi * 3.5f + time * 0.35f)), 10.0f) * g_Misc.x;
		float falloff = 1.0f - 0.55f * smoothstep(0.4f, 2.6f, length(v));
		float beamA = (core * (0.75f + 0.45f * slat) + (wide - core) * 0.32f) * g_Sun.w * falloff;
		beamA *= lerp(1.0f, g_Window.w, window) * open;
		Over(acc, g_Beam.rgb, beamA);
	}

	// ---- 2. 壁の影 ----
	// 光の先へ、主役の輪郭を大きく落とす。斜線で埋めて、塗り潰しより一段軽く見せる。
	if (g_EchoColor.w > 0.0001f)
	{
		float echo = GhostAlpha(ac, g_Echo.xy, g_Echo.z, g_Echo.w);
		if (echo > 0.001f)
		{
			float hatchCoord = dot(ac, float2(0.866f, 0.5f)) * 64.0f + time * 0.6f;
			float hatch = smoothstep(0.42f, 0.5f, abs(frac(hatchCoord) - 0.5f));
			// 輪郭のすぐ内側だけは斜線を切らずに塗る。形が網に溶けないように。
			float edge = saturate(1.0f - GhostAlpha(ac, g_Echo.xy, g_Echo.z * 0.965f, g_Echo.w));
			float echoA = echo * g_EchoColor.w * saturate(0.45f + 0.55f * max(hatch, edge));
			echoA *= lerp(1.0f, g_Misc.y, window) * open;
			Over(acc, g_EchoColor.rgb, echoA);
		}
	}

	// ---- 3. 文字の下敷き ----
	// 上辺に白線を1本。窓の縁と同じ白で、版面の線をそろえる。
	if (plate > 0.0001f)
	{
		Over(acc, g_PlateColor.rgb, plate);
	}
	if (g_Calm.z > 0.0001f && g_Plate.w > 0.0001f)
	{
		float lw = g_Calm.z;
		float topLine = smoothstep(-lw - 0.0012f, -lw, plateEdge) * (1.0f - smoothstep(-0.0012f, 0.0f, plateEdge));
		Over(acc, g_OutlineColor.rgb, topLine * saturate(g_Plate.w));
	}

	// ---- ワールド切り替え: あふれ出す影 ----
	// 足元から、縁を揺らしながら画面いっぱいまで広がる。縁の手前は少し暗く、縁には細い光を入れる。
	float floodR = g_Flood.z;
	if (floodR > 0.0001f)
	{
		float2 d = ac - g_Flood.xy;
		float dist = length(d);
		float ang = atan2(d.y, d.x);
		float wobble = 0.050f * sin(ang * 5.0f + time * 2.3f)
					 + 0.032f * sin(ang * 11.0f - time * 3.1f)
					 + 0.018f * sin(ang * 23.0f + time * 5.7f);
		float edgeR = floodR * (1.0f + wobble * saturate(floodR * 2.5f));
		// 影だまりと同じくらいまで縮んだら、影だまりへ溶け込ませる。小さな塊のまま残すと足元に半球が浮いて見える。
		float poolR = max(g_Pool.x, 0.02f);
		float merge = smoothstep(poolR * 1.1f, poolR * 2.6f, floodR);
		float inside = (1.0f - smoothstep(edgeR - 0.0025f, edgeR + 0.0025f, dist)) * merge;
		float ahead = (1.0f - smoothstep(edgeR, edgeR + 0.10f, dist)) * (1.0f - inside) * merge;
		Over(acc, float3(0.0f, 0.0f, 0.0f), ahead * 0.45f);
		// 影の中は真っ平らにせず、縁の近くだけ色を残す。
		float3 inkCol = lerp(g_FloodColor.rgb, g_Accent.rgb * 0.35f, (1.0f - smoothstep(0.0f, 0.14f, edgeR - dist)) * 0.6f);
		Over(acc, inkCol, inside);
		float rimBand = smoothstep(edgeR - 0.012f, edgeR - 0.004f, dist) * inside;
		Over(acc, g_Accent.rgb, rimBand * 0.9f);
	}

	// ---- ワールド切り替え: 足元の影だまり ----
	if (g_Pool.x > 0.0001f)
	{
		float2 q = (ac - g_Flood.xy) / float2(g_Pool.x, max(g_Pool.y, 1.0e-4f));
		float e = length(q);
		float poolFill = 1.0f - smoothstep(0.97f, 1.0f, e);
		Over(acc, g_FloodColor.rgb, poolFill);
		float poolRim = smoothstep(0.90f, 0.96f, e) * poolFill;
		Over(acc, g_Accent.rgb, poolRim * 0.85f);
		// 触れた所から広がる波紋を2重に。
		float rp = g_FloodColor.w;
		if (rp >= 0.0f)
		{
			[unroll]
			for (int r = 0; r < 2; ++r)
			{
				float k = saturate(rp - r * 0.22f);
				float ringR = 1.0f + k * 0.9f;
				float ring = 1.0f - smoothstep(0.0f, 0.05f, abs(e - ringR));
				Over(acc, g_Accent.rgb, ring * (1.0f - k) * 0.7f * step(0.001f, k));
			}
		}
	}

	// 本体まわりは近くの画素だけ見る。全画面で何度もサンプルしないように、外側を先に切る。
	float2 local = Rotate2D(ac - ghostC, -ghostRot) / max(ghostH, 1.0e-4f);
	float reach = 0.08f + kick * 0.25f + max(abs(g_Squash.x - 1.0f), abs(g_Squash.y - 1.0f)) * 0.6f;
	bool nearGhost = g_Data0.w > 0.5f && abs(local.x) < 0.5f + reach && abs(local.y) < 0.5f + reach;
	float poolClip = PoolClip(ac);

	if (nearGhost)
	{
		// ---- 4. 選択切り替えの残像 ----
		if (kick > 0.001f && g_Misc.z > 0.0001f)
		{
			[unroll]
			for (int i = 1; i <= 3; ++i)
			{
				float2 c = ghostC - float2(kickDir * 0.055f * i * kick, 0.0f);
				float trail = BodyAlpha(ac, c, ghostH, ghostRot) * poolClip;
				Over(acc, g_Accent.rgb, trail * g_Misc.z * kick * (1.0f - 0.28f * i));
			}
		}

		// ---- 5. ずらし影 ----
		// 切り抜きを紙で重ねたように、光と反対側へ平行にずらした色面を置く。
		float drop = BodyAlpha(ac, ghostC + g_React.xy, ghostH, ghostRot) * poolClip;
		Over(acc, g_Accent.rgb, drop * g_Accent.w);

		// ---- 6. 白フチ ----
		float hover = saturate(g_Squash.z);
		float outlineW = g_LightColor.w * (1.0f + hover * 0.7f);
		if (outlineW > 0.0001f)
		{
			float outline = 0.0f;
			[unroll]
			for (int k = 0; k < 12; ++k)
			{
				float a = (k / 12.0f) * 2.0f * kPi;
				outline = max(outline, BodyAlpha(ac + float2(cos(a), sin(a)) * outlineW, ghostC, ghostH, ghostRot));
			}
			float3 oc = lerp(g_OutlineColor.rgb, g_RimColor.rgb, hover * (0.5f + 0.5f * sin(time * 6.0f)) * 0.6f);
			Over(acc, oc, smoothstep(0.2f, 0.6f, outline) * poolClip);
		}

		// ---- 7. 本体 ----
		float2 uv = SquashUV(SpriteUV(ac, ghostC, ghostH, ghostRot));
		if (InUnit(uv))
		{
			float4 cap = g_Capture.SampleLevel(g_Sampler, uv, 0.0f);
			if (cap.a > 0.001f)
			{
				float light = cap.r;
				float lum = cap.g;
				float fresnel = cap.b;
				const float e = 0.012f;
				float tInk = g_InkColor.w;
				float tDark = g_DarkColor.w;
				float tLight = g_MidColor.w;

				float3 col = g_DarkColor.rgb;
				// 影から中間への境目だけ網点でつなぐ。ベタの2値だと立体が抜けて切り紙になりすぎる。
				float bandWidth = 0.14f;
				float coverage = saturate((light - (tDark - bandWidth)) / bandWidth);
				float dots = DotMask(ac, g_RimColor.w, 0.785f, coverage * coverage * 0.85f);
				col = lerp(col, g_MidColor.rgb, dots * (1.0f - smoothstep(tDark - e, tDark + e, light)) * step(tDark - bandWidth, light));
				col = lerp(col, g_MidColor.rgb, smoothstep(tDark - e, tDark + e, light));
				col = lerp(col, g_LightColor.rgb, smoothstep(tLight - e, tLight + e, light));
				// 顔の瞳・ほっぺなど、色の付いた所（B が負。R が色相）はその色で塗る。明るさは元の塗りに合わせる。
				float keep = saturate(-cap.b);
				if (keep > 0.001f)
				{
					float hue = frac(cap.r - 0.25f + 1.0f);
					float sat = saturate(-cap.b - 1.0f);
					float3 pure = saturate(abs(frac(hue + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
					float3 rgb = lerp(float3(1.0f, 1.0f, 1.0f), pure, sat);
					float y = dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
					float target = pow(saturate(lum), 2.2f);
					float3 spot = saturate(rgb * min(target / max(y, 1.0e-4f), 1.0f / max(max(rgb.r, max(rgb.g, rgb.b)), 1.0e-4f)));
					col = lerp(col, spot, keep);
				}
				// 目・口・角など、地の塗りが暗い所は墨で締める。
				col = lerp(col, g_InkColor.rgb, 1.0f - smoothstep(tInk - e, tInk + e, lum));

				// 光の側の輪郭に暖色の縁。白フチの内側に1本入れると、光源の位置が読める。
				float rimW = g_OutlineColor.w;
				if (rimW > 0.0001f)
				{
					float2 toLight = normalize(sun - ghostC);
					float inner = BodyAlpha(ac + toLight * rimW, ghostC, ghostH, ghostRot);
					float rim = saturate(cap.a - inner);
					col = lerp(col, g_RimColor.rgb, smoothstep(0.15f, 0.5f, rim));
				}
				// 光の当たる側の回り込みにも薄く入れる。
				col = lerp(col, g_RimColor.rgb, smoothstep(0.72f, 0.92f, fresnel) * smoothstep(0.55f, 0.75f, light) * g_Misc.w);

				Over(acc, col, smoothstep(0.35f, 0.65f, cap.a) * poolClip);
			}
		}
	}

	if (acc.a <= 0.001f) discard;

	float3 outColor = acc.rgb / acc.a;
	outColor = lerp(outColor, float3(1.0f, 1.0f, 1.0f), flash * 0.85f * (1.0f - plate));
	return float4(saturate(outColor), saturate(acc.a) * opacity);
}
