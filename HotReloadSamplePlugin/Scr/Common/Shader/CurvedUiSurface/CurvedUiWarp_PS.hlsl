// 歪めながら合成するピクセルシェーダー。
//
// 元→先の変換は「列ごとに縦へずらして縦に伸縮する」だけなので、
// 逆変換が厳密に解ける。だから出力画素から元画素を1回サンプルするだけで済む。
//   dstY = anchorY + (srcY - anchorY) * thickness(x) + offsetY(x)
//   srcY = anchorY + (dstY - offsetY(x) - anchorY) / thickness(x)
//
// 回転は入れない。列ごとの縦ずらしが連続していれば、
// 見た目の傾きは隣接列との差から自然に生まれる。

cbuffer cbWarp : register(b0)
{
	float4 g_data0; // x:centerX y:curveDepth z:halfWidth w:curveSkew
	float4 g_data1; // x:anchorY y:thicknessLeft z:thicknessRight w:thicknessPower
	float4 g_data2; // x:waistPosition y:waistDepth z:waistWidth w:thicknessAnchor
	float4 g_data3; // x:rtWidth y:rtHeight z:linearRise w:waveAmplitude
	float4 g_data4; // x:waveFreq y:wavePhase z:thicknessWave w:thicknessWaveFreq
	float4 g_extra; // x:thicknessWavePhase
	float4 g_color1;
	float4 g_color2;
	float4 g_color3;
	float4 g_color4;
	float4 g_color5;
};

Texture2D g_Tex : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

float ResolveThickness(float u)
{
	float shaped = pow(saturate(u), max(g_data1.w, 0.01f));
	float taper = g_data1.y + (g_data1.z - g_data1.y) * shaped;

	float w = max(g_data2.z, 0.01f);
	float d = (u - g_data2.x) / w;
	float waist = 1.0f - g_data2.y * exp(-0.5f * d * d);

	// ところどころ太く細くするうねり。
	float ripple = 1.0f + g_data4.z * sin(g_data4.w * 3.14159265f * u + g_extra.x);

	return max(taper * waist * ripple, 0.0001f);
}

float4 main(PSInput input) : SV_TARGET
{
	float rtW = max(g_data3.x, 1.0f);
	float rtH = max(g_data3.y, 1.0f);

	// 画面中心が原点、+Yが上の2D座標へ移す。Sprite2Dと同じ取り方。
	float x2d = (input.UV.x - 0.5f) * rtW;
	float y2d = (0.5f - input.UV.y) * rtH;

	// half はHLSLの組み込み型名なので変数名には使えない。
	float halfSpan = max(abs(g_data0.z), 1.0f);
	float t = (x2d - g_data0.x) / halfSpan;
	// 斜めの振り + 弧 + うねり。弧だけだと単調になるので3つ重ねる。
	float rise = -g_data3.z * t;
	float arc = -g_data0.y * (t * t + g_data0.w * t * t * t);
	float wave = g_data3.w * sin(g_data4.x * 3.14159265f * t + g_data4.y);
	float offsetY = rise + arc + wave;

	float u = saturate(0.5f + (x2d - g_data0.x) / (2.0f * halfSpan));
	float thickness = ResolveThickness(u);

	// 細らせる時にどの辺を残すか。thicknessAnchorが0なら基準線のまま中心へ縮む。
	float anchorY = g_data1.x;

	float srcY2d = anchorY + (y2d - offsetY - anchorY) / thickness;
	float srcV = 0.5f - srcY2d / rtH;

	// 元の範囲外は何も無かったことにする。Clampサンプラーの端色を引き伸ばさない。
	if (srcV < 0.0f || srcV > 1.0f) return float4(0, 0, 0, 0);

	return g_Tex.Sample(g_Sampler, float2(input.UV.x, srcV));
}
