// Live2D の描画（HRLive2D::Renderer）。
// 色の計算は公式の D3D11 描画（CubismEffect.fx の PixelNormal / PixelMasked）と同じ。
// テクスチャはストレートアルファ（乗算済みでない）、出力は乗算済みアルファ。
// 頂点は CPU 側でクリップ座標まで直してある。

cbuffer DrawConstants : register(b0)
{
	float4 g_Base;      // rgb: モデル色, a: 不透明度
	float4 g_Multiply;  // 乗算色
	float4 g_Screen;    // スクリーン色
	float4 g_Params;    // x: マスク（0 無し / 1 通常 / 2 反転）
};

Texture2D    g_Tex     : register(t0);
Texture2D    g_Mask    : register(t1);
SamplerState g_Sampler : register(s0);

struct VSInput
{
	float2 pos : POSITION;
	float2 uv  : TEXCOORD;
};

struct VSOutput
{
	float4 pos : SV_POSITION;
	float2 uv  : TEXCOORD0;
};

VSOutput VSMain(VSInput input)
{
	VSOutput o;
	o.pos = float4(input.pos, 0.0f, 1.0f);
	o.uv = input.uv;
	return o;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
	float4 texColor = g_Tex.Sample(g_Sampler, input.uv);
	texColor.rgb = texColor.rgb * g_Multiply.rgb;
	texColor.rgb = (texColor.rgb + g_Screen.rgb) - (texColor.rgb * g_Screen.rgb);
	float4 color = texColor * g_Base;
	color.rgb *= color.a;

	if (g_Params.x > 0.5f)
	{
		// マスクは描画先と同じ大きさなので、同じピクセルを読む
		float mask = g_Mask.Load(int3(int2(input.pos.xy), 0)).r;
		if (g_Params.x > 1.5f) mask = 1.0f - mask;
		color *= mask;
	}
	return color;
}

// マスク: テクスチャの不透明度を書く（重なりは MAX で合成）
float4 PSMask(VSOutput input) : SV_TARGET
{
	float a = g_Tex.Sample(g_Sampler, input.uv).a;
	return float4(a, a, a, a);
}
