cbuffer cbHotReloadFullscreen : register(b0)
{
	// data0: time, opacity, stripeAngleRad, stripeWidth
	float4 g_Data0;
	// data1: stripeScroll, stripeSoftness, halftoneScale, halftoneStrength
	float4 g_Data1;
	// data2: halftoneScroll, burstStrength, burstSpin, aspect
	float4 g_Data2;
	// data3: burstCenterX, burstCenterY, vignette, flashPulse
	float4 g_Data3;
	// data4: selectionKick, rayCount, grain, stripeStrength
	float4 g_Data4;
	float4 g_BackColor;
	float4 g_StripeColor;
	float4 g_HalftoneColor;
	float4 g_AccentColor;
	float4 g_FlashColor;
	// holeRadius, holeSoftness, windowHalfHeight, windowCenterY
	float4 g_Hole;
	// 色は rgb しか使わないので、空いている w に窓の設定を詰めている。
	//   g_BackColor.w     : windowAngleRad
	//   g_StripeColor.w   : windowSoftness
	//   g_HalftoneColor.w : windowEdgeWidth
	//   g_AccentColor.w   : windowJag
	//   g_FlashColor.w    : windowTintStrength
};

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

float2 Rotate2D(float2 v, float radians)
{
	float s = sin(radians);
	float c = cos(radians);
	return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

float4 main(PSInput input) : SV_TARGET
{
	float time = g_Data0.x;
	float opacity = saturate(g_Data0.y);
	if (opacity <= 0.001f) discard;

	float stripeAngle = g_Data0.z;
	float stripeWidth = max(g_Data0.w, 0.01f);
	float stripeScroll = g_Data1.x;
	float stripeSoftness = clamp(g_Data1.y, 0.001f, 0.49f);
	float halftoneScale = max(g_Data1.z, 1.0f);
	float halftoneStrength = saturate(g_Data1.w);
	float halftoneScroll = g_Data2.x;
	float burstStrength = saturate(g_Data2.y);
	float burstSpin = g_Data2.z;
	float aspect = max(g_Data2.w, 0.01f);
	float2 burstCenter = float2(g_Data3.x, g_Data3.y);
	float vignette = saturate(g_Data3.z);
	float flashPulse = saturate(g_Data3.w);
	float selectionKick = saturate(g_Data4.x);
	float rayCount = max(g_Data4.y, 1.0f);
	float grain = max(g_Data4.z, 0.0f);
	float stripeStrength = saturate(g_Data4.w);
	float holeRadius = max(g_Hole.x, 0.0f);
	float holeSoftness = max(g_Hole.y, 0.001f);

	float2 uv = input.UV;
	float2 centered = uv - 0.5f;
	// 縦を基準にアスペクトを直す。こうしないと画面比を変えた時に
	// ストライプの角度とドットの丸さが一緒に崩れる。
	float2 ac = float2(centered.x * aspect, centered.y);

	float3 col = g_BackColor.rgb;

	// ---- 放射バースト ----
	// 中心を画面の外側寄りへ置くと、視線が選択中の方向へ流れる。
	// 中心付近は帯が潰れて汚くなるので、距離でマスクして抜く。
	float2 rayVec = ac - burstCenter;
	float rayAngle = atan2(rayVec.y, rayVec.x) + time * burstSpin;
	float rays = 0.5f + 0.5f * cos(rayAngle * rayCount);
	rays = smoothstep(0.42f, 0.78f, rays);
	float rayFalloff = saturate(length(rayVec) * 1.7f);
	col = lerp(col, g_AccentColor.rgb, rays * rayFalloff * burstStrength);

	// ---- 斜めストライプ ----
	// 三角波にしてから閾値を切る。frac をそのまま使うと片側の縁だけ硬くなる。
	float2 stripeDir = float2(cos(stripeAngle), sin(stripeAngle));
	float stripeProj = dot(ac, stripeDir) + time * stripeScroll;
	float stripeTri = abs(frac(stripeProj / stripeWidth) - 0.5f) * 2.0f;
	float stripe = 1.0f - smoothstep(0.5f - stripeSoftness, 0.5f + stripeSoftness, stripeTri);
	col = lerp(col, g_StripeColor.rgb, stripe * stripeStrength);

	// ---- ハーフトーン ----
	// ストライプと目が揃うとモアレになるため、格子だけ別の角度へ倒す。
	// ドット半径を画面端ほど太らせて、中央を軽く見せる。
	float2 hp = Rotate2D(ac, stripeAngle + 0.45f) * halftoneScale;
	hp += float2(time * halftoneScroll, time * halftoneScroll * 0.55f);
	float2 cell = frac(hp) - 0.5f;
	float dotRadius = lerp(0.10f, 0.42f, saturate(length(ac) * 1.35f));
	float dots = 1.0f - smoothstep(dotRadius - 0.07f, dotRadius + 0.07f, length(cell));
	col = lerp(col, g_HalftoneColor.rgb, dots * halftoneStrength);

	// ---- 選択が変わった瞬間の輪 ----
	// kick は 1 から 0 へ落ちる。半径をその逆で伸ばすと、外へ抜けていく輪になる。
	if (selectionKick > 0.001f)
	{
		float ringRadius = (1.0f - selectionKick) * 1.15f;
		float ring = 1.0f - smoothstep(0.0f, 0.14f, abs(length(ac) - ringRadius));
		col = lerp(col, g_FlashColor.rgb, ring * selectionKick * 0.85f);
	}

	// ---- 決定フラッシュ ----
	col = lerp(col, g_FlashColor.rgb, flashPulse);

	// ---- ビネット ----
	float vig = 1.0f - smoothstep(0.32f, 0.95f, length(centered) * 1.28f);
	col *= lerp(1.0f, vig, vignette);

	// ---- グレイン ----
	// 平面塗りだけだとバンディングが出るので、最後に軽く散らす。
	if (grain > 0.0001f)
	{
		float n = Hash21(uv * 940.0f + frac(time) * 71.0f) - 0.5f;
		col += n * grain;
	}

	float alpha = opacity;

	// ---- 斜めの窓 ----
	// 傾けた座標系で上下の距離を測り、帯の内側を抜く。
	// 縁は帯のすぐ外側へ置くので、窓を開いても白い線の太さは変わらない。
	float windowHalf = g_Hole.z;
	if (windowHalf > 0.0001f)
	{
		float windowAngle = g_BackColor.w;
		float windowSoft = max(g_StripeColor.w, 0.0005f);
		float edgeWidth = max(g_HalftoneColor.w, 0.0f);
		float jag = max(g_AccentColor.w, 0.0f);
		float tint = saturate(g_FlashColor.w);

		float2 wp = Rotate2D(float2(ac.x, ac.y - g_Hole.w), -windowAngle);
		// 上と下で位相をずらした三角波。同じ波にすると帯全体が波打つだけに見える。
		float jagTop = jag * abs(frac(wp.x * 2.5f) - 0.5f) * 2.0f;
		float jagBottom = jag * abs(frac(wp.x * 2.5f + 0.5f) - 0.5f) * 2.0f;
		float dist = (wp.y < 0.0f)
			? (-wp.y - (windowHalf - jagTop))
			: (wp.y - (windowHalf - jagBottom));

		float inside = 1.0f - smoothstep(-windowSoft, windowSoft, dist);
		float edge = smoothstep(-windowSoft, windowSoft, dist)
			* (1.0f - smoothstep(edgeWidth - windowSoft, edgeWidth + windowSoft, dist));
		if (edgeWidth <= 0.0001f) edge = 0.0f;

		col = lerp(col, g_FlashColor.rgb, edge);
		col = lerp(col, g_AccentColor.rgb, inside);
		alpha *= lerp(1.0f, tint, inside);

		// 決定フラッシュは窓の中にも出す。抜いたままだと窓だけ光らず穴に見える。
		col = lerp(col, g_FlashColor.rgb, flashPulse * inside);
		alpha = lerp(alpha, opacity, flashPulse * inside);
	}

	// ---- 中心の抜き ----
	// 後ろの3Dを覗かせたい時だけ使う。0なら何も抜かない。
	if (holeRadius > 0.0001f)
	{
		float hole = 1.0f - smoothstep(holeRadius - holeSoftness, holeRadius + holeSoftness, length(ac));
		alpha *= saturate(1.0f - hole);
	}

	return float4(saturate(col), alpha);
}
